/*
  Copyright (C) 2002-2006, 2008, 2011-2012, 2014, 2017, 2025
    Rocky Bernstein <rocky@gnu.org>
  Copyright (C) 2001 Herbert Valerio Riedel <hvr@gnu.org>
    cue parsing routine adapted from cuetools
  Copyright (C) 2003 Svend Sanjay Sorensen <ssorensen@fastmail.fm>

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

/* This code implements low-level access functions for a CD images
   residing inside a disk file (*.bin) and its associated cue sheet.
   (*.cue).
*/
#include "portable.h"
#include "image.h"
#include "cdio_assert.h"
#include "cdio_private.h"
#include "cdtext_private.h"
#include "_cdio_stdio.h"

#include <cdio/logging.h>
#include <cdio/track.h>
#include <cdio/util.h>
#include <cdio/version.h>

#ifdef HAVE_STDIO_H
#include <stdio.h>
#endif
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif
#ifdef HAVE_STRING_H
#include <string.h>
#endif
#ifdef HAVE_STRINGS_H
#include <strings.h>
#endif
#ifdef HAVE_ERRNO_H
#include <errno.h>
#endif
#ifdef HAVE_GLOB_H
#include <glob.h>
#endif
#ifdef HAVE_INTTYPES_H
#include <inttypes.h>
#else
#define PRId64 "lld"
#endif
#ifdef HAVE_WINDOWS_H
#include <windows.h>
#endif

#include <ctype.h>

#include <cdio/logging.h>
#include <cdio/util.h>
#include <cdio/utf8.h>
#include <cdio/version.h>

#include "image.h"
#include "cdio_assert.h"
#include "cdio_private.h"
#include "_cdio_stdio.h"

/* reader */

#define DEFAULT_CDIO_DEVICE "videocd.bin"
#define DEFAULT_CDIO_CUE    "videocd.cue"

#ifdef _WIN32
#define CDIO_FOPEN cdio_fopen_utf8
#else
#define CDIO_FOPEN fopen
#endif

static lsn_t get_disc_last_lsn_bincue(void *p_user_data);
#include "image_common.h"

/**
  A run of sectors as a file holds them: a CUE sheet's FILE may hold
  several tracks, and a disc may be in several FILEs, one a track as
  often as not. Sectors are read through these.
*/
typedef struct {
  lsn_t             lsn;         /**< The first sector. */
  lsn_t             count;       /**< Sectors in the run. */
  /** The file, which the image's files[] own; NULL for silence that
      no file holds (a PREGAP or POSTGAP), which reads as zeros. */
  CdioDataSource_t *data_source;
  lsn_t             rel;         /**< Its first sector's in the file. */
  off_t             offset;      /**< Byte offset of the first sector. */
  uint16_t          blocksize;   /**< Bytes a sector in the file. */
  /** Where those bytes are in a whole 2352-byte frame: 0 when the file
      holds whole frames, else 16 or 24 (past the sync and header, and
      sub-header) for files of user data. */
  uint16_t          frame_offset;
  bool              swap;        /**< 16-bit samples are big-endian
                                      (a MOTOROLA FILE). */
} image_extent_t;

/* Room for a run of sectors for each FILE and each track, and for a
   PREGAP and a POSTGAP each: more than any real CUE sheet has. */
#define BINCUE_MAX_EXTENTS (4 * (CDIO_CD_MAX_TRACKS + 1))

/* The BIN/CUE driver's own data: what every image driver has first (see
   image_common.h), then what is this driver's alone. */
typedef struct {
  _img_private_t img;
  internal_position_t pos;    /* where _lseek_bincue() left _read_bincue() */
  /* Where each sector is: the map of the FILEs, run by run. */
  image_extent_t    extents[BINCUE_MAX_EXTENTS];
  int               i_extents;
  CdioDataSource_t *files[BINCUE_MAX_EXTENTS]; /* one a FILE, owned here */
  int               i_files;
  /* The first track of the last session (REM SESSION), as an index in
     tocent[]: 0 for a disc of one session. */
  int               i_last_session_track;
} _bincue_private_t;

/* The BIN/CUE driver's own part of @p_env, which is the start of it. */
static inline _bincue_private_t *
bincue_private(_img_private_t *p_env)
{
  return (_bincue_private_t *) p_env;
}

static inline const _bincue_private_t *
bincue_private_const(const _img_private_t *p_env)
{
  return (const _bincue_private_t *) p_env;
}
static bool parse_cuefile(_img_private_t *cd, const char *toc_name);

/* The run of sectors holding @lsn, or NULL: past the disc. */
static const image_extent_t *
find_extent(const _img_private_t *p_env, lsn_t lsn)
{
  const _bincue_private_t *p_bincue = bincue_private_const(p_env);
  int lo = 0, hi = p_bincue->i_extents - 1;

  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    const image_extent_t *e = &p_bincue->extents[mid];
    if (lsn < e->lsn)
      hi = mid - 1;
    else if (lsn >= e->lsn + e->count)
      lo = mid + 1;
    else
      return e;
  }
  return NULL;
}

/* Swap the bytes of each 16-bit sample: a MOTOROLA FILE's. */
static void
swap_samples(uint8_t *p, size_t size)
{
  size_t i;
  for (i = 0; i + 1 < size; i += 2) {
    uint8_t b = p[i];
    p[i] = p[i + 1];
    p[i + 1] = b;
  }
}

/* Sector @lsn as its FILE holds it, at its place in a whole 2352-byte
   frame, @frame; what the FILE does not hold of it is zeros. */
static driver_return_code_t
read_frame(_img_private_t *p_env, lsn_t lsn, uint8_t *frame)
{
  const image_extent_t *e = find_extent(p_env, lsn);

  if (!e) return DRIVER_OP_ERROR;
  memset(frame, 0, CDIO_CD_FRAMESIZE_RAW);
  if (!e->data_source) return DRIVER_OP_SUCCESS;  /* silence */
  if (0 != cdio_stream_seek(e->data_source,
                            e->offset + (off_t) (lsn - e->lsn) * e->blocksize,
                            SEEK_SET)
      || cdio_stream_read(e->data_source, frame + e->frame_offset,
                          e->blocksize, 1) != (ssize_t) e->blocksize)
    return DRIVER_OP_ERROR;
  if (e->swap) swap_samples(frame, CDIO_CD_FRAMESIZE_RAW);
  return DRIVER_OP_SUCCESS;
}

/**
  Initialize image structures.
 */
static bool
_init_bincue(_img_private_t *p_env)
{
  lsn_t lead_lsn;

  if (p_env->gen.init)
    return false;

  if (NULL == p_env->psz_cue_name) return false;

  /* Have to set init before calling get_disc_last_lsn_bincue() or we will
     get into infinite recursion calling passing right here.
   */
  p_env->gen.init      = true;
  p_env->gen.i_first_track = 1;
  p_env->psz_mcn       = NULL;
  p_env->disc_mode     = CDIO_DISC_MODE_NO_INFO;

  /* Read in CUE sheet. */
  if ( !parse_cuefile(p_env, p_env->psz_cue_name) ) return false;

  if (!(p_env->gen.data_source = cdio_stdio_new (p_env->gen.source_name))) {
    cdio_warn ("init failed");
    return false;
  }

  lead_lsn = get_disc_last_lsn_bincue( (_img_private_t *) p_env);

  if (-1 == lead_lsn) return false;

  /* Fake out leadout track and sector count for last track*/
  cdio_lsn_to_msf (lead_lsn, &p_env->tocent[p_env->gen.i_tracks].start_msf);
  p_env->tocent[p_env->gen.i_tracks].start_lba = cdio_lsn_to_lba(lead_lsn);
  /* tocent[] is indexed from 0 regardless of the first track number,
     and parse_cuefile() guarantees at least one track. */
  p_env->tocent[p_env->gen.i_tracks - 1].sec_count =
    cdio_lsn_to_lba(lead_lsn -
                    p_env->tocent[p_env->gen.i_tracks - 1].start_lba);

  return true;
}

/**
  Reads into buf the next size bytes.
  Returns -1 on error.
  Would be libc's seek() but we have to adjust for the extra track header
  information in each sector.
*/
static off_t
_lseek_bincue (void *p_user_data, off_t offset, int whence)
{
  _img_private_t *p_env = p_user_data;
  _bincue_private_t *p_bincue = bincue_private(p_env);

  unsigned int i_track;

  p_bincue->pos.lba = 0;
  for (i_track=0; i_track<p_env->gen.i_tracks; i_track++) {
    track_info_t  *this_track;
    off_t track_size;

    if (i_track > CDIO_CD_MAX_TRACKS) {
      cdio_warn ("Track number %d is too large; maximum track number is %d.", i_track, CDIO_CD_MAX_TRACKS);
      return DRIVER_OP_ERROR;
    }

    this_track=&(p_env->tocent[i_track]);
    track_size = (off_t) this_track->sec_count * this_track->datasize;

    p_bincue->pos.index = i_track;
    /* Where a track ends the next one starts, with its own sector size;
       the last one's end is the disc's, where there is nothing to read. */
    if (track_size > offset
        || (track_size == offset && i_track + 1 == p_env->gen.i_tracks)) {
      int blocks            = (int) (offset / this_track->datasize);
      int rem               = (int) (offset % this_track->datasize);
      p_bincue->pos.buff_offset = rem;
      p_bincue->pos.lba       += (lba_t) blocks;
      break;
    }
    offset        -= track_size;
    p_bincue->pos.lba += this_track->sec_count;
  }

  if (i_track==p_env->gen.i_tracks) {
    cdio_warn ("Seeking outside range of disk image.");
    return DRIVER_OP_ERROR;
  }
  (void) whence;
  /* Reads find the sector through the FILEs' runs of sectors. */
  return find_extent(p_env, p_bincue->pos.lba)
    || p_bincue->pos.lba == get_disc_last_lsn_bincue(p_env)
    ? 0 : DRIVER_OP_ERROR;
}

