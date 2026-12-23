/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that mmc_read_data_sectors() reads blocks of the size it is
   given, without requiring an optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/mmc.h>
#include "../../lib/driver/cdio_private.h"

/* More than one READ CD command reads */
#define BLOCKS 60

static uint8_t data[BLOCKS * M2RAW_SECTOR_SIZE];
static unsigned int i_bytes;  /* asked for so far */
static bool b_in_order;       /* each command goes on where the last ended */

/* Stands in for a driver's run_mmc_cmd: only notes what is asked for. */
static driver_return_code_t
note_read(void *p_user_data, unsigned int i_timeout_ms,
          unsigned int i_cdb, const mmc_cdb_t *p_cdb,
          cdio_mmc_direction_t e_direction, unsigned int i_buf,
          void *p_buf)
{
  (void) p_user_data; (void) i_timeout_ms; (void) i_cdb; (void) p_cdb;
  (void) e_direction;
  if ((uint8_t *) p_buf != data + i_bytes)
    b_in_order = false;
  i_bytes += i_buf;
  return DRIVER_OP_SUCCESS;
}

int
main(void)
{
  static const uint16_t sizes[] = {
    ISO_BLOCKSIZE, M2F2_SECTOR_SIZE, M2RAW_SECTOR_SIZE
  };
  CdIo_t cdio;
  unsigned int i;

  memset(&cdio, 0, sizeof(cdio));
  cdio.op.run_mmc_cmd = note_read;

  for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    const unsigned int i_expected = BLOCKS * (unsigned int) sizes[i];

    i_bytes = 0;
    b_in_order = true;
    if (mmc_read_data_sectors(&cdio, data, 16, sizes[i], BLOCKS)
        != DRIVER_OP_SUCCESS || i_bytes != i_expected || !b_in_order) {
      fprintf(stderr, "%d blocks of %u bytes: expected %u bytes, got %u%s\n",
              BLOCKS, (unsigned int) sizes[i], i_expected, i_bytes,
              b_in_order ? "" : ", not one after the other");
      return 1;
    }
  }
  return 0;
}
