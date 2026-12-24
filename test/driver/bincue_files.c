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
   file; a Mode 1 data track first, unquoted. */
static int
check_files_gaps_prepended(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 300, 350, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE bincue-1.bin BINARY\n"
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

/* Mode 2 reads of each layout a FILE may hold: MODE2/2336 (the 2336
   bytes after the header), MODE2/2048 (Form 1 user data) and
   MODE2/2352 (whole frames). Form 1 data is 24 bytes into the frame,
   Form 2's 16. */
static int
check_mode2_files(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[2 * M2RAW_SECTOR_SIZE];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 100, COOKED_2336, false)
      || write_sectors("bincue-2.bin", 100, 100, COOKED_2048, false)
      || write_sectors("bincue-4.bin", 200, 100, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE2/2336\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 MODE2/2048\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-4.bin\" BINARY\n"
                    "  TRACK 03 MODE2/2352\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: MODE2/2336, MODE2/2048 and MODE2/2352 FILEs don't "
           "open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 100
      || cdio_get_track_lsn(p_cdio, 3) != 200
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 300) {
    printf("Incorrect: Mode 2 FILEs: tracks 2 and 3 at %ld and %ld, the "
           "lead-out at %ld; not 100, 200 and 300.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, 3),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS != cdio_read_mode2_sector(p_cdio, buf, 50, true)
      || holds_sector(buf, M2RAW_SECTOR_SIZE, 50, "MODE2/2336, Form 2")
      || DRIVER_OP_SUCCESS != cdio_read_mode2_sector(p_cdio, buf, 50, false)
      || filled_with(buf, CDIO_CD_FRAMESIZE, 50, "MODE2/2336, Form 1")
      || DRIVER_OP_SUCCESS != cdio_read_mode2_sector(p_cdio, buf, 150, false)
      || holds_sector(buf, CDIO_CD_FRAMESIZE, 150, "MODE2/2048")
      || DRIVER_OP_SUCCESS != cdio_read_mode2_sector(p_cdio, buf, 250, true)
      || filled_with(buf, M2RAW_SECTOR_SIZE, 250, "MODE2/2352, Form 2")
      || DRIVER_OP_SUCCESS != cdio_read_mode2_sector(p_cdio, buf, 250, false)
      || filled_with(buf, CDIO_CD_FRAMESIZE, 250, "MODE2/2352, Form 1")) {
    printf("Incorrect: Mode 2 reads of MODE2/2336, MODE2/2048 and "
           "MODE2/2352 FILEs.\n");
    ret = 1;
  }
  /* Two sectors, across the first two FILEs. */
  if (DRIVER_OP_SUCCESS != cdio_read_mode2_sectors(p_cdio, buf, 99, false, 2)
      || filled_with(buf, CDIO_CD_FRAMESIZE, 99, "MODE2/2336, Form 1")
      || holds_sector(buf + CDIO_CD_FRAMESIZE, CDIO_CD_FRAMESIZE, 100,
                      "MODE2/2048")) {
    printf("Incorrect: a Mode 2 read across two FILEs.\n");
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS == cdio_read_mode2_sector(p_cdio, buf, 300, false)) {
    printf("Incorrect: a Mode 2 read past the last FILE.\n");
    ret = 1;
  }
  /* cdio_read(): a MODE2/2336 track's data is all 2336 bytes. */
  if (cdio_lseek(p_cdio, 0, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, 2 * M2RAW_SECTOR_SIZE)
         != 2 * M2RAW_SECTOR_SIZE
      || holds_sector(buf, M2RAW_SECTOR_SIZE, 0, "cdio_read() of MODE2/2336")
      || holds_sector(buf + M2RAW_SECTOR_SIZE, M2RAW_SECTOR_SIZE, 1,
                      "cdio_read() of MODE2/2336")) {
    printf("Incorrect: cdio_read() of a MODE2/2336 track.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* cdio_read() after cdio_lseek(): across a track boundary, in pieces
   smaller than a sector, and up to the end of the disc. */
static int
check_sequential_reads(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[3 * CDIO_CD_FRAMESIZE_RAW];
  const off_t frame = CDIO_CD_FRAMESIZE_RAW;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:02:00\n");
  if (!p_cdio) {
    printf("Incorrect: two tracks in a FILE don't open.\n");
    remove_files();
    return 1;
  }
  /* The last sector of track 1 and the first of track 2. */
  if (cdio_lseek(p_cdio, 149 * frame, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, 2 * frame) != 2 * frame
      || holds_sector(buf, frame, 149, "a read across tracks")
      || holds_sector(buf + frame, frame, 150, "a read across tracks")) {
    printf("Incorrect: cdio_read() across a track boundary.\n");
    ret = 1;
  }
  /* 1000 bytes, then a sector's worth: the rest of sector 10 and the
     start of 11, then the rest of 11. */
  if (cdio_lseek(p_cdio, 10 * frame, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, 1000) != 1000
      || cdio_read(p_cdio, buf + 1000, frame) != frame
      || cdio_read(p_cdio, buf + 1000 + frame, frame - 1000) != frame - 1000
      || holds_sector(buf, frame, 10, "reads in pieces")
      || holds_sector(buf + frame, frame, 11, "reads in pieces")) {
    printf("Incorrect: cdio_read() in pieces smaller than a sector.\n");
    ret = 1;
  }
  /* Only what is left of the disc. */
  if (cdio_lseek(p_cdio, 299 * frame, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, 2 * frame) != frame
      || holds_sector(buf, frame, 299, "a read to the end")) {
    printf("Incorrect: cdio_read() past the end of the disc.\n");
    ret = 1;
  }
  /* The end of the disc can be sought, with nothing to read there; past
     it can't. */
  if (cdio_lseek(p_cdio, 300 * frame, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, frame) != 0) {
    printf("Incorrect: cdio_lseek() to the end of the disc.\n");
    ret = 1;
  }
  if (cdio_lseek(p_cdio, 300 * frame + 1, SEEK_SET) >= 0) {
    printf("Incorrect: cdio_lseek() past the end of the disc.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);

  /* The start of a track is read with its own sector size, not that of
     the track before. */
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:02:00\n");
  if (!p_cdio
      || cdio_lseek(p_cdio, 150 * (off_t) CDIO_CD_FRAMESIZE, SEEK_SET) < 0
      || cdio_read(p_cdio, buf, 2 * frame) != 2 * frame
      || holds_sector(buf, frame, 150, "a track's start")
      || holds_sector(buf + frame, frame, 151, "a track's start")) {
    printf("Incorrect: cdio_read() from the start of an audio track after a "
           "data track.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* CUE sheets whose FILEs don't add up, all refused. */
static int
check_bad_files(void)
{
  static const struct {
    const char *what;
    const char *cue;
  } bad[] = {
    { "a last FILE with no INDEX in it",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "FILE \"bincue-2.bin\" BINARY\n" },
    { "a FILE shorter than its INDEXes, before another",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:10:00\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 03 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
    /* Track 3 before the start of track 2's sectors in the FILE. */
    { "an INDEX before the run of sectors before it in its FILE",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:02:00\n"
      "  TRACK 03 AUDIO\n"
      "    INDEX 01 00:01:00\n" },
    { "track 2 before track 1 in their FILE",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:02:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:01:00\n" },
    { "an INDEX before the one before it in its track",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:02:00\n"
      "    INDEX 02 00:01:00\n" },
    /* Past the FILE's 300 sectors, after an INDEX 00 that is not. */
    { "an INDEX 01 past its FILE's end",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 00 00:00:00\n"
      "    INDEX 01 00:05:00\n" },
    { "a FILE that doesn't exist",
      "FILE \"bincue-none.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
    { "a WAVE FILE that doesn't exist",
      "FILE \"bincue-none.wav\" WAVE\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
    { "a FILE name without its closing quote",
      "FILE \"bincue-1.bin BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
    { "an empty FILE name",
      "FILE \"\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n" },
  };
  unsigned int i;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 300, 100, RAW_LE, false))
    return 1;
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    CdIo_t *p_cdio = open_cue(bad[i].cue);
    if (p_cdio) {
      printf("Incorrect: %s opens.\n", bad[i].what);
      cdio_destroy(p_cdio);
      ret = 1;
    }
  }
  remove_files();
  return ret;
}

/* A FILE cut short after the CUE sheet was read: reads of what is no
   longer there fail. Skipped where a file open for reading can't be
   rewritten. */
static int
check_truncated_file(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE2/2352\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: a MODE2/2352 FILE doesn't open.\n");
    remove_files();
    return 1;
  }
  if (0 == write_sectors("bincue-1.bin", 0, 100, RAW_LE, false)
      && (DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 200, 1)
          || DRIVER_OP_SUCCESS == cdio_read_mode2_sector(p_cdio, buf, 250,
                                                         false))) {
    printf("Incorrect: reads past the end of a FILE cut short.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* A CUE sheet with no FILE: its sectors are in the BIN file of its own
   name. Refused when there is none. */
static int
check_no_file_line(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  static const char *const cue = "  TRACK 01 AUDIO\n"
                                 "    INDEX 01 00:00:00\n";
  int ret = 0;

  if (write_sectors("bincue-files.bin", 0, 10, RAW_LE, false))
    return 1;
  p_cdio = open_cue(cue);
  if (!p_cdio
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 10
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 9, 1)
      || holds_sector(buf, sizeof(buf), 9, "no FILE")) {
    printf("Incorrect: a CUE sheet with no FILE.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);
  remove("bincue-files.bin");
  if ((p_cdio = open_cue(cue))) {
    printf("Incorrect: a CUE sheet with no FILE and no BIN file opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  remove("bincue-files.cue");
  return ret;
}

/* A UTF-8 byte order mark before the sheet, as EAC and CUETools write
   before one that is not all ASCII. */
static int
check_byte_order_mark(void)
{
  CdIo_t *p_cdio;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false))
    return 1;
  p_cdio = open_cue("\xEF\xBB\xBF" "FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio || cdio_get_num_tracks(p_cdio) != 1
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 300) {
    printf("Incorrect: a sheet after a byte order mark.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);
  remove_files();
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
  if (check_mode2_files())
    ret = 1;
  if (check_sequential_reads())
    ret = 1;
  if (check_bad_files())
    ret = 1;
  if (check_truncated_file())
    ret = 1;
  if (check_no_file_line())
    ret = 1;
  if (check_byte_order_mark())
    ret = 1;
  return ret;
}
