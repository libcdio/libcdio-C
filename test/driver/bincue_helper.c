/* -*- C -*-
  Copyright (C) 2004, 2006, 2008, 2010, 2011, 2012, 2025
  Rocky Bernstein <rocky@gnu.org>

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

/* What the BIN/CUE driver's tests share: bincue_helper.h. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#ifdef HAVE_STDIO_H
#include <stdio.h>
#endif
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif
#ifdef HAVE_STRING_H
#include <string.h>
#endif

#include <cdio/cdio.h>
#include <cdio/logging.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h> /* chdir */
#endif
#ifdef _WIN32
#include <direct.h> /* _mkdir */
#else
#include <sys/stat.h> /* mkdir */
#endif

#include "bincue_helper.h"

int
enter_test_dir(const char *name)
{
#ifdef _WIN32
  _mkdir(name);
#else
  mkdir(name, 0777);
#endif
  if (chdir(name) != 0) {
    printf("Can't enter %s\n", name);
    return 1;
  }
  return 0;
}

/* @count sectors from @lsn into @name, after @head_size bytes of
   @head: whole frames, their samples big-endian for RAW_BE, or the
   2048 or 2336 bytes of user data a cooked file holds. */
int
write_file(const char *name, const unsigned char *head, size_t head_size,
           lsn_t lsn, int count, enum file_kind kind)
{
  FILE *f = fopen(name, "wb");
  int size = COOKED_2048 == kind ? CDIO_CD_FRAMESIZE
    : COOKED_2336 == kind ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE_RAW;
  unsigned char sector[CDIO_CD_FRAMESIZE_RAW];
  int i, k;

  if (!f) {
    printf("Can't create %s\n", name);
    return 1;
  }
  if (head_size)
    fwrite(head, 1, head_size, f);
  for (i = 0; i < count; i++) {
    lsn_t n = lsn + i;
    memset(sector, n & 0xFF, sizeof(sector));
    for (k = 0; k < 4; k++)
      sector[k] = (unsigned char) (n >> (8 * k));
    if (RAW_BE == kind)
      for (k = 0; k + 1 < size; k += 2) {
        unsigned char b = sector[k];
        sector[k] = sector[k + 1];
        sector[k + 1] = b;
      }
    fwrite(sector, 1, size, f);
  }
  fclose(f);
  return 0;
}

/* As write_file(), with the WAVE header when @wave. */
int
write_sectors(const char *name, lsn_t lsn, int count, enum file_kind kind,
              bool wave)
{
  return write_file(name, wave_head, wave ? sizeof(wave_head) : 0, lsn,
                    count, kind);
}

/* @buf's @size bytes are all @byte: user data past the start of a
   frame, where it holds its LSN. */
int
filled_with(const unsigned char *buf, size_t size, lsn_t lsn,
            const char *what)
{
  size_t i;
  for (i = 0; i < size; i++)
    if (buf[i] != (unsigned char) (lsn & 0xFF)) {
      printf("Incorrect: %s: sector %ld's byte %lu is %u, not %u\n", what,
             (long) lsn, (unsigned long) i, buf[i],
             (unsigned) (lsn & 0xFF));
      return 1;
    }
  return 0;
}

/* @buf, @size bytes read, holds sector @lsn's bytes from its start. */
int
holds_sector(const unsigned char *buf, size_t size, lsn_t lsn,
             const char *what)
{
  size_t i;
  for (i = 0; i < size; i++) {
    unsigned char want = i < 4 ? (unsigned char) (lsn >> (8 * i))
      : (unsigned char) (lsn & 0xFF);
    if (buf[i] != want) {
      printf("Incorrect: %s: sector %ld's byte %lu is %u, not %u\n", what,
             (long) lsn, (unsigned long) i, buf[i], want);
      return 1;
    }
  }
  return 0;
}

CdIo_t *
open_cue(const char *psz_cue)
{
  FILE *f = fopen("bincue-files.cue", "w");
  if (!f) return NULL;
  fputs(psz_cue, f);
  fclose(f);
  return cdio_open_bincue("bincue-files.cue");
}

void
remove_files(void)
{
  remove("bincue-files.cue");
  remove("bincue-1.bin");
  remove("bincue-2.bin");
  remove("bincue-3.wav");
  remove("bincue-4.bin");
}

/* @n sectors from @lsn read as zeros: silence no FILE holds. */
int
reads_silence(CdIo_t *p_cdio, lsn_t lsn, int n, const char *what)
{
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int i, k;

  for (i = 0; i < n; i++) {
    if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, lsn + i, 1))
    {
      printf("Incorrect: %s: sector %ld doesn't read.\n", what,
             (long) (lsn + i));
      return 1;
    }
    for (k = 0; k < CDIO_CD_FRAMESIZE_RAW; k++)
      if (buf[k]) {
        printf("Incorrect: %s: sector %ld isn't silence.\n", what,
               (long) (lsn + i));
        return 1;
      }
  }
  return 0;
}
