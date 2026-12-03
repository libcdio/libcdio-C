/*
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

/* Tests iso9660_get_mode2form2_size() on a Super Video CD's files: its
   MPEG streams are in Mode 2 Form 2 sectors, its other files are not.
   The sizes are those cd-info shows (test/videocd.right).  */

#ifndef DATA_DIR
#define DATA_DIR "./data"
#endif
#define VIDEOCD_IMAGE DATA_DIR "/videocd.nrg"

#include <stdio.h>
#include <stdlib.h>

#include <cdio/cdio.h>
#include <cdio/iso9660.h>

static int failures = 0;

#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) {                                                       \
      fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,   \
              #cond);                                                    \
      failures++;                                                        \
    }                                                                    \
  } while (0)

/* The file @psz_path's Mode 2 Form 2 size: whether it is one, and how
   big, which its directory record counts as @i_total_size. */
static void
check_file(CdIo_t *p_cdio, const char *psz_path, bool b_m2f2,
           uint64_t i_total_size, uint64_t i_m2f2_size)
{
  uint64_t i_size = 0;
  iso9660_stat_t *p_stat = iso9660_fs_stat(p_cdio, psz_path);
  if (!p_stat) {
    fprintf(stderr, "%s: not found in %s\n", psz_path, VIDEOCD_IMAGE);
    failures++;
    return;
  }
  CHECK(p_stat->total_size == i_total_size);
  CHECK(iso9660_get_mode2form2_size(p_stat, &i_size) == b_m2f2);
  CHECK(i_size == i_m2f2_size);
  CHECK(!iso9660_get_mode2form2_size(p_stat, NULL));
  iso9660_stat_free(p_stat);
}

int
main(int argc, const char *argv[])
{
  uint64_t i_size = 0;
  CdIo_t *p_cdio = cdio_open(VIDEOCD_IMAGE, DRIVER_NRG);
  (void) argc;
  (void) argv;
  if (!p_cdio) {
    fprintf(stderr, "Could not open %s\n", VIDEOCD_IMAGE);
    return 1;
  }

  /* 75 sectors: 75 * 2048 in the directory, 75 * 2324 of MPEG. */
  check_file(p_cdio, "/MPEG2/AVSEQ01.MPG;1", true, 153600, 174300);
  /* 28 sectors. */
  check_file(p_cdio, "/SEGMENT/ITEM0001.MPG;1", true, 57344, 65072);
  /* Form 1, part of a sector: its size is its directory record's. */
  check_file(p_cdio, "/EXT/SCANDATA.DAT;1", false, 78, 0);

  CHECK(!iso9660_get_mode2form2_size(NULL, &i_size));

  cdio_destroy(p_cdio);
  if (failures)
    fprintf(stderr, "%d checks failed\n", failures);
  return failures ? 1 : 0;
}
