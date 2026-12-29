/*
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
   A program to show how to give libcdio a decoder, here libFLAC, for the
   audio files a CUE sheet or a cdrdao TOC file names. It lists the tracks
   of the image, and writes one of them to a WAVE file.

   All that is about FLAC comes before main(), which reads the image
   as it would any disc.
*/
#ifdef HAVE_CONFIG_H
#include "config.h"
#define __CDIO_CONFIG_H__ 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <FLAC/stream_decoder.h>

#include <cdio/cdio.h>
#include <cdio/audio_decoder.h>

#ifndef TEST_DATA_DIR
#define TEST_DATA_DIR "../test/data"
#endif
#define DEFAULT_IMAGE TEST_DATA_DIR "/flac.cue"

/**** The decoder ****/

/* An open FLAC file. libcdio knows only of the first member. */
typedef struct {
  cdio_audio_file_t    file;
  FLAC__StreamDecoder *p_flac;
  /* libFLAC decodes a block at a time, of a length it chooses: this is
     the last one, of which libcdio has had the first i_used frames. */
  int16_t             *p_block;
  size_t               i_block_max;   /* frames there is room for */
  size_t               i_block;       /* frames in it */
  size_t               i_used;
  bool                 b_failed;      /* the file is damaged here */
} flac_file_t;

/* libFLAC calls these three. */

static void
on_metadata(const FLAC__StreamDecoder *p_flac,
            const FLAC__StreamMetadata *p_metadata, void *p_user_data)
{
  cdio_audio_file_t *p_file = &((flac_file_t *) p_user_data)->file;

  (void) p_flac;
  if (FLAC__METADATA_TYPE_STREAMINFO == p_metadata->type) {
    const FLAC__StreamMetadata_StreamInfo *p_info =
      &p_metadata->data.stream_info;

    /* libcdio refuses the file if this isn't CD audio, or if the length
       isn't known, which FLAC too has as 0. */
    p_file->sample_rate = p_info->sample_rate;
    p_file->channels    = p_info->channels;
    p_file->bits        = p_info->bits_per_sample;
    p_file->frames      = p_info->total_samples;
  }
}