/**
  Reads into buf the next size bytes, from where _lseek_bincue() left
  off, across sectors, tracks and FILEs, up to the end of the disc.
  Returns how many it read.
*/
static ssize_t
_read_bincue (void *p_user_data, void *data, size_t size)
{
  _img_private_t *p_env = p_user_data;
  _bincue_private_t *p_bincue = bincue_private(p_env);
  uint8_t frame[CDIO_CD_FRAMESIZE_RAW];
  char *p = data;
  ssize_t final_size=0;

  while (size > 0) {
    track_info_t *this_track = &(p_env->tocent[p_bincue->pos.index]);
    const image_extent_t *e = find_extent(p_env, p_bincue->pos.lba);
    size_t at, rem, this_size;

    if (!e || DRIVER_OP_SUCCESS != read_frame(p_env, p_bincue->pos.lba, frame))
      break;
    /* The track's data in the frame, as its FILE holds it. */
    at = (size_t) e->frame_offset + this_track->datastart
      + p_bincue->pos.buff_offset;
    if (this_track->datasize <= p_bincue->pos.buff_offset
        || at >= CDIO_CD_FRAMESIZE_RAW)
      break;
    rem = this_track->datasize - p_bincue->pos.buff_offset;
    if (rem > CDIO_CD_FRAMESIZE_RAW - at)
      rem = CDIO_CD_FRAMESIZE_RAW - at;
    this_size = size < rem ? size : rem;
    memcpy(p, frame + at, this_size);
    p += this_size;
    size -= this_size;
    final_size += (ssize_t) this_size;
    p_bincue->pos.buff_offset += (unsigned int) this_size;
    if (this_size < rem)
      break;

    /* On to the next sector. */
    p_bincue->pos.buff_offset = 0;
    p_bincue->pos.lba++;

    /* Have gone into next track. pos.lba counts sectors from the
       start of the image, from 0, while start_lba includes the
       pregap. The entry after the last track's is the lead-out, which
       holds no data: stay in the last track. */
    if (p_bincue->pos.index + 1 < p_env->gen.i_tracks
        && cdio_lsn_to_lba(p_bincue->pos.lba)
           >= p_env->tocent[p_bincue->pos.index+1].start_lba)
      p_bincue->pos.index++;
  }
  return final_size;
}

/**
   Return the size of the CD in logical block address (LBA) units.
 */
static lsn_t
get_disc_last_lsn_bincue (void *p_user_data)
{
  _img_private_t *p_env = p_user_data;
  _bincue_private_t *p_bincue = bincue_private(p_env);
  off_t size;

  /* The FILEs' runs of sectors end where the disc does. */
  if (p_bincue->i_extents > 0) {
    const image_extent_t *e = &p_bincue->extents[p_bincue->i_extents - 1];
    return e->lsn + e->count;
  }

  size = cdio_stream_stat (p_env->gen.data_source);

  if (size % CDIO_CD_FRAMESIZE_RAW)
    {
      cdio_warn ("image %s size (%" PRId64 ") not multiple of blocksize (%d)",
                 p_env->gen.source_name, (int64_t)size, CDIO_CD_FRAMESIZE_RAW);
      if (size % M2RAW_SECTOR_SIZE == 0)
        cdio_warn ("this may be a 2336-type disc image");
      else if (size % CDIO_CD_FRAMESIZE_RAW == 0)
        cdio_warn ("this may be a 2352-type disc image");
      /* exit (EXIT_FAILURE); */
    }

  size /= CDIO_CD_FRAMESIZE_RAW;

  return (lsn_t)size;
}

/**
  Get the LSN of the first track of the last session of the disc: a
  CUE sheet's sessions are its REM SESSION lines. One without them, or
  of one session, says nothing of sessions: unsupported, as before.
*/
static driver_return_code_t
get_last_session_bincue (void *p_user_data, /*out*/ lsn_t *i_last_session)
{
  const _img_private_t *p_env = p_user_data;
  const _bincue_private_t *p_bincue = bincue_private_const(p_env);

  if (!p_env->gen.toc_init) return DRIVER_OP_ERROR;
  if (0 == p_bincue->i_last_session_track) return DRIVER_OP_UNSUPPORTED;
  *i_last_session =
    cdio_lba_to_lsn(p_env->tocent[p_bincue->i_last_session_track].start_lba);
  return DRIVER_OP_SUCCESS;
}

#define MAXLINE 4096            /* maximum line length + 1 */

/* Between two sessions, a disc has the first one's lead-out (6750
   sectors after the first session, 2250 after a later one) and the
   next one's lead-in (4500), then its first track's pregap: what a
   REM LEAD-OUT, REM LEAD-IN and REM PREGAP give when they are there. */
#define BINCUE_FIRST_LEADOUT_SECTORS 6750
#define BINCUE_LEADOUT_SECTORS       2250
#define BINCUE_LEADIN_SECTORS        4500

/* A REM line of CUE sheets' sessions: SESSION, LEAD-OUT, LEAD-IN or
   PREGAP, which IsoBuster began and Redump's tools also write. */
typedef enum {
  REM_OTHER, REM_SESSION, REM_LEADOUT, REM_LEADIN, REM_PREGAP
} rem_word_t;

static rem_word_t
rem_word(const char *psz_word)
{
  if (!psz_word)                             return REM_OTHER;
  if (0 == strcmp("SESSION", psz_word))      return REM_SESSION;
  if (0 == strcmp("LEAD-OUT", psz_word))     return REM_LEADOUT;
  if (0 == strcmp("LEAD-IN", psz_word))      return REM_LEADIN;
  if (0 == strcmp("PREGAP", psz_word))       return REM_PREGAP;
  return REM_OTHER;
}

/* Where a whole 2352-byte frame's bytes are in a file holding only
   part of each: past the sync and header (16), and the XA sub-header
   (24). */
static uint16_t
frame_offset(const track_info_t *p_track)
{
  switch (p_track->blocksize) {
  case CDIO_CD_FRAMESIZE_RAW:
    return 0;
  case M2RAW_SECTOR_SIZE:  /* MODE2/2336 */
    return CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE;
  case CDIO_CD_FRAMESIZE:  /* MODE1/2048 or MODE2/2048 */
    return MODE2_FORM1 == p_track->mode ? CDIO_CD_XA_SYNC_HEADER
      : CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE;
  default:                 /* MODE2/2324 */
    return CDIO_CD_XA_SYNC_HEADER;
  }
}

static uint32_t
le32(const unsigned char *p)
{
  return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16
    | (uint32_t) p[3] << 24;
}

/* Where a WAVE FILE's samples begin: at its "data" chunk; and where they
   end, *end, with it, or -1 for the end of the file: its size is 0 or
   0xFFFFFFFF where a writer could not go back to fill it in. What comes
   after them (a "LIST" or "id3 " chunk of tags) is not samples. They
   must be CD audio: 16-bit stereo PCM at 44.1 kHz. */
static bool
wave_data_offset(const char *psz_name, off_t *offset, off_t *end,
                 cdio_log_level_t log_level)
{
  /* WAVE_FORMAT_EXTENSIBLE's SubFormat, a GUID, for PCM. */
  static const unsigned char pcm[16] = {
    1,0,0,0, 0,0, 0x10,0, 0x80,0, 0,0xAA,0,0x38,0x9B,0x71 };
  unsigned char head[24], ext[24];
  bool ok = false, format = false;
  char *psz_dup = _cdio_strdup_fixpath(psz_name);
  FILE *fp = psz_dup ? CDIO_FOPEN(psz_dup, "rb") : NULL;

  cdio_free(psz_dup);
  if (!fp) {
    cdio_log(log_level, "error opening %s for reading: %s", psz_name,
             strerror(errno));
    return false;
  }
  if (fread(head, 1, 12, fp) != 12 || memcmp(head, "RIFF", 4)
      || memcmp(head + 8, "WAVE", 4)) {
    cdio_log(log_level, "%s: not a WAVE file", psz_name);
    goto done;
  }
  /* Chunks: an id, a size, then that many bytes and one to pad it to
     an even size. */
  while (fread(head, 1, 8, fp) == 8) {
    uint32_t size = le32(head + 4);
    if (0 == memcmp(head, "fmt ", 4)) {
      if (size < 16 || fread(head + 8, 1, 16, fp) != 16) break;
      size -= 16;
      /* PCM, or WAVE_FORMAT_EXTENSIBLE, which says what it is 8 bytes
         further on; 2 channels, 44100 Hz, 4 bytes for each pair of
         samples, 16 bits. The bytes a second and the extensible format's
         valid bits don't change how the samples are read. */
      if (head[8] == 0xFE && head[9] == 0xFF && size >= sizeof(ext)) {
        if (fread(ext, 1, sizeof(ext), fp) != sizeof(ext)) break;
        size -= sizeof(ext);
        format = 0 == memcmp(ext + 8, pcm, sizeof(pcm));
      } else
        format = head[8] == 1 && head[9] == 0;
      format = format && head[10] == 2 && head[11] == 0
        && le32(head + 12) == 44100 && head[20] == 4 && head[21] == 0
        && head[22] == 16 && head[23] == 0;
      if (!format) {
        cdio_log(log_level, "%s: not CD audio (16-bit stereo PCM at "
                 "44.1 kHz)", psz_name);
        goto done;
      }
    } else if (0 == memcmp(head, "data", 4)) {
      if (!format) {
        cdio_log(log_level, "%s: no format before the samples", psz_name);
        goto done;
      }
      *offset = (off_t) ftell(fp);
      *end = (0 == size || 0xFFFFFFFF == size) ? -1
        : *offset + (off_t) size;
      ok = *offset > 0;
      goto done;
    }
    /* More than a 32-bit long has would seek back, to read the same
       chunk again and again. */
    if (size >= 0x7FFFFFFF
        || 0 != fseek(fp, (long) size + (long) (size & 1), SEEK_CUR)) break;
  }
  cdio_log(log_level, "%s: no samples (no \"data\" chunk)", psz_name);

 done:
  fclose(fp);
  return ok;
}

