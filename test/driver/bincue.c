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
   Regression test for BIN/CUE device driver: lib/driver/image/bincue.c.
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
#ifdef HAVE_UNISTD_H
#include <unistd.h> /* chdir */
#endif

#include <cdio/cdio.h>
#include <cdio/logging.h>
#include "helper.h"

#ifndef DATA_DIR
#define DATA_DIR "../data"
#endif

#define NUM_GOOD_CUES 3
#define NUM_BAD_CUES 8

static int
check_too_many_tracks(void)
{
  const char *cue_name = "bincue-too-many-tracks.cue";
  FILE *cue;
  CdIo_t *p_cdio;
  unsigned int i;

  cue = fopen(cue_name, "w");
  if (!cue) {
    printf("Can't create %s\n", cue_name);
    return 1;
  }

  fprintf(cue, "FILE \"%s/cdda.bin\" BINARY\n", DATA_DIR);
  for (i = 1; i <= CDIO_CD_MAX_TRACKS; i++)
    fprintf(cue, "TRACK %02u AUDIO\n", i);
  fprintf(cue, "TRACK %02u AUDIO\n", CDIO_CD_MAX_TRACKS);
  fclose(cue);

  p_cdio = cdio_open_bincue(cue_name);
  remove(cue_name);
  if (p_cdio) {
    printf("Incorrect: %s with too many tracks opened.\n", cue_name);
    cdio_destroy(p_cdio);
    return 1;
  }
  return 0;
}

static int
check_file_before_first_track(void)
{
  CdIo_t *p_cdio = cdio_open_bincue(DATA_DIR "/cdda.cue");

  if (!p_cdio) {
    printf("Can't open cdda.cue with FILE before TRACK\n");
    return 1;
  }

  cdio_destroy(p_cdio);
  return 0;
}

/* A CUE sheet may start at a track number other than 1. The sector
   count of its last track must still be set, so seeking into it works */
static int
check_first_track_not_one(void)
{
  const char *cue_name = "bincue-first-track-50.cue";
  const char *bin_name = "bincue-first-track-50.bin";
  FILE *cue, *bin;
  CdIo_t *p_cdio;
  long i;
  int ret = 0;

  /* The BIN file is named as cue sheets name it, next to the cue sheet */
  bin = fopen(bin_name, "wb");
  if (!bin) {
    printf("Can't create %s\n", bin_name);
    return 1;
  }
  for (i = 0; i < 20 * CDIO_CD_FRAMESIZE_RAW; i++)
    fputc(0, bin);
  fclose(bin);
  cue = fopen(cue_name, "w");
  if (!cue) {
    printf("Can't create %s\n", cue_name);
    remove(bin_name);
    return 1;
  }
  fprintf(cue, "FILE \"%s\" BINARY\n", bin_name);
  fprintf(cue, "  TRACK 50 AUDIO\n");
  fprintf(cue, "    INDEX 01 00:00:00\n");
  fclose(cue);

  p_cdio = cdio_open_bincue(cue_name);
  remove(cue_name);
  if (!p_cdio) {
    printf("Can't open %s\n", cue_name);
    remove(bin_name);
    return 1;
  }

  if (cdio_get_first_track_num(p_cdio) != 50) {
    printf("%s first track is %d, not 50\n", cue_name,
           cdio_get_first_track_num(p_cdio));
    ret = 1;
  }
  if (cdio_lseek(p_cdio, 10 * CDIO_CD_FRAMESIZE_RAW, SEEK_SET) < 0) {
    printf("Can't seek into the last track of %s\n", cue_name);
    ret = 1;
  }

  cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

/* BIN/CUE images have no sub-channel data and the driver can't run MMC
   commands, so cdio_read_audio_sectors_sub() only reads without it */
static int
check_read_audio_sectors_sub(void)
{
  static uint8_t audio[2 * CDIO_CD_FRAMESIZE_RAW];
  static uint8_t buf[2 * (CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB)];
  CdIo_t *p_cdio = cdio_open_bincue(DATA_DIR "/cdda.cue");
  int ret = 0;

  if (!p_cdio) {
    printf("Can't open cdda.cue\n");
    return 1;
  }

  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, audio, 0, 2) ||
      DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_NONE, 2) ||
      memcmp(buf, audio, sizeof(audio))) {
    printf("cdda.cue read without sub-channel doesn't match the audio\n");
    ret = 1;
  }
  if (DRIVER_OP_UNSUPPORTED !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_PW_RAW, 2) ||
      DRIVER_OP_UNSUPPORTED !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_Q, 2)) {
    printf("cdda.cue read with sub-channel isn't unsupported\n");
    ret = 1;
  }
  if (DRIVER_OP_BAD_PARAMETER !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, (cdio_read_sub_t) 3, 1)) {
    printf("cdda.cue read with an invalid sub-channel isn't rejected\n");
    ret = 1;
  }

  cdio_destroy(p_cdio);
  return ret;
}

