/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check how mmc_get_drive_mmc_cap() finds a drive's MMC level, and that it
   only asks for what drives can be asked for, without requiring an optical
   drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <string.h>

#include <cdio/cdio.h>
#include <cdio/mmc.h>
#include "../../lib/driver/cdio_private.h"

typedef enum { REFUSES, SENDS_NOTHING, ANSWERS } answer_t;

/* A drive */
typedef struct {
  const char *name;
  answer_t inquiry;             /* to a request for 36 bytes */
  answer_t long_inquiry;        /* to one for more */
  uint8_t type;
  uint8_t additional_length;
  uint16_t descriptors[8];
  answer_t configuration;
  answer_t mode_sense_10, mode_sense_6;
  uint8_t block_descriptor;     /* length of what is before a mode page */
  cdio_mmc_level_t expected;
  unsigned int longest_inquiry; /* that it is to be asked for */
} drive_t;

#define CD 0x05
#define DISK 0x00

static const drive_t drives[] = {
  { "MMC-1", ANSWERS, ANSWERS, CD, 91, { 0x015c },
    REFUSES, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_1, 74 },
  { "MMC-2", ANSWERS, ANSWERS, CD, 91, { 0x0077, 0x025b },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_2, 74 },
  { "MMC-3, in the last place", ANSWERS, ANSWERS, CD, 69,
    { 0, 0, 0, 0, 0, 0, 0, 0x02a0 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_3, 74 },
  { "MMC-4", ANSWERS, ANSWERS, CD, 91, { 0x03bf },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_4, 74 },
  { "MMC-2 and MMC-5", ANSWERS, ANSWERS, CD, 91, { 0x0240, 0x0420 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_5, 74 },
  { "MMC-6", ANSWERS, ANSWERS, CD, 255, { 0x04e0 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_6, 74 },
  { "other standards only", ANSWERS, ANSWERS, CD, 91,
    { 0x0300, 0x0260, 0x0400, 0x0500 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 74 },
  { "empty descriptors", ANSWERS, ANSWERS, CD, 91, { 0 },
    ANSWERS, ANSWERS, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 74 },
  { "one byte too few for the descriptors", ANSWERS, ANSWERS, CD, 68,
    { 0x0420 }, ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 36 },
  { "36 bytes only", ANSWERS, REFUSES, CD, 31, { 0x0420 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 36 },
  { "refuses more than 36 bytes", ANSWERS, REFUSES, CD, 91, { 0x0420 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 74 },
  { "sends nothing for more than 36 bytes", ANSWERS, SENDS_NOTHING, CD, 91,
    { 0x0420 }, ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 74 },
  { "refuses INQUIRY", REFUSES, REFUSES, CD, 91, { 0x0420 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 36 },
  { "sends nothing for INQUIRY", SENDS_NOTHING, REFUSES, CD, 91, { 0x0420 },
    ANSWERS, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 36 },
  { "MODE SENSE (10) only", ANSWERS, REFUSES, CD, 31, { 0 },
    REFUSES, ANSWERS, REFUSES, 0, CDIO_MMC_LEVEL_WEIRD, 36 },
  { "MODE SENSE (6) only, with a block descriptor", ANSWERS, REFUSES, CD, 31,
    { 0 }, SENDS_NOTHING, SENDS_NOTHING, ANSWERS, 8, CDIO_MMC_LEVEL_WEIRD,
    36 },
  { "MODE SENSE (10) with too long a block descriptor", ANSWERS, REFUSES, CD,
    31, { 0 }, REFUSES, ANSWERS, REFUSES, 255, CDIO_MMC_LEVEL_NONE, 36 },
  { "CD-ROM drive from before MMC", ANSWERS, REFUSES, CD, 31, { 0 },
    REFUSES, REFUSES, REFUSES, 0, CDIO_MMC_LEVEL_NONE, 36 },
  { "successes with nothing in them", SENDS_NOTHING, SENDS_NOTHING, CD, 0,
    { 0 }, SENDS_NOTHING, SENDS_NOTHING, SENDS_NOTHING, 0,
    CDIO_MMC_LEVEL_NONE, 36 },
  { "disk", ANSWERS, ANSWERS, DISK, 91, { 0x0420 },
    ANSWERS, ANSWERS, ANSWERS, 0, CDIO_MMC_LEVEL_NONE, 36 },
};

static const drive_t *p_drive;
static unsigned int longest_inquiry;

/* Stands in for a driver's run_mmc_cmd */
static driver_return_code_t
run_cmd(void *p_user_data, unsigned int i_timeout_ms, unsigned int i_cdb,
        const mmc_cdb_t *p_cdb, cdio_mmc_direction_t e_direction,
        unsigned int i_buf, void *p_buf)
{
  uint8_t reply[512] = { 0, };
  unsigned int i, i_asked;
  answer_t answer;

  (void) p_user_data; (void) i_timeout_ms; (void) i_cdb; (void) e_direction;
  switch (p_cdb->field[0]) {
  case CDIO_MMC_GPCMD_INQUIRY:
    i_asked = p_cdb->field[3] << 8 | p_cdb->field[4];
    if (i_asked > longest_inquiry)
      longest_inquiry = i_asked;
    answer = i_asked > 36 ? p_drive->long_inquiry : p_drive->inquiry;
    reply[0] = p_drive->type;
    reply[4] = p_drive->additional_length;
    for (i = 0; i < 8; i++) {
      reply[58 + 2 * i] = p_drive->descriptors[i] >> 8;
      reply[59 + 2 * i] = p_drive->descriptors[i] & 0xff;
    }
    break;
  case CDIO_MMC_GPCMD_GET_CONFIGURATION:
    i_asked = p_cdb->field[7] << 8 | p_cdb->field[8];
    answer = p_drive->configuration;
    reply[3] = 16;
    reply[9] = CDIO_MMC_FEATURE_CORE;
    reply[11] = 8;
    break;
  case CDIO_MMC_GPCMD_MODE_SENSE_10:
    i_asked = p_cdb->field[7] << 8 | p_cdb->field[8];
    answer = p_drive->mode_sense_10;
    reply[7] = p_drive->block_descriptor;
    reply[8 + p_drive->block_descriptor] = CDIO_MMC_CAPABILITIES_PAGE;
    break;
  case CDIO_MMC_GPCMD_MODE_SENSE_6:
    i_asked = p_cdb->field[4];
    answer = p_drive->mode_sense_6;
    reply[3] = p_drive->block_descriptor;
    reply[4 + p_drive->block_descriptor] = CDIO_MMC_CAPABILITIES_PAGE;
    break;
  default:
    return DRIVER_OP_ERROR;
  }
  if (i_asked != i_buf) {
    fprintf(stderr, "Command %02x asks for %u bytes with room for %u\n",
            p_cdb->field[0], i_asked, i_buf);
    return DRIVER_OP_ERROR;
  }
  if (REFUSES == answer)
    return DRIVER_OP_ERROR;
  if (ANSWERS == answer)
    memcpy(p_buf, reply, i_buf);
  return DRIVER_OP_SUCCESS;
}

int
main(void)
{
  CdIo_t cdio;
  unsigned int i;
  int i_ret = 0;

  memset(&cdio, 0, sizeof(cdio));
  /* A driver that can't send commands, as those for disk images */
  if (CDIO_MMC_LEVEL_NONE != mmc_get_drive_mmc_cap(&cdio)
      || CDIO_MMC_LEVEL_NONE != mmc_get_drive_mmc_cap(NULL)) {
    fprintf(stderr, "No commands: expected no MMC\n");
    i_ret = 1;
  }

  cdio.op.run_mmc_cmd = run_cmd;
  for (i = 0; i < sizeof(drives) / sizeof(drives[0]); i++) {
    cdio_mmc_level_t level;

    p_drive = &drives[i];
    longest_inquiry = 0;
    level = mmc_get_drive_mmc_cap(&cdio);
    if (level != p_drive->expected
        || longest_inquiry != p_drive->longest_inquiry) {
      fprintf(stderr, "%s: expected level %d with an INQUIRY of up to %u "
              "bytes, got %d with %u\n", p_drive->name, p_drive->expected,
              p_drive->longest_inquiry, level, longest_inquiry);
      i_ret = 2;
    }
  }
  return i_ret;
}