/* A FILE line's name and type, from the line as read: the name is in
   quotes, or one word without them; the type, if any, is the word
   after it. */
static bool
file_name_and_type(char *psz_rest, char **ppsz_name, char **ppsz_type)
{
  char *p = psz_rest;

  while (*p == ' ' || *p == '\t') p++;
  if (*p == '"') {
    *ppsz_name = ++p;
    while (*p && *p != '"') p++;
    if (*p != '"') return false;
  } else {
    *ppsz_name = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
  }
  if (p == *ppsz_name) return false;
  if (*p) *p++ = '\0';
  while (*p == ' ' || *p == '\t') p++;
  *ppsz_type = p;
  while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
  *p = '\0';
  if (!**ppsz_type) *ppsz_type = NULL;
  return true;
}

/* The FILE that has just ended: its last run of sectors is as long as
   what is left of it, to its end or to @i_end bytes into it if that is
   before (a WAVE's samples', or -1), and must hold its last INDEX,
   @i_last_index sectors into it; the next FILE's first sector comes
   after it. */
static bool
end_file(_img_private_t *cd, int i_file_extent, off_t i_end,
         lsn_t i_last_index, lsn_t *p_next, const char *psz_cue_name,
         cdio_log_level_t log_level)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  image_extent_t *e;
  off_t size;

  if (i_file_extent < 0) {
    cdio_log(log_level, "%s: a FILE without an INDEX in it", psz_cue_name);
    return false;
  }
  e = &p_bincue->extents[p_bincue->i_extents - 1];
  size = cdio_stream_stat(e->data_source);
  if (i_end >= 0 && i_end < size)
    size = i_end;
  if (size < e->offset) {
    cdio_log(log_level, "%s: a FILE shorter than its INDEXes say",
             psz_cue_name);
    return false;
  }
  if ((size - e->offset) % e->blocksize)
    cdio_warn("%s: a FILE that is not a whole number of %u-byte sectors",
              psz_cue_name, (unsigned) e->blocksize);
  e->count = (lsn_t) ((size - e->offset) / e->blocksize);
  if (i_last_index >= e->rel + e->count) {
    cdio_log(log_level, "%s: a FILE shorter than its INDEXes say",
             psz_cue_name);
    return false;
  }
  *p_next = e->lsn + e->count;
  return true;
}

/* Room for one more run in the map, zeroed, or NULL when it is full. */
static image_extent_t *
new_extent(_img_private_t *cd)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  image_extent_t *e;

  if (p_bincue->i_extents == BINCUE_MAX_EXTENTS) return NULL;
  e = &p_bincue->extents[p_bincue->i_extents++];
  memset(e, 0, sizeof(*e));
  return e;
}

/* An INDEX at @i_rel sectors into the current FILE, of track @i_track:
   the start of a run of the track's sectors, unless the track already
   has one in this FILE. A FILE's first run covers it from its start.
   Silence still to come (a PREGAP, or the POSTGAP before) goes before
   it, and what comes after in the FILE moves by as much: *pi_shift. */
static bool
add_extent(_img_private_t *cd, int i_track, lsn_t i_base, lsn_t i_rel,
           off_t i_header, bool b_swap, int *pi_file_extent,
           int *pi_extent_track, lsn_t *pi_shift, lsn_t *pi_silence,
           int *pi_silence_track, const char *psz_cue_name,
           cdio_log_level_t log_level)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  const track_info_t *p_track = &cd->tocent[i_track];
  image_extent_t *e;
  lsn_t at = i_base + *pi_shift + i_rel;
  lsn_t rel = 0;
  off_t offset = i_header;

  if (0 == *pi_silence && *pi_file_extent >= 0
      && *pi_extent_track == i_track)
    return true;
  if (*pi_file_extent >= 0) {
    /* The run before, of this FILE, ends here. */
    image_extent_t *prev = &p_bincue->extents[p_bincue->i_extents - 1];
    if (at < prev->lsn) {
      cdio_log(log_level, "%s: an INDEX before the one before it in its "
               "FILE", psz_cue_name);
      return false;
    }
    prev->count = at - prev->lsn;
    offset = prev->offset + (off_t) (i_rel - prev->rel) * prev->blocksize;
    rel = i_rel;
  } else {
    at = i_base + *pi_shift;
  }
  if (*pi_silence > 0) {
    /* No file holds it: zeros. A track with a PREGAP and no INDEX 00 has
       its pregap there. */
    if (NULL == (e = new_extent(cd))) {
      cdio_log(log_level, "%s: too many FILEs, tracks and gaps", psz_cue_name);
      return false;
    }
    e->lsn       = at;
    e->count     = *pi_silence;
    e->blocksize = CDIO_CD_FRAMESIZE_RAW;
    if (*pi_silence_track >= 0 && 0 == cd->tocent[*pi_silence_track].pregap)
      /* After the POSTGAP of the track before, if it has one. */
      cd->tocent[*pi_silence_track].pregap =
        cdio_lsn_to_lba(at + *pi_silence
                        - (lsn_t) cd->tocent[*pi_silence_track].silence);
    *pi_shift += *pi_silence;
    at += *pi_silence;
    *pi_silence = 0;
    *pi_silence_track = -1;
  }
  if (NULL == (e = new_extent(cd))) {
    cdio_log(log_level, "%s: too many FILEs, tracks and gaps", psz_cue_name);
    return false;
  }
  e->lsn          = at;
  e->rel          = rel;
  e->data_source  = p_bincue->files[p_bincue->i_files - 1];
  e->offset       = offset;
  e->blocksize    = p_track->blocksize;
  e->frame_offset = frame_offset(p_track);
  e->swap         = b_swap && CDIO_CD_FRAMESIZE_RAW == p_track->blocksize;
  if (*pi_file_extent < 0)
    *pi_file_extent = p_bincue->i_extents - 1;
  *pi_extent_track = i_track;
  return true;
}

/* Silence at the end of the disc: a last track's POSTGAP. */
static bool
add_silence_at_end(_img_private_t *cd, lsn_t i_silence,
                   const char *psz_cue_name, cdio_log_level_t log_level)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  image_extent_t *e;
  /* Before the map grows, which may move it. */
  lsn_t end = p_bincue->extents[p_bincue->i_extents - 1].lsn
    + p_bincue->extents[p_bincue->i_extents - 1].count;

  if (0 == i_silence) return true;
  if (NULL == (e = new_extent(cd))) {
    cdio_log(log_level, "%s: too many FILEs, tracks and gaps", psz_cue_name);
    return false;
  }
  e->lsn       = end;
  e->count     = i_silence;
  e->blocksize = CDIO_CD_FRAMESIZE_RAW;
  return true;
}

/* Open @psz_file as the current FILE. */
static bool
open_file(_img_private_t *cd, const char *psz_file,
          const char *psz_cue_name, cdio_log_level_t log_level)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  if (p_bincue->i_files == BINCUE_MAX_EXTENTS) {
    cdio_log(log_level, "%s: too many FILEs", psz_cue_name);
    return false;
  }
  if (NULL == (p_bincue->files[p_bincue->i_files] = cdio_stdio_new(psz_file))) {
    cdio_log(log_level, "%s: cannot open %s", psz_cue_name, psz_file);
    return false;
  }
  p_bincue->i_files++;
  return true;
}

/* The gap before the first INDEX of @p_track, the first track of
   session @i_session, in a FILE that began after its REM SESSION: no
   FILE holds it. A POSTGAP of the track before is still in the session
   before. The lead-out and lead-in, as REM LEAD-OUT and REM LEAD-IN give
   them or the standard lengths, are no sectors: the FILE begins after
   them, *pi_base. The pregap is silence: the track's own PREGAP, if it
   has one (@b_pregap), else REM PREGAP's length, else the standard one
   unless the FILE has it (an INDEX 00 first). */
static bool
session_gap(_img_private_t *cd, track_info_t *p_track, int i_session,
            int i_index, lsn_t *pi_base, lsn_t *pi_silence,
            int *pi_silence_track, lba_t i_leadout, lba_t i_leadin,
            lba_t i_pregap, bool b_pregap, const char *psz_cue_name,
            cdio_log_level_t log_level)
{
  lsn_t postgap = *pi_silence - (b_pregap ? (lsn_t) p_track->silence : 0);

  if (i_leadout < 0)
    i_leadout = 2 == i_session ? BINCUE_FIRST_LEADOUT_SECTORS
      : BINCUE_LEADOUT_SECTORS;
  if (i_leadin < 0)
    i_leadin = BINCUE_LEADIN_SECTORS;
  if (i_pregap < 0)
    i_pregap = 0 == i_index ? 0 : CDIO_PREGAP_SECTORS;
  if (i_leadout > CDIO_CD_MAX_LSN || i_leadin > CDIO_CD_MAX_LSN
      || i_pregap > CDIO_CD_MAX_LSN) {
    cdio_log(log_level, "%s: a gap before session %d longer than a disc",
             psz_cue_name, i_session);
    return false;
  }
  if (!add_silence_at_end(cd, postgap, psz_cue_name, log_level))
    return false;
  *pi_silence -= postgap;
  *pi_base += postgap + (lsn_t) i_leadout + (lsn_t) i_leadin;
  if (!b_pregap && i_pregap > 0) {
    *pi_silence = (lsn_t) i_pregap;
    *pi_silence_track = (int) (p_track - cd->tocent);
    p_track->silence = i_pregap;
  }
  return true;
}