static int
check_no_tracks(void)
{
  const char *cue_name = "bincue-no-tracks.cue";
  FILE *cue = fopen(cue_name, "w");
  CdIo_t *p_cdio;

  if (!cue) {
    printf("Can't create %s\n", cue_name);
    return 1;
  }
  fprintf(cue, "FILE \"%s/cdda.bin\" BINARY\n", DATA_DIR);
  fclose(cue);

  p_cdio = cdio_open_bincue(cue_name);
  remove(cue_name);
  if (p_cdio) {
    printf("Incorrect: %s with no tracks opened.\n", cue_name);
    cdio_destroy(p_cdio);
    return 1;
  }
  return 0;
}

/* An INDEX or PREGAP given an MSF string out of range or that isn't
   one must be rejected, and the same cue sheet with a valid one
   accepted. Frames that weren't digits used to be read as -1 */
static int
check_msf_cue(const char *psz_line, const char *psz_msf, bool b_valid)
{
  const char *cue_name = "bincue-bad-msf.cue";
  const char *bin_name = "bincue-bad-msf.bin";
  FILE *cue, *bin;
  CdIo_t *p_cdio;
  long i;
  int ret = 0;

  /* The BIN file is named as cue sheets name it, next to the cue
     sheet: an absolute DATA_DIR may start with a drive letter */
  bin = fopen(bin_name, "wb");
  if (!bin) {
    printf("Can't create %s\n", bin_name);
    return 1;
  }
  for (i = 0; i < 4 * CDIO_CD_FRAMESIZE_RAW; i++)
    fputc(0, bin);
  fclose(bin);
  cue = fopen(cue_name, "w");
  if (!cue) {
    printf("Can't create %s\n", cue_name);
    remove(bin_name);
    return 1;
  }
  fprintf(cue, "FILE \"%s\" BINARY\n  TRACK 01 AUDIO\n", bin_name);
  if (0 == strcmp(psz_line, "INDEX"))
    fprintf(cue, "    INDEX 01 %s\n", psz_msf);
  else
    fprintf(cue, "    PREGAP %s\n    INDEX 01 00:00:00\n", psz_msf);
  fclose(cue);

  p_cdio = cdio_open_bincue(cue_name);
  remove(cue_name);
  if (b_valid != (NULL != p_cdio)) {
    printf("Incorrect: %s %s %s.\n", psz_line, psz_msf,
           b_valid ? "doesn't open" : "opened");
    ret = 1;
  }
  if (p_cdio)
    cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

static int
check_bad_msf(const char *psz_line)
{
  static const char *const bad[] = {
    "00:00:x", "477218:00:00", "954437:10:43", "00:60:00", "00:00:75",
  };
  unsigned int i;
  int ret = check_msf_cue(psz_line, "00:00:00", true);

  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    if (check_msf_cue(psz_line, bad[i], false))
      ret = 1;
  return ret;
}

/* cdio_read() past the end of the image stops in the last track: it
   used to go on into the lead-out entry, which has no data, and from
   there past the end of tocent[]. Only a memory checker sees that */
static int
check_read_past_end(void)
{
  const size_t i_size = 710304; /* cdda.bin */
  char *buf = malloc(2 * i_size);
  CdIo_t *p_cdio = cdio_open_bincue(DATA_DIR "/cdda.cue");
  ssize_t i_read;
  int ret = 0;

  if (!buf || !p_cdio) {
    printf("Can't open cdda.cue\n");
    free(buf);
    if (p_cdio)
      cdio_destroy(p_cdio);
    return 1;
  }
  if (cdio_lseek(p_cdio, 0, SEEK_SET) < 0) {
    printf("Can't seek in cdda.cue\n");
    ret = 1;
  } else {
    i_read = cdio_read(p_cdio, buf, 2 * i_size);
    if (i_read < 0 || (size_t) i_read > i_size) {
      printf("Incorrect: read %ld bytes past the end of cdda.cue\n",
             (long) i_read);
      ret = 1;
    }
  }
  cdio_destroy(p_cdio);
  free(buf);
  return ret;
}

/* Write a cue sheet whose FILE is a 4-sector BIN file of zeros, followed
   by psz_body, and open it. Both files are in the current directory and
   are removed again; the BIN file only once p_cdio is destroyed, which
   remove_bin_cue() does. */
static const char *bin_cue_bin = "bincue-tracks.bin";

static CdIo_t *
open_bin_cue(const char *psz_body)
{
  const char *cue_name = "bincue-tracks.cue";
  FILE *cue, *bin;
  CdIo_t *p_cdio;
  long i;

  bin = fopen(bin_cue_bin, "wb");
  if (!bin) {
    printf("Can't create %s\n", bin_cue_bin);
    return NULL;
  }
  for (i = 0; i < 4 * CDIO_CD_FRAMESIZE_RAW; i++)
    fputc(0, bin);
  fclose(bin);
  cue = fopen(cue_name, "w");
  if (!cue) {
    printf("Can't create %s\n", cue_name);
    return NULL;
  }
  fprintf(cue, "FILE \"%s\" BINARY\n%s", bin_cue_bin, psz_body);
  fclose(cue);

  p_cdio = cdio_open_bincue(cue_name);
  remove(cue_name);
  return p_cdio;
}

static void
remove_bin_cue(CdIo_t *p_cdio)
{
  if (p_cdio)
    cdio_destroy(p_cdio);
  remove(bin_cue_bin);
}

/* The track getters must reject a track number the image doesn't have,
   also below the first track: they used to index the table of tracks
   with it */
static int
check_track_range(void)
{
  static const track_t bad[] = { 1, 98, 100 };
  CdIo_t *p_cdio = open_bin_cue("  TRACK 99 AUDIO\n    INDEX 01 00:00:00\n");
  unsigned int i;
  int ret = 0;

  if (!p_cdio) {
    printf("Can't open a cue sheet whose only track is 99\n");
    remove_bin_cue(NULL);
    return 1;
  }
  if (CDIO_TRACK_FLAG_ERROR == cdio_get_track_copy_permit(p_cdio, 99)
      || -1 == cdio_get_track_channels(p_cdio, 99)) {
    printf("Incorrect: track 99 is rejected.\n");
    ret = 1;
  }
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    char *isrc = cdio_get_track_isrc(p_cdio, bad[i]);

    if (isrc
        || -1 != cdio_get_track_channels(p_cdio, bad[i])
        || CDIO_TRACK_FLAG_ERROR != cdio_get_track_copy_permit(p_cdio, bad[i])
        || CDIO_TRACK_FLAG_ERROR != cdio_get_track_preemphasis(p_cdio, bad[i])
        || CDIO_INVALID_LBA != cdio_get_track_pregap_lba(p_cdio, bad[i])) {
      printf("Incorrect: track %u of a disc with only track 99 accepted.\n",
             (unsigned int) bad[i]);
      ret = 1;
    }
    free(isrc);
  }
  remove_bin_cue(p_cdio);
  return ret;
}

