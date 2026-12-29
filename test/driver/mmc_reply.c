/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that replies whose headers claim more than was sent are read
   within the buffers they are in, without requiring an optical drive.
   The checks are best run with AddressSanitizer or valgrind. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/cdtext.h>
#include <cdio/mmc.h>
#include "../../lib/driver/cdio_private.h"
#include "../../lib/driver/generic.h"

#define PACK 18
#define MAX_PACKS (8 * 256)

static generic_img_private_t env;

/* The lengths that the header of the first CD-Text reply has, and that
   of any after it */
static unsigned int first_length, next_length;
static unsigned int i_commands;

/* Stands in for a driver's run_mmc_cmd */
static driver_return_code_t
read_cdtext(void *p_user_data, unsigned int i_timeout_ms,
            unsigned int i_cdb, const mmc_cdb_t *p_cdb,
            cdio_mmc_direction_t e_direction, unsigned int i_buf,
            void *p_buf)
{
  const unsigned int length = 0 == i_commands++ ? first_length : next_length;
  uint8_t reply[4 + PACK] = { 0, };

  (void) p_user_data; (void) i_timeout_ms; (void) i_cdb; (void) e_direction;
  if (CDIO_MMC_GPCMD_READ_TOC != p_cdb->field[0])
    return DRIVER_OP_ERROR;
  reply[0] = (length >> 8) & 0xff;
  reply[1] = length & 0xff;
  reply[4] = 0x80;              /* a title, to tell packs were copied */
  memcpy(p_buf, reply, i_buf < sizeof(reply) ? i_buf : sizeof(reply));
  return DRIVER_OP_SUCCESS;
}

/* Returns 0 if a CD-Text reply has i_packs packs that can be read */
static int
check_cdtext(CdIo_t *p_cdio, unsigned int i_first, unsigned int i_next,
             unsigned int i_packs)
{
  uint8_t *p_reply;
  cdtext_t *p_cdtext;
  unsigned int i_length;

  first_length = i_first;
  next_length = i_next;
  i_commands = 0;
  p_reply = mmc_read_cdtext(p_cdio);
  if (NULL == p_reply) {
    fprintf(stderr, "CD-Text of %u, then %u bytes: not read\n", i_first,
            i_next);
    return 1;
  }
  i_length = (p_reply[0] << 8) + p_reply[1];
  if (i_length != 2 + i_packs * PACK || (i_packs && 0x80 != p_reply[4])) {
    fprintf(stderr, "CD-Text of %u, then %u bytes: expected %u packs, "
            "got a length of %u\n", i_first, i_next, i_packs, i_length);
    cdio_free(p_reply);
    return 1;
  }
  /* The packs aren't valid CD-Text, but have to be there to find that out */
  p_cdtext = cdtext_init();
  if (i_packs)
    cdtext_data_init(p_cdtext, p_reply + 4, i_length - 2);
  cdtext_destroy(p_cdtext);
  cdio_free(p_reply);
  return 0;
}

int
main(void)
{
  CdIo_t cdio;

  memset(&cdio, 0, sizeof(cdio));
  cdio.env = &env;
  cdio.op.run_mmc_cmd = read_cdtext;

  /* Replies that are as they should be */
  if (check_cdtext(&cdio, 2, 2, 0)
      || check_cdtext(&cdio, 2 + PACK, 2 + PACK, 1)
      || check_cdtext(&cdio, 2 + 3 * PACK, 2 + 3 * PACK, 3)
      || check_cdtext(&cdio, 2 + MAX_PACKS * PACK, 2 + MAX_PACKS * PACK,
                      MAX_PACKS)
      /* less the second time */
      || check_cdtext(&cdio, 2 + 3 * PACK, 2 + PACK, 1))
    return 1;

  /* More the second time, and more than there can be both times */
  if (check_cdtext(&cdio, 2 + PACK, 2 + 3640 * PACK, 1)
      || check_cdtext(&cdio, 2, 2 + PACK, 0)
      || check_cdtext(&cdio, 2 + 3640 * PACK, 2 + 3640 * PACK, MAX_PACKS)
      || check_cdtext(&cdio, 65535, 65535, MAX_PACKS))
    return 2;
  return 0;
}