static bool
parse_cuefile (_img_private_t *cd, const char *psz_cue_name)
{
  _bincue_private_t *p_bincue = bincue_private(cd);
  /* The below declarations may be common in other image-parse routines. */
  FILE *fp;
  char         psz_line[MAXLINE];   /* text of current line read in file fp. */
  unsigned int i_line=0;            /* line number in file of psz_line. */
  int          i = -1;              /* Position in tocent. Same as
				       cd->gen.i_tracks - 1 */
  int          i_first_track = 1;   /* Number of the first track */
  char *psz_keyword, *psz_field, *psz_cue_name_dup;
  cdio_log_level_t log_level = (NULL == cd) ? CDIO_LOG_INFO : CDIO_LOG_WARN;
  cdtext_field_t cdtext_key;
  char *saveptr;

  /* The below declarations may be unique to this image-parse routine. */
  int start_index;
  /* What the track has had: any INDEX, its INDEX 01, PREGAP, POSTGAP. */
  bool b_index = false;
  bool b_first_index_for_track=false;
  bool b_pregap = false;
  bool b_postgap = false;
  char psz_raw[MAXLINE];        /* the line as read, before strtok_r */
  char *psz_file = NULL;        /* the current FILE */
  lsn_t i_file_base = 0;        /* LSN of its first sector */
  off_t i_file_header = 0;      /* bytes before it (a WAVE's header) */
  off_t i_file_end = -1;        /* where its sectors end, if before its
                                   end (a WAVE's samples) */
  lsn_t i_file_last_index = -1; /* its last INDEX, sectors into it */
  bool b_file_swap = false;     /* MOTOROLA: big-endian samples */
  int i_file_extent = -1;       /* its first run in extents[], if any */
  int i_extent_track = -1;      /* the track of the last run */
  lsn_t i_file_shift = 0;       /* silence put in it so far, in sectors */
  lsn_t i_silence = 0;          /* silence still to put: PREGAP, POSTGAP */
  int i_silence_track = -1;     /* the track whose PREGAP that is */
  /* Sessions: a REM SESSION line begins one. Its first track's FILE
     holds what is between it and the session before (their lead-out,
     lead-in and pregap), as IsoBuster writes one FILE for the disc, if
     the FILE began before the session; else no FILE does, as Redump's
     tools write a FILE a track. */
  int i_session = 1;            /* the session the tracks are in */
  bool b_session_new = false;   /* its first track's INDEX 01 to come */
  bool b_session_file = false;  /* a FILE began after its REM SESSION,
                                   before its first track */
  bool b_session_gap = false;   /* the gap before it is in place */
  int i_session_track = -1;     /* its first track */
  lba_t i_leadout = -1;         /* REM LEAD-OUT's MSF, if any */
  lsn_t i_leadout_base = 0;     /* its FILE's first sector, then */
  lba_t i_leadin = -1;          /* REM LEAD-IN's */
  lba_t i_session_pregap = -1;  /* REM PREGAP's */
  /* EAC's TRACK MODEx/2xxx, an Enhanced CD's data track it did not
     extract: the lines after it are that track's, which is dropped. */
  bool b_placeholder = false;

  if (NULL == psz_cue_name)
    return false;

  psz_cue_name_dup = _cdio_strdup_fixpath(psz_cue_name);
  if (NULL == psz_cue_name_dup)
    return false;

  fp = CDIO_FOPEN (psz_cue_name_dup, "r");
  cdio_free(psz_cue_name_dup);
  if (fp == NULL) {
    cdio_log(log_level, "error opening %s for reading: %s",
             psz_cue_name, strerror(errno));
    return false;
  }

  if (cd) {
    cd->gen.i_tracks=0;
    cd->gen.i_first_track=1;
    cd->psz_mcn=NULL;
  }

  while ((fgets(psz_line, MAXLINE, fp)) != NULL) {

    i_line++;
    /* A UTF-8 byte order mark, as EAC and CUETools write before a sheet
       that is not all ASCII. */
    if (1 == i_line && 0 == strncmp(psz_line, "\xEF\xBB\xBF", 3))
      memmove(psz_line, psz_line + 3, strlen(psz_line + 3) + 1);
    memcpy(psz_raw, psz_line, sizeof(psz_raw));

    saveptr = NULL;
    if (NULL != (psz_keyword = strtok_r(psz_line, " \t\n\r", &saveptr))) {
      if (b_placeholder) {
        /* It is the last track, as EAC writes it. */
        if (0 == strcmp("TRACK", psz_keyword)
            || 0 == strcmp("FILE", psz_keyword)) {
          cdio_log(log_level, "%s line %d: %s after a MODEx/2xxx track",
                   psz_cue_name, i_line, psz_keyword);
          goto err_exit;
        }
        continue;
      }
      /* REM remarks ... and the sessions of a disc, which CUE sheets
         have no word for: IsoBuster's REM SESSION, REM LEAD-OUT,
         REM LEAD-IN and REM PREGAP. Lines that are not those, or not
         where they could be, are remarks still. */
      if (0 == strcmp ("REM", psz_keyword)) {
        rem_word_t word =
          rem_word(strtok_r(NULL, " \t\n\r", &saveptr));
        if (REM_OTHER != word
            && NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))
            && cd) {
          if (REM_SESSION == word) {
            int i_number = -1;
            if (1 != sscanf(psz_field, "%d", &i_number)
                || (i < 0 ? 1 != i_number
                    : b_session_new || i_session + 1 != i_number))
              cdio_warn("%s line %d: REM SESSION %s does not follow "
                        "session %d: taken as a remark", psz_cue_name,
                        i_line, psz_field, i_session);
            else if (i >= 0) {
              i_session = i_number;
              b_session_new = true;
              b_session_file = false;
              b_session_gap = false;
              i_session_track = -1;
              i_leadin = -1;
              i_session_pregap = -1;
            }
          } else {
            lba_t sectors = cdio_mmssff_to_lba(psz_field);
            if (CDIO_INVALID_LBA == sectors)
              cdio_warn("%s line %d: REM %s with an invalid MSF %s: taken "
                        "as a remark", psz_cue_name, i_line,
                        REM_LEADOUT == word ? "LEAD-OUT"
                        : REM_LEADIN == word ? "LEAD-IN" : "PREGAP",
                        psz_field);
            else if (REM_LEADOUT == word && i >= 0 && !b_session_new) {
              /* The lead-out's length, if the next session is in a FILE
                 of its own; else where it begins in the FILE, which
                 holds it: the disc ends there if no session follows. */
              i_leadout = sectors;
              i_leadout_base = i_file_base + i_file_shift;
            } else if (REM_LEADIN == word && b_session_new) {
              i_leadin = sectors;
            } else if (REM_PREGAP == word && b_session_new) {
              i_session_pregap = sectors;
            }
          }
        }

        /* global section */
        /* CATALOG ddddddddddddd */
      } else if (0 == strcmp ("CATALOG", psz_keyword)) {
        if (-1 == i) {
          if (NULL == (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            cdio_log(log_level,
                     "%s line %d after word CATALOG: ",
                     psz_cue_name, i_line);
            cdio_log(log_level,
                     "expecting 13-digit media catalog number, got nothing.");
            goto err_exit;
          }
          if (strlen(psz_field) != 13) {
            cdio_log(log_level,
                     "%s line %d after word CATALOG: ",
                     psz_cue_name, i_line);
            cdio_log(log_level,
                       "Token %s has length %ld. Should be 13 digits.",
                     psz_field, (long int) strlen(psz_field));
            goto err_exit;
          } else {
            /* Check that we have all digits*/
            unsigned int j;
            for (j=0; j<13; j++) {
              if (!isdigit((unsigned char) psz_field[j])) {
                cdio_log(log_level,
                         "%s line %d after word CATALOG:",
                         psz_cue_name, i_line);
                cdio_log(log_level,
                         "Character \"%c\" at position %i of token \"%s\" "
                         "is not all digits.",
                         psz_field[j], j+1, psz_field);
                goto err_exit;
              }
            }
          }

          if (cd) {
            free(cd->psz_mcn);
            cd->psz_mcn = strdup (psz_field);
          }
          if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            goto format_error;
          }
        } else {
          goto not_in_global_section;
        }

  /* CDTEXTFILE "<filename>" */
  } else if (0 == strcmp ("CDTEXTFILE", psz_keyword)) {
        if(NULL != (psz_field = strtok_r(NULL, "\"\t\n\r", &saveptr))) {
      if (cd) {
        uint8_t *cdt_data = NULL, *cdt_packs;
        int size, mmc_len;
        CdioDataSource_t *source;
        char *dirname = cdio_dirname(psz_cue_name);
        char *psz_filename = cdio_abspath(dirname, psz_field);

        cdt_data = calloc(CDTEXT_LEN_BINARY_MAX + 4, 1);
        if (NULL == cdt_data) {
          cdio_log(log_level,
                  "%s line %d: cannot allocate memory for CD-TEXT data buffer",
                  psz_cue_name, i_line);
          free(psz_filename);
          free(dirname);
          goto err_exit;
        }

        if(NULL == (source = cdio_stdio_new(psz_filename))) {
          cdio_log(log_level, "%s line %d: can't open file `%s' for reading",
		   psz_cue_name, i_line, psz_field);
          free(psz_filename);
          free(dirname);
          free(cdt_data);
          goto err_exit;
        }
        size = cdio_stream_read(source, cdt_data, CDTEXT_LEN_BINARY_MAX, 1);

        if (size < 5) {
          cdio_log(log_level,
		   "%s line %d: file `%s' is too small to contain CD-TEXT",
                   psz_cue_name, i_line, psz_filename);
          free(psz_filename);
          free(dirname);
          free(cdt_data);
          cdio_stdio_destroy (source);
          goto err_exit;
        }

        /* Check whether obviously a MMC header is prepended and if so,skip it.
           cdtext_data_init() wants to see only the text pack bytes.
        */
        cdt_packs = cdt_data;
        if (cdt_data[0] < 0x80) {
          /* This cannot be a text pack start */
          mmc_len = CDIO_MMC_GET_LEN16(cdt_data) + 2;
          if ((size == mmc_len || size == mmc_len + 1) && mmc_len % 18 == 4 &&
              cdt_data[4] >= 0x80 && cdt_data[4] <= 0x8f) {
            /* It looks much like a MMC header followed by a text pack start */
            size -= 4;
            cdt_packs = cdt_data + 4;
            cdio_log (CDIO_LOG_INFO,
                      "%s line %d: skipped 4 bytes of apparent MMC header in CD-TEXT file `%s'\n",
                      psz_cue_name, i_line, psz_filename);
          }
        }

        /* ignore trailing 0 */
        if (1 == size % 18)
          size -= 1;

        /* init cdtext */
        if (NULL == cd->gen.cdtext) {
          cd->gen.cdtext = cdtext_init ();
        }

        if(0 != cdtext_data_init(cd->gen.cdtext, cdt_packs, size))
          cdio_log (log_level, "%s line %d: failed to parse CD-TEXT file `%s'", psz_cue_name, i_line, psz_filename);

        cdio_stdio_destroy (source);
        free(psz_filename);
        free(dirname);
        free(cdt_data);
      }
    } else {
      goto format_error;
    }

        /* FILE "<filename>" <BINARY|WAVE|other?> */
      } else if (0 == strcmp ("FILE", psz_keyword)) {
        char *psz_name, *psz_type;
        if (!file_name_and_type(psz_raw + (psz_keyword - psz_line)
                                + strlen(psz_keyword),
                                &psz_name, &psz_type))
          goto format_error;
        if (cd) {
          char *dirname = cdio_dirname(psz_cue_name);
          char *filename = cdio_abspath(dirname, psz_name);
          off_t i_header = 0, i_end = -1;
          bool b_swap = false;

          free(dirname);
          /* The FILE before ends here, and this one begins after it;
             one with no INDEX in it is replaced, as ever. */
          if (psz_file && i_file_extent < 0) {
            cdio_stdio_destroy(p_bincue->files[--p_bincue->i_files]);
            p_bincue->files[p_bincue->i_files] = NULL;
          } else if (psz_file
                     && !end_file(cd, i_file_extent, i_file_end,
                                  i_file_last_index, &i_file_base,
                                  psz_cue_name, log_level)) {
            free(filename);
            goto err_exit;
          }
          if (!psz_type || 0 == strcmp(psz_type, "BINARY")) {
            /* the sectors as they are */
          } else if (0 == strcmp(psz_type, "MOTOROLA")) {
            b_swap = true;
          } else if (0 == strcmp(psz_type, "WAVE")) {
            if (!wave_data_offset(filename, &i_header, &i_end, log_level)) {
              free(filename);
              goto err_exit;
            }
          } else {
            cdio_log(log_level, "%s line %d: FILE type %s is not supported "
                     "(BINARY, MOTOROLA and WAVE are)", psz_cue_name, i_line,
                     psz_type);
            free(filename);
            goto err_exit;
          }
          if (!open_file(cd, filename, psz_cue_name, log_level)) {
            free(filename);
            goto err_exit;
          }
          /* The "source" is the first FILE. */
          if (1 == p_bincue->i_files) {
            free(cd->gen.source_name);
            cd->gen.source_name = strdup(filename);
          }
          free(psz_file);
          psz_file = filename;
          /* Before the session's first track: no FILE holds the gap. */
          if (b_session_new && i_session_track < 0)
            b_session_file = true;
          i_file_header = i_header;
          i_file_end = i_end;
          i_file_last_index = -1;
          b_file_swap = b_swap;
          i_file_extent = -1;
          i_file_shift = 0;
        }

        /* TRACK N <mode> */
      } else if (0 == strcmp("TRACK", psz_keyword)) {
        int i_track;

        if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
          if (1!=sscanf(psz_field, "%d", &i_track)) {
            cdio_log(log_level,
                     "%s line %d after word TRACK:",
                     psz_cue_name, i_line);
            cdio_log(log_level,
                     "Expecting a track number, got %s.", psz_field);
            goto err_exit;
          }
          if (i_track < 1 || i_track > 99) {
            cdio_log(log_level,
                     "Track number out of range 1 to %d, got %s.", CDIO_CD_MAX_TRACKS, psz_field);
            goto err_exit;
          }
          /* Track numbers must follow each other, so the last one is
             at most 99 too. */
          if (-1 == i) {
            i_first_track = i_track;
            if (cd)
              cd->gen.i_first_track = i_track;
          } else if (i_first_track + i + 1 != i_track) {
            cdio_log(log_level,
                     "%s line %d: track number out of sequence. "
                     "Expected %d, got %d", psz_cue_name, i_line,
                     i_first_track + i + 1, i_track);
            goto err_exit;
          }
        }
        if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
          track_info_t  *this_track=NULL;

          /* EAC's placeholder for an Enhanced CD's data track that it
             did not extract: no FILE holds the track, so the disc is
             its audio. */
          if (0 == strcmp("MODEx/2xxx", psz_field)) {
            if (cd)
              cdio_warn("%s line %d: TRACK %d MODEx/2xxx, a data track "
                        "that was not extracted: dropped", psz_cue_name,
                        i_line, i_track);
            b_placeholder = true;
            continue;
          }
          if (0 <= i && !b_first_index_for_track)
            goto no_index_1;
          b_index = b_first_index_for_track = b_pregap = b_postgap = false;
          if (cd) {
            if (cd->gen.i_tracks >= CDIO_CD_MAX_TRACKS) {
              cdio_log(log_level,
                       "Too many tracks; maximum track number is %d.",
                       CDIO_CD_MAX_TRACKS);
              goto err_exit;
            }
            /* No FILE before it: the "source" one. */
            if (!psz_file) {
              if (!cd->gen.source_name
                  || !open_file(cd, cd->gen.source_name, psz_cue_name,
                                log_level))
                goto err_exit;
              psz_file = strdup(cd->gen.source_name);
              i_file_base = 0;
              i_file_header = 0;
              i_file_end = -1;
              i_file_last_index = -1;
              b_file_swap = false;
              i_file_extent = -1;
            }
            this_track = &(cd->tocent[cd->gen.i_tracks]);
            free(this_track->filename);
            this_track->filename    = strdup(psz_file);
            this_track->track_num   = cd->gen.i_tracks;
            this_track->num_indices = 0;
            if (b_session_new && i_session_track < 0)
              i_session_track = cd->gen.i_tracks;
            cd->gen.i_tracks++;
          }
          i++;


          if (0 == strcmp("AUDIO", psz_field)) {
            if (cd) {
              this_track->mode           = AUDIO;
              this_track->blocksize      = CDIO_CD_FRAMESIZE_RAW;
              this_track->datasize       = CDIO_CD_FRAMESIZE_RAW;
              this_track->datastart      = 0;
              this_track->endsize        = 0;
              this_track->track_format   = TRACK_FORMAT_AUDIO;
              this_track->track_green    = false;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_DA;
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DATA:
              case CDIO_DISC_MODE_CD_XA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE1/2048", psz_field)) {
            if (cd) {
              this_track->mode        = MODE1;
              this_track->blocksize   = 2048;
              this_track->track_format= TRACK_FORMAT_DATA;
              this_track->track_green = false;
              /* Is the below correct? */
              this_track->datastart   = 0;
              this_track->datasize    = CDIO_CD_FRAMESIZE;
              this_track->endsize     = 0;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_DATA;
                break;
              case CDIO_DISC_MODE_CD_DATA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_XA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE1/2352", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2352;
              this_track->track_format= TRACK_FORMAT_DATA;
              this_track->track_green = false;
              this_track->datastart   = CDIO_CD_SYNC_SIZE
                + CDIO_CD_HEADER_SIZE;
              this_track->datasize    = CDIO_CD_FRAMESIZE;
              this_track->endsize     = CDIO_CD_EDC_SIZE
                + CDIO_CD_M1F1_ZERO_SIZE + CDIO_CD_ECC_SIZE;
              this_track->mode        = MODE1_RAW;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_DATA;
                break;
              case CDIO_DISC_MODE_CD_DATA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_XA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE2/2336", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2336;
              this_track->track_format= TRACK_FORMAT_XA;
              this_track->track_green = true;
              this_track->mode        = MODE2;
              this_track->datastart   = 0;
              this_track->datasize    = M2RAW_SECTOR_SIZE;
              this_track->endsize     = 0;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_DATA;
                break;
              case CDIO_DISC_MODE_CD_DATA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_XA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE2/2048", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2048;
              this_track->track_format= TRACK_FORMAT_XA;
              this_track->track_green = true;
              this_track->mode        = MODE2_FORM1;
              this_track->datastart   = 0;
              this_track->datasize    = CDIO_CD_FRAMESIZE;
              this_track->endsize     = 0;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_XA;
                break;
              case CDIO_DISC_MODE_CD_XA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_DATA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE2/2324", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2324;
              this_track->track_format= TRACK_FORMAT_XA;
              this_track->track_green = true;
              this_track->mode        = MODE2_FORM2;
              this_track->datastart   = 0;
              this_track->datasize    = M2F2_SECTOR_SIZE;
              this_track->endsize     = 0;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_XA;
                break;
              case CDIO_DISC_MODE_CD_XA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_DATA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE2/2336", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2336;
              this_track->track_format= TRACK_FORMAT_XA;
              this_track->track_green = true;
              this_track->mode        = MODE2_FORM_MIX;
              this_track->datastart   = 0;
              this_track->datasize    = M2RAW_SECTOR_SIZE;
              this_track->endsize     = 0;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_XA;
                break;
              case CDIO_DISC_MODE_CD_XA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_DATA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else if (0 == strcmp("MODE2/2352", psz_field)) {
            if (cd) {
              this_track->blocksize   = 2352;
              this_track->track_format= TRACK_FORMAT_XA;
              this_track->track_green = true;
              this_track->mode        = MODE2_RAW;
              this_track->datastart   = CDIO_CD_SYNC_SIZE
                + CDIO_CD_HEADER_SIZE + CDIO_CD_SUBHEADER_SIZE;
              this_track->datasize    = CDIO_CD_FRAMESIZE;
              this_track->endsize     = CDIO_CD_SYNC_SIZE + CDIO_CD_ECC_SIZE;
              switch(cd->disc_mode) {
              case CDIO_DISC_MODE_NO_INFO:
                cd->disc_mode = CDIO_DISC_MODE_CD_XA;
                break;
              case CDIO_DISC_MODE_CD_XA:
              case CDIO_DISC_MODE_CD_MIXED:
              case CDIO_DISC_MODE_ERROR:
                /* Disc type stays the same. */
                break;
              case CDIO_DISC_MODE_CD_DA:
              case CDIO_DISC_MODE_CD_DATA:
                cd->disc_mode = CDIO_DISC_MODE_CD_MIXED;
                break;
              default:
                cd->disc_mode = CDIO_DISC_MODE_ERROR;
              }
            }
          } else {
            cdio_log(log_level,
                     "%s line %d after word TRACK:",
                     psz_cue_name, i_line);
            cdio_log(log_level,
                     "Unknown track mode %s", psz_field);
            goto err_exit;
          }
        } else {
          goto format_error;
        }

        /* FLAGS flag1 flag2 ... */
      } else if (0 == strcmp("FLAGS", psz_keyword)) {
        if (0 <= i) {
          while (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            if (0 == strcmp ("PRE", psz_field)) {
              if (cd) cd->tocent[i].flags |= CDIO_TRACK_FLAG_PRE_EMPHASIS;
            } else if (0 == strcmp ("DCP", psz_field)) {
              if (cd) cd->tocent[i].flags |= CDIO_TRACK_FLAG_COPY_PERMITTED;
            } else if (0 == strcmp ("4CH", psz_field)) {
              if (cd)
                cd->tocent[i].flags |= CDIO_TRACK_FLAG_FOUR_CHANNEL_AUDIO;
            } else if (0 == strcmp ("SCMS", psz_field)) {
              if (cd) cd->tocent[i].flags |= CDIO_TRACK_FLAG_SCMS;
            } else {
              goto format_error;
            }
          }
        } else {
          goto format_error;
        }

        /* ISRC CCOOOYYSSSSS */
      } else if (0 == strcmp("ISRC", psz_keyword)) {
        if (0 <= i) {
          if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            if (cd) {
              free(cd->tocent[i].isrc);
              cd->tocent[i].isrc = strdup (psz_field);
            }
          } else {
            goto format_error;
          }
        } else {
          goto in_global_section;
        }

        /* PREGAP MM:SS:FF */
      } else if (0 == strcmp("PREGAP", psz_keyword)
                 || 0 == strcmp("POSTGAP", psz_keyword)) {
        /* Silence no FILE holds, which the disc has: a PREGAP before
           the track's first INDEX, a POSTGAP after its last, one each. */
        if (0 <= i) {
          bool b_pre = 'R' == psz_keyword[1];
          if (b_pre ? b_index || b_pregap || b_postgap
              : !b_first_index_for_track || b_postgap) {
            cdio_log(log_level, "%s line %d: a second %s in a track, or "
                     "one %s", psz_cue_name, i_line, psz_keyword,
                     b_pre ? "after an INDEX" : "before its INDEX 01");
            goto err_exit;
          }
          if (b_pre)
            b_pregap = true;
          else
            b_postgap = true;
          if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            lba_t sectors = cdio_mmssff_to_lba (psz_field);
            if (CDIO_INVALID_LBA == sectors) {
              cdio_log(log_level, "%s line %d: after word %s:",
                       psz_cue_name, i_line, psz_keyword);
              cdio_log(log_level, "Invalid MSF string %s",
                       psz_field);
              goto err_exit;
            }
            if (cd) {
              i_silence += sectors;
              if (b_pre) {
                cd->tocent[i].silence = sectors;
                i_silence_track = i;
              }
            }
          } else {
            goto format_error;
          } if (NULL != strtok_r(NULL, " \t\n\r", &saveptr)) {
            goto format_error;
          }
        } else {
          goto in_global_section;
        }

        /* INDEX [##] MM:SS:FF */
      } else if (0 == strcmp ("INDEX", psz_keyword)) {
        if (0 <= i) {
          if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr)))
            if (1!=sscanf(psz_field, "%d", &start_index)) {
              cdio_log(log_level,
                       "%s line %d after word INDEX:",
                       psz_cue_name, i_line);
              cdio_log(log_level,
                       "expecting an index number, got %s",
                       psz_field);
              goto err_exit;
            }
          if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
            lba_t lba = cdio_mmssff_to_lba (psz_field);
            if (CDIO_INVALID_LBA == lba) {
              cdio_log(log_level, "%s line %d: after word INDEX:",
                       psz_cue_name, i_line);
              cdio_log(log_level, "Invalid MSF string %s",
                       psz_field);
              goto err_exit;
            }
            if (b_postgap) {
              cdio_log(log_level, "%s line %d: an INDEX after its track's "
                       "POSTGAP", psz_cue_name, i_line);
              goto err_exit;
            }
            b_index = true;
            if (cd) {
#ifdef FIXME
              cd->tocent[i].indexes[cd->tocent[i].nindex++] = lba;
#else
              track_info_t  *this_track=
                &(cd->tocent[cd->gen.i_tracks - 1]);

              /* An INDEX counts from its FILE's start, after the one
                 before it there. */
              if ((lsn_t) lba < i_file_last_index) {
                cdio_log(log_level, "%s: an INDEX before the one before it "
                         "in its FILE", psz_cue_name);
                goto err_exit;
              }
              i_file_last_index = (lsn_t) lba;
              if (b_session_new && b_session_file && !b_session_gap
                  && i_session_track == cd->gen.i_tracks - 1) {
                if (!session_gap(cd, this_track, i_session, start_index,
                                 &i_file_base, &i_silence, &i_silence_track,
                                 i_leadout, i_leadin, i_session_pregap,
                                 b_pregap, psz_cue_name, log_level))
                  goto err_exit;
                b_session_gap = true;
              }
              if (!add_extent(cd, cd->gen.i_tracks - 1, i_file_base,
                              (lsn_t) lba, i_file_header, b_file_swap,
                              &i_file_extent, &i_extent_track,
                              &i_file_shift, &i_silence, &i_silence_track,
                              psz_cue_name, log_level))
                goto err_exit;
              lba += i_file_base + i_file_shift;

              switch (start_index) {

              case 0:
                /* Unless a PREGAP's silence before it began the pregap. */
                lba += CDIO_PREGAP_SECTORS;
                if (0 == this_track->pregap)
                  this_track->pregap = lba;
                break;

              case 1:
                if (!b_first_index_for_track) {
                  lba += CDIO_PREGAP_SECTORS;
                  cdio_lba_to_msf(lba, &(this_track->start_msf));
                  this_track->start_lba   = lba;
                }

                if (b_session_new
                    && i_session_track == cd->gen.i_tracks - 1) {
                  /* The new session has begun. */
                  p_bincue->i_last_session_track = cd->gen.i_tracks - 1;
                  b_session_new = false;
                  i_leadout = -1;
                }
                if (cd->gen.i_tracks > 1) {
                  /* Figure out number of sectors for previous track */
                  track_info_t *prev_track=&(cd->tocent[cd->gen.i_tracks-2]);
                  if ( this_track->start_lba < prev_track->start_lba ) {
                    cdio_log (log_level,
                              "track %d at LBA %lu starts before track %d at LBA %lu",
                              cd->gen.i_tracks,
                              (unsigned long int) this_track->start_lba,
                              cd->gen.i_tracks,
                              (unsigned long int) prev_track->start_lba);
                    prev_track->sec_count = 0;
                  } else if ( this_track->start_lba >= prev_track->start_lba
                              + CDIO_PREGAP_SECTORS ) {
				if ( this_track->pregap ) {
	                    prev_track->sec_count = this_track->pregap - prev_track->start_lba ;
				} else {
	                    prev_track->sec_count = this_track->start_lba - prev_track->start_lba ;
				}
                  } else {
                    cdio_log (log_level,
                              "%lu fewer than pregap (%d) sectors in track %d",
                              (long unsigned int)
                              this_track->start_lba - prev_track->start_lba,
                              CDIO_PREGAP_SECTORS,
                              cd->gen.i_tracks);
                    /* Include pregap portion in sec_count. Maybe the pregap
                       was omitted. */
                    prev_track->sec_count = this_track->start_lba -
                      prev_track->start_lba;
                  }
                }
                this_track->num_indices++;
                break;

              default:
                break;
              }
#endif
            }
            if (1 == start_index)
              b_first_index_for_track = true;
          } else {
            goto format_error;
          }
        } else {
          goto in_global_section;
        }

        /* CD-Text */
      } else if ( CDTEXT_FIELD_INVALID !=
                  (cdtext_key = cdtext_is_field (psz_keyword)) ) {
        if (cd) {
          if (NULL == cd->gen.cdtext) {
            cd->gen.cdtext = cdtext_init ();
            if (NULL == cd->gen.cdtext)
              goto err_exit;
            cd->gen.cdtext->block[cd->gen.cdtext->block_i].language_code = CDTEXT_LANGUAGE_ENGLISH;
          }
          cdtext_set(cd->gen.cdtext, cdtext_key,
                     (uint8_t*) strtok_r(NULL, "\"\t\n\r", &saveptr),
                      (-1 == i ? 0 : cd->gen.i_first_track + i),
                      "ISO-8859-1");
        }

        /* unrecognized line */
      } else {
        cdio_log(log_level, "%s line %d: warning: unrecognized keyword: %s",
                 psz_cue_name, i_line, psz_keyword);
        goto err_exit;
      }
    }
  }

  if (i < 0) {
    cdio_log(log_level, "%s contains no tracks", psz_cue_name);
    goto err_exit;
  }
  if (!b_first_index_for_track)
    goto no_index_1;

  if (NULL != cd) {
    if (!psz_file || !end_file(cd, i_file_extent, i_file_end,
                               i_file_last_index, &i_file_base, psz_cue_name,
                               log_level))
      goto err_exit;
    if (b_session_new) {
      cdio_log(log_level, "%s: a REM SESSION without a track after it",
               psz_cue_name);
      goto err_exit;
    }
    /* A REM LEAD-OUT after the last track is where the lead-out begins
       in the one FILE of the disc, which holds it: it is not the disc's.
       With more FILEs it is a length, which nothing needs here. One that
       is not after the last INDEX is a remark. */
    if (i_leadout >= 0 && 1 == p_bincue->i_files) {
      image_extent_t *e = &p_bincue->extents[p_bincue->i_extents - 1];
      int64_t count = (int64_t) i_leadout_base + i_leadout - e->lsn;
      if (count + e->rel > i_file_last_index && count < e->count)
        e->count = (lsn_t) count;
    }
    if (!add_silence_at_end(cd, i_silence, psz_cue_name, log_level))
      goto err_exit;
    cd->gen.toc_init = true;
  }
  free(psz_file);

  fclose (fp);
  return true;

 format_error:
  cdio_log(log_level, "%s line %d after word %s",
           psz_cue_name, i_line, psz_keyword);
  goto err_exit;

 no_index_1:
  cdio_log(log_level, "%s: track %d has no INDEX 01", psz_cue_name,
           i_first_track + i);
  goto err_exit;

 in_global_section:
  cdio_log(log_level, "%s line %d: word %s not allowed in global section",
           psz_cue_name, i_line, psz_keyword);
  goto err_exit;

 not_in_global_section:
  cdio_log(log_level, "%s line %d: word %s only allowed in global section",
           psz_cue_name, i_line, psz_keyword);

 err_exit:
  free(psz_file);
  fclose (fp);
  return false;

}