static FLAC__StreamDecoderWriteStatus
on_block(const FLAC__StreamDecoder *p_flac, const FLAC__Frame *p_frame,
         const FLAC__int32 *const channels[], void *p_user_data)
{
  flac_file_t *p = p_user_data;
  const size_t i_frames = p_frame->header.blocksize;
  size_t i;

  (void) p_flac;
  if (2 != p_frame->header.channels || 16 != p_frame->header.bits_per_sample)
    return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
  if (i_frames > p->i_block_max) {
    int16_t *p_new = realloc(p->p_block, i_frames * 2 * sizeof(int16_t));
    if (NULL == p_new) return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    p->p_block     = p_new;
    p->i_block_max = i_frames;
  }
  for (i = 0; i < i_frames; i++) {
    p->p_block[2*i]   = (int16_t) channels[0][i];
    p->p_block[2*i+1] = (int16_t) channels[1][i];
  }
  p->i_block = i_frames;
  p->i_used  = 0;
  return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

/* libFLAC would go on after the damage, but with samples missing. */
static void
on_error(const FLAC__StreamDecoder *p_flac,
         FLAC__StreamDecoderErrorStatus status, void *p_user_data)
{
  (void) p_flac;
  (void) status;
  ((flac_file_t *) p_user_data)->b_failed = true;
}

/* libcdio calls these four. */

static void
flac_close(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file)
{
  flac_file_t *p = (flac_file_t *) p_file;

  (void) p_self;
  if (p->p_flac) FLAC__stream_decoder_delete(p->p_flac);
  free(p->p_block);
  free(p);
}

static cdio_audio_open_t
flac_open(const cdio_audio_decoder_t *p_self, const char *psz_path,
          cdio_audio_file_t **pp_file)
{
  char magic[4];
  bool b_flac;
  flac_file_t *p;
  /* On Windows psz_path is UTF-8, and fopen() and libFLAC take it for the
     system's code page: a program for more than ASCII names would use
     _wfopen() and FLAC__stream_decoder_init_stream(). */
  FILE *p_fd = fopen(psz_path, "rb");

  if (NULL == p_fd) return CDIO_AUDIO_ERROR;
  b_flac = 1 == fread(magic, sizeof(magic), 1, p_fd)
    && 0 == memcmp(magic, "fLaC", sizeof(magic));
  fclose(p_fd);
  if (!b_flac) return CDIO_AUDIO_NOT_MINE;

  p = calloc(1, sizeof(*p));
  if (NULL == p) return CDIO_AUDIO_ERROR;
  p->p_flac = FLAC__stream_decoder_new();
  if (NULL == p->p_flac
      || FLAC__STREAM_DECODER_INIT_STATUS_OK !=
         FLAC__stream_decoder_init_file(p->p_flac, psz_path, on_block,
                                        on_metadata, on_error, p)
      || !FLAC__stream_decoder_process_until_end_of_metadata(p->p_flac)
      || p->b_failed) {
    flac_close(p_self, &p->file);
    return CDIO_AUDIO_ERROR;
  }
  *pp_file = &p->file;
  return CDIO_AUDIO_OPENED;
}

static size_t
flac_read(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
          int16_t *p_samples, size_t i_frames)
{
  flac_file_t *p = (flac_file_t *) p_file;
  size_t i_done = 0;

  (void) p_self;
  while (i_done < i_frames) {
    size_t i_copy = p->i_block - p->i_used;

    if (p->b_failed) break;
    if (0 == i_copy) {
      /* on_block() gets the next one */
      if (!FLAC__stream_decoder_process_single(p->p_flac)
          || FLAC__STREAM_DECODER_END_OF_STREAM ==
             FLAC__stream_decoder_get_state(p->p_flac))
        break;
      continue;
    }
    if (i_copy > i_frames - i_done) i_copy = i_frames - i_done;
    memcpy(p_samples + 2 * i_done, p->p_block + 2 * p->i_used,
           i_copy * 2 * sizeof(int16_t));
    p->i_used += i_copy;
    i_done    += i_copy;
  }
  return i_done;
}

static bool
flac_seek(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
          uint64_t i_frame)
{
  flac_file_t *p = (flac_file_t *) p_file;

  (void) p_self;
  p->i_block = p->i_used = 0;
  p->b_failed = false;
  /* This calls on_block() with what there is from i_frame on. */
  if (FLAC__stream_decoder_seek_absolute(p->p_flac, i_frame)) return true;
  /* libFLAC needs this before it can be used again. */
  FLAC__stream_decoder_flush(p->p_flac);
  return false;
}

/* libcdio keeps a pointer to it, so it has to last. */
static const cdio_audio_decoder_t flac_decoder = {
  "FLAC", flac_open, flac_read, flac_seek, flac_close
};

/**** The program ****/

static void
put_le(unsigned char *p, uint32_t i, int i_bytes)
{
  while (i_bytes-- > 0) {
    *p++ = (unsigned char) (i & 0xFF);
    i >>= 8;
  }
}

static bool
write_wave_header(FILE *p_fd, uint32_t i_size)
{
  unsigned char header[44] = "RIFF....WAVEfmt ";

  put_le(header +  4, 36 + i_size, 4);
  put_le(header + 16, 16, 4);           /* size of what describes it: */
  put_le(header + 20, 1, 2);            /* PCM */
  put_le(header + 22, 2, 2);            /* channels */
  put_le(header + 24, 44100, 4);        /* frames a second */
  put_le(header + 28, 44100 * 4, 4);    /* bytes a second */
  put_le(header + 32, 4, 2);            /* bytes a frame */
  put_le(header + 34, 16, 2);           /* bits a sample */
  memcpy(header + 36, "data", 4);
  put_le(header + 40, i_size, 4);
  return 1 == fwrite(header, sizeof(header), 1, p_fd);
}

/* Write the audio of a track to a WAVE file. */
static bool
write_track(const CdIo_t *p_cdio, track_t i_track, const char *psz_wave)
{
  const lsn_t i_first = cdio_get_track_lsn(p_cdio, i_track);
  const lsn_t i_last  = cdio_get_track_last_lsn(p_cdio, i_track);
  FILE *p_fd = fopen(psz_wave, "wb");
  bool b_ok;
  lsn_t i;

  if (NULL == p_fd) {
    perror(psz_wave);
    return false;
  }
  b_ok = write_wave_header(p_fd, (uint32_t) (i_last - i_first + 1)
                           * CDIO_CD_FRAMESIZE_RAW);
  for (i = i_first; b_ok && i <= i_last; i++) {
    /* The bytes of a CD's sector are in the order a WAVE file has them. */
    unsigned char sector[CDIO_CD_FRAMESIZE_RAW];

    if (DRIVER_OP_SUCCESS != cdio_read_audio_sector(p_cdio, sector, i)) {
      fprintf(stderr, "Can't read the audio at LSN %ld\n", (long) i);
      fclose(p_fd);
      return false;
    }
    b_ok = 1 == fwrite(sector, sizeof(sector), 1, p_fd);
  }
  if (0 != fclose(p_fd)) b_ok = false;
  if (!b_ok) fprintf(stderr, "Can't write %s\n", psz_wave);
  return b_ok;
}

int
main(int argc, const char *argv[])
{
  const char *psz_image = argc > 1 ? argv[1] : DEFAULT_IMAGE;
  const int i_wanted = argc > 2 ? atoi(argv[2]) : 1;
  char sz_wave[] = "track-NN.wav";
  const char *psz_wave = argc > 3 ? argv[3] : sz_wave;
  track_t i_first, i_last, i;
  CdIo_t *p_cdio;
  bool b_ok;

  if (argc > 4 || (argc > 1 && '-' == argv[1][0])) {
    printf("usage: %s [image [track [WAVE-file]]]\n", argv[0]);
    printf("Lists the tracks of a CUE sheet or cdrdao TOC file, whose files may "
           "be FLAC,\nand writes one (track 1) to a WAVE file "
           "(track-01.wav).\n");
    return 1;
  }

  /* All it takes; cdio_open() is as ever. */
  if (!cdio_register_audio_decoder(&flac_decoder)) {
    fprintf(stderr, "Can't add the FLAC decoder\n");
    return 1;
  }

  p_cdio = cdio_open(psz_image, DRIVER_UNKNOWN);
  if (NULL == p_cdio) {
    fprintf(stderr, "Can't open %s\n", psz_image);
    return 1;
  }

  i_first = cdio_get_first_track_num(p_cdio);
  i_last  = cdio_get_last_track_num(p_cdio);
  printf("Track    LSN  Sectors\n");
  for (i = i_first; i <= i_last; i++)
    printf("%5d %6ld %8u%s\n", i, (long) cdio_get_track_lsn(p_cdio, i),
           cdio_get_track_sec_count(p_cdio, i),
           TRACK_FORMAT_AUDIO == cdio_get_track_format(p_cdio, i)
           ? "" : "  (data)");

  if (i_wanted < i_first || i_wanted > i_last
      || TRACK_FORMAT_AUDIO !=
         cdio_get_track_format(p_cdio, (track_t) i_wanted)) {
    fprintf(stderr, "There is no audio track %d\n", i_wanted);
    cdio_destroy(p_cdio);
    return 1;
  }

  sz_wave[6] = (char) ('0' + i_wanted / 10);
  sz_wave[7] = (char) ('0' + i_wanted % 10);
  b_ok = write_track(p_cdio, (track_t) i_wanted, psz_wave);
  if (b_ok) printf("Track %d is in %s\n", i_wanted, psz_wave);
  cdio_destroy(p_cdio);
  return b_ok ? 0 : 1;
}
