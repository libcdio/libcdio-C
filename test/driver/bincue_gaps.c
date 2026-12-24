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
   BIN/CUE: PREGAP and POSTGAP, silence on the disc that no FILE holds;
   the map of the disc full at each place it grows.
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

/* A CUE sheet of @tracks tracks, each with a PREGAP and 99 INDEXes,
   each INDEX in a FILE of its own: a run of silence and 99 runs of
   sectors a track. @postgap gives the last track a POSTGAP. With
   @plain, a track after them has one INDEX and no gap. */
static CdIo_t *
open_runs(int tracks, bool postgap, bool plain)
{
  FILE *f = fopen("bincue-files.cue", "w");
  int i, k;

  if (!f) return NULL;
  for (i = 1; i <= tracks; i++)
    for (k = 1; k <= 99; k++) {
      fputs("FILE \"bincue-1.bin\" BINARY\n", f);
      if (1 == k)
        fprintf(f, "  TRACK %02d AUDIO\n    PREGAP 00:00:01\n", i);
      fprintf(f, "    INDEX %02d 00:00:00\n", k);
    }
  if (postgap)
    fputs("    POSTGAP 00:00:01\n", f);
  if (plain)
    fprintf(f, "FILE \"bincue-1.bin\" BINARY\n  TRACK %02d AUDIO\n"
            "    INDEX 01 00:00:00\n", tracks + 1);
  fclose(f);
  return cdio_open_bincue("bincue-files.cue");
}

/* PREGAP: silence no FILE holds before a track, as written after a
   mixed-mode disc's data track, and for a silent hidden first track. */