/**
   Reads a single audio sector from CD device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_audio_sectors_bincue (void *p_user_data, void *data, lsn_t lsn,
                          unsigned int nblocks)
{
  _img_private_t *p_env = p_user_data;
  uint8_t *p = data;

  /* A run at a time: whole 2352-byte frames, from their FILE. */
  while (nblocks > 0) {
    const image_extent_t *e = find_extent(p_env, lsn);
    unsigned int n;
    size_t size;

    if (!e || CDIO_CD_FRAMESIZE_RAW != e->blocksize) return DRIVER_OP_ERROR;
    n = (unsigned int) (e->lsn + e->count - lsn);
    if (n > nblocks) n = nblocks;
    size = (size_t) n * CDIO_CD_FRAMESIZE_RAW;
    if (!e->data_source)  /* silence */
      memset(p, 0, size);
    else if (0 != cdio_stream_seek(e->data_source,
                              e->offset + (off_t) (lsn - e->lsn)
                              * CDIO_CD_FRAMESIZE_RAW, SEEK_SET)
        || cdio_stream_read(e->data_source, p, size, 1) != (ssize_t) size)
      return DRIVER_OP_ERROR;
    if (e->swap) swap_samples(p, size);
    p += size;
    lsn += (lsn_t) n;
    nblocks -= n;
  }
  return DRIVER_OP_SUCCESS;
}

