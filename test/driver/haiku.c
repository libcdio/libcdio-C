/*
  Copyright (C) 2026 Robert Kausch <robert.kausch@freac.org>

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
/*
   Unit test for lib/driver/haiku.c
*/
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#ifdef HAVE_STDIO_H
#include <stdio.h>
#endif
#ifdef HAVE_SYS_TYPES_H
#include <sys/types.h>
#endif
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif
#ifdef HAVE_STRING_H
#include <string.h>
#endif

#include <cdio/cdio.h>
#include <cdio/logging.h>

#define TEST_BLOCKS 64

/* Read TEST_BLOCKS audio sectors of the first audio track with the given
   access mode. Return 0 on success. */
static int
read_audio(const char *psz_drive, const char *psz_access_mode,
           uint8_t *p_buf)
{
  CdIo_t *p_cdio = cdio_open_am_haiku(psz_drive, psz_access_mode);
  track_t i_track, i_first, i_last;
  int rc = 77;

  if (!p_cdio) {
    fprintf(stderr, "Can't open %s with access mode %s\n",
            psz_drive, psz_access_mode);
    return 3;
  }

  i_first = cdio_get_first_track_num(p_cdio);
  i_last  = i_first + cdio_get_num_tracks(p_cdio) - 1;
  for (i_track = i_first; i_track <= i_last; i_track++) {
    if (TRACK_FORMAT_AUDIO == cdio_get_track_format(p_cdio, i_track)) {
      lsn_t i_lsn = cdio_get_track_lsn(p_cdio, i_track);
      if (DRIVER_OP_SUCCESS !=
          cdio_read_audio_sectors(p_cdio, p_buf, i_lsn, TEST_BLOCKS)) {
        fprintf(stderr, "Reading audio with access mode %s failed\n",
                psz_access_mode);
        rc = 4;
      } else
        rc = 0;
      break;
    }
  }

  cdio_destroy(p_cdio);
  return rc;
}

int
main(int argc, const char *argv[])
{
  CdIo_t *p_cdio;
  char **ppsz_drives=NULL;
  const char *psz_arg;
  track_t i_tracks;
  int rc;

  cdio_loglevel_default = (argc > 1) ? CDIO_LOG_DEBUG : CDIO_LOG_INFO;

  if (!cdio_have_driver(DRIVER_HAIKU)) return(77);
  ppsz_drives = cdio_get_devices(DRIVER_DEVICE);
  if (!ppsz_drives || !ppsz_drives[0]) {
      printf("Can't find a CD-ROM drive. Skipping test.\n");
      exit(77);
  }

  p_cdio = cdio_open_haiku(ppsz_drives[0]);
  if (!p_cdio) {
      fprintf(stderr, "Can't open %s\n", ppsz_drives[0]);
      exit(1);
  }

  psz_arg = cdio_get_arg(p_cdio, "source");
  if (0 != strcmp(psz_arg, ppsz_drives[0])) {
      fprintf(stderr,
              "Got %s; should get back %s, the name we opened.\n",
              psz_arg, ppsz_drives[0]);
      exit(1);
  }

  psz_arg = cdio_get_arg(p_cdio, "access-mode");
  if (0 != strcmp(psz_arg, "IOCTL")) {
      fprintf(stderr,
              "Got %s; should get back %s, the default access mode.\n",
              psz_arg, "IOCTL");
      exit(2);
  }

  i_tracks = cdio_get_num_tracks(p_cdio);
  cdio_destroy(p_cdio);

  p_cdio = cdio_open_am_haiku(ppsz_drives[0], "READ_CD");
  if (!p_cdio) {
      fprintf(stderr, "Can't open %s with access mode READ_CD\n",
              ppsz_drives[0]);
      exit(1);
  }
  psz_arg = cdio_get_arg(p_cdio, "access-mode");
  if (0 != strcmp(psz_arg, "READ_CD")) {
      fprintf(stderr,
              "Got %s; should get back %s, the access mode requested.\n",
              psz_arg, "READ_CD");
      exit(2);
  }
  cdio_destroy(p_cdio);

  if (CDIO_INVALID_TRACK == i_tracks) {
      printf("No disc in %s. Skipping read tests.\n", ppsz_drives[0]);
      cdio_free_device_list(ppsz_drives);
      return 0;
  }

  /* Audio read through the ioctl and through MMC must agree. */
  {
      uint8_t *p_ioctl = calloc(TEST_BLOCKS, CDIO_CD_FRAMESIZE_RAW);
      uint8_t *p_mmc   = calloc(TEST_BLOCKS, CDIO_CD_FRAMESIZE_RAW);

      if (NULL == p_ioctl || NULL == p_mmc) {
          fprintf(stderr, "Out of memory\n");
          free(p_ioctl);
          free(p_mmc);
          cdio_free_device_list(ppsz_drives);
          return 1;
      }

      rc = read_audio(ppsz_drives[0], "IOCTL", p_ioctl);
      if (0 == rc) rc = read_audio(ppsz_drives[0], "READ_CD", p_mmc);
      if (0 == rc && 0 != memcmp(p_ioctl, p_mmc,
                                 TEST_BLOCKS * CDIO_CD_FRAMESIZE_RAW)) {
          fprintf(stderr, "Audio read via IOCTL and READ_CD differs\n");
          rc = 5;
      }
      if (77 == rc) {
          printf("No audio track on disc. Skipping audio read test.\n");
          rc = 0;
      }

      free(p_ioctl);
      free(p_mmc);
  }

  cdio_free_device_list(ppsz_drives);
  return rc;
}