/* Track numbers must follow each other. A first track of 99 followed by
   2 and 3 used to give a disc whose last track is 101 */
static int
check_track_sequence(void)
{
  static const char *const bad[] = {
    "  TRACK 99 AUDIO\n    INDEX 01 00:00:00\n"
    "  TRACK 02 AUDIO\n    INDEX 01 00:00:01\n"
    "  TRACK 03 AUDIO\n    INDEX 01 00:00:02\n",
    "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
    "  TRACK 03 AUDIO\n    INDEX 01 00:00:01\n",
    "  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n"
    "  TRACK 01 AUDIO\n    INDEX 01 00:00:01\n",
  };
  unsigned int i;
  int ret = 0;
  CdIo_t *p_cdio = open_bin_cue("  TRACK 98 AUDIO\n    INDEX 01 00:00:00\n"
                                "  TRACK 99 AUDIO\n    INDEX 01 00:00:01\n");

  if (!p_cdio || 99 != cdio_get_last_track_num(p_cdio)) {
    printf("Incorrect: tracks 98 and 99 don't open.\n");
    ret = 1;
  }
  remove_bin_cue(p_cdio);
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    p_cdio = open_bin_cue(bad[i]);
    if (p_cdio) {
      printf("Incorrect: tracks out of sequence opened (case %u).\n", i);
      ret = 1;
    }
    remove_bin_cue(p_cdio);
  }
  return ret;
}

/* A keyword given twice replaces the first value. The first value
   used to be leaked, which only a memory checker sees */
