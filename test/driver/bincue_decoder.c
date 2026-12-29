/* -*- C -*-
  Copyright (C) 2026 Rocky Bernstein <rocky@gnu.org>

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
   CUE sheets, and cdrdao TOC files, whose files a program's decoder
   reads, with a format made up for this test, so that it needs no codec:
   "TOY!", then the samples, big-endian. bincue_helper.h says what the
   files hold.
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

#include <cdio/audio_decoder.h>
#include <cdio/cdio.h>
#include <cdio/logging.h>

#include "bincue_helper.h"

static const unsigned char toy_head[] = { 'T', 'O', 'Y', '!' };

/* The decoder, and what this test keeps with it. */
typedef struct {
  cdio_audio_file_t file;        /* first: the functions are given this */
  FILE *f;
} toy_file_t;

typedef struct {
  cdio_audio_decoder_t decoder;  /* first: the functions are given this */
  cdio_audio_file_t info;        /* what open() says; frames 0: the file's */
  int  offered, open, seeks;     /* open() calls, files open, seek() calls */
  bool fail_open, fail_read, no_file;
} toy_t;

static cdio_audio_open_t
toy_open(const cdio_audio_decoder_t *p_self, const char *psz_path,
         cdio_audio_file_t **pp_file)
{
  toy_file_t *p;
  toy_t *p_toy = (toy_t *) p_self;
  unsigned char head[sizeof(toy_head)];
  FILE *f = fopen(psz_path, "rb");

  p_toy->offered++;
  if (!f) return CDIO_AUDIO_NOT_MINE;
  if (fread(head, 1, sizeof(head), f) != sizeof(head)
      || memcmp(head, toy_head, sizeof(head))) {
    fclose(f);
    return CDIO_AUDIO_NOT_MINE;
  }
  if (p_toy->fail_open) {
    fclose(f);
    *pp_file = &p_toy->info;  /* not to be closed */
    return CDIO_AUDIO_ERROR;
  }
  p = p_toy->no_file ? NULL : calloc(1, sizeof(*p));
  if (!p) {
    fclose(f);
    return CDIO_AUDIO_OPENED;  /* wrongly: there is no file */
  }
  p->file = p_toy->info;
  if (0 == p->file.frames) {
    fseek(f, 0, SEEK_END);
    p->file.frames = (uint64_t) (ftell(f) - (long) sizeof(head)) / 4;
    fseek(f, (long) sizeof(head), SEEK_SET);
  }
  p_toy->open++;
  p->f = f;
  *pp_file = &p->file;
  return CDIO_AUDIO_OPENED;
}

static size_t
toy_read(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
         int16_t *p_samples, size_t i_frames)
{
  FILE *f = ((toy_file_t *) p_file)->f;
  size_t i;
  if (((const toy_t *) p_self)->fail_read) {
    /* Where a decoder is after an error, nobody knows. */
    fseek(f, 0, SEEK_SET);
    return i_frames - 1;
  }
  for (i = 0; i < 2 * i_frames; i++) {
    unsigned char b[2];
    if (fread(b, 1, 2, f) != 2) return i / 2;
    p_samples[i] = (int16_t) (b[0] << 8 | b[1]);
  }
  return i_frames;
}

static bool
toy_seek(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
         uint64_t i_frame)
{
  ((toy_t *) p_self)->seeks++;
  return 0 == fseek(((toy_file_t *) p_file)->f,
                    (long) (sizeof(toy_head) + 4 * i_frame), SEEK_SET);
}

static void
toy_close(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file)
{
  ((toy_t *) p_self)->open--;
  fclose(((toy_file_t *) p_file)->f);
  free(p_file);
}

/* The decoder, registered once; toy_init() sets how it is to behave. */
static toy_t toy;

static void
toy_init(toy_t *p_toy)
{
  memset(p_toy, 0, sizeof(*p_toy));
  p_toy->decoder.name  = "toy";
  p_toy->decoder.open  = toy_open;
  p_toy->decoder.read  = toy_read;
  p_toy->decoder.seek  = toy_seek;
  p_toy->decoder.close = toy_close;
  p_toy->info.sample_rate = 44100;
  p_toy->info.channels    = 2;
  p_toy->info.bits        = 16;
}

/* A decoder that takes nothing, and is asked for nothing more. */
static cdio_audio_open_t
none_open(const cdio_audio_decoder_t *p_self, const char *psz_path,
          cdio_audio_file_t **pp_file)
{
  (void) p_self; (void) psz_path; (void) pp_file;
  return CDIO_AUDIO_NOT_MINE;
}

