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
   BIN/CUE: FILE types: WAVE files, read from their "data" chunk, and
   MOTOROLA, big-endian; the types refused.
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

/* FILE types: WAVE (past its header) and MOTOROLA (big-endian samples),
   after a cooked MODE1/2048 track. */
static int
check_file_types(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 200, COOKED_2048, false)
      || write_sectors("bincue-3.wav", 200, 160, RAW_LE, true)
      || write_sectors("bincue-4.bin", 360, 170, RAW_BE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 MODE1/2048\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-3.wav\" WAVE\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-4.bin\" MOTOROLA\n"
                    "  TRACK 03 AUDIO\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: WAVE, MOTOROLA and MODE1/2048 FILEs don't open.\n");
    remove_files();
    return 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 200
      || cdio_get_track_lsn(p_cdio, 3) != 360
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 530) {
    printf("Incorrect: FILE types: tracks 2 and 3 at %ld and %ld, the "
           "lead-out at %ld; not 200, 360 and 530.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, 3),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  if (DRIVER_OP_SUCCESS != cdio_read_mode1_sector(p_cdio, buf, 199, false)
      || holds_sector(buf, CDIO_CD_FRAMESIZE, 199, "MODE1/2048")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 200, 1)
      || holds_sector(buf, sizeof(buf), 200, "WAVE")
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 529, 1)
      || holds_sector(buf, sizeof(buf), 529, "MOTOROLA")) {
    printf("Incorrect: reads of WAVE, MOTOROLA and MODE1/2048 FILEs.\n");
    ret = 1;
  }
  /* A cooked track has no whole frames to read as audio. */
  if (DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 0, 1)) {
    printf("Incorrect: an audio read of a MODE1/2048 FILE.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);

  /* A type it cannot read. */
  p_cdio = open_cue("FILE \"bincue-1.bin\" AIFF\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n");
  if (p_cdio) {
    printf("Incorrect: an AIFF FILE opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  remove_files();
  return ret;
}

/* WAVE headers: refused unless they hold 16-bit stereo PCM at 44.1 kHz,
   described before the samples; WAVE_FORMAT_EXTENSIBLE is read, and the
   samples end with their "data" chunk. Each
   is a RIFF header, a "fmt " chunk and a "data" chunk, changed. */
static int
check_wave_headers(void)
{
  enum { RIFF_ID = 0, FMT_ID = 12, FMT_SIZE = 16, CHANNELS = 22,
         BLOCK_ALIGN = 32, DATA_ID = 36 };
  static const unsigned char good[] = {
    'R','I','F','F', 0,0,0,0, 'W','A','V','E',
    'f','m','t',' ', 16,0,0,0, 1,0, 2,0, 0x44,0xAC,0,0,
    0x10,0xB1,2,0, 4,0, 16,0,
    'd','a','t','a', 0,0,0,0 };
  /* WAVE_FORMAT_EXTENSIBLE: a 40-byte "fmt " chunk. */
  static const unsigned char extensible[] = {
    'R','I','F','F', 0,0,0,0, 'W','A','V','E',
    'f','m','t',' ', 40,0,0,0, 0xFE,0xFF, 2,0, 0x44,0xAC,0,0,
    0x10,0xB1,2,0, 4,0, 16,0,
    22,0, 16,0, 3,0,0,0,
    1,0,0,0, 0,0, 0x10,0, 0x80,0,0,0xAA,0,0x38,0x9B,0x71,
    'd','a','t','a', 0,0,0,0 };
  static const char *const cue =
    "FILE \"bincue-3.wav\" WAVE\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n";
  unsigned char head[sizeof(good)];
  unsigned char other[sizeof(extensible)];
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int i, ret = 0;

  for (i = 0; i < 7; i++) {
    const char *what = NULL;
    size_t size = sizeof(good);

    memcpy(head, good, sizeof(good));
    switch (i) {
    case 0:
      head[RIFF_ID + 3] = 'X';
      what = "not RIFF";
      break;
    case 1:
      head[CHANNELS] = 1;
      what = "mono";
      break;
    case 2:
      /* "data" first: its samples before their format. */
      memcpy(head + FMT_ID, good + DATA_ID, 8);
      memcpy(head + FMT_ID + 8, good + FMT_ID, 24);
      what = "samples before their format";
      break;
    case 3:
      size = DATA_ID;
      what = "no \"data\" chunk";
      break;
    case 4:
      head[FMT_SIZE] = 14;
      what = "a \"fmt \" chunk too short";
      break;
    case 5:
      /* As a 32-bit long, -8: back to this chunk's start. */
      memcpy(head + DATA_ID, "LIST\xF8\xFF\xFF\xFF", 8);
      what = "a chunk of almost 4 GB before the samples";
      break;
    case 6:
      head[BLOCK_ALIGN] = 8;
      what = "8 bytes for each pair of 16-bit samples";
      break;
    }
    if (write_file("bincue-3.wav", head, size, 0, 3 == i ? 0 : 10, RAW_LE))
      return 1;
    p_cdio = open_cue(cue);
    if (p_cdio) {
      printf("Incorrect: a WAVE FILE opens: %s.\n", what);
      cdio_destroy(p_cdio);
      ret = 1;
    }
  }
  /* The same, holding AC-3 rather than PCM; and FLAC's, whatever the
     sheet and its name say. */
  for (i = 0; i < 2; i++) {
    memcpy(other, extensible, sizeof(other));
    if (0 == i)
      other[44] = 0x92;
    else
      memcpy(other, "fLaC", 4);
    if (write_file("bincue-3.wav", other, sizeof(other), 0, 10, RAW_LE))
      return 1;
    p_cdio = open_cue(cue);
    if (p_cdio) {
      printf("Incorrect: a WAVE FILE opens: %s.\n",
             0 == i ? "AC-3, by its SubFormat" : "FLAC");
      cdio_destroy(p_cdio);
      ret = 1;
    }
  }
  if (write_file("bincue-3.wav", extensible, sizeof(extensible), 0, 10,
                 RAW_LE))
    return 1;
  p_cdio = open_cue(cue);
  if (!p_cdio
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 10
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 9, 1)
      || holds_sector(buf, sizeof(buf), 9, "WAVE_FORMAT_EXTENSIBLE")) {
    printf("Incorrect: a WAVE_FORMAT_EXTENSIBLE FILE.\n");
    ret = 1;
  }
  if (p_cdio) cdio_destroy(p_cdio);

  /* Tags after the samples, as many writers put them (here 3 sectors'
     worth, in an "id3 " chunk): not samples, so the track is the "data"
     chunk's 10 sectors. */
  memcpy(head, good, sizeof(good));
  for (i = 0; i < 4; i++)
    head[DATA_ID + 4 + i] =
      (unsigned char) ((10 * CDIO_CD_FRAMESIZE_RAW) >> (8 * i));
  if (write_file("bincue-3.wav", head, sizeof(head), 0, 10, RAW_LE))
    return 1;
  {
    FILE *f = fopen("bincue-3.wav", "ab");
    static const unsigned char id3[8] = { 'i','d','3',' ', 0x90,0x1B,0,0 };
    size_t k;
    if (!f) return 1;
    fwrite(id3, 1, sizeof(id3), f);
    for (k = 0; k < 3 * CDIO_CD_FRAMESIZE_RAW; k++)
      fputc(0xAB, f);
    fclose(f);
  }
  p_cdio = open_cue(cue);
  if (!p_cdio || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 10
      || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 9, 1)
      || holds_sector(buf, sizeof(buf), 9, "a WAVE FILE with tags after")) {
    printf("Incorrect: a WAVE FILE's tags after its samples are read as "
           "samples.\n");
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
  if (enter_test_dir("bincue_wave.d"))
    return 1;
  if (check_file_types())
    ret = 1;
  if (check_wave_headers())
    ret = 1;
  return ret;
}