static int
check_repeated_keywords(void)
{
  CdIo_t *p_cdio = open_bin_cue("CATALOG 0000000000001\n"
                                "CATALOG 0000000000002\n"
                                "FILE \"bincue-tracks.bin\" BINARY\n"
                                "  TRACK 01 AUDIO\n"
                                "    ISRC USAAA0000001\n"
                                "    ISRC USAAA0000002\n"
                                "    INDEX 01 00:00:00\n");
  char *psz;
  int ret = 0;

  if (!p_cdio) {
    printf("Incorrect: repeated CATALOG, FILE and ISRC don't open.\n");
    remove_bin_cue(NULL);
    return 1;
  }
  psz = cdio_get_track_isrc(p_cdio, 1);
  if (!psz || strcmp(psz, "USAAA0000002")) {
    printf("Incorrect: ISRC is %s, not the last one given.\n",
           psz ? psz : "(none)");
    ret = 1;
  }
  free(psz);
  psz = cdio_get_mcn(p_cdio);
  if (!psz || strcmp(psz, "0000000000002")) {
    printf("Incorrect: CATALOG is %s, not the last one given.\n",
           psz ? psz : "(none)");
    ret = 1;
  }
  free(psz);
  remove_bin_cue(p_cdio);
  return ret;
}

/* Several FILEs. Each sector of a test file holds its disc LSN in its
   first four bytes, little-endian, and in the rest the low byte of it,
   so a read shows which sector it got. */

enum file_kind { RAW_LE, RAW_BE, COOKED_2048, COOKED_2336 };

/* A WAVE header, with a chunk before "fmt ", as some writers put. */
static const unsigned char wave_head[] = {
  'R','I','F','F', 0,0,0,0, 'W','A','V','E',
  'L','I','S','T', 4,0,0,0, 'I','N','F','O',
  'f','m','t',' ', 16,0,0,0, 1,0, 2,0, 0x44,0xAC,0,0,
  0x10,0xB1,2,0, 4,0, 16,0,
  'd','a','t','a', 0,0,0,0 };

/* @count sectors from @lsn into @name, after @head_size bytes of
   @head: whole frames, their samples big-endian for RAW_BE, or the
   2048 or 2336 bytes of user data a cooked file holds. */
static int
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
static int
write_sectors(const char *name, lsn_t lsn, int count, enum file_kind kind,
              bool wave)
{
  return write_file(name, wave_head, wave ? sizeof(wave_head) : 0, lsn,
                    count, kind);
}

/* @buf's @size bytes are all @byte: user data past the start of a
   frame, where it holds its LSN. */
static int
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
static int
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

static CdIo_t *
open_cue(const char *psz_cue)
{
  FILE *f = fopen("bincue-files.cue", "w");
  if (!f) return NULL;
  fputs(psz_cue, f);
  fclose(f);
  return cdio_open_bincue("bincue-files.cue");
}

static void
remove_files(void)
{
  remove("bincue-files.cue");
  remove("bincue-1.bin");
  remove("bincue-2.bin");
  remove("bincue-3.wav");
  remove("bincue-4.bin");
}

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

/* @n sectors from @lsn read as zeros: silence no FILE holds. */
static int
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
  cdio_destroy(p_cdio);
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
    /* Track 3 before the start of track 2's sectors in the FILE. (Track
       2 before track 1 only draws a warning, as the FILE's first run
       of sectors starts at its start.) */
    { "an INDEX before the run of sectors before it in its FILE",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:02:00\n"
      "  TRACK 03 AUDIO\n"
      "    INDEX 01 00:01:00\n" },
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

/* WAVE headers: refused unless they hold 16-bit stereo PCM at 44.1 kHz,
   described before the samples; WAVE_FORMAT_EXTENSIBLE is read. Each
   is a RIFF header, a "fmt " chunk and a "data" chunk, changed. */
