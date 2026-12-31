/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that mmc_get_drive_cap() uses both the capabilities mode page and
   the features of a drive, without requiring an optical drive. The checks
   are best run with AddressSanitizer or valgrind. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/mmc.h>
#include <cdio/mmc_util.h>
#include "../../lib/driver/cdio_private.h"

typedef struct {
  const uint8_t *p_data;        /* NULL if the drive refuses the command */
  unsigned int i_data;
} reply_t;

/* An Optiarc AD-7740H's capabilities page, after a header, and what it
   says about its features, without some that don't matter here */
static const uint8_t page[] = {
  0x00, 0x1e, 0x04, 0, 0, 0, 0, 0,
  0x2a, 0x16, 0x3f, 0x37, 0xf1, 0x73, 0x2b, 0x23,
  0x0d, 0xc8, 0x01, 0x00, 0x04, 0x00, 0x0d, 0xc8,
  0x00, 0x00, 0x10, 0x8a, 0x10, 0x8a, 0x00, 0x01
};
static const uint8_t writer[] = {
  0, 0, 0, 72, 0, 0, 0, 8,
  0x00, 0x03, 0x0b, 4, 0x2b, 0, 0, 0, /* removable, no loading */
  0x00, 0x1d, 0x01, 0,                /* multi-read, with no data */
  0x00, 0x1e, 0x09, 4, 0x03, 0, 0, 0, /* CD, with C2 */
  0x00, 0x1f, 0x04, 4, 0x01, 0, 1, 0, /* DVD */
  0x00, 0x2a, 0x04, 4, 0x01, 0, 0, 0, /* DVD+RW, writes */
  0x00, 0x2b, 0x00, 4, 0x01, 0, 0, 0, /* DVD+R, writes */
  0x00, 0x2d, 0x08, 4, 0x57, 0, 0, 0, /* CD-R, CD-RW */
  0x00, 0x2f, 0x08, 4, 0x4e, 0, 0, 0, /* DVD-R, DVD-RW */
  0x01, 0x07, 0x15, 4, 0x3f, 0, 0, 0  /* sets the speed */
};
/* A drive that only reads, including DVD+RW and DVD+R */
static const uint8_t reader[] = {
  0, 0, 0, 40, 0, 0, 0, 0x10,
  0x00, 0x03, 0x0b, 4, 0x39, 0, 0, 0,
  0x00, 0x1e, 0x09, 4, 0x01, 0, 0, 0, /* no C2 */
  0x00, 0x2a, 0x04, 4, 0x00, 0, 0, 0,
  0x00, 0x2b, 0x00, 4, 0x00, 0, 0, 0,
  0x01, 0x07, 0x15, 4, 0x37, 0, 0, 0  /* doesn't set the speed */
};
/* The length ends in the header, then before the data, of the CD feature */
static const uint8_t cut_header[] = {
  0, 0, 0, 15, 0, 0, 0, 8,
  0x00, 0x03, 0x0b, 4, 0x01, 0, 0, 0,
  0x00, 0x1e, 0x09, 4, 0x03, 0, 0, 0
};
static const uint8_t cut_data[] = {
  0, 0, 0, 16, 0, 0, 0, 8,
  0x00, 0x03, 0x0b, 4, 0x01, 0, 0, 0,
  0x00, 0x1e, 0x09, 4, 0x03, 0, 0, 0
};
/* Claims to be longer than any buffer */
static const uint8_t too_long[] = {
  0xff, 0xff, 0xff, 0xff, 0, 0, 0, 8,
  0x01, 0x07, 0x15, 4, 0x08, 0, 0, 0
};
static const uint8_t nothing[1];

#define PAGE_READ (CDIO_DRIVE_CAP_READ_CD_R | CDIO_DRIVE_CAP_READ_CD_RW \
                   | CDIO_DRIVE_CAP_READ_DVD_ROM | CDIO_DRIVE_CAP_READ_AUDIO \
                   | CDIO_DRIVE_CAP_READ_MODE2_FORM1                    \
                   | CDIO_DRIVE_CAP_READ_MODE2_FORM2                    \
                   | CDIO_DRIVE_CAP_READ_CD_DA | CDIO_DRIVE_CAP_READ_C2_ERRS \
                   | CDIO_DRIVE_CAP_READ_ISRC | CDIO_DRIVE_CAP_READ_MCN)
#define PAGE_WRITE (CDIO_DRIVE_CAP_WRITE_CD | CDIO_DRIVE_CAP_WRITE_DVD_R \
                    | CDIO_DRIVE_CAP_WRITE_DVD_RAM                      \
                    | CDIO_DRIVE_CAP_WRITE_BURN_PROOF)
#define PAGE_MISC (CDIO_DRIVE_CAP_MISC_MULTI_SESSION | CDIO_DRIVE_CAP_MISC_LOCK \
                   | CDIO_DRIVE_CAP_MISC_EJECT | CDIO_DRIVE_CAP_MISC_CLOSE_TRAY)
#define CD_READ (CDIO_DRIVE_CAP_READ_CD_DA | CDIO_DRIVE_CAP_READ_MODE2_FORM1 \
                 | CDIO_DRIVE_CAP_READ_MODE2_FORM2)
#define ERR CDIO_DRIVE_CAP_ERROR
#define REPLY(data) { data, sizeof(data) }
#define REFUSED { NULL, 0 }