static const cdio_audio_decoder_t none = {
  "none", none_open, toy_read, toy_seek, toy_close };

/* Write @psz_cue and open it as programs do, with cdio_open(). */
static CdIo_t *
open_any(const char *psz_cue)
{
  FILE *f = fopen("bincue-files.cue", "w");

  if (!f) return NULL;
  fputs(psz_cue, f);
  fclose(f);
  return cdio_open("bincue-files.cue", DRIVER_UNKNOWN);
}

/* "none", then the toy, which is there once, though added twice. */
static int
add_decoders(void)
{
  cdio_audio_decoder_t lacks = none;

  toy_init(&toy);
  lacks.seek = NULL;
  if (cdio_register_audio_decoder(NULL)
      || cdio_register_audio_decoder(&lacks)) {
    printf("Incorrect: no decoder, or part of one, is added.\n");
    return 1;
  }
  if (!cdio_register_audio_decoder(&none)
      || !cdio_register_audio_decoder(&toy.decoder)
      || !cdio_register_audio_decoder(&toy.decoder)) {
    printf("Incorrect: a decoder isn't added.\n");
    return 1;
  }
  return 0;
}

/* More decoders than there is room for: refused, and those there stay. */
static int
check_full(void)
{
  static cdio_audio_decoder_t more[100];
  int i;

  for (i = 0; i < 100; i++) {
    more[i] = none;
    if (!cdio_register_audio_decoder(&more[i])) break;
  }
  if (100 == i || !cdio_register_audio_decoder(&toy.decoder)) {
    printf("Incorrect: %d decoders more are added.\n", i);
    return 1;
  }
  return 0;
}

static int
reads(CdIo_t *p_cdio, lsn_t lsn, int n)
{
  static unsigned char buf[10 * CDIO_CD_FRAMESIZE_RAW];
  int i;

  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, lsn, n)) {
    printf("Incorrect: sector %ld doesn't read.\n", (long) lsn);
    return 1;
  }
  for (i = 0; i < n; i++)
    if (holds_sector(buf + i * CDIO_CD_FRAMESIZE_RAW, CDIO_CD_FRAMESIZE_RAW,
                     lsn + i, "decoded"))
      return 1;
  return 0;
}

/* Two files for the decoder, one of a type libcdio doesn't know, and a
   WAVE file, which libcdio reads itself. */