static int
check_wave_headers(void)
{
  enum { RIFF_ID = 0, FMT_ID = 12, FMT_SIZE = 16, CHANNELS = 22,
         DATA_ID = 36 };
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
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int i, ret = 0;

  for (i = 0; i < 5; i++) {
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

static int
check_mode2_seek(const char *cue_name, const char *mode)
{
  CdIo_t *p_cdio;
  char cue_path[500];
  int result = 1;

  snprintf(cue_path, sizeof(cue_path), "%s/%s", DATA_DIR, cue_name);
  p_cdio = cdio_open_bincue(cue_path);
  if (!p_cdio) {
    printf("Can't open %s track image\n", mode);
    return 1;
  }
  if (cdio_lseek(p_cdio, 0, SEEK_SET) < 0) {
    printf("Can't seek %s track image\n", mode);
  } else {
    result = 0;
  }
  cdio_destroy(p_cdio);
  return result;
}

int
main(int argc, const char *argv[])
{
  const char *cue_file[NUM_GOOD_CUES] = {
    "cdda.cue",
    "cdda2.cue",
    "isofs-m1.cue",
  };

  const char *badcue_file[NUM_BAD_CUES] = {
    "bad-cat1.cue",
    "bad-cat2.cue",
    "bad-cat3.cue",
    "bad-mode1.cue",
    "bad-msf-1.cue",
    "bad-msf-2.cue",
    "bad-msf-3.cue",
    "bad-tracknum-exceeded.cue",
  };
  int ret=0;
  unsigned int i;
  char psz_cuefile[500];
  unsigned int verbose = (argc > 1);

  psz_cuefile[sizeof(psz_cuefile)-1] = '\0';
  cdio_loglevel_default = (argc > 1) ? CDIO_LOG_DEBUG : CDIO_LOG_WARN;

  if (check_too_many_tracks())
    ret = 1;
  if (check_no_tracks())
    ret = 1;
  if (check_file_before_first_track())
    ret = 1;
  if (check_first_track_not_one())
    ret = 1;
  if (check_read_audio_sectors_sub())
    ret = 1;
  if (check_bad_msf("INDEX") || check_bad_msf("PREGAP"))
    ret = 1;
  if (check_read_past_end())
    ret = 1;
  if (check_track_range() || check_track_sequence()
      || check_repeated_keywords())
    ret = 1;
  if (check_mode2_seek("mode2-2048.cue", "MODE2/2048")
      || check_mode2_seek("mode2-2324.cue", "MODE2/2324"))
    ret = 1;
  if (check_files_gaps_appended() || check_files_gaps_prepended()
      || check_cooked_file() || check_many_files()
      || check_too_many_runs() || check_file_types())
    ret = 1;
  if (check_pregap_silence() || check_postgap_silence())
    ret = 1;
  if (check_mode2_files() || check_sequential_reads() || check_bad_files()
      || check_wave_headers() || check_truncated_file() || check_full_map()
      || check_no_file_line())
    ret = 1;

  for (i=0; i<NUM_GOOD_CUES; i++) {
    char *psz_binfile;
    snprintf(psz_cuefile, sizeof(psz_cuefile)-1,
             "%s/%s", DATA_DIR, cue_file[i]);
    psz_binfile = cdio_is_cuefile(psz_cuefile);
    if (!psz_binfile) {
      printf("Incorrect: %s doesn't parse as a CDRWin CUE file.\n",
             cue_file[i]);
      ret=i+1;
    } else {
        if (verbose)
            printf("Correct: %s parses as a CDRWin CUE file.\n",
                   cue_file[i]);
      free(psz_binfile);
    }
  }

  for (i=0; i<NUM_BAD_CUES; i++) {
    char *psz_binfile;
    snprintf(psz_cuefile, sizeof(psz_cuefile)-1,
             "%s/%s", DATA_DIR, badcue_file[i]);
    psz_binfile=cdio_is_cuefile(psz_cuefile);
    if (!psz_binfile) {
        if (verbose)
            printf("Correct: %s doesn't parse as a CDRWin CUE file.\n",
                   badcue_file[i]);
    } else {
      printf("Incorrect: %s parses as a CDRWin CUE file.\n",
             badcue_file[i]);
      free(psz_binfile);
      ret+=50*i+1;
      break;
    }
  }

  {
    CdIo_t *p_cdio;
    snprintf(psz_cuefile, sizeof(psz_cuefile)-1,
             "%s/%s", DATA_DIR, "cdda.cue");
    p_cdio  = cdio_open (psz_cuefile, DRIVER_UNKNOWN);
    if (!p_cdio) {
      printf("Can't open cdda.cue\n");
    } else {
      char *psz_device;

      /* Just test performing some operations. */
      cdio_set_blocksize(p_cdio, 2048);

#ifdef HAVE_CHDIR
      if (0 == chdir(DATA_DIR))
#endif
      {
          psz_device = cdio_get_default_device(p_cdio);

          check_mmc_supported(p_cdio, 1);
          check_access_mode(p_cdio, "image");
          // check_get_arg_source(p_cdio, psz_device);

          /* Could chdir to srcdir to hedge the bet? */
          if (psz_device)
              free(psz_device);
          else {
              /* Unless we do the chdir, will fail. So don't set as an
               * error. */
              printf("Can't get default device\n");
          }
          cdio_set_speed(p_cdio, 5);
      }

      cdio_destroy(p_cdio);

    }

  }

  return ret;
}