static int
check_pregap_silence(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 450, 200, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 AUDIO\n"
                    "    PREGAP 00:02:00\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: a PREGAP after a data track doesn't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 450
      || cdio_get_track_pregap_lsn(p_cdio, 2) != 300
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 650) {
    printf("Incorrect: PREGAP: track 2 at %ld, its pregap at %ld, the "
           "lead-out at %ld; not 450, 300 and 650.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_pregap_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (reads_silence(p_cdio, 300, 150, "PREGAP")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 450, 1)
      || holds_sector(buf, sizeof(buf), 450, "after a PREGAP"))
    ret = 1;
  cdio_destroy(p_cdio);

  /* Before track 1: the disc's first sectors. */
  if (write_sectors("bincue-1.bin", 150, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    PREGAP 00:02:00\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio || cdio_get_track_lsn(p_cdio, 1) != 150
      || cdio_get_track_pregap_lsn(p_cdio, 1) != 0
      || reads_silence(p_cdio, 0, 150, "track 1's PREGAP")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 150, 1)
      || holds_sector(buf, sizeof(buf), 150, "after track 1's PREGAP")) {
    printf("Incorrect: a PREGAP before track 1.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);

  /* A PREGAP and an INDEX 00: the pregap begins with the silence. */
  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 375, 200, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 AUDIO\n"
                    "    PREGAP 00:01:00\n"
                    "    INDEX 00 00:00:00\n"
                    "    INDEX 01 00:02:00\n");
  if (!p_cdio || cdio_get_track_lsn(p_cdio, 2) != 525
      || cdio_get_track_pregap_lsn(p_cdio, 2) != 300
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 575
      || reads_silence(p_cdio, 300, 75, "a PREGAP before an INDEX 00")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 375, 1)
      || holds_sector(buf, sizeof(buf), 375, "an INDEX 00 after a PREGAP")) {
    printf("Incorrect: a PREGAP and an INDEX 00: track 2 at %ld, its "
           "pregap at %ld; not 525 and 300.\n",
           p_cdio ? (long) cdio_get_track_lsn(p_cdio, 2) : -1L,
           p_cdio ? (long) cdio_get_track_pregap_lsn(p_cdio, 2) : -1L);
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* POSTGAP: silence no FILE holds after a track, between two tracks of a
   FILE and after the last. Each file sector holds its place in the file
   here: sectors after the gap are 75 on on the disc. */
static int
check_postgap_silence(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "    POSTGAP 00:01:00\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:02:00\n"
                    "    POSTGAP 00:00:10\n");
  if (!p_cdio) {
    printf("Incorrect: POSTGAPs don't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 225
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 385) {
    printf("Incorrect: POSTGAP: track 2 at %ld, the lead-out at %ld; not "
           "225 and 385.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 149, 1)
      || holds_sector(buf, sizeof(buf), 149, "before a POSTGAP")
      || reads_silence(p_cdio, 150, 75, "POSTGAP")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 225, 1)
      || holds_sector(buf, sizeof(buf), 150, "after a POSTGAP")
      || reads_silence(p_cdio, 375, 10, "the last POSTGAP"))
    ret = 1;
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* A POSTGAP and the next track's PREGAP, in a FILE holding both tracks:
   the pregap begins after the POSTGAP, and the track before ends where
   its sectors in the FILE do. */
static int
check_postgap_then_pregap(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "    POSTGAP 00:01:00\n"
                    "  TRACK 02 AUDIO\n"
                    "    PREGAP 00:00:20\n"
                    "    INDEX 01 00:02:00\n");
  if (!p_cdio) {
    printf("Incorrect: a POSTGAP and then a PREGAP don't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_pregap_lsn(p_cdio, 2) != 225
      || cdio_get_track_lsn(p_cdio, 2) != 245
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 395) {
    printf("Incorrect: POSTGAP, PREGAP: track 2's pregap at %ld, its start "
           "at %ld, the lead-out at %ld; not 225, 245 and 395.\n",
           (long) cdio_get_track_pregap_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 149, 1)
      || holds_sector(buf, sizeof(buf), 149, "before both gaps")
      || reads_silence(p_cdio, 150, 95, "POSTGAP and PREGAP")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 245, 1)
      || holds_sector(buf, sizeof(buf), 150, "after both gaps"))
    ret = 1;
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* CUE sheets with a gap where it can't be, or a track that starts
   nowhere, all refused: each after a FILE line and "TRACK 01 AUDIO". */
static int
check_bad_gaps(void)
{
  static const struct {
    const char *what;
    const char *cue;
  } bad[] = {
    { "a PREGAP after an INDEX 01",
      "    INDEX 01 00:00:00\n"
      "    PREGAP 00:01:00\n" },
    { "a PREGAP between an INDEX 00 and an INDEX 01",
      "    INDEX 00 00:00:00\n"
      "    PREGAP 00:01:00\n"
      "    INDEX 01 00:01:00\n" },
    { "a second PREGAP",
      "    PREGAP 00:01:00\n"
      "    PREGAP 00:01:00\n"
      "    INDEX 01 00:00:00\n" },
    { "a POSTGAP before an INDEX",
      "    POSTGAP 00:01:00\n"
      "    INDEX 01 00:00:00\n" },
    { "a POSTGAP between an INDEX 00 and an INDEX 01",
      "    INDEX 00 00:00:00\n"
      "    POSTGAP 00:01:00\n"
      "    INDEX 01 00:01:00\n" },
    { "a second POSTGAP",
      "    INDEX 01 00:00:00\n"
      "    POSTGAP 00:01:00\n"
      "    POSTGAP 00:01:00\n" },
    { "an INDEX after a POSTGAP",
      "    INDEX 01 00:00:00\n"
      "    POSTGAP 00:01:00\n"
      "    INDEX 02 00:01:00\n" },
    { "a track without an INDEX 01",
      "    INDEX 00 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:01:00\n" },
    { "a last track without an INDEX 01",
      "    INDEX 01 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 00 00:01:00\n" },
    { "a track without an INDEX",
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
  };
  unsigned int i;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    char cue[512];
    CdIo_t *p_cdio;
    snprintf(cue, sizeof(cue), "FILE \"bincue-1.bin\" BINARY\n"
             "  TRACK 01 AUDIO\n%s", bad[i].cue);
    p_cdio = open_cue(cue);
    if (p_cdio) {
      printf("Incorrect: %s opens.\n", bad[i].what);
      cdio_destroy(p_cdio);
      ret = 1;
    }
    /* The same without opening the FILE. */
    if (cdio_is_cuefile("bincue-files.cue")) {
      printf("Incorrect: %s is a CUE sheet.\n", bad[i].what);
      ret = 1;
    }
  }
  remove_files();
  return ret;
}

/* The map holds 400 runs: 4 tracks of open_runs() fill it, with 396
   FILEs. Refused when one more is needed: for the PREGAP of a fifth
   track, for its sectors, or for the last track's POSTGAP. */
static int
check_full_map(void)
{
  FILE *f = fopen("bincue-1.bin", "wb");
  static const unsigned char sector[CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int ret = 0;

  if (!f) return 1;
  fwrite(sector, 1, sizeof(sector), f);
  fclose(f);
  if (!(p_cdio = open_runs(4, false, false))) {
    printf("Incorrect: a CUE sheet of 400 runs of sectors doesn't open.\n");
    ret = 1;
  } else
    cdio_destroy(p_cdio);
  if ((p_cdio = open_runs(5, false, false))) {
    printf("Incorrect: a PREGAP with the map full opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  if ((p_cdio = open_runs(4, false, true))) {
    printf("Incorrect: a track with the map full opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  if ((p_cdio = open_runs(4, true, false))) {
    printf("Incorrect: a last POSTGAP with the map full opens.\n");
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
  if (enter_test_dir("bincue_gaps.d"))
    return 1;
  if (check_pregap_silence())
    ret = 1;
  if (check_postgap_silence())
    ret = 1;
  if (check_postgap_then_pregap())
    ret = 1;
  if (check_bad_gaps())
    ret = 1;
  if (check_full_map())
    ret = 1;
  return ret;
}