/**
   Reads a single mode2 sector from cd device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_mode1_sector_bincue (void *p_user_data, void *data, lsn_t lsn,
                           bool b_form2)
{
  _img_private_t *p_env = p_user_data;
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW];
  driver_return_code_t ret = read_frame(p_env, lsn, buf);

  if (DRIVER_OP_SUCCESS != ret) return ret;

  memcpy (data, buf + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
          b_form2 ? M2RAW_SECTOR_SIZE: CDIO_CD_FRAMESIZE);

  return DRIVER_OP_SUCCESS;
}

/**
   Reads nblocks of mode1 sectors from cd device into data starting
   from lsn.
   Returns 0 if no error.
 */
static driver_return_code_t
_read_mode1_sectors_bincue (void *p_user_data, void *data, lsn_t lsn,
                            bool b_form2, unsigned int nblocks)
{
  _img_private_t *p_env = p_user_data;
  int i;
  int retval;
  unsigned int blocksize = b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;

  for (i = 0; i < nblocks; i++) {
    if ( (retval = _read_mode1_sector_bincue (p_env,
                                            ((char *)data) + (blocksize * i),
                                            lsn + i, b_form2)) )
      return retval;
  }
  return DRIVER_OP_SUCCESS;
}

/**
   Reads a single mode1 sector from cd device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_mode2_sector_bincue (void *p_user_data, void *data, lsn_t lsn,
                         bool b_form2)
{
  _img_private_t *p_env = p_user_data;
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW];
  /* The sector at its place in a whole frame, whatever its FILE holds
     of it. */
  driver_return_code_t ret = read_frame(p_env, lsn, buf);

  if (DRIVER_OP_SUCCESS != ret) return ret;


  if (b_form2)
    memcpy (data, buf + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
            M2RAW_SECTOR_SIZE);
  else
    memcpy (data, buf + CDIO_CD_XA_SYNC_HEADER, CDIO_CD_FRAMESIZE);

  return DRIVER_OP_SUCCESS;
}

