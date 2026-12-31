/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that reading several sectors never asks a driver for more than the
   caller did, and stops at the end of the disc, without requiring an
   optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include "../../lib/driver/cdio_private.h"

#define END_LSN 1000

static const struct {
  lsn_t i_lsn;
  uint32_t i_blocks;
  driver_return_code_t rc;
  uint32_t expected;            /* what the driver is to get */
} reads[] = {
  { 0, 1, DRIVER_OP_SUCCESS, 1 },
  { 0, 1000, DRIVER_OP_SUCCESS, 1000 },
  /* The end of the disc */
  { 990, 10, DRIVER_OP_SUCCESS, 10 },
  { 990, 11, DRIVER_OP_SUCCESS, 11 },
  { 990, 12, DRIVER_OP_SUCCESS, 11 },
  { 1000, 5, DRIVER_OP_SUCCESS, 1 },
  { 1001, 1, DRIVER_OP_ERROR, 0 },
  /* Before track 1, which some drives can read */
  { -1, 1, DRIVER_OP_SUCCESS, 1 },
  { -2, 1, DRIVER_OP_SUCCESS, 1 },
  { -150, 25, DRIVER_OP_SUCCESS, 25 },
  { -150, 150, DRIVER_OP_SUCCESS, 150 },
  { -150, 151, DRIVER_OP_SUCCESS, 151 },
  { -150, 2000, DRIVER_OP_SUCCESS, 1151 },
  { CDIO_CD_MIN_LSN, 1, DRIVER_OP_SUCCESS, 1 },
  /* Counts that don't fit in 31 or 32 bits once added to the sector */
  { 10, INT32_MAX, DRIVER_OP_SUCCESS, 991 },
  { 10, UINT32_MAX, DRIVER_OP_SUCCESS, 991 },
  { -10, UINT32_MAX, DRIVER_OP_SUCCESS, 1011 },
};

static lsn_t i_lsn_got;
static uint32_t i_blocks_got;

/* Stand in for a driver's functions */
static lba_t
get_track_lba(void *p_env, track_t i_track)
{
  (void) p_env;
  return CDIO_CDROM_LEADOUT_TRACK == i_track
    ? END_LSN + CDIO_PREGAP_SECTORS : CDIO_PREGAP_SECTORS;
}

static driver_return_code_t
read_audio(void *p_env, void *p_buf, lsn_t i_lsn, unsigned int i_blocks)
{
  (void) p_env; (void) p_buf;
  i_lsn_got = i_lsn;
  i_blocks_got = i_blocks;
  return DRIVER_OP_SUCCESS;
}

static driver_return_code_t
read_data(void *p_env, void *p_buf, lsn_t i_lsn, bool b_form2,
          unsigned int i_blocks)
{
  (void) b_form2;
  return read_audio(p_env, p_buf, i_lsn, i_blocks);
}

int
main(void)
{
  static const char *names[] = { "audio", "Mode 1", "Mode 2" };
  CdIo_t cdio;
  uint8_t buf[1];               /* nothing is written */
  unsigned int i, j;
  int i_ret = 0;

  memset(&cdio, 0, sizeof(cdio));
  cdio.op.get_track_lba      = get_track_lba;
  cdio.op.read_audio_sectors = read_audio;
  cdio.op.read_mode1_sectors = read_data;
  cdio.op.read_mode2_sectors = read_data;

  for (i = 0; i < sizeof(reads) / sizeof(reads[0]); i++)
    for (j = 0; j < 3; j++) {
      const lsn_t i_lsn = reads[i].i_lsn;
      const uint32_t i_blocks = reads[i].i_blocks;
      driver_return_code_t rc;

      i_lsn_got = CDIO_INVALID_LSN;
      i_blocks_got = 0;
      rc = 0 == j ? cdio_read_audio_sectors(&cdio, buf, i_lsn, i_blocks)
        : 1 == j ? cdio_read_mode1_sectors(&cdio, buf, i_lsn, false, i_blocks)
        : cdio_read_mode2_sectors(&cdio, buf, i_lsn, false, i_blocks);
      if (rc != reads[i].rc || i_blocks_got != reads[i].expected
          || (DRIVER_OP_SUCCESS == rc && i_lsn_got != i_lsn)) {
        fprintf(stderr, "%s, %lu sectors from %ld: expected %lu and a return "
                "of %d, got %lu from %ld and %d\n", names[j],
                (unsigned long) i_blocks, (long) i_lsn,
                (unsigned long) reads[i].expected, reads[i].rc,
                (unsigned long) i_blocks_got, (long) i_lsn_got, rc);
        i_ret = 1;
      }
    }
  return i_ret;
}
