/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Decode MODE SENSE replies without requiring an optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include "../src/mmc-capabilities.h"

int
main(void)
{
  /* A short page from a drive using MODE SENSE(6), no block descriptor. */
  static const uint8_t sense6[] = {
    0x17, 1, 0, 0,
    0x2a, 0x12, 7, 7, 0x70, 0, 0x28, 0,
    0x56, 0xa0, 0, 0, 0, 0, 0x56, 0xa0, 0, 0, 0, 0
  };
  /* MODE SENSE(10) with one block descriptor and the Parameters Savable bit set. */
  uint8_t sense10[MMC_CAPABILITIES_REPLY_SIZE] = {
    0, 46, 0, 0, 0, 0, 0, 8,
    0, 0, 0, 0, 0, 0, 8, 0,
    0xaa, 30, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 12
  };
  const uint8_t *page;
  size_t len;

  page = mmc_capabilities_page(sense6, sizeof(sense6), 6, &len);
  if (page != sense6 + 4 || len != 20 ||
      (CDIO_MMC_GETPOS_LEN16(page, 10)) != 0) {
    fprintf(stderr, "Wrong MODE SENSE(6) page or volume level count\n");
    return 1;
  }

  page = mmc_capabilities_page(sense10, sizeof(sense10), 10, &len);
  if (page != sense10 + 16 || len != 32 || page[5] != 0x40 ||
      (CDIO_MMC_GETPOS_LEN16(page, 10)) != 12) {
    fprintf(stderr, "Wrong MODE SENSE(10) page after block descriptor\n");
    return 1;
  }

  /* Respect the allocation length, mode data length and page length. */
  if (!mmc_capabilities_page(sense10, 28, 10, &len) || len != 12) {
    fprintf(stderr, "Ignored the allocation length\n");
    return 1;
  }
  sense10[1] = 30;
  if (!mmc_capabilities_page(sense10, sizeof(sense10), 10, &len) || len != 16) {
    fprintf(stderr, "Ignored the mode data length\n");
    return 1;
  }
  sense10[17] = 6;
  if (!mmc_capabilities_page(sense10, sizeof(sense10), 10, &len) || len != 8) {
    fprintf(stderr, "Ignored the page length\n");
    return 1;
  }
  sense10[17] = 5;
  if (mmc_capabilities_page(sense10, sizeof(sense10), 10, &len)) {
    fprintf(stderr, "Accepted a page missing feature flags\n");
    return 1;
  }
  sense10[17] = 30;
  sense10[16] = 0x0e;
  if (mmc_capabilities_page(sense10, sizeof(sense10), 10, &len)) {
    fprintf(stderr, "Accepted an unrelated page\n");
    return 1;
  }
  return 0;
}