static int
check_reads(void)
{
  static const char cue[] =
    "FILE \"bincue-1.bin\" WAVE\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "  TRACK 02 AUDIO\n"
    "    INDEX 00 00:01:00\n"
    "    INDEX 01 00:01:25\n"
    "FILE \"bincue-3.wav\" WAVE\n"
    "  TRACK 03 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "FILE \"bincue-2.bin\" TOY\n"
    "  TRACK 04 AUDIO\n"
    "    INDEX 01 00:00:00\n";
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int ret = 0, seeks;

  if (write_file("bincue-1.bin", toy_head, sizeof(toy_head), 0, 200, RAW_BE)
      || write_sectors("bincue-3.wav", 200, 100, RAW_LE, true)
      || write_file("bincue-2.bin", toy_head, sizeof(toy_head), 300, 50,
                    RAW_BE))
    return 1;

  /* Without a decoder it is refused, as ever. */
  p_cdio = open_any(cue);
  if (p_cdio) {
    printf("Incorrect: a file that isn't WAVE opens without a decoder.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }

  if (add_decoders()) return 1;
  p_cdio = open_any(cue);
  if (!p_cdio) {
    printf("Incorrect: the sheet doesn't open with a decoder.\n");
    return 1;
  }
  if (2 != toy.offered || 2 != toy.open) {
    printf("Incorrect: %d files offered and %d open, not 2 and 2.\n",
           toy.offered, toy.open);
    ret = 1;
  }
  if (cdio_get_track_lsn(p_cdio, 2) != 100
      || cdio_get_track_lsn(p_cdio, 3) != 200
      || cdio_get_track_lsn(p_cdio, 4) != 300
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 350) {
    printf("Incorrect: tracks 2, 3, 4 and the lead-out at %ld, %ld, %ld and "
           "%ld; not 100, 200, 300 and 350.\n",
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_lsn(p_cdio, 3),
           (long) cdio_get_track_lsn(p_cdio, 4),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }

  /* On, back, across the three files, and to the disc's end. */
  ret |= reads(p_cdio, 0, 10);
  ret |= reads(p_cdio, 150, 1);
  ret |= reads(p_cdio, 3, 2);
  ret |= reads(p_cdio, 195, 10);
  ret |= reads(p_cdio, 295, 10);
  ret |= reads(p_cdio, 340, 10);

  /* One read after another needs no seek, which can be slow. */
  ret |= reads(p_cdio, 20, 5);
  seeks = toy.seeks;
  ret |= reads(p_cdio, 25, 5);
  ret |= reads(p_cdio, 30, 5);
  if (toy.seeks != seeks) {
    printf("Incorrect: a seek between reads that follow each other.\n");
    ret = 1;
  }

  /* A short read is an error, and the next read recovers. */
  toy.fail_read = true;
  if (DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 35, 1)) {
    printf("Incorrect: a read the decoder cut short works.\n");
    ret = 1;
  }
  toy.fail_read = false;
  ret |= reads(p_cdio, 35, 1);

  cdio_destroy(p_cdio);
  if (0 != toy.open) {
    printf("Incorrect: %d files left open.\n", toy.open);
    ret = 1;
  }
  return ret;
}

/* Files that a decoder takes, but that can't be used. */
static int
check_refused(void)
{
  static const char cue[] =
    "FILE \"bincue-1.bin\" WAVE\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "FILE \"bincue-2.bin\" WAVE\n"
    "  TRACK 02 AUDIO\n"
    "    INDEX 01 00:00:00\n";
  static const char *const what[] = {
    "48 kHz", "one channel", "24 bits", "longer than any WAVE file",
    "a decoder's error", "opened, but no file", "a file no decoder takes" };
  int i, ret = 0;

  for (i = 0; i < 7; i++) {
    CdIo_t *p_cdio;

    toy_init(&toy);
    switch (i) {
    case 0: toy.info.sample_rate = 48000; break;
    case 1: toy.info.channels = 1; break;
    case 2: toy.info.bits = 24; break;
    case 3: toy.info.frames = 0x40000000; break;
    case 4: toy.fail_open = true; break;
    case 5: toy.no_file = true; break;
    default:
      if (write_sectors("bincue-2.bin", 300, 50, RAW_LE, false)) return 1;
    }
    p_cdio = open_any(cue);
    if (p_cdio) {
      printf("Incorrect: %s: the sheet opens.\n", what[i]);
      cdio_destroy(p_cdio);
      ret = 1;
    }
    if (0 != toy.open) {
      printf("Incorrect: %s: %d files left open.\n", what[i], toy.open);
      ret = 1;
    }
  }
  return ret;
}

/* Open @psz_toc, a cdrdao TOC file. */
static CdIo_t *
open_toc(const char *psz_toc)
{
  FILE *f = fopen("bincue-files.toc", "w");
  CdIo_t *p_cdio;

  if (!f) return NULL;
  fputs(psz_toc, f);
  fclose(f);
  p_cdio = cdio_open("bincue-files.toc", DRIVER_UNKNOWN);
  remove("bincue-files.toc");
  return p_cdio;
}

/* A TOC file of the decoder's files, a WAVE file and raw samples, one a
   track. */
static int
check_toc(void)
{
  static unsigned char mp3[2 * 626 + 4], mp3_two[2 * 626 + 4];
  static unsigned char quiet[CDIO_CD_FRAMESIZE_RAW];
  static const struct {
    const char *psz_what;
    const void *p_head;
    size_t i_size;
    bool b_raw;
  } others[] = {
    { "a FLAC file", "fLaC", 4, false },
    { "an Ogg file", "OggS", 4, false },
    { "an AVI file", "RIFF\0\0\0\0AVI ", 12, false },
    { "a WAVE file without samples", "RIFF\0\0\0\0WAVE", 12, false },
    { "an M4A file", "\0\0\0\x20" "ftypM4A ", 12, false },
    { "an MP3 file with tags", "ID3", 3, false },
    { "an MP3 file without tags", mp3, sizeof(mp3), false },
    { "what has two MP3 frames only", mp3_two, sizeof(mp3_two), true },
    { "quiet audio", quiet, sizeof(quiet), true },
    { "silence", "\0\0\0\0", 4, true } };
  static const char toc[] =
    "CD_DA\n"
    "TRACK AUDIO\nFILE \"bincue-1.bin\" 0\n"
    "TRACK AUDIO\nFILE \"bincue-3.wav\" 0 00:01:00\n"
    "TRACK AUDIO\nFILE \"bincue-3.wav\" 00:01:00\n"
    "TRACK AUDIO\nFILE \"bincue-4.bin\" 0\n"
    "TRACK AUDIO\nFILE \"bincue-2.bin\" 0\n";
  static const lsn_t start[] = { 0, 200, 275, 300, 320, 370 };
  unsigned char buf[2 * CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int i, k, ret = 0;

  toy_init(&toy);
  if (write_file("bincue-1.bin", toy_head, sizeof(toy_head), 0, 200, RAW_BE)
      || write_sectors("bincue-3.wav", 200, 100, RAW_LE, true)
      || write_sectors("bincue-4.bin", 300, 20, RAW_BE, false)
      || write_file("bincue-2.bin", toy_head, sizeof(toy_head), 320, 50,
                    RAW_BE))
    return 1;
  p_cdio = open_toc(toc);
  if (!p_cdio) {
    printf("Incorrect: a TOC file doesn't open with a decoder.\n");
    return 1;
  }
  for (i = 0; i < 6; i++) {
    const lsn_t lsn = cdio_get_track_lsn(p_cdio, i < 5 ? i + 1
                                         : CDIO_CDROM_LEADOUT_TRACK);
    if (start[i] != lsn) {
      printf("Incorrect: TOC file: track %d at %ld, not %ld.\n", i + 1,
             (long) lsn, (long) start[i]);
      ret = 1;
    }
  }
  ret |= reads(p_cdio, 0, 3);
  ret |= reads(p_cdio, 195, 10);
  ret |= reads(p_cdio, 270, 10);
  ret |= reads(p_cdio, 295, 10);
  ret |= reads(p_cdio, 315, 10);
  ret |= reads(p_cdio, 360, 10);

  /* Any bytes of a sector, not whole samples only: from the second one of
     sector 322's LSN, 0x142, on. */
  for (i = 1; i < 4; i++) {
    const int n = 2000 + i;
    if (0 > cdio_lseek(p_cdio, 322 * CDIO_CD_FRAMESIZE_RAW + i, SEEK_SET)
        || n > CDIO_CD_FRAMESIZE_RAW || n != cdio_read(p_cdio, buf + i, n)) {
      printf("Incorrect: TOC file: no read from byte %d.\n", i);
      ret = 1;
      continue;
    }
    for (k = i; k < i + n; k++)
      if (buf[k] != (k < 4 ? (322 >> (8 * k)) & 0xFF : 322 & 0xFF)) {
        printf("Incorrect: TOC file: from byte %d, byte %d is %d.\n", i, k,
               buf[k]);
        ret = 1;
        break;
      }
  }
  cdio_destroy(p_cdio);
  if (0 != toy.open) {
    printf("Incorrect: TOC file: %d files left open.\n", toy.open);
    ret = 1;
  }

  /* Audio, but no decoder takes it: not raw samples. The last three are. */
  for (k = 0; k < 3; k++) memcpy(mp3 + k * 626, "\xFF\xFB\xB0\x44", 4);
  memcpy(mp3_two, mp3, 626 + 4);
  for (k = 0; k < (int) sizeof(quiet); k += 2) {
    quiet[k]   = 0xFF;              /* -5 and -6, big-endian */
    quiet[k+1] = k % 4 ? 0xFA : 0xFB;
  }
  for (i = 0; i < (int) (sizeof(others) / sizeof(others[0])); i++) {
    if (write_file("bincue-4.bin", others[i].p_head, others[i].i_size,
                   300, 20, RAW_LE))
      return 1;
    p_cdio = open_toc(toc);
    if ((NULL != p_cdio) != others[i].b_raw) {
      printf("Incorrect: TOC file: %s is %s.\n", others[i].psz_what,
             p_cdio ? "read as raw" : "refused");
      ret = 1;
    }
    if (p_cdio) cdio_destroy(p_cdio);
  }
  return ret;
}

int
main(int argc, const char *argv[])
{
  int ret;

  (void) argc; (void) argv;
  cdio_loglevel_default = CDIO_LOG_ERROR;
  if (enter_test_dir("bincue_decoder.d")) return 1;
  ret = check_reads();
  ret |= check_refused();
  ret |= check_toc();
  ret |= check_full();
  remove_files();
  return ret;
}
