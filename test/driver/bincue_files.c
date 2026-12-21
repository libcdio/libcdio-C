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

/*
   BIN/CUE: CUE sheets with several FILEs, as EAC, XLD, CUETools and
   Redump write them; cooked files, Mode 2 reads, reads across files,
   and the sheets refused.
*/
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
#include "bincue_helper.h"

/* EAC's "gaps appended": a file a track, each
   pregap at the end of the file before. Track 1: 300 sectors, the last
   150 track 2's pregap; track 2: 200 sectors, in its own file. */
static int
check_files_gaps_appended(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[2 * CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 300, 200, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 00 00:02:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: a cue sheet with a FILE a track doesn't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 300
      || cdio_get_track_pregap_lsn(p_cdio, 2) != 150
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 500) {
    printf("Incorrect: a FILE a track: track 2 at %ld, its pregap at %ld, "
           "the lead-out at %ld; not 300, 150 and 500.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_pregap_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  /* Across the two FILEs, and the last sector of the second. */
  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 299, 2)
      || holds_sector(buf, CDIO_CD_FRAMESIZE_RAW, 299, "gaps appended")
      || holds_sector(buf + CDIO_CD_FRAMESIZE_RAW, CDIO_CD_FRAMESIZE_RAW, 300,
                      "gaps appended")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 499, 1)
      || holds_sector(buf, CDIO_CD_FRAMESIZE_RAW, 499, "gaps appended")) {
    printf("Incorrect: reads across a FILE a track.\n");
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 500, 1)) {
    printf("Incorrect: a read past the last FILE.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* Redump's: a FILE a track, each pregap at the start of its own track's
   file; a Mode 1 data track first. */
static int
check_files_gaps_prepended(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 300, 350, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 00 00:00:00\n"
                    "    INDEX 01 00:02:00\n");
  if (!p_cdio) {
    printf("Incorrect: a Redump cue sheet doesn't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 450
      || cdio_get_track_pregap_lsn(p_cdio, 2) != 300
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 650
      || cdio_get_track_format(p_cdio, 1) != TRACK_FORMAT_DATA) {
    printf("Incorrect: Redump's layout: track 2 at %ld, its pregap at %ld, "
           "the lead-out at %ld; not 450, 300 and 650.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_pregap_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  /* The pregap is in the second FILE. */
  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 300, 1)
      || holds_sector(buf, sizeof(buf), 300, "gaps prepended")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 450, 1)
      || holds_sector(buf, sizeof(buf), 450, "gaps prepended")) {
    printf("Incorrect: reads of a Redump image.\n");
    ret = 1;
  }
  /* Mode 1 user data, past the sync and header. */
  if (DRIVER_OP_SUCCESS != cdio_read_mode1_sector(p_cdio, buf, 299, false)
      || buf[0] != 299 % 256 || buf[2047] != 299 % 256) {
    printf("Incorrect: a Mode 1 read in a FILE a track.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* A cooked MODE1/2048 track, in a FILE of its own: 2048 bytes a sector,
   where they were taken as 2352. */
static int
check_cooked_file(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 200, COOKED_2048, false)
      || write_sectors("bincue-2.bin", 200, 160, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE1/2048\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: a MODE1/2048 FILE doesn't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 200
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 360) {
    printf("Incorrect: MODE1/2048: track 2 at %ld, the lead-out at %ld; "
           "not 200 and 360.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS != cdio_read_mode1_sector(p_cdio, buf, 199, false)
      || holds_sector(buf, CDIO_CD_FRAMESIZE, 199, "MODE1/2048")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 200, 1)
      || holds_sector(buf, sizeof(buf), 200, "after MODE1/2048")) {
    printf("Incorrect: reads of a MODE1/2048 FILE and the one after.\n");
    ret = 1;
  }
  /* A cooked track has no whole frames to read as audio. */
  if (DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 0, 1)) {
    printf("Incorrect: an audio read of a MODE1/2048 FILE.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* Every track in a FILE of its own, 99 of them: as many as a disc can
   have. */
static int
check_many_files(void)
{
  FILE *f = fopen("bincue-files.cue", "w");
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  char name[32];
  int i, ret = 0;

  if (!f) return 1;
  for (i = 1; i <= CDIO_CD_MAX_TRACKS; i++) {
    snprintf(name, sizeof(name), "bincue-f%02d.bin", i);
    if (write_sectors(name, 2 * (i - 1), 2, RAW_LE, false)) {
      fclose(f);
      return 1;
    }
    fprintf(f, "FILE \"%s\" BINARY\n  TRACK %02d AUDIO\n"
            "    INDEX 01 00:00:00\n", name, i);
  }
  fclose(f);
  p_cdio = cdio_open_bincue("bincue-files.cue");
  if (!p_cdio || cdio_get_track_lsn(p_cdio, 99) != 196
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 198
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 197, 1)
      || holds_sector(buf, sizeof(buf), 197, "99 FILEs")) {
    printf("Incorrect: 99 FILEs, one a track.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);
  for (i = 1; i <= CDIO_CD_MAX_TRACKS; i++) {
    snprintf(name, sizeof(name), "bincue-f%02d.bin", i);
    remove(name);
  }
  remove("bincue-files.cue");
  return ret;
}

/* More runs of sectors than any real CUE sheet has, which the map has no
   room for: 5 tracks of 99 INDEXes, each in a FILE of its own. Refused,
   and what was opened closed. */
static int
check_too_many_runs(void)
{
  FILE *f = fopen("bincue-1.bin", "wb");
  CdIo_t *p_cdio;
  int i, k, ret = 0;
  static const unsigned char sector[CDIO_CD_FRAMESIZE_RAW];

  if (!f) return 1;
  fwrite(sector, 1, sizeof(sector), f);
  fclose(f);
  if (!(f = fopen("bincue-files.cue", "w"))) return 1;
  for (i = 1; i <= 5; i++) {
    fprintf(f, "FILE \"bincue-1.bin\" BINARY\n  TRACK %02d AUDIO\n"
            "    INDEX 01 00:00:00\n", i);
    for (k = 2; k <= 99; k++)
      fprintf(f, "FILE \"bincue-1.bin\" BINARY\n    INDEX %02d 00:00:00\n",
              k);
  }
  fclose(f);
  p_cdio = cdio_open_bincue("bincue-files.cue");
  if (p_cdio) {
    printf("Incorrect: a CUE sheet of 495 runs of sectors opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  remove("bincue-files.cue");
  remove("bincue-1.bin");
  return ret;
}

int
main(int argc, const char *argv[])
{
  int ret = 0;

  (void) argv;
  cdio_loglevel_default = (argc > 1) ? CDIO_LOG_DEBUG : CDIO_LOG_WARN;
  if (enter_test_dir("bincue_files.d"))
    return 1;
  if (check_files_gaps_appended())
    ret = 1;
  if (check_files_gaps_prepended())
    ret = 1;
  if (check_cooked_file())
    ret = 1;
  if (check_many_files())
    ret = 1;
  if (check_too_many_runs())
    ret = 1;
  return ret;
}