/**
   Reads nblocks of mode2 sectors from cd device into data starting
   from lsn.
   Returns 0 if no error.
 */
static driver_return_code_t
_read_mode2_sectors_bincue (void *p_user_data, void *data, lsn_t lsn,
                            bool b_form2, unsigned int nblocks)
{
  _img_private_t *p_env = p_user_data;
  int i;
  int retval;
  unsigned int blocksize = b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;

  for (i = 0; i < nblocks; i++) {
    if ( (retval = _read_mode2_sector_bincue (p_env,
                                            ((char *)data) + (blocksize * i),
                                            lsn + i, b_form2)) )
      return retval;
  }
  return 0;
}

#if !defined(HAVE_GLOB_H) && defined(_WIN32)
static void Win32Glob(const char* pattern, const char* szCurPath, char ***drives, unsigned int *num_files)
{
  char szPath[MAX_PATH];
  WIN32_FIND_DATAA ffd;
  HANDLE hFind;
  BOOL bFound;

  SetCurrentDirectoryA(szCurPath);

  hFind = FindFirstFileA(pattern, &ffd);
  bFound = (hFind != INVALID_HANDLE_VALUE);
  while (bFound) {
    cdio_add_device_list(drives, ffd.cFileName, num_files);
    bFound = FindNextFileA(hFind, &ffd);
  }
  if (hFind != INVALID_HANDLE_VALUE)
    FindClose(hFind);

  hFind = FindFirstFileA("*", &ffd);
  bFound = (hFind != INVALID_HANDLE_VALUE);
  while (bFound) {
    if ( (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
         (strcmp(ffd.cFileName, ".") != 0) && (strcmp(ffd.cFileName, "..") != 0) ) {
      GetFullPathNameA(ffd.cFileName, sizeof(szPath), szPath, NULL);
      Win32Glob(pattern, szPath, drives, num_files);
      SetCurrentDirectoryA(szCurPath);
    }
    bFound = FindNextFileA(hFind, &ffd);
  }
  if (hFind != INVALID_HANDLE_VALUE)
    FindClose(hFind);
}
#endif

/**
  Return an array of strings giving possible BIN/CUE disk images.
 */
char **
cdio_get_devices_bincue (void)
{
  char **drives = NULL;
  unsigned int num_files=0;
#ifdef HAVE_GLOB_H
  unsigned int i;
  glob_t globbuf;
  globbuf.gl_offs = 0;
  glob("*.cue", GLOB_DOOFFS, NULL, &globbuf);
  for (i=0; i<globbuf.gl_pathc; i++) {
    cdio_add_device_list(&drives, globbuf.gl_pathv[i], &num_files);
  }
  globfree(&globbuf);
#elif defined(_WIN32)
  char szStartDir[MAX_PATH];
  GetCurrentDirectoryA(sizeof(szStartDir), szStartDir);
  Win32Glob("*.cue", szStartDir, &drives, &num_files);
#else
  cdio_add_device_list(&drives, DEFAULT_CDIO_DEVICE, &num_files);
#endif /*HAVE_GLOB_H*/
  cdio_add_device_list(&drives, NULL, &num_files);
  return drives;
}

/**
  Return a string containing the default CD device.
 */
char *
cdio_get_default_device_bincue(void)
{
  char **drives = cdio_get_devices_bincue();
  char *drive = (drives[0] == NULL) ? NULL : strdup(drives[0]);
  cdio_free_device_list(drives);
  return drive;
}

static bool
get_hwinfo_bincue ( const CdIo_t *p_cdio, /*out*/ cdio_hwinfo_t *hw_info)
{
  strncpy(hw_info->psz_vendor, "libcdio",
          sizeof(hw_info->psz_vendor)-1);
  hw_info->psz_vendor[sizeof(hw_info->psz_vendor)-1] = '\0';
  strncpy(hw_info->psz_model, "CDRWIN",
         sizeof(hw_info->psz_model)-1);
  hw_info->psz_model[sizeof(hw_info->psz_model)-1] = '\0';
  strncpy(hw_info->psz_revision, CDIO_VERSION,
          sizeof(hw_info->psz_revision)-1);
  hw_info->psz_revision[sizeof(hw_info->psz_revision)-1] = '\0';
  return true;

}

/**
  Return the number of tracks in the current medium.
  CDIO_INVALID_TRACK is returned on error.
*/
static track_format_t
_get_track_format_bincue(void *p_user_data, track_t i_track)
{
  const _img_private_t *p_env = p_user_data;

  if (!p_env->gen.init) return TRACK_FORMAT_ERROR;

  if (i_track > p_env->gen.i_first_track + p_env->gen.i_tracks - 1
      || i_track < p_env->gen.i_first_track)
    return TRACK_FORMAT_ERROR;

  return p_env->tocent[i_track-p_env->gen.i_first_track].track_format;
}

/**
  Return true if we have XA data (green, mode2 form1) or
  XA data (green, mode2 form2). That is track begins:
  sync - header - subheader
  12     4      -  8

  FIXME: there's gotta be a better design for this and get_track_format?
*/
static bool
_get_track_green_bincue(void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;

  if ( NULL == p_env ||
       ( i_track < p_env->gen.i_first_track
         || i_track >= p_env->gen.i_tracks + p_env->gen.i_first_track ) )
    return false;

  return p_env->tocent[i_track-p_env->gen.i_first_track].track_green;
}

/**
  Return the starting LSN track number
  i_track in obj.  Track numbers start at 1.
  The "leadout" track is specified either by
  using i_track LEADOUT_TRACK or the total tracks+1.
  False is returned if there is no track entry.
*/
static lba_t
_get_lba_track_bincue(void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;

  if (i_track == CDIO_CDROM_LEADOUT_TRACK)
    i_track = p_env->gen.i_tracks + p_env->gen.i_first_track;

  if (i_track <= p_env->gen.i_tracks + p_env->gen.i_first_track
      && i_track >= p_env->gen.i_first_track) {
    return p_env->tocent[i_track-p_env->gen.i_first_track].start_lba;
  } else
    return CDIO_INVALID_LBA;
}

/**
  Return corresponding BIN file if psz_cue_name is a cue file or NULL
  if not a CUE file.
*/
char *
cdio_is_cuefile(const char *psz_cue_name)
{
  int   i;
  char *psz_bin_name;

  if (psz_cue_name == NULL) return NULL;

  /* FIXME? Now that we have cue parsing, should we really force
     the filename extension requirement or is it enough just to
     parse the cuefile?
   */

  psz_bin_name=strdup(psz_cue_name);
  i=strlen(psz_bin_name)-strlen("cue");

  if (i>0) {
    if (psz_cue_name[i]=='c' && psz_cue_name[i+1]=='u' && psz_cue_name[i+2]=='e') {
      psz_bin_name[i++]='b'; psz_bin_name[i++]='i'; psz_bin_name[i++]='n';
      if (parse_cuefile(NULL, psz_cue_name))
        return psz_bin_name;
      else
        goto error;
    }
    else if (psz_cue_name[i]=='C' && psz_cue_name[i+1]=='U' && psz_cue_name[i+2]=='E') {
      psz_bin_name[i++]='B'; psz_bin_name[i++]='I'; psz_bin_name[i++]='N';
      if (parse_cuefile(NULL, psz_cue_name))
        return psz_bin_name;
      else
        goto error;
    }
  }
 error:
  free(psz_bin_name);
  return NULL;
}

/**
  Return corresponding CUE file if psz_bin_name is a bin file or NULL
  if not a BIN file.
*/
char *
cdio_is_binfile(const char *psz_bin_name)
{
  int   i;
  char *psz_cue_name;

  if (psz_bin_name == NULL) return NULL;

  psz_cue_name=strdup(psz_bin_name);
  i=strlen(psz_bin_name)-strlen("bin");

  if (i>0) {
    if (psz_bin_name[i]=='b' && psz_bin_name[i+1]=='i' && psz_bin_name[i+2]=='n') {
      psz_cue_name[i++]='c'; psz_cue_name[i++]='u'; psz_cue_name[i++]='e';
      return psz_cue_name;
    }
    else if (psz_bin_name[i]=='B' && psz_bin_name[i+1]=='I' && psz_bin_name[i+2]=='N') {
      psz_cue_name[i++]='C'; psz_cue_name[i++]='U'; psz_cue_name[i++]='E';
      return psz_cue_name;
    }
  }
  free(psz_cue_name);
  return NULL;
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_am_bincue (const char *psz_source_name, const char *psz_access_mode)
{
  if (psz_access_mode != NULL)
    cdio_warn ("there is only one access mode for bincue. Arg %s ignored",
               psz_access_mode);
  return cdio_open_bincue(psz_source_name);
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_bincue (const char *psz_source)
{
  char *psz_bin_name = cdio_is_cuefile(psz_source);

  if (NULL != psz_bin_name) {
    free(psz_bin_name);
    return cdio_open_cue(psz_source);
  } else {
    char *psz_cue_name = cdio_is_binfile(psz_source);
    CdIo_t *cdio = cdio_open_cue(psz_cue_name);
    free(psz_cue_name);
    return cdio;
  }
}

/**
  Close the BIN/CUE driver's FILEs, then free what every image driver
  has.
*/
static void
_free_bincue (void *p_user_data)
{
  _img_private_t *p_env = p_user_data;
  _bincue_private_t *p_bincue = bincue_private(p_env);
  int i;

  if (NULL == p_env) return;
  for (i = 0; i < p_bincue->i_files; i++)
    if (p_bincue->files[i]) cdio_stdio_destroy(p_bincue->files[i]);
  _free_image(p_user_data);
}

CdIo_t *
cdio_open_cue (const char *psz_cue_name)
{
  CdIo_t *ret;
  _img_private_t *p_data;
  char *psz_bin_name;

  cdio_funcs_t _funcs;

  memset( &_funcs, 0, sizeof(_funcs) );

  _funcs.eject_media           = _eject_media_image;
  _funcs.free                  = _free_bincue;
  _funcs.get_arg               = _get_arg_image;
  _funcs.get_cdtext            = _get_cdtext_image;
  _funcs.get_cdtext_raw        = NULL;
  _funcs.get_default_device    = cdio_get_default_device_bincue;
  _funcs.get_device_fd         = NULL;
  _funcs.get_devices           = cdio_get_devices_bincue;
  _funcs.get_disc_last_lsn     = get_disc_last_lsn_bincue;
  _funcs.get_last_session      = get_last_session_bincue;
  _funcs.get_discmode          = _get_discmode_image;
  _funcs.get_drive_cap         = _get_drive_cap_image;
  _funcs.get_first_track_num   = _get_first_track_num_image;
  _funcs.get_hwinfo            = get_hwinfo_bincue;
  _funcs.get_media_changed     = get_media_changed_image;
  _funcs.get_mcn               = _get_mcn_image;
  _funcs.get_num_tracks        = _get_num_tracks_image;
  _funcs.get_track_channels    = get_track_channels_image;
  _funcs.get_track_copy_permit = get_track_copy_permit_image;
  _funcs.get_track_format      = _get_track_format_bincue;
  _funcs.get_track_green       = _get_track_green_bincue;
  _funcs.get_track_lba         = _get_lba_track_bincue;
  _funcs.get_track_msf         = _get_track_msf_image;
  _funcs.get_track_preemphasis = get_track_preemphasis_image;
  _funcs.get_track_pregap_lba  = get_track_pregap_lba_image;
  _funcs.get_track_isrc        = get_track_isrc_image;
  _funcs.lseek                 = _lseek_bincue;
  _funcs.read                  = _read_bincue;
  _funcs.read_audio_sectors    = _read_audio_sectors_bincue;
  _funcs.read_data_sectors     = read_data_sectors_image;
  _funcs.read_mode1_sector     = _read_mode1_sector_bincue;
  _funcs.read_mode1_sectors    = _read_mode1_sectors_bincue;
  _funcs.read_mode2_sector     = _read_mode2_sector_bincue;
  _funcs.read_mode2_sectors    = _read_mode2_sectors_bincue;
  _funcs.run_mmc_cmd           =  NULL;
  _funcs.set_arg               = _set_arg_image;
  _funcs.set_speed             = cdio_generic_unimplemented_set_speed;
  _funcs.set_blocksize         = cdio_generic_unimplemented_set_blocksize;

  if (NULL == psz_cue_name) return NULL;

  p_data                 = calloc(1, sizeof (_bincue_private_t));
  if (NULL == p_data) return NULL;
  p_data->gen.init       = false;
  p_data->psz_cue_name   = NULL;

  ret = cdio_new ((void *)p_data, &_funcs);

  if (ret == NULL) {
    free(p_data);
    return NULL;
  }

  ret->driver_id = DRIVER_BINCUE;
  psz_bin_name = cdio_is_cuefile(psz_cue_name);

  if (NULL == psz_bin_name) {
    cdio_error ("source name %s is not recognized as a CUE file",
                psz_cue_name);
  }

  _set_arg_image (p_data, "cue", psz_cue_name);
  _set_arg_image (p_data, "source", psz_bin_name);
  _set_arg_image (p_data, "access-mode", "bincue");
  free(psz_bin_name);

  if (_init_bincue(p_data)) {
    return ret;
  } else {
    _free_bincue(p_data);
    free(ret);
    return NULL;
  }
}

bool
cdio_have_bincue (void)
{
  return true;
}