static const struct {
  const char *name;
  reply_t page, features;
  uint32_t i_read, i_write, i_misc;
} drives[] = {
  { "page and features", REPLY(page), REPLY(writer), PAGE_READ,
    PAGE_WRITE | CDIO_DRIVE_CAP_WRITE_DVD,
    PAGE_MISC | CDIO_DRIVE_CAP_MISC_SELECT_SPEED },
  { "page only", REPLY(page), REFUSED, PAGE_READ, PAGE_WRITE, PAGE_MISC },
  { "page, and features with nothing in them", REPLY(page), REPLY(nothing),
    PAGE_READ, PAGE_WRITE, PAGE_MISC },
  { "features only", REFUSED, REPLY(writer),
    CD_READ | CDIO_DRIVE_CAP_READ_C2_ERRS | CDIO_DRIVE_CAP_READ_DVD_ROM
    | CDIO_DRIVE_CAP_READ_CD_R | CDIO_DRIVE_CAP_READ_CD_RW,
    CDIO_DRIVE_CAP_WRITE_CD | CDIO_DRIVE_CAP_WRITE_DVD_R
    | CDIO_DRIVE_CAP_WRITE_DVD_PR | CDIO_DRIVE_CAP_WRITE_DVD_RW
    | CDIO_DRIVE_CAP_WRITE_DVD_RPW,
    CDIO_DRIVE_CAP_MISC_LOCK | CDIO_DRIVE_CAP_MISC_EJECT
    | CDIO_DRIVE_CAP_MISC_SELECT_SPEED },
  { "features of a drive that only reads", REFUSED, REPLY(reader), CD_READ, 0,
    CDIO_DRIVE_CAP_MISC_LOCK | CDIO_DRIVE_CAP_MISC_EJECT
    | CDIO_DRIVE_CAP_MISC_CLOSE_TRAY },
  { "features cut short in a header", REFUSED, REPLY(cut_header), 0, 0,
    CDIO_DRIVE_CAP_MISC_LOCK },
  { "features cut short before the data", REFUSED, REPLY(cut_data), CD_READ,
    0, CDIO_DRIVE_CAP_MISC_LOCK },
  { "features longer than was asked for", REFUSED, REPLY(too_long), 0, 0,
    CDIO_DRIVE_CAP_MISC_SELECT_SPEED },
  { "neither", REFUSED, REFUSED, ERR, ERR, ERR },
  { "no page, and features with nothing in them", REFUSED, REPLY(nothing),
    ERR, ERR, ERR },
};

static unsigned int i_drive;

/* Stands in for a driver's run_mmc_cmd */
static driver_return_code_t
run_cmd(void *p_user_data, unsigned int i_timeout_ms, unsigned int i_cdb,
        const mmc_cdb_t *p_cdb, cdio_mmc_direction_t e_direction,
        unsigned int i_buf, void *p_buf)
{
  const unsigned int i_asked = p_cdb->field[7] << 8 | p_cdb->field[8];
  const reply_t *p_reply;

  (void) p_user_data; (void) i_timeout_ms; (void) i_cdb; (void) e_direction;
  switch (p_cdb->field[0]) {
  case CDIO_MMC_GPCMD_MODE_SENSE_10:
    p_reply = &drives[i_drive].page;
    break;
  case CDIO_MMC_GPCMD_GET_CONFIGURATION:
    p_reply = &drives[i_drive].features;
    break;
  default:
    return DRIVER_OP_ERROR;
  }
  /* Older drives only heed the low byte of GET CONFIGURATION's length. */
  if (i_asked != i_buf
      || (CDIO_MMC_GPCMD_GET_CONFIGURATION == p_cdb->field[0]
          && 0 == (i_asked & 0xff))) {
    fprintf(stderr, "Command %02x asks for %u bytes with room for %u\n",
            p_cdb->field[0], i_asked, i_buf);
    return DRIVER_OP_ERROR;
  }
  if (!p_reply->p_data)
    return DRIVER_OP_ERROR;
  memcpy(p_buf, p_reply->p_data,
         i_buf < p_reply->i_data ? i_buf : p_reply->i_data);
  return DRIVER_OP_SUCCESS;
}

int
main(void)
{
  CdIo_t cdio;
  int i_ret = 0;

  memset(&cdio, 0, sizeof(cdio));
  cdio.op.run_mmc_cmd = run_cmd;
  for (i_drive = 0; i_drive < sizeof(drives) / sizeof(drives[0]); i_drive++) {
    cdio_drive_read_cap_t i_read = 0xffffffff;
    cdio_drive_write_cap_t i_write = 0xffffffff;
    cdio_drive_misc_cap_t i_misc = 0xffffffff;

    mmc_get_drive_cap(&cdio, &i_read, &i_write, &i_misc);
    if (i_read != drives[i_drive].i_read || i_write != drives[i_drive].i_write
        || i_misc != drives[i_drive].i_misc) {
      fprintf(stderr, "%s: expected %05x %05x %05x, got %05x %05x %05x\n",
              drives[i_drive].name, (unsigned) drives[i_drive].i_read,
              (unsigned) drives[i_drive].i_write,
              (unsigned) drives[i_drive].i_misc,
              (unsigned) i_read, (unsigned) i_write, (unsigned) i_misc);
      i_ret = 1;
    }
  }
  return i_ret;
}
