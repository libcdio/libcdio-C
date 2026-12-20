/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MMC_CAPABILITIES_H
#define MMC_CAPABILITIES_H

#include <cdio/mmc.h>

/* Space for a MODE SENSE(10) header, a block descriptor and the first
   32 bytes of the Capabilities and Mechanical Status page. */
#define MMC_CAPABILITIES_REPLY_SIZE (8 + 8 + 32)

static const uint8_t *
mmc_capabilities_page(const uint8_t *reply, size_t size, unsigned int cmd_len,
                      size_t *page_len)
{
  size_t total, offset;

  /* Mode data length excludes the length field itself. Skip the mode
     parameter header and any block descriptors before reading page 2Ah. */
  if (cmd_len == 6 && size >= 4) {
    total = 1 + reply[0];
    offset = 4 + reply[3];
  } else if (cmd_len == 10 && size >= 8) {
    total = 2 + (CDIO_MMC_GET_LEN16(reply));
    offset = 8 + (CDIO_MMC_GETPOS_LEN16(reply, 6));
  } else {
    return NULL;
  }

  if (size > total)
    size = total;

  /* Bytes 2 through 7 contain the feature flags. Older drives may
     return a shorter page without the later speed fields. */
  if (offset + 8 > size ||
      (reply[offset] & 0x7f) != CDIO_MMC_CAPABILITIES_PAGE)
    return NULL;

  *page_len = 2 + reply[offset + 1];
  if (*page_len > size - offset)
    *page_len = size - offset;
  return *page_len >= 8 ? reply + offset : NULL;
}

#endif
