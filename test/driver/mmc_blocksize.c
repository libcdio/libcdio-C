/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that mmc_read_data_sectors() reads only sectors whose user data
   is of the size it is given, and refuses sizes no data sector has,
   without requiring an optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/mmc.h>
#include "../../lib/driver/cdio_private.h"
#include "../../lib/driver/generic.h"

/* More than one READ CD command reads */
#define BLOCKS 60
#define START  16

/* The sector types of READ CD, and the user data a drive sends for each */
enum { TYPE_CDDA = 1, TYPE_MODE1, TYPE_MODE2, TYPE_FORM1, TYPE_FORM2 };
static const unsigned int user_data[] = { 0, 2352, 2048, 2336, 2048, 2328 };

static uint8_t data[BLOCKS * CDIO_CD_FRAMESIZE_RAW + 1];
static generic_img_private_t env;
static int disc_type;           /* the type of all of the disc's sectors */
static int sense_key;           /* fail with this, if not 0 */
static bool b_sense;            /* does the driver say why a read failed? */
static bool b_overrun;          /* a command had no room for its data */
static unsigned int i_commands;

/* What byte i of the user data of sector lsn is */
static uint8_t
pattern(unsigned int lsn, unsigned int i)
{
  return (uint8_t) (1 + (lsn * 7 + i * 3 + i / 256) % 250);
}

static driver_return_code_t
fail(int key)
{
  cdio_mmc_request_sense_t sense;

  memset(&sense, 0, sizeof(sense));
  sense.sense_key = key;
  memcpy(env.scsi_mmc_sense, &sense, sizeof(sense));
  env.scsi_mmc_sense_valid = b_sense ? (int) sizeof(sense) : 0;
  return DRIVER_OP_ERROR;
}

/* Stands in for a driver's run_mmc_cmd, with a drive that sends all of
   the user data of the sectors, as real ones do. */
static driver_return_code_t
read_cd(void *p_user_data, unsigned int i_timeout_ms,
        unsigned int i_cdb, const mmc_cdb_t *p_cdb,
        cdio_mmc_direction_t e_direction, unsigned int i_buf,
        void *p_buf)
{
  const uint8_t *cdb = p_cdb->field;
  const int type = (cdb[1] >> 2) & 7;
  const unsigned int lsn = (unsigned int) cdb[2] << 24 | cdb[3] << 16
    | cdb[4] << 8 | cdb[5];
  const unsigned int blocks = cdb[6] << 16 | cdb[7] << 8 | cdb[8];
  unsigned int i, j;

  (void) p_user_data; (void) i_timeout_ms; (void) i_cdb; (void) e_direction;
  i_commands++;
  env.scsi_mmc_sense_valid = 0;
  if (0 != type && type != disc_type)
    return fail(CDIO_MMC_SENSE_KEY_ILLEGAL_REQUEST);
  if (0 != sense_key)
    return fail(sense_key);
  if (blocks * user_data[disc_type] > i_buf) {
    b_overrun = true;
    return DRIVER_OP_ERROR;
  }
  for (i = 0; i < blocks; i++)
    for (j = 0; j < user_data[disc_type]; j++)
      *((uint8_t *) p_buf + i * user_data[disc_type] + j)
        = pattern(lsn + i, j);
  return DRIVER_OP_SUCCESS;
}

/* Are there i_blocks blocks of i_blocksize bytes in data, and no more? */
static bool
data_is_right(unsigned int i_blocksize, unsigned int i_blocks)
{
  unsigned int i, j;

  for (i = 0; i < i_blocks; i++)
    for (j = 0; j < i_blocksize; j++)
      if (data[i * i_blocksize + j] != pattern(START + i, j))
        return false;
  return 0 == data[i_blocks * i_blocksize];
}

int
main(void)
{
  static const uint16_t sizes[] = {
    ISO_BLOCKSIZE, M2F2_SECTOR_SIZE, M2F2_SECTOR_SIZE + 4, M2RAW_SECTOR_SIZE
  };
  static const uint16_t bad_sizes[] = {
    0, 1024, ISO_BLOCKSIZE - 1, CDIO_CD_FRAMESIZE_RAW, 65535
  };
  CdIo_t cdio;
  unsigned int i;
  int sense;

  memset(&cdio, 0, sizeof(cdio));
  cdio.op.run_mmc_cmd = read_cd;
  cdio.env = &env;

  /* Each size with each type of sector, and with a driver that says why
     a read failed and one that doesn't */
  for (sense = 0; sense < 2; sense++)
    for (disc_type = TYPE_CDDA; disc_type <= TYPE_FORM2; disc_type++)
      for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        const bool b_fits = TYPE_CDDA != disc_type
          && (sizes[i] == user_data[disc_type]
              || (TYPE_FORM2 == disc_type && M2F2_SECTOR_SIZE == sizes[i]));
        driver_return_code_t rc;

        b_sense = 0 != sense;
        b_overrun = false;
        memset(data, 0, sizeof(data));
        rc = mmc_read_data_sectors(&cdio, data, START, sizes[i], BLOCKS);
        if (b_overrun || b_fits != (DRIVER_OP_SUCCESS == rc)
            || !data_is_right(sizes[i], b_fits ? BLOCKS : 0)) {
          fprintf(stderr, "Blocks of %u bytes, sectors of type %d: expected "
                  "them %s, got %d%s\n", (unsigned int) sizes[i], disc_type,
                  b_fits ? "read" : "refused", rc,
                  b_overrun ? " and too little room" : "");
          return 1;
        }
      }

  for (i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); i++) {
    driver_return_code_t rc;

    i_commands = 0;
    rc = mmc_read_data_sectors(&cdio, data, START, bad_sizes[i], 1);
    if (rc != DRIVER_OP_BAD_PARAMETER || i_commands != 0) {
      fprintf(stderr, "A block of %u bytes: expected it refused, got %d "
              "and %u commands\n", (unsigned int) bad_sizes[i], rc,
              i_commands);
      return 2;
    }
  }

  /* The first read may have to find out whether sectors are Mode 1 or
     Mode 2 Form 1, but not those after it. */
  for (i = 0; i < 4; i++) {
    disc_type = i % 2 ? TYPE_MODE1 : TYPE_FORM1;
    if (mmc_read_data_sectors(&cdio, data, START, ISO_BLOCKSIZE, 1)
        != DRIVER_OP_SUCCESS)
      return 4;
    i_commands = 0;
    if (mmc_read_data_sectors(&cdio, data, START, ISO_BLOCKSIZE, 1)
        != DRIVER_OP_SUCCESS || i_commands != 1) {
      fprintf(stderr, "Another sector of type %d: expected 1 command, "
              "got %u\n", disc_type, i_commands);
      return 5;
    }
  }

  /* A Mode 1 sector that can't be read is no reason to look for a Mode 2
     one, which would lose the drive's reason. */
  disc_type = TYPE_MODE1;
  sense_key = CDIO_MMC_SENSE_KEY_MEDIUM_ERROR;
  b_sense = true;
  i_commands = 0;
  if (mmc_read_data_sectors(&cdio, data, START, ISO_BLOCKSIZE, 1)
      == DRIVER_OP_SUCCESS || i_commands != 1) {
    fprintf(stderr, "An unreadable sector: expected 1 command, got %u\n",
            i_commands);
    return 3;
  }
  return 0;
}
