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
   The audio files that disc images name: read through decoders
   (cdio/audio_decoder.h), libcdio's own one for WAVE files and then
   those the program has registered, as data sources of the bytes a CD
   has.
*/

#ifdef HAVE_CONFIG_H
# include "config.h"
# define __CDIO_CONFIG_H__ 1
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
#include <cdio/logging.h>
#include <cdio/util.h>

#include "cdio_private.h"
#include "_cdio_stdio.h"
#include "audio_file.h"

/* A sample for each of CD audio's two channels. */
#define CDDA_FRAME_BYTES 4

/* The most a WAVE file can hold, 4 GB, or what an off_t can count: over
   three hours, so more than a disc, but a sheet may use the start of a
   longer recording. */
#define MAX_FRAMES (sizeof(off_t) > 4 ? 0x3FFFFFFF : 0x1FFFFFFF)

/* Samples are kept as a CD and a WAVE file have them, little-endian;
   decoders deal in the host's. Swap them if those differ. */
static void
host_samples(int16_t *p_samples, size_t i_frames)
{
  const uint16_t one = 1;
  size_t i;

  if (*(const uint8_t *) &one) return;
  for (i = 0; i < 2 * i_frames; i++) {
    const uint16_t s = (uint16_t) p_samples[i];
    p_samples[i] = (int16_t) (uint16_t) (s << 8 | s >> 8);
  }
}

/**** WAVE files ****/

typedef struct {
  cdio_audio_file_t file;       /* first: the functions are given this */
  CdioDataSource_t *p_source;
  off_t             i_data;     /* where the samples begin */
  off_t             i_size;     /* bytes of them */
} wave_t;

static uint32_t
le32(const unsigned char *p)
{
  return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16
    | (uint32_t) p[3] << 24;
}

static bool
read_at(CdioDataSource_t *p_source, off_t i_offset, void *p_buf, size_t size)
{
  return 0 == cdio_stream_seek(p_source, i_offset, SEEK_SET)
    && cdio_stream_read(p_source, p_buf, size, 1) == (ssize_t) size;
}

/* Find p->p_source's samples: its "data" chunk, or to the end of the
   file where that is sooner, or where the chunk's size is 0 or
   0xFFFFFFFF: a writer could not go back to fill it in. What comes after
   them (a "LIST" or "id3 " chunk of tags) is not samples. They must be CD
   audio: 16-bit stereo PCM at 44.1 kHz. NULL, or what is wrong. */
static const char *
find_samples(wave_t *p)
{
  /* WAVE_FORMAT_EXTENSIBLE's SubFormat, a GUID, for PCM. */
  static const unsigned char pcm[16] = {
    1,0,0,0, 0,0, 0x10,0, 0x80,0, 0,0xAA,0,0x38,0x9B,0x71 };
  const off_t i_file = cdio_stream_stat(p->p_source);
  unsigned char head[12], fmt[40];
  bool format = false;
  off_t at = 12;

  if (!read_at(p->p_source, 0, head, 12) || memcmp(head, "RIFF", 4)
      || memcmp(head + 8, "WAVE", 4))
    return "not a WAVE file";
  /* Chunks: an id, a size, then that many bytes and one to pad it to
     an even size. */
  while (at < i_file && read_at(p->p_source, at, head, 8)) {
    const uint32_t size = le32(head + 4);

    at += 8;
    if (0 == memcmp(head, "fmt ", 4)) {
      /* PCM, or WAVE_FORMAT_EXTENSIBLE, which says what it is 8 bytes
         further on; 2 channels, 44100 Hz, 4 bytes for each pair of
         samples, 16 bits. The bytes a second and the extensible format's
         valid bits don't change how the samples are read. */
      if (size < 16 || !read_at(p->p_source, at, fmt, 16)) break;
      if (fmt[0] == 0xFE && fmt[1] == 0xFF && size >= sizeof(fmt)) {
        if (!read_at(p->p_source, at, fmt, sizeof(fmt))) break;
        format = 0 == memcmp(fmt + 24, pcm, sizeof(pcm));
      } else
        format = fmt[0] == 1 && fmt[1] == 0;
      format = format && fmt[2] == 2 && fmt[3] == 0
        && le32(fmt + 4) == 44100 && fmt[12] == 4 && fmt[13] == 0
        && fmt[14] == 16 && fmt[15] == 0;
      if (!format) return "not CD audio (16-bit stereo PCM at 44.1 kHz)";
    } else if (0 == memcmp(head, "data", 4)) {
      if (!format) return "no format before the samples";
      p->i_data = at;
      p->i_size = i_file - at;
      if (0 != size && 0xFFFFFFFF != size && (off_t) size > 0
          && (off_t) size < p->i_size)
        p->i_size = (off_t) size;
      return NULL;
    }
    /* More than a 32-bit off_t has would go back, to read the same
       chunk again and again. */
    if (size >= 0x7FFFFFFF
        || (sizeof(off_t) <= 4 && size > (uint32_t) (0x7FFFFFF0 - at)))
      break;
    at += (off_t) size + (off_t) (size & 1);
  }
  return "no samples (no \"data\" chunk)";
}

