/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check the timeout mmc_start_stop_unit() gives a driver, without
   requiring an optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/mmc_ll_cmds.h>
#include <cdio/mmc_util.h>
#include "../../lib/driver/cdio_private.h"

static unsigned int i_timeout_seen;

/* Stands in for a driver's run_mmc_cmd: only notes the timeout. */
static driver_return_code_t
note_timeout(void *p_user_data, unsigned int i_timeout_ms,
             unsigned int i_cdb, const mmc_cdb_t *p_cdb,
             cdio_mmc_direction_t e_direction, unsigned int i_buf,
             void *p_buf)
{
  (void) p_user_data; (void) i_cdb; (void) p_cdb;
  (void) e_direction; (void) i_buf; (void) p_buf;
  i_timeout_seen = i_timeout_ms;
  return DRIVER_OP_SUCCESS;
}

int
main(void)
{
  CdIo_t cdio;

  memset(&cdio, 0, sizeof(cdio));
  cdio.op.run_mmc_cmd = note_timeout;

  if (mmc_start_stop_unit(&cdio, true, false, 0, 54321) != DRIVER_OP_SUCCESS
      || i_timeout_seen != 54321) {
    fprintf(stderr, "Expected a timeout of 54321 ms, got %u\n",
            i_timeout_seen);
    return 1;
  }

  /* 0 asks for the default timeout. */
  i_timeout_seen = 0;
  if (mmc_start_stop_unit(&cdio, true, false, 0, 0) != DRIVER_OP_SUCCESS
      || i_timeout_seen != mmc_timeout_ms) {
    fprintf(stderr, "Expected the default timeout of %u ms, got %u\n",
            (unsigned int) mmc_timeout_ms, i_timeout_seen);
    return 2;
  }
  return 0;
}
