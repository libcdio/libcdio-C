/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check that the GNU/Linux driver's Mode 2 reads never ask a drive for a
   sector with room for less than what the drive sends, as for an audio
   sector, without requiring an optical drive. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>

#if defined(HAVE_LINUX_CDROM)

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>

#include <cdio/cdio.h>
#include <cdio/logging.h>
#include <cdio/mmc.h>

/* After <cdio/cdio.h>, which defines some of the same names */
#include <linux/cdrom.h>

#define RAW CDIO_CD_FRAMESIZE_RAW

/* The disc: audio, and then a data track with one of each type */
enum { S_AUDIO, S_MODE1, S_FORMLESS, S_FORM1, S_FORM2, S_SILENCE,
       NUM_SECTORS };
#define DATA_LSN S_MODE1

static int b_hang;              /* a command had the wrong room */
static unsigned int i_reads;

static void
make_sector(int i_lsn, uint8_t *p)
{
  int i;
  for (i = 0; i < RAW; i++)
    p[i] = S_SILENCE == i_lsn ? 0 : 1 + (i_lsn * 31 + i * 7 + i / 256) % 250;
  if (S_AUDIO == i_lsn || S_SILENCE == i_lsn) return;
  memset(p, 0xff, 12);
  p[0] = p[11] = 0;
  p[15] = S_MODE1 == i_lsn ? 1 : 2;
}

/* READ CD of one sector, of any type */
static int
read_cd(int i_lsn, uint8_t i_flags, uint8_t *p_buf, unsigned int i_buf)
{
  uint8_t sector[RAW];
  const int b_audio = S_AUDIO == i_lsn || S_SILENCE == i_lsn;
  /* All after the header, or all */
  const unsigned int i_skip = !b_audio && 0x58 == i_flags ? 16 : 0;

  i_reads++;
  if (i_lsn < 0 || i_lsn >= NUM_SECTORS) {
    errno = EIO;
    return -1;
  }
  if ((0x58 != i_flags && 0xf8 != i_flags) || RAW - i_skip != i_buf) {
    b_hang = 1;
    errno = EIO;
    return -1;
  }
  make_sector(i_lsn, sector);
  memcpy(p_buf, sector + i_skip, i_buf);
  return 0;
}

/* What the C library declares the request as */
#ifdef __GLIBC__
typedef unsigned long int request_t;
#else
typedef int request_t;
#endif

/* Stands in for the C library's, to answer for the drive. */
int
ioctl(int fd, request_t i_request, ...)
{
  va_list args;
  void *p_arg;

  (void) fd;
  va_start(args, i_request);
  p_arg = va_arg(args, void *);
  va_end(args);

  switch (i_request) {
  case CDROMREADTOCHDR: {
    struct cdrom_tochdr *p_header = p_arg;
    p_header->cdth_trk0 = 1;
    p_header->cdth_trk1 = 2;
    return 0;
  }
  case CDROMREADTOCENTRY: {
    struct cdrom_tocentry *p_entry = p_arg;
    const int i_lsn = CDROM_LEADOUT == p_entry->cdte_track ? NUM_SECTORS
      : 2 == p_entry->cdte_track ? DATA_LSN : 0;
    p_entry->cdte_ctrl = 1 == p_entry->cdte_track ? 0 : CDROM_DATA_TRACK;
    if (CDROM_MSF == p_entry->cdte_format) {
      p_entry->cdte_addr.msf.minute = 0;
      p_entry->cdte_addr.msf.second = 2;
      p_entry->cdte_addr.msf.frame = i_lsn;
    } else
      p_entry->cdte_addr.lba = i_lsn;
    return 0;
  }
  case CDROMREADMODE2:
  case CDROMREADRAW: {
    /* As the kernel does it */
    const struct cdrom_msf *p_msf = p_arg;
    const int i_lsn = (p_msf->cdmsf_min0 * 60 + p_msf->cdmsf_sec0) * 75
      + p_msf->cdmsf_frame0 - CDIO_PREGAP_SECTORS;
    return CDROMREADRAW == i_request ? read_cd(i_lsn, 0xf8, p_arg, RAW)
      : read_cd(i_lsn, 0x58, p_arg, M2RAW_SECTOR_SIZE);
  }
  case CDROM_SEND_PACKET: {
    struct cdrom_generic_command *p_cgc = p_arg;
    const unsigned char *p_cmd = p_cgc->cmd;
    if (CDIO_MMC_GPCMD_READ_CD == p_cmd[0])
      return read_cd(p_cmd[2] << 24 | p_cmd[3] << 16 | p_cmd[4] << 8
                     | p_cmd[5], p_cmd[9], p_cgc->buffer, p_cgc->buflen);
    break;
  }
  default: ;
  }
  errno = EIO;
  return -1;
}

static int
check(const char *psz_access_mode)
{
  CdIo_t *p_cdio = cdio_open_am("/dev/null", DRIVER_LINUX, psz_access_mode);
  uint8_t sector[RAW], buf[3 * M2RAW_SECTOR_SIZE];
  int i_lsn, b_form2, rc = 0;

  if (!p_cdio) return 77;
  for (i_lsn = 0; i_lsn < NUM_SECTORS; i_lsn++)
    for (b_form2 = 0; b_form2 < 2; b_form2++) {
      const size_t i_size = b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;
      const int b_audio = S_AUDIO == i_lsn || S_SILENCE == i_lsn;
      driver_return_code_t ret;

      make_sector(i_lsn, sector);
      memset(buf, 0xee, sizeof(buf));
      b_hang = 0;
      i_reads = 0;
      ret = cdio_read_mode2_sector(p_cdio, buf, i_lsn, b_form2);
      if (b_hang || 0 == i_reads || b_audio != (DRIVER_OP_SUCCESS != ret)
          || (!b_audio && 0 != memcmp(buf, sector + (b_form2 ? 16 : 24),
                                      i_size))
          || 0xee != buf[b_audio ? 0 : i_size]) {
        fprintf(stderr, "%s, sector %d, Form %d: returned %d%s\n",
                psz_access_mode, i_lsn, 1 + b_form2, ret,
                b_hang ? ", and the drive hangs" : "");
        rc = 1;
      }
    }

  /* Several sectors, and into the audio after them */
  b_hang = 0;
  make_sector(S_FORM2, sector);
  if (DRIVER_OP_SUCCESS
      != cdio_read_mode2_sectors(p_cdio, buf, S_FORMLESS, true, 3)
      || 0 != memcmp(buf + 2 * M2RAW_SECTOR_SIZE, sector + 16,
                     M2RAW_SECTOR_SIZE)
      || DRIVER_OP_SUCCESS
      == cdio_read_mode2_sectors(p_cdio, buf, S_FORM1, true, 3) || b_hang) {
    fprintf(stderr, "%s: several sectors are wrong\n", psz_access_mode);
    rc = 1;
  }
  cdio_destroy(p_cdio);
  return rc;
}

int
main(void)
{
  int rc;

  cdio_loglevel_default = CDIO_LOG_ERROR;
  rc = check("IOCTL");
  if (77 == rc) return rc;
  rc |= check("READ_CD");
  /* This drive has no READ(10): the driver goes on to the ioctl. */
  rc |= check("READ_10");
  return rc;
}

#else

int
main(void)
{
  fprintf(stderr, "Only for GNU/Linux\n");
  return 77;
}

#endif