static void
wave_close(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file)
{
  wave_t *p = (wave_t *) p_file;

  (void) p_self;
  cdio_stdio_destroy(p->p_source);
  free(p);
}

static cdio_audio_open_t
wave_open(const cdio_audio_decoder_t *p_self, const char *psz_path,
          cdio_audio_file_t **pp_file)
{
  wave_t *p = calloc(1, sizeof(*p));

  if (NULL == p) return CDIO_AUDIO_ERROR;
  if (NULL == (p->p_source = cdio_stdio_new(psz_path))) {
    free(p);
    return CDIO_AUDIO_ERROR;
  }
  if (find_samples(p)) {
    wave_close(p_self, &p->file);
    return CDIO_AUDIO_NOT_MINE;
  }
  p->file.sample_rate = 44100;
  p->file.channels    = 2;
  p->file.bits        = 16;
  p->file.frames      = (uint64_t) p->i_size / CDDA_FRAME_BYTES;
  *pp_file = &p->file;
  return CDIO_AUDIO_OPENED;
}

static size_t
wave_read(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
          int16_t *p_samples, size_t i_frames)
{
  const ssize_t got = cdio_stream_read(((wave_t *) p_file)->p_source,
                                       p_samples, CDDA_FRAME_BYTES, i_frames);

  (void) p_self;
  if (got <= 0) return 0;
  host_samples(p_samples, (size_t) got / CDDA_FRAME_BYTES);
  return (size_t) got / CDDA_FRAME_BYTES;
}

static bool
wave_seek(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
          uint64_t i_frame)
{
  const wave_t *p = (const wave_t *) p_file;

  (void) p_self;
  return 0 == cdio_stream_seek(p->p_source,
                               p->i_data + (off_t) i_frame * CDDA_FRAME_BYTES,
                               SEEK_SET);
}

static const cdio_audio_decoder_t wave = {
  "WAVE", wave_open, wave_read, wave_seek, wave_close };

const char *
cdio_why_not_wave(const char *psz_file)
{
  wave_t file;
  const char *psz_why;

  memset(&file, 0, sizeof(file));
  if (NULL == (file.p_source = cdio_stdio_new(psz_file)))
    return "cannot open it";
  psz_why = find_samples(&file);
  cdio_stdio_destroy(file.p_source);
  return psz_why ? psz_why : "it can't be read";
}

/* The length of the MPEG-1 Layer III frame that begins with the four bytes
   of @p, or 0 if none does. */
static unsigned int
mp3_frame_size(const unsigned char *p)
{
  static const unsigned int kbits[] = {
    0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
  static const unsigned int rates[] = { 44100, 48000, 32000, 0 };
  const unsigned int i_kbits = kbits[p[2] >> 4];
  const unsigned int i_rate  = rates[p[2] >> 2 & 3];

  if (0xFF != p[0] || 0xFA != (p[1] & 0xFE) || 0 == i_kbits || 0 == i_rate)
    return 0;
  return 144 * 1000 * i_kbits / i_rate + (p[2] >> 1 & 1);
}

/* An MP3 file without tags begins with a frame, which has no magic number
   but its first bits, and quiet raw samples have those too. So there must
   be three frames, each where the one before it ends. */
static bool
is_mp3(CdioDataSource_t *p_source)
{
  unsigned char header[4];
  off_t at = 0;
  int i;

  for (i = 0; i < 3; i++) {
    const unsigned int i_size = read_at(p_source, at, header, sizeof(header))
      ? mp3_frame_size(header) : 0;
    if (0 == i_size) return false;
    at += (off_t) i_size;
  }
  return true;
}

const char *
cdio_audio_file_format(const char *psz_file)
{
  static const struct {
    size_t i_offset;
    const char *psz_magic, *psz_name;
  } formats[] = {
    { 8, "WAVE", "WAVE" },      /* after "RIFF" or "RF64", and a size */
    { 0, "RIFF", "RIFF" },      /* AVI, for one */
    { 0, "fLaC", "FLAC" },
    { 0, "OggS", "Ogg" },
    { 0, "wvpk", "WavPack" },
    { 0, "MAC ", "Monkey's Audio" },
    { 0, "FORM", "AIFF" },
    { 0, "ID3",  "MP3" },
    { 4, "ftyp", "M4A" } };
  CdioDataSource_t *p_source = cdio_stdio_new(psz_file);
  const char *psz_name = NULL;
  char head[12];
  size_t i;

  if (NULL == p_source) return NULL;
  if (read_at(p_source, 0, head, sizeof(head))) {
    for (i = 0; !psz_name && i < sizeof(formats) / sizeof(formats[0]); i++)
      if (0 == memcmp(head + formats[i].i_offset, formats[i].psz_magic,
                      strlen(formats[i].psz_magic)))
        psz_name = formats[i].psz_name;
    if (!psz_name && is_mp3(p_source)) psz_name = "MP3";
  }
  cdio_stdio_destroy(p_source);
  return psz_name;
}

/**** What a decoder reads, as a data source ****/

typedef struct {
  const cdio_audio_decoder_t *p_decoder;
  cdio_audio_file_t *p_file;
  off_t    size;     /* in bytes, as are the two below */
  off_t    want;     /* where the next read is to be */
  off_t    at;       /* where the decoder is, or -1 if it isn't known */
} decoded_file_t;

static int
decoded_open(void *p_user_data)
{
  (void) p_user_data;  /* cdio_open_audio_file() has */
  return 0;
}

static int
decoded_close(void *p_user_data)
{
  (void) p_user_data;  /* decoded_free() does */
  return 0;
}

static void
decoded_free(void *p_user_data)
{
  decoded_file_t *p = p_user_data;
  p->p_decoder->close(p->p_decoder, p->p_file);
  free(p);
}

static off_t
decoded_stat(void *p_user_data)
{
  return ((const decoded_file_t *) p_user_data)->size;
}

/* Only noted: the read goes there, if the decoder isn't there already. */
static int
decoded_seek(void *p_user_data, off_t offset, int whence)
{
  if (SEEK_SET != whence) return DRIVER_OP_ERROR;
  ((decoded_file_t *) p_user_data)->want = offset;
  return 0;
}

/* @i_frames from the decoder, as a CD has them. */
static bool
decode(decoded_file_t *p, int16_t *p_samples, size_t i_frames)
{
  if (p->p_decoder->read(p->p_decoder, p->p_file, p_samples, i_frames)
      != i_frames) {
    cdio_warn("%s decoder: read failed", p->p_decoder->name);
    p->at = -1;
    return false;
  }
  p->at += (off_t) (i_frames * CDDA_FRAME_BYTES);
  host_samples(p_samples, i_frames);
  return true;
}

/* All @size bytes, or none. */
static ssize_t
decoded_read(void *p_user_data, void *p_buf, size_t size)
{
  decoded_file_t *p = p_user_data;
  uint8_t *p_out = p_buf;
  int16_t samples[2 * CDIO_CD_FRAMESIZE_RAW / CDDA_FRAME_BYTES];
  /* Reads need not begin or end with a frame. */
  size_t i_skip = (size_t) (p->want % CDDA_FRAME_BYTES);
  size_t i_left = size;

  if (0 == size || p->want > p->size
      || size > (uint64_t) (p->size - p->want))
    return 0;
  if (p->at != p->want - (off_t) i_skip) {
    p->at = p->want - (off_t) i_skip;
    if (!p->p_decoder->seek(p->p_decoder, p->p_file,
                            (uint64_t) p->at / CDDA_FRAME_BYTES)) {
      cdio_warn("%s decoder: seek failed", p->p_decoder->name);
      p->at = -1;
      return 0;
    }
  }
  if (0 == i_skip && 0 == ((size_t) p_out) % sizeof(int16_t)) {
    /* Whole frames, straight to where they go. */
    const size_t n = i_left / CDDA_FRAME_BYTES;
    if (n > 0 && !decode(p, (int16_t *) p_buf, n)) return 0;
    p_out  += n * CDDA_FRAME_BYTES;
    i_left -= n * CDDA_FRAME_BYTES;
  }
  while (i_left > 0) {
    size_t n = (i_skip + i_left + CDDA_FRAME_BYTES - 1) / CDDA_FRAME_BYTES;
    size_t i_bytes;

    if (n > sizeof(samples) / CDDA_FRAME_BYTES)
      n = sizeof(samples) / CDDA_FRAME_BYTES;
    if (!decode(p, samples, n)) return 0;
    i_bytes = n * CDDA_FRAME_BYTES - i_skip;
    if (i_bytes > i_left) i_bytes = i_left;
    memcpy(p_out, (const uint8_t *) samples + i_skip, i_bytes);
    p_out  += i_bytes;
    i_left -= i_bytes;
    i_skip  = 0;
  }
  p->want += (off_t) size;
  return (ssize_t) size;
}

cdio_audio_open_t
cdio_open_audio_file(const char *psz_file, CdioDataSource_t **pp_source,
                     cdio_log_level_t log_level)
{
  static const cdio_stream_io_functions funcs = {
    decoded_open, decoded_seek, decoded_stat, decoded_read, decoded_close,
    decoded_free };
  char *psz_path = _cdio_strdup_fixpath(psz_file);
  const cdio_audio_decoder_t *p_decoder = &wave;
  cdio_audio_open_t ret = CDIO_AUDIO_NOT_MINE;
  size_t i;

  if (NULL == psz_path) return CDIO_AUDIO_ERROR;
  for (i = 0; CDIO_AUDIO_NOT_MINE == ret && NULL != p_decoder;
       p_decoder = cdio_get_audio_decoder(i++)) {
    cdio_audio_file_t *p_file = NULL;
    decoded_file_t *p;

    ret = p_decoder->open(p_decoder, psz_path, &p_file);
    if (CDIO_AUDIO_NOT_MINE == ret) continue;
    if (CDIO_AUDIO_OPENED != ret || NULL == p_file) {
      cdio_log(log_level, "%s: the %s decoder can't read it", psz_file,
               p_decoder->name);
      ret = CDIO_AUDIO_ERROR;
      break;
    }
    if (2 != p_file->channels || 16 != p_file->bits
        || 44100 != p_file->sample_rate) {
      cdio_log(log_level, "%s: not CD audio (16-bit stereo at 44.1 kHz)",
               psz_file);
      ret = CDIO_AUDIO_ERROR;
    } else if (0 == p_file->frames || p_file->frames > MAX_FRAMES) {
      cdio_log(log_level, "%s: empty, of unknown length, or too long",
               psz_file);
      ret = CDIO_AUDIO_ERROR;
    } else if (NULL == (p = calloc(1, sizeof(*p)))) {
      ret = CDIO_AUDIO_ERROR;
    } else {
      p->p_decoder = p_decoder;
      p->p_file    = p_file;
      p->size      = (off_t) (p_file->frames * CDDA_FRAME_BYTES);
      p->at        = -1;
      *pp_source   = cdio_stream_new(p, &funcs);
      break;
    }
    p_decoder->close(p_decoder, p_file);
  }
  cdio_free(psz_path);
  return ret;
}
