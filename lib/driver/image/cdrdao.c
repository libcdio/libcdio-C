/*
  Copyright (C) 2004-2008, 2011-2012, 2014, 2017, 2025
  Rocky Bernstein <rocky@gnu.org>
    toc reading routine adapted from cuetools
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

#ifdef HAVE_LIMITS_H
#include <limits.h>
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
#ifdef HAVE_STRINGS_H
#include <strings.h>
#endif
#ifdef HAVE_GLOB_H
#include <glob.h>
#endif
#ifdef HAVE_ERRNO_H
#include <errno.h>
#endif
#ifdef HAVE_INTTYPES_H
#include <inttypes.h>
#else
#define PRId64 "lld"
#endif

#include <ctype.h>

#include <cdio/logging.h>
#include <cdio/sector.h>
#include <cdio/util.h>
#include <stdio.h>
#include <cdio/utf8.h>
#include <cdio/version.h>

#include "image.h"
#include "cdio_assert.h"
#include "_cdio_stdio.h"
#include "audio_file.h"

/* reader */

#define DEFAULT_CDIO_DEVICE "videocd.bin"
#define DEFAULT_CDIO_CDRDAO "videocd.toc"

#ifdef _WIN32
#define CDIO_FOPEN cdio_fopen_utf8
#else
#define CDIO_FOPEN fopen
#endif

#include "image_common.h"

#include "cdtext_private.h"

/* The cdrdao driver's own data: what every image driver has first (see
   image_common.h), then what is this driver's alone. */
typedef struct {
  _img_private_t img;
  internal_position_t pos;    /* where _lseek_cdrdao() left _read_cdrdao() */
  off_t         file_pos;     /* and where in the track's file that is */
  lsn_t         last_read_lsn; /* Last audio sector read, whose sub-channel
                                  cdio_audio_read_subchannel() returns */
} _cdrdao_private_t;

/* The cdrdao driver's own part of @p_env, which is the start of it. */
static inline _cdrdao_private_t *
cdrdao_private(_img_private_t *p_env)
{
  return (_cdrdao_private_t *) p_env;
}

static lsn_t get_disc_last_lsn_cdrdao (void *p_user_data);
static bool parse_tocfile (_img_private_t *cd, const char *p_toc_name);


static bool
check_track_is_blocksize_multiple(const char *psz_fname,
				  track_t i_track, off_t i_size,
				  uint16_t i_blocksize)
{
  if (i_size % i_blocksize) {
    cdio_info ("image %s track %d size (%" PRId64 ") not a multiple"
	       " of the blocksize (%ld)",
	       psz_fname ? psz_fname : "unknown??", i_track, (int64_t)i_size,
	       (long int) i_blocksize);
    if (i_size % M2RAW_SECTOR_SIZE == 0)
      cdio_info ("this may be a 2336-type disc image");
    else if (i_size % CDIO_CD_FRAMESIZE_RAW == 0)
      cdio_info ("this may be a 2352-type disc image");
    return false;
  }
  return true;
}


/**
  Initialize image structures.
 */
static bool
_init_cdrdao (_img_private_t *env)
{
  lsn_t lead_lsn;

  if (env->gen.init)
    return false;

  /* Have to set init before calling get_disc_last_lsn_cdrdao() or we will
     get into infinite recursion calling passing right here.
   */
  env->gen.init          = true;
  env->gen.i_first_track = 1;
  env->psz_mcn           = NULL;
  env->disc_mode         = CDIO_DISC_MODE_NO_INFO;

  /* Read in TOC sheet. */
  if ( !parse_tocfile(env, env->psz_cue_name) ) return false;

  lead_lsn = get_disc_last_lsn_cdrdao( (_img_private_t *) env);

  if (-1 == lead_lsn)
    return false;

  /* Fake out leadout track and sector count for last track*/
  cdio_lsn_to_msf (lead_lsn, &env->tocent[env->gen.i_tracks].start_msf);
  env->tocent[env->gen.i_tracks].start_lba = cdio_lsn_to_lba(lead_lsn);
  env->tocent[env->gen.i_tracks-env->gen.i_first_track].sec_count =
    cdio_lsn_to_lba(lead_lsn - env->tocent[env->gen.i_tracks-1].start_lba);

  return true;
}

/* The samples of a CD are little-endian: swap those of a file that has
   them the other way round. */
static void
swap_samples (uint8_t *p, size_t size)
{
  size_t i;

  for (i = 0; i + 1 < size; i += 2) {
    const uint8_t tmp = p[i];
    p[i] = p[i+1];
    p[i+1] = tmp;
  }
}

/**
  Reads into buf the next size bytes.
  Returns -1 on error.
  Would be libc's seek() but we have to adjust for the extra track header
  information in each sector.
*/
static off_t
_lseek_cdrdao (void *user_data, off_t offset, int whence)
{
  _img_private_t *env = user_data;
  _cdrdao_private_t *p_cdrdao = cdrdao_private(env);

  /* real_offset is the real byte offset inside the disk image
     The number below was determined empirically. I'm guessing
     the 1st 24 bytes of a bin file are used for something.
  */
  off_t real_offset=0;

  unsigned int i;

  p_cdrdao->pos.lba = 0;
  for (i=0; i<env->gen.i_tracks; i++) {
    track_info_t  *this_track=&(env->tocent[i]);
    const off_t track_size =
      (off_t) this_track->sec_count * this_track->datasize;

    p_cdrdao->pos.index = i;
    /* Where a track ends the next one starts, but for the last. */
    if (track_size > offset
	|| (track_size == offset && i + 1 == env->gen.i_tracks)) {
      int blocks            = (int) (offset / this_track->datasize);
      int rem               = (int) (offset % this_track->datasize);
      off_t block_offset    = (off_t) blocks * this_track->blocksize;

      /* Each track has its place in a file of its own. */
      if (this_track->data_lba)
	real_offset = this_track->offset
	  + (off_t) (this_track->start_lba - this_track->data_lba)
	  * this_track->blocksize;
      real_offset          += block_offset + rem;
      p_cdrdao->pos.buff_offset = rem;
      p_cdrdao->pos.lba        += (lba_t)blocks;
      break;
    }
    real_offset   += (off_t) this_track->sec_count*this_track->blocksize;
    offset        -= track_size;
    p_cdrdao->pos.lba += this_track->sec_count;
  }

  if (i==env->gen.i_tracks) {
    cdio_warn ("seeking outside range of disk image");
    return -1;
  } else {
    real_offset += env->tocent[i].datastart;
    p_cdrdao->file_pos = real_offset;
    return cdio_stream_seek(env->tocent[i].data_source, real_offset, whence);
  }
}

/* Read the next size bytes, up to a sector, of the track's file. */
static ssize_t
_read_file_cdrdao (_cdrdao_private_t *p_cdrdao, const track_info_t *this_track,
		   char *buf, size_t size)
{
  const size_t odd = p_cdrdao->file_pos & 1;
  uint8_t samples[CDIO_CD_FRAMESIZE_RAW + 2];
  ssize_t got;

  if (!this_track->big_endian) {
    got = cdio_stream_read(this_track->data_source, buf, size, 1);
  } else {
    /* Whole samples, and of those the bytes asked for. */
    if (odd && 0 != cdio_stream_seek(this_track->data_source,
				     p_cdrdao->file_pos - 1, SEEK_SET))
      return 0;
    got = cdio_stream_read(this_track->data_source, samples,
			   (odd + size + 1) & ~(size_t) 1, 1);
    if (got <= (ssize_t) odd)
      return 0;
    swap_samples(samples, (size_t) got);
    got -= (ssize_t) odd;
    if (got > (ssize_t) size)
      got = (ssize_t) size;
    memcpy(buf, samples + odd, (size_t) got);
    if (0 != cdio_stream_seek(this_track->data_source,
			      p_cdrdao->file_pos + got, SEEK_SET))
      return 0;
  }
  p_cdrdao->file_pos += got;
  return got;
}

/**
  Reads into buf the next size bytes.
  Returns -1 on error.
  FIXME:
   At present we assume a read doesn't cross sector or track
   boundaries.
*/
static ssize_t
_read_cdrdao (void *user_data, void *data, size_t size)
{
  _img_private_t *env = user_data;
  _cdrdao_private_t *p_cdrdao = cdrdao_private(env);
  char buf[CDIO_CD_FRAMESIZE_RAW] = { 0, };
  char *p = data;
  ssize_t final_size=0;
  ssize_t this_size;
  track_info_t  *this_track=&(env->tocent[p_cdrdao->pos.index]);
  ssize_t skip_size = this_track->datastart + this_track->endsize;

  while (size > 0) {
    int rem = (int) (this_track->datasize - p_cdrdao->pos.buff_offset);
    /* Nothing left of this sector to read. */
    if (rem <= 0)
      break;
    if (size <= (size_t) rem) {
      this_size = _read_file_cdrdao(p_cdrdao, this_track, buf, size);
      final_size += this_size;
      memcpy (p, buf, this_size);
      break;
    }

    /* Finish off reading this sector. */
    cdio_warn ("Reading across block boundaries not finished");

    size -= rem;
    this_size = _read_file_cdrdao(p_cdrdao, this_track, buf, rem);
    final_size += this_size;
    memcpy (p, buf, this_size);
    p += this_size;
    _read_file_cdrdao(p_cdrdao, this_track, buf, rem);

    /* Skip over stuff at end of this sector and the beginning of the next.
     */
    _read_file_cdrdao(p_cdrdao, this_track, buf, skip_size);

    /* Get ready to read another sector. */
    p_cdrdao->pos.buff_offset=0;
    p_cdrdao->pos.lba++;

    /* Have gone into next track. pos.lba counts sectors from the
       start of the image, from 0, while start_lba includes the
       pregap. The entry after the last track's is the lead-out, which
       holds no data: stay in the last track. */
    if (p_cdrdao->pos.index + 1 < env->gen.i_tracks
        && cdio_lsn_to_lba(p_cdrdao->pos.lba)
           >= env->tocent[p_cdrdao->pos.index+1].start_lba) {
      p_cdrdao->pos.index++;
      this_track=&(env->tocent[p_cdrdao->pos.index]);
      skip_size = this_track->datastart + this_track->endsize;
    }
  }
  return final_size;
}

/**
   Return the size of the CD in logical block address (LBA) units.

   FIXME: this assumes there is only one source for data or
   one track of silence.
 */
static lsn_t
get_disc_last_lsn_cdrdao (void *p_user_data)
{
  _img_private_t *p_env = p_user_data;
  track_t i_leadout = p_env->gen.i_tracks;
  uint16_t i_blocksize  = p_env->tocent[i_leadout-1].blocksize;
  off_t i_size;

  if (p_env->tocent[i_leadout-1].sec_count) {
    i_size = p_env->tocent[i_leadout-1].sec_count;
  } else {
      if (NULL == p_env->tocent[i_leadout-1].data_source) {
	  if (!p_env->tocent[i_leadout-1].silence) {
	      cdio_warn ("Data source for image %s is null",
			 p_env->gen.source_name);
	      return -1;
	  }
	  /* FIXME: this is only correct if there is one
	     track of silence. */
	  i_size = p_env->tocent[i_leadout-1].silence;
      } else {
	  i_size = cdio_stream_stat(p_env->tocent[i_leadout-1].data_source)
	      - p_env->tocent[i_leadout-1].offset;
      }
    if (i_size < 0) {
      cdio_error ("Disc data size too small for track specification in image %s",
		  p_env->gen.source_name);
      return (lsn_t)i_size;
    }
    if (check_track_is_blocksize_multiple(p_env->tocent[i_leadout-1].filename,
					  i_leadout-1, i_size, i_blocksize)) {
      i_size /= i_blocksize;
    } else {
      /* Round up */
      i_size = (i_size / i_blocksize) + 1;
    }
    /* That is from where the file's data begins, not the track. (Test
       images may have a track that starts after the file's end.) */
    if (p_env->tocent[i_leadout-1].data_lba
	&& p_env->tocent[i_leadout-1].data_lba + i_size
	   > p_env->tocent[i_leadout-1].start_lba)
      i_size += p_env->tocent[i_leadout-1].data_lba
	- p_env->tocent[i_leadout-1].start_lba;
  }

  i_size += p_env->tocent[i_leadout-1].start_lba;
  i_size -= CDIO_PREGAP_SECTORS;

  return (lsn_t)i_size;
}

#define MAXLINE 512
#define UNIMPLIMENTED_MSG \
  cdio_log(log_level, "%s line %d: unimplemented keyword: %s",  \
	   psz_cue_name, i_line, psz_keyword)


/* Free the file a track read so far, when FILE or DATAFILE is given
   again for the same track */
static void
free_track_file(track_info_t *p_tocent)
{
  free(p_tocent->filename);
  p_tocent->filename = NULL;
  if (p_tocent->data_source) {
    cdio_stdio_destroy(p_tocent->data_source);
    p_tocent->data_source = NULL;
  }
}

/*!
  Skips a "{ ... }" block that the TOC file parser doesn't keep, such as
  the binary CD-TEXT data cdrdao writes (SIZE_INFO { 0, 1, ... }), which
  may span lines.  Called with the text where the block may start, then
  with each following line until it returns false, when the block's closing
  brace has been reached.  The opening brace may be on a later line than
  the keyword.
*/
static bool
skip_block (const char *psz_text, unsigned int *pi_nest)
{
  for (; psz_text && *psz_text; psz_text++) {
    if ('{' == *psz_text)
      (*pi_nest)++;
    else if ('}' == *psz_text && *pi_nest > 0 && 0 == --(*pi_nest))
      return false;
  }
  return true;
}

/* Where the data of track i_track, counted from 0, begins: where the
   track before it ends. */
static lba_t
track_data_lba (_img_private_t *cd, int i_track)
{
  track_info_t *prev;

  if (0 == i_track)
    return CDIO_PREGAP_SECTORS;
  prev = &cd->tocent[i_track-1];
  if (0 == prev->sec_count && prev->data_source) {
    /* No length: the previous track takes up the rest of its file */
    const off_t i_size = cdio_stream_stat(prev->data_source) - prev->offset;

    check_track_is_blocksize_multiple(prev->filename, i_track-1, i_size,
				      prev->blocksize);
    prev->sec_count = (int) ((prev->data_lba ? prev->data_lba
			      : prev->start_lba)
			     + (lba_t) (i_size / prev->blocksize)
			     - prev->start_lba);
  }
  return prev->start_lba + prev->sec_count;
}

/* cdrdao has raw audio big-endian, in a FILE and, as it writes audio with
   sub-channel data, in a DATAFILE. A WAVE file is little-endian. */
static void
set_byte_order (track_info_t *p_track)
{
  char header[12];

  p_track->big_endian = TRACK_FORMAT_AUDIO == p_track->track_format
    && p_track->blocksize >= CDIO_CD_FRAMESIZE_RAW;
  if (p_track->big_endian
      && sizeof(header) == cdio_stream_read (p_track->data_source, header,
					     sizeof(header), 1)
      && 0 == memcmp (header, "RIFF", 4)
      && 0 == memcmp (header + 8, "WAVE", 4))
    p_track->big_endian = false;
}

/* Open p_track's FILE: an audio track's may be a WAVE file, or one that a
   decoder of the program's reads; else it is the sectors as they are.
   Audio that is neither would be read as noise, so it is refused. */
static bool
open_track_file (track_info_t *p_track, cdio_log_level_t log_level)
{
  if (TRACK_FORMAT_AUDIO == p_track->track_format
      && CDIO_CD_FRAMESIZE_RAW == p_track->blocksize) {
    const char *psz_format;

    switch (cdio_open_audio_file (p_track->filename, &p_track->data_source,
				  log_level)) {
    case CDIO_AUDIO_OPENED:
      p_track->big_endian = false;
      return true;
    case CDIO_AUDIO_NOT_MINE:
      break;
    default:
      return false;
    }
    psz_format = cdio_audio_file_format (p_track->filename);
    if (psz_format && 0 == strcmp (psz_format, "WAVE")) {
      cdio_log (log_level, "%s: %s", p_track->filename,
		cdio_why_not_wave (p_track->filename));
      return false;
    } else if (psz_format) {
      cdio_log (log_level, "%s: there is no decoder for %s files",
		p_track->filename, psz_format);
      return false;
    }
  }
  p_track->data_source = cdio_stdio_new (p_track->filename);
  if (NULL == p_track->data_source)
    return false;
  set_byte_order (p_track);
  return true;
}

/* Place track i_track, whose data is i_start sectors into its FILE. */
static void
place_file_track (_img_private_t *cd, int i_track, lba_t i_start)
{
  track_info_t *p_track = &cd->tocent[i_track];
  int i_first = i_track;	/* the first track of this file */

  while (i_first > 0 && p_track->filename && cd->tocent[i_first-1].filename
	 && 0 == strcmp(cd->tocent[i_first-1].filename, p_track->filename))
    i_first--;

  if (0 == i_first || i_first < i_track) {
    /* One file for these tracks: they are as far from each other on the
       disc as in the file. */
    lba_t i_file = 0;		/* where in the file data_lba is */

    p_track->data_lba = CDIO_PREGAP_SECTORS;
    if (i_first < i_track) {
      const track_info_t *p_first = &cd->tocent[i_first];
      if (p_first->blocksize)
	i_file = (lba_t) (p_first->offset / p_first->blocksize);
      p_track->data_lba = p_first->data_lba;
    }
    p_track->offset    = (off_t) i_file * p_track->blocksize;
    p_track->start_lba = p_track->data_lba + i_start - i_file;
    /* A track without a length goes on to the next one. */
    if (i_first < i_track && 0 == p_track[-1].sec_count
	&& p_track->start_lba > p_track[-1].start_lba)
      p_track[-1].sec_count = p_track->start_lba - p_track[-1].start_lba;
  } else {
    /* A file of its own: it comes after the track before. */
    p_track->offset    = (off_t) i_start * p_track->blocksize;
    p_track->start_lba = track_data_lba (cd, i_track);
    p_track->data_lba  = p_track->start_lba;
  }
  cdio_lba_to_msf(p_track->start_lba, &p_track->start_msf);
}

static bool
parse_tocfile (_img_private_t *cd, const char *psz_cue_name)
{
  /* The below declarations may be common in other image-parse routines. */
  FILE        *fp;
  char         psz_line[MAXLINE];   /* text of current line read in file fp. */
  unsigned int i_line=0;            /* line number in file of psz_line. */
  int          i_track = -1;        /* Position in tocent. Same as
				       cd->gen.i_tracks - 1 */
  char *psz_keyword, *psz_field, *psz_cue_name_dup;
  cdio_log_level_t log_level = (cd) ? CDIO_LOG_WARN : CDIO_LOG_INFO ;
  cdtext_field_t cdtext_key;

  /* The below declaration(s) may be unique to this image-parse routine. */
  unsigned int i_cdtext_nest = 0;
  bool b_skipping = false;          /* inside a block being skipped */
  unsigned int i_skip_nest = 0;     /* its braces opened so far */
  char *saveptr;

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
    cd->gen.b_cdtext_error = false;
  }

  while (fgets(psz_line, MAXLINE, fp)) {

    i_line++;

    /* strip comment from line */
    /* todo: // in quoted strings? */
    /* //comment */
    if ((psz_field = strstr (psz_line, "//")))
      *psz_field = '\0';

    /* The rest of a block being skipped (see skip_block()) */
    if (b_skipping) {
      b_skipping = skip_block (psz_line, &i_skip_nest);
      continue;
    }

    saveptr = NULL;
    if ((psz_keyword = strtok_r(psz_line, " \t\n\r", &saveptr))) {
      /* CATALOG "ddddddddddddd" */
      if (0 == strcmp ("CATALOG", psz_keyword)) {
	if (-1 == i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, "\"\t\n\r", &saveptr))) {
	    if (13 != strlen(psz_field)) {
	      cdio_log(log_level,
		       "%s line %d after word CATALOG:",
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
			     "Character \"%c\" at position %i of token \"%s\""
			     " is not all digits.",
			     psz_field[j], j+1, psz_field);
		    goto err_exit;
		}
	      }
	      if (NULL != cd) {
		free(cd->psz_mcn);
		cd->psz_mcn = strdup (psz_field);
	      }
	    }
	  } else {
	    cdio_log(log_level,
		     "%s line %d after word CATALOG:",
		     psz_cue_name, i_line);
	    cdio_log(log_level, "Expecting 13 digits; nothing seen.");
	    goto err_exit;
	  }
	} else {
	  goto err_exit;
	}

	/* CD_DA | CD_ROM | CD_ROM_XA */
      } else if (0 == strcmp ("CD_DA", psz_keyword)) {
	if (-1 == i_track) {
	  if (NULL != cd)
	    cd->disc_mode = CDIO_DISC_MODE_CD_DA;
	} else {
	  goto not_in_global_section;
	}
      } else if (0 == strcmp ("CD_ROM", psz_keyword)) {
	if (-1 == i_track) {
	  if (NULL != cd)
	    cd->disc_mode = CDIO_DISC_MODE_CD_DATA;
	} else {
	  goto not_in_global_section;
	}

      } else if (0 == strcmp ("CD_ROM_XA", psz_keyword)) {
	if (-1 == i_track) {
	  if (NULL != cd)
	    cd->disc_mode = CDIO_DISC_MODE_CD_XA;
	} else {
	  goto not_in_global_section;
	}

	/* TRACK <track-mode> [<sub-channel-mode>] */
      } else if (0 == strcmp ("TRACK", psz_keyword)) {
        if (i_track >= CDIO_CD_MAX_TRACKS - 1) {
	  cdio_log(log_level,
		   "%s line %d:",
		   psz_cue_name, i_line);
	  cdio_log(log_level, "Maximum number of tracks %d exceeded.", CDIO_CD_MAX_TRACKS);
	  goto err_exit;

	}
	i_track++;
	if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	  if (0 == strcmp ("AUDIO", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_AUDIO;
	      cd->tocent[i_track].blocksize    = CDIO_CD_FRAMESIZE_RAW;
	      cd->tocent[i_track].datasize     = CDIO_CD_FRAMESIZE_RAW;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE1", psz_field)) {
	    if (NULL != cd) {
	      /* 2048 bytes of user data per sector */
	      cd->tocent[i_track].track_format = TRACK_FORMAT_DATA;
	      cd->tocent[i_track].blocksize    = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].datasize     = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE1_RAW", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_DATA;
	      cd->tocent[i_track].blocksize = CDIO_CD_FRAMESIZE_RAW;
	      cd->tocent[i_track].datastart = CDIO_CD_SYNC_SIZE
		+ CDIO_CD_HEADER_SIZE;
	      cd->tocent[i_track].datasize  = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].endsize   = CDIO_CD_EDC_SIZE
		+ CDIO_CD_M1F1_ZERO_SIZE + CDIO_CD_ECC_SIZE;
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
	  } else if (0 == strcmp ("MODE2", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_XA;
	      /* 2336 bytes per sector: the sector without sync and header */
	      cd->tocent[i_track].blocksize    = M2RAW_SECTOR_SIZE;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].datasize     = M2RAW_SECTOR_SIZE;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE2_FORM1", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_XA;
	      /* 2048 bytes of user data per sector */
	      cd->tocent[i_track].blocksize    = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].datasize     = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE2_FORM2", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_XA;
	      /* 2324 bytes of user data per sector */
	      cd->tocent[i_track].blocksize    = M2F2_SECTOR_SIZE;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].datasize     = M2F2_SECTOR_SIZE;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE2_FORM_MIX", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_XA;
	      /* 2336 bytes per sector, as MODE2, with the sub-header saying
		 whether a sector is form 1 or form 2 */
	      cd->tocent[i_track].blocksize    = M2RAW_SECTOR_SIZE;
	      cd->tocent[i_track].datastart    = 0;
	      cd->tocent[i_track].datasize     = M2RAW_SECTOR_SIZE;
	      cd->tocent[i_track].track_green  = true;
	      cd->tocent[i_track].endsize      = 0;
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
	  } else if (0 == strcmp ("MODE2_RAW", psz_field)) {
	    if (NULL != cd) {
	      cd->tocent[i_track].track_format = TRACK_FORMAT_XA;
	      cd->tocent[i_track].blocksize    = CDIO_CD_FRAMESIZE_RAW;
	      cd->tocent[i_track].datastart    = CDIO_CD_SYNC_SIZE +
		CDIO_CD_HEADER_SIZE + CDIO_CD_SUBHEADER_SIZE;
	      cd->tocent[i_track].datasize     = CDIO_CD_FRAMESIZE;
	      cd->tocent[i_track].track_green  = true;
	      cd->tocent[i_track].endsize      = CDIO_CD_XA_TAIL;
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
	    cdio_log(log_level, "%s line %d after TRACK:",
		     psz_cue_name, i_line);
	    cdio_log(log_level, "'%s' not a valid mode.", psz_field);
	    goto err_exit;
	  }
	  } else {
	    cdio_log(log_level, "%s line %d after word TRACK:",
	             psz_cue_name, i_line);
	    cdio_log(log_level, "Expecting a track mode, got nothing.");
	    goto err_exit;
	  }
	if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	  /* <sub-channel-mode>: 96 bytes follow each sector in the file */
	  image_subchannel_t subchannel;
	  if (0 == strcmp ("RW", psz_field))
	    subchannel = IMAGE_SUBCHANNEL_RW;
	  else if (0 == strcmp ("RW_RAW", psz_field))
	    subchannel = IMAGE_SUBCHANNEL_RW_RAW;
	  else {
	    cdio_log(log_level, "%s line %d after TRACK:",
		     psz_cue_name, i_line);
	    cdio_log(log_level, "'%s' not a valid sub-channel mode.",
		     psz_field);
	    goto err_exit;
	  }
	  if (NULL != cd) {
	    cd->tocent[i_track].subchannel = subchannel;
	    cd->tocent[i_track].endsize   += CDIO_CD_FRAMESIZE_SUB;
	    cd->tocent[i_track].blocksize += CDIO_CD_FRAMESIZE_SUB;
	  }
	}
	if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	  goto format_error;
	}

	/* track flags */
	/* [NO] COPY | [NO] PRE_EMPHASIS */
      } else if (0 == strcmp ("NO", psz_keyword)) {
	if (i_track < 0)
	  goto not_in_global_section;
	if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	  if (0 == strcmp ("COPY", psz_field)) {
	    if (NULL != cd)
	      cd->tocent[i_track].flags &= ~CDIO_TRACK_FLAG_COPY_PERMITTED;

	  } else if (0 == strcmp ("PRE_EMPHASIS", psz_field))
	    if (NULL != cd) {
	      cd->tocent[i_track].flags &= ~CDIO_TRACK_FLAG_PRE_EMPHASIS;
	    }
	} else {
	  goto format_error;
	}
	if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	  goto format_error;
	}
      } else if (0 == strcmp ("COPY", psz_keyword)) {
	if (NULL != cd && i_track >= 0)
	  cd->tocent[i_track].flags |= CDIO_TRACK_FLAG_COPY_PERMITTED;
      } else if (0 == strcmp ("PRE_EMPHASIS", psz_keyword)) {
	if (NULL != cd && i_track >= 0)
	  cd->tocent[i_track].flags |= CDIO_TRACK_FLAG_PRE_EMPHASIS;
	/* TWO_CHANNEL_AUDIO */
      } else if (0 == strcmp ("TWO_CHANNEL_AUDIO", psz_keyword)) {
	if (NULL != cd && i_track >= 0)
	  cd->tocent[i_track].flags &= ~CDIO_TRACK_FLAG_FOUR_CHANNEL_AUDIO;
	/* FOUR_CHANNEL_AUDIO */
      } else if (0 == strcmp ("FOUR_CHANNEL_AUDIO", psz_keyword)) {
	if (NULL != cd && i_track >= 0)
	  cd->tocent[i_track].flags |= CDIO_TRACK_FLAG_FOUR_CHANNEL_AUDIO;

	/* ISRC "CCOOOYYSSSSS" */
      } else if (0 == strcmp ("ISRC", psz_keyword)) {
	if (i_track < 0)
	  goto not_in_global_section;
	if (NULL != (psz_field = strtok_r(NULL, "\"\t\n\r", &saveptr))) {
	  if (NULL != cd) {
	    free(cd->tocent[i_track].isrc);
	    cd->tocent[i_track].isrc = strdup(psz_field);
	  }
	} else {
	  goto format_error;
	}

	/* SILENCE <length> */
      } else if (0 == strcmp ("SILENCE", psz_keyword)) {
	if (i_track < 0)
	  goto not_in_global_section;
        if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	      lba_t lba = cdio_mmssff_to_lba (psz_field);
	      if (CDIO_INVALID_LBA == lba) {
		cdio_log(log_level, "%s line %d: invalid MSF string %s",
			 psz_cue_name, i_line, psz_field);
		goto err_exit;
	      }
	      if (NULL != cd)
		  cd->tocent[i_track].silence = lba;
	  } else {
	      goto format_error;
	  }
	  cdio_log(log_level, "%s line %d: SILENCE not fully implemented",
		   psz_cue_name, i_line);

	/* ZERO <length> */
      } else if (0 == strcmp ("ZERO", psz_keyword)) {
	UNIMPLIMENTED_MSG;

	/* [FILE|AUDIOFILE] "<filename>" [SWAP] <start-msf> [<length-msf>] */
      } else if (0 == strcmp ("FILE", psz_keyword)
		 || 0 == strcmp ("AUDIOFILE", psz_keyword)) {
	if (0 <= i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, "\"\t\n\r", &saveptr))) {
	    /* Handle "<filename>" */
	    char *psz_dirname = cdio_dirname(psz_cue_name);
	    char *psz_filename = cdio_abspath(psz_dirname, psz_field);
	    free(psz_dirname);
	    if (cd) {
	      free_track_file(&cd->tocent[i_track]);
	      cd->tocent[i_track].filename = strdup (psz_filename);
	      /* To do: do something about reusing existing files. */
	      if (!open_track_file (&cd->tocent[i_track], log_level)) {
		cdio_log (log_level,
			  "%s line %d: can't open file `%s' for reading",
			   psz_cue_name, i_line, psz_field);
		free(psz_filename);
		goto err_exit;
	      }
	    } else {
	      CdioDataSource_t *s = cdio_stdio_new (psz_filename);
	      if (!s) {
		cdio_log (log_level,
			  "%s line %d: can't open file `%s' for reading",
			  psz_cue_name, i_line, psz_field);
		free(psz_filename);
		goto err_exit;
	      }
	      cdio_stdio_destroy (s);
	    }
	    free(psz_filename);
	  }

	  psz_field = strtok_r(NULL, " \t\n\r", &saveptr);
	  if (NULL != psz_field && 0 == strcmp ("SWAP", psz_field)) {
	    /* The other byte order than cdrdao's own: little-endian */
	    if (cd)
	      cd->tocent[i_track].big_endian = false;
	    psz_field = strtok_r(NULL, " \t\n\r", &saveptr);
	  }
	  if (NULL != psz_field) {
	    /* Handle <start-msf> */
	    const lba_t i_start = cdio_mmssff_to_lba (psz_field);
	    if (CDIO_INVALID_LBA == i_start) {
	      cdio_log(log_level, "%s line %d: invalid MSF string %s",
		       psz_cue_name, i_line, psz_field);
	      goto err_exit;
	    }

	    if (NULL != cd)
	      place_file_track (cd, i_track, i_start);
	  }
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    /* Handle <length-msf> */
	    lba_t lba = cdio_mmssff_to_lba (psz_field);
	    if (CDIO_INVALID_LBA == lba) {
	      cdio_log(log_level, "%s line %d: invalid MSF string %s",
		       psz_cue_name, i_line, psz_field);
	      goto err_exit;
	    }
	    if (cd) {
	      off_t i_size = cdio_stream_stat(cd->tocent[i_track].data_source)
		- cd->tocent[i_track].offset;
	      if (lba) {
		if ( ((off_t) lba * cd->tocent[i_track].blocksize) > i_size) {
		  cdio_log(log_level,
			   "%s line %d: MSF length %s exceeds end of file",
			   psz_cue_name, i_line, psz_field);
		  goto err_exit;
		}
	      } else {
		lba = (lba_t) (i_size / cd->tocent[i_track].blocksize);
	      }
	      cd->tocent[i_track].sec_count = lba;
	    }
	  }
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    goto format_error;
	  }
	} else {
	  goto not_in_global_section;
	}

	/* DATAFILE "<filename>" [#byte-offset] [<length>] */
      } else if (0 == strcmp ("DATAFILE", psz_keyword)) {
	if (0 <= i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, "\"\t\n\r", &saveptr))) {
	    /* Handle <filename> */
	    char *psz_dirname = cdio_dirname(psz_cue_name);
	    char *psz_filename = cdio_abspath(psz_dirname, psz_field);
	    if (cd) {
	      free_track_file(&cd->tocent[i_track]);
	      cd->tocent[i_track].filename = strdup(psz_filename);
	      /* To do: do something about reusing existing files. */
	      if (!(cd->tocent[i_track].data_source = cdio_stdio_new (psz_filename))) {
		cdio_log (log_level,
			  "%s line %d: can't open file `%s' for reading",
			  psz_cue_name, i_line, psz_field);
		free(psz_filename);
		free(psz_dirname);
		goto err_exit;
	      }
	      set_byte_order (&cd->tocent[i_track]);
	    } else {
	      CdioDataSource_t *s = cdio_stdio_new (psz_filename);
	      if (!s) {
		cdio_log (log_level,
			  "%s line %d: can't open file `%s' for reading",
			  psz_cue_name, i_line, psz_field);
		free(psz_filename);
		free(psz_dirname);
		goto err_exit;
	      }
	      cdio_stdio_destroy (s);
	    }
	    free(psz_filename);
	    free(psz_dirname);
	  }

	  psz_field = strtok_r(NULL, " \t\n\r", &saveptr);
	  if (psz_field) {
	    /* Handle optional #byte-offset */
	    if ( psz_field[0] == '#') {
	      long int offset;
	      psz_field++;
	      errno = 0;
	      offset = strtol(psz_field, (char **)NULL, 10);
	      if ( (LONG_MIN == offset || LONG_MAX == offset)
		   && 0 != errno ) {
		cdio_log (log_level,
			  "%s line %d: can't convert `%s' to byte offset",
			  psz_cue_name, i_line, psz_field);
		goto err_exit;
	      } else {
		if (NULL != cd) {
		  cd->tocent[i_track].offset = offset;
		}
	      }
	      psz_field = strtok_r(NULL, " \t\n\r", &saveptr);
	    }
	  }
	  if (psz_field) {
	    /* Handle <length> */
	    lba_t lba = cdio_mmssff_to_lba (psz_field);
	    if (CDIO_INVALID_LBA == lba) {
	      cdio_log(log_level, "%s line %d: invalid MSF string %s",
		       psz_cue_name, i_line, psz_field);
	      goto err_exit;
	    }
	    if (cd)
	      cd->tocent[i_track].sec_count = lba;
	  }
	  if (cd) {
	    cd->tocent[i_track].start_lba = track_data_lba (cd, i_track);
	    cd->tocent[i_track].data_lba = cd->tocent[i_track].start_lba;
	    cdio_lba_to_msf(cd->tocent[i_track].start_lba,
			    &(cd->tocent[i_track].start_msf));
	  }

	} else {
	  goto not_in_global_section;
	}

	/* FIFO "<fifo path>" [<length>] */
      } else if (0 == strcmp ("FIFO", psz_keyword)) {
	goto unimplimented_error;

	/* START MM:SS:FF */
      } else if (0 == strcmp ("START", psz_keyword)) {
	if (0 <= i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    /* todo: line is too long! */
	    lba_t lba = cdio_mmssff_to_lba (psz_field);
	    if (CDIO_INVALID_LBA == lba) {
	      cdio_log(log_level, "%s line %d: invalid MSF string %s",
		       psz_cue_name, i_line, psz_field);
	      goto err_exit;
	    }
	    if (NULL != cd) {
	      cd->tocent[i_track].pregap = cd->tocent[i_track].start_lba;
	      cd->tocent[i_track].start_lba += lba;
	      cdio_lba_to_msf(cd->tocent[i_track].start_lba,
			      &(cd->tocent[i_track].start_msf));
	      /* Unknown lengths stay unknown */
	      if (cd->tocent[i_track].sec_count)
		cd->tocent[i_track].sec_count -= lba;
	    }
	  }

	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    goto format_error;
	  }
	} else {
	  goto not_in_global_section;
	}

	/* PREGAP MM:SS:FF */
      } else if (0 == strcmp ("PREGAP", psz_keyword)) {
	if (0 <= i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    lba_t lba = cdio_mmssff_to_lba (psz_field);
	    if (CDIO_INVALID_LBA == lba) {
	      cdio_log(log_level, "%s line %d: invalid MSF string %s",
		       psz_cue_name, i_line, psz_field);
	      goto err_exit;
	    }
	    if (NULL != cd)
	      cd->tocent[i_track].pregap = lba;
	  } else {
	    goto format_error;
	  }
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    goto format_error;
	  }
	} else {
	  goto not_in_global_section;
	}

	  /* INDEX MM:SS:FF */
      } else if (0 == strcmp ("INDEX", psz_keyword)) {
	if (0 <= i_track) {
	  if (NULL != (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
	    if (NULL != cd) {
#if 0
	      if (1 == cd->tocent[i_track+1].nindex) {
		cd->tocent[i_track+1].indexes[1] = cd->tocent[i_track+1].indexes[0];
		cd->tocent[i_track+1].nindex++;
	      }
	      cd->tocent[i_track+1].indexes[cd->tocent[i_track+1].nindex++] =
		cdio_mmssff_to_lba (psz_field) + cd->tocent[i_track+1].indexes[0];
#else
	      ;

#endif
	    }
	  } else {
	    goto format_error;
	  }
	  if (NULL != strtok_r(NULL, " \t\n\r", &saveptr)) {
	    goto format_error;
	  }
	}  else {
	  goto not_in_global_section;
	}

  /* CD_TEXT { ... } */
  /* todo: opening { must be on same line as CD_TEXT */
      } else if (0 == strcmp ("CD_TEXT", psz_keyword)) {
        if (NULL == (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
          goto format_error;
        }
        if ( 0 == strcmp( "{", psz_field ) ) {
          i_cdtext_nest++;
        } else {
          cdio_log (log_level,
              "%s line %d: expecting '{'", psz_cue_name, i_line);
          goto err_exit;
        }

      /* LANGUAGE_MAP { 0: 9 ... }, and the binary CD-TEXT data that cdrdao
         writes, SIZE_INFO { 0, 1, ... } and TOC_INFO1/2 { ... }, possibly
         over several lines.  None of it is kept: the language mapping is
         not implemented (all CD-TEXT is taken as English), and the binary
         items are derived from the others or have nowhere to go. */
      } else if (0 == strcmp ("LANGUAGE_MAP", psz_keyword)
                 || 0 == strcmp ("SIZE_INFO", psz_keyword)
                 || 0 == strcmp ("TOC_INFO1", psz_keyword)
                 || 0 == strcmp ("TOC_INFO2", psz_keyword)) {
        i_skip_nest = 0;
        b_skipping = skip_block (saveptr, &i_skip_nest);
      } else if (0 == strcmp ("LANGUAGE", psz_keyword)) {
        /* Language number */
        if (NULL == (psz_field = strtok_r(NULL, " \t\n\r", &saveptr))) {
          goto format_error;
        }
        if ( 0 == strcmp( "{", psz_field ) ) {
          i_cdtext_nest++;
        }
      } else if (0 == strcmp ("{", psz_keyword)) {
        i_cdtext_nest++;
      } else if (0 == strcmp ("}", psz_keyword)) {
        if (i_cdtext_nest > 0) i_cdtext_nest--;
      } else if ( CDTEXT_FIELD_INVALID !=
          (cdtext_key = cdtext_is_field (psz_keyword)) ) {
        const char *psz_value =
          saveptr ? saveptr + strspn (saveptr, " \t") : NULL;
        if (psz_value && '{' == *psz_value) {
          /* The binary form, GENRE { 0, 9, ... } as cdrdao writes it, is
             not kept */
          i_skip_nest = 0;
          b_skipping = skip_block (psz_value, &i_skip_nest);
        } else if (NULL != cd) {
          if (NULL == cd->gen.cdtext) {
            cd->gen.cdtext = cdtext_init ();
            /* until language mapping is implemented ...*/
            cd->gen.cdtext->block[cd->gen.cdtext->block_i].language_code = CDTEXT_LANGUAGE_ENGLISH;
          }
          cdtext_set (cd->gen.cdtext, cdtext_key, (uint8_t*) strtok_r(NULL, "\"\t\n\r", &saveptr),
              (-1 == i_track ? 0 : cd->gen.i_first_track + i_track),
              "ISO-8859-1");
        }

	/* unrecognized line */
      } else {
	cdio_log(log_level, "%s line %d: warning: unrecognized word: %s",
		 psz_cue_name, i_line, psz_keyword);
	goto err_exit;
      }
    }
  }

  if (i_track < 0) {
    cdio_log(log_level, "%s contains no tracks", psz_cue_name);
    goto err_exit;
  }

  if (NULL != cd) {
    cd->gen.i_tracks = i_track+1;
    cd->gen.toc_init = true;
  }

  fclose (fp);
  return true;

 unimplimented_error:
  UNIMPLIMENTED_MSG;
  goto err_exit;

 format_error:
  cdio_log(log_level, "%s line %d after word %s",
	   psz_cue_name, i_line, psz_keyword);
  goto err_exit;

 not_in_global_section:
  cdio_log(log_level, "%s line %d: word %s only allowed in global section",
	   psz_cue_name, i_line, psz_keyword);

 err_exit:
  /* Let the caller free the tracks read so far */
  if (NULL != cd)
    cd->gen.i_tracks = i_track+1;
  fclose (fp);
  return false;
}

/**
   Returns the FILE or DATAFILE track that holds lsn, or NULL if there is
   none.
   Pregap sectors set with START belong to the track that follows them.
 */
static const track_info_t *
_get_data_track_cdrdao (const _img_private_t *env, lsn_t lsn)
{
  const lba_t lba = cdio_lsn_to_lba(lsn);
  int i;

  for (i = env->gen.i_tracks - 1; i >= 0; i--) {
    const track_info_t *this_track = &env->tocent[i];
    if (this_track->data_lba && this_track->data_lba <= lba)
      return this_track;
  }
  return NULL;
}

/**
   Reads the whole block of the sector at lsn, blocksize bytes, from
   this_track's data file into buf.
 */
static driver_return_code_t
_read_block_cdrdao (const track_info_t *this_track, uint8_t *buf, lsn_t lsn)
{
  const off_t pos = this_track->offset + (off_t)
    (cdio_lsn_to_lba(lsn) - this_track->data_lba) * this_track->blocksize;

  if (0 != cdio_stream_seek (this_track->data_source, pos, SEEK_SET))
    return DRIVER_OP_ERROR;
  if (this_track->blocksize !=
      cdio_stream_read (this_track->data_source, buf, this_track->blocksize, 1))
    return DRIVER_OP_ERROR;
  /* Not the sub-channel data after them */
  if (this_track->big_endian)
    swap_samples (buf, CDIO_CD_FRAMESIZE_RAW);
  return DRIVER_OP_SUCCESS;
}

/**
   Extracts the 12 byte Q sub-channel from 96 bytes of raw P-W: Q is
   bit 6 of each byte.
 */
static void
_get_subq_cdrdao (const uint8_t *pw, uint8_t *q)
{
  unsigned int j;

  memset(q, 0, CDIO_CD_FRAMESIZE_SUB / 8);
  for (j = 0; j < CDIO_CD_FRAMESIZE_SUB; j++)
    q[j / 8] |= ((pw[j] >> 6) & 1) << (7 - j % 8);
}

/**
   Reads a single audio sector from CD device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_audio_sectors_cdrdao (void *user_data, void *data, lsn_t lsn,
			  unsigned int nblocks)
{
  _img_private_t *env = user_data;
  int ret;

  if (_get_data_track_cdrdao(env, lsn)) {
    uint8_t buf[CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB];
    uint8_t *p = data;
    unsigned int i;

    for (i = 0; i < nblocks; i++) {
      const track_info_t *this_track = _get_data_track_cdrdao(env, lsn + i);
      if (!this_track || this_track->blocksize < CDIO_CD_FRAMESIZE_RAW ||
	  this_track->blocksize > sizeof(buf))
	return DRIVER_OP_ERROR;
      ret = _read_block_cdrdao(this_track, buf, lsn + i);
      if (ret)
	return ret;
      memcpy(p, buf, CDIO_CD_FRAMESIZE_RAW);
      p += CDIO_CD_FRAMESIZE_RAW;
    }
    if (nblocks)
      cdrdao_private(env)->last_read_lsn = lsn + nblocks - 1;
    return DRIVER_OP_SUCCESS;
  }

  /* No FILE or DATAFILE track holds lsn */
  ret = cdio_stream_seek (env->tocent[0].data_source,
            lsn * CDIO_CD_FRAMESIZE_RAW, SEEK_SET);
  if (ret!=0) return ret;

  ret = cdio_stream_read (env->tocent[0].data_source, data,
            CDIO_CD_FRAMESIZE_RAW, nblocks);

  /* ret is number of bytes if okay, but we need to return 0 okay. */
  return ret == 0;
}

/**
   Reads audio sectors into data starting from lsn, each followed by
   the sub-channel data of RW_RAW tracks: raw P-W as stored, or
   formatted Q taken from it. Returns 0 if no error.
 */
static driver_return_code_t
_read_audio_sectors_sub_cdrdao (void *user_data, void *data, lsn_t lsn,
				cdio_read_sub_t i_sub, unsigned int nblocks)
{
  _img_private_t *env = user_data;
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB];
  uint8_t *p = data;
  unsigned int sub_size, i;

  switch (i_sub) {
  case CDIO_READ_SUB_NONE:
    return _read_audio_sectors_cdrdao(user_data, data, lsn, nblocks);
  case CDIO_READ_SUB_PW_RAW: sub_size = CDIO_CD_FRAMESIZE_SUB; break;
  case CDIO_READ_SUB_Q:      sub_size = 16; break;
  default: return DRIVER_OP_BAD_PARAMETER;
  }

  for (i = 0; i < nblocks; i++) {
    const track_info_t *this_track = _get_data_track_cdrdao(env, lsn + i);
    driver_return_code_t ret;

    /* Only RW_RAW tracks have sub-channel data to return */
    if (!this_track || IMAGE_SUBCHANNEL_RW_RAW != this_track->subchannel ||
	sizeof(buf) != this_track->blocksize)
      return DRIVER_OP_UNSUPPORTED;
    if (TRACK_FORMAT_AUDIO != this_track->track_format)
      return DRIVER_OP_ERROR;

    ret = _read_block_cdrdao(this_track, buf, lsn + i);
    if (ret)
      return ret;

    memcpy(p, buf, CDIO_CD_FRAMESIZE_RAW);
    p += CDIO_CD_FRAMESIZE_RAW;

    if (CDIO_READ_SUB_PW_RAW == i_sub) {
      memcpy(p, buf + CDIO_CD_FRAMESIZE_RAW, CDIO_CD_FRAMESIZE_SUB);
    } else {
      memset(p, 0, sub_size);
      _get_subq_cdrdao(buf + CDIO_CD_FRAMESIZE_RAW, p);
    }
    p += sub_size;
    cdrdao_private(env)->last_read_lsn = lsn + i;
  }
  return DRIVER_OP_SUCCESS;
}

/**
   Returns the Q sub-channel position of the last audio sector read, as
   READ SUB-CHANNEL does on a drive. Like a drive, it gives the last
   position (mode 1) Q, going back past MCN and ISRC frames. Only RW_RAW
   tracks have sub-channel data.
 */
static driver_return_code_t
_audio_read_subchannel_cdrdao (void *p_user_data,
			       cdio_subchannel_t *p_subchannel)
{
  const _cdrdao_private_t *p_cdrdao = p_user_data;
  const _img_private_t *env = &p_cdrdao->img;
  const track_info_t *this_track =
    _get_data_track_cdrdao(env, p_cdrdao->last_read_lsn);
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB];
  uint8_t q[CDIO_CD_FRAMESIZE_SUB / 8];
  lsn_t lsn;

  if (!this_track || TRACK_FORMAT_AUDIO != this_track->track_format ||
      IMAGE_SUBCHANNEL_RW_RAW != this_track->subchannel)
    return DRIVER_OP_UNSUPPORTED;

  for (lsn = p_cdrdao->last_read_lsn; lsn > p_cdrdao->last_read_lsn - 10;
       lsn--) {
    driver_return_code_t ret;

    this_track = _get_data_track_cdrdao(env, lsn);
    if (!this_track || TRACK_FORMAT_AUDIO != this_track->track_format ||
	IMAGE_SUBCHANNEL_RW_RAW != this_track->subchannel ||
	this_track->blocksize != sizeof(buf))
      break;

    ret = _read_block_cdrdao(this_track, buf, lsn);
    if (ret)
      return ret;
    _get_subq_cdrdao(buf + CDIO_CD_FRAMESIZE_RAW, q);
    if (1 != (q[0] & 0x0f))
      continue;

    p_subchannel->format       = CDIO_SUBCHANNEL_CURRENT_POSITION;
    p_subchannel->audio_status = CDIO_MMC_READ_SUB_ST_NO_STATUS;
    p_subchannel->address      = q[0] & 0x0f;
    p_subchannel->control      = q[0] >> 4;
    p_subchannel->track        = cdio_from_bcd8(q[1]);
    p_subchannel->index        = cdio_from_bcd8(q[2]);
    p_subchannel->rel_addr.m   = q[3];
    p_subchannel->rel_addr.s   = q[4];
    p_subchannel->rel_addr.f   = q[5];
    p_subchannel->abs_addr.m   = q[7];
    p_subchannel->abs_addr.s   = q[8];
    p_subchannel->abs_addr.f   = q[9];
    return DRIVER_OP_SUCCESS;
  }
  return DRIVER_OP_ERROR;
}

/**
   Reads the sector at lsn into raw, a raw sector of CDIO_CD_FRAMESIZE_RAW
   bytes, with what the track's file doesn't store as zeros. Returns 0 if
   no error.
 */
static driver_return_code_t
_read_raw_sector_cdrdao (const _img_private_t *env, uint8_t *raw, lsn_t lsn)
{
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB];
  const track_info_t *this_track = _get_data_track_cdrdao(env, lsn);
  unsigned int size, start;
  driver_return_code_t ret;

  if (!this_track || this_track->blocksize > sizeof(buf))
    return DRIVER_OP_ERROR;

  /* Where the bytes stored for each sector go in the raw sector */
  size = this_track->blocksize;
  if (IMAGE_SUBCHANNEL_NONE != this_track->subchannel)
    size -= CDIO_CD_FRAMESIZE_SUB;
  switch (size) {
  case CDIO_CD_FRAMESIZE_RAW:
    start = 0;
    break;
  case M2RAW_SECTOR_SIZE:
    start = CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE;
    break;
  case M2F2_SECTOR_SIZE:
    start = CDIO_CD_XA_SYNC_HEADER;
    break;
  case CDIO_CD_FRAMESIZE:
    start = TRACK_FORMAT_XA == this_track->track_format
      ? CDIO_CD_XA_SYNC_HEADER : CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE;
    break;
  default:
    return DRIVER_OP_ERROR;
  }

  ret = _read_block_cdrdao(this_track, buf, lsn);
  if (ret)
    return ret;
  memset(raw, 0, CDIO_CD_FRAMESIZE_RAW);
  memcpy(raw + start, buf, size);
  return DRIVER_OP_SUCCESS;
}

/**
   Reads a single mode1 sector from cd device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_mode1_sector_cdrdao (void *user_data, void *data, lsn_t lsn,
			 bool b_form2)
{
  _img_private_t *env = user_data;
  uint8_t raw[CDIO_CD_FRAMESIZE_RAW];
  driver_return_code_t ret = _read_raw_sector_cdrdao(env, raw, lsn);

  if (ret)
    return ret;
  memcpy (data, raw + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
	  b_form2 ? M2RAW_SECTOR_SIZE: CDIO_CD_FRAMESIZE);
  return DRIVER_OP_SUCCESS;
}

/**
   Reads nblocks of mode1 sectors from cd device into data starting
   from lsn.
   Returns 0 if no error.
 */
static driver_return_code_t
_read_mode1_sectors_cdrdao (void *user_data, void *data, lsn_t lsn,
			    bool b_form2, unsigned int nblocks)
{
  _img_private_t *env = user_data;
  int i;
  int retval;
  unsigned int blocksize = b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;

  for (i = 0; i < nblocks; i++) {
    if ( (retval = _read_mode1_sector_cdrdao (env,
					    ((char *)data) + (blocksize * i),
					    lsn + i, b_form2)) )
      return retval;
  }
  return DRIVER_OP_SUCCESS;
}

/**
   Reads a single mode2 sector from cd device into data starting
   from lsn. Returns 0 if no error.
 */
static driver_return_code_t
_read_mode2_sector_cdrdao (void *user_data, void *data, lsn_t lsn,
			 bool b_form2)
{
  _img_private_t *env = user_data;
  uint8_t raw[CDIO_CD_FRAMESIZE_RAW];
  driver_return_code_t ret = _read_raw_sector_cdrdao(env, raw, lsn);

  if (ret)
    return ret;
  if (b_form2)
    memcpy (data, raw + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
	    M2RAW_SECTOR_SIZE);
  else
    memcpy (data, raw + CDIO_CD_XA_SYNC_HEADER, CDIO_CD_FRAMESIZE);
  return DRIVER_OP_SUCCESS;
}

/**
   Reads nblocks of mode2 sectors from cd device into data starting
   from lsn.
   Returns 0 if no error.
 */
static driver_return_code_t
_read_mode2_sectors_cdrdao (void *user_data, void *data, lsn_t lsn,
			    bool b_form2, unsigned int nblocks)
{
  _img_private_t *env = user_data;
  int i;
  int retval;
  unsigned int blocksize = b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;

  for (i = 0; i < nblocks; i++) {
    if ( (retval = _read_mode2_sector_cdrdao (env,
					    ((char *)data) + (blocksize * i),
					    lsn + i, b_form2)) )
      return retval;
  }
  return 0;
}

/**
  Return an array of strings giving possible TOC disk images.
 */
char **
cdio_get_devices_cdrdao (void)
{
  char **drives = NULL;
  unsigned int num_files=0;
#ifdef HAVE_GLOB_H
  unsigned int i;
  glob_t globbuf;
  globbuf.gl_offs = 0;
  glob("*.toc", GLOB_DOOFFS, NULL, &globbuf);
  for (i=0; i<globbuf.gl_pathc; i++) {
    cdio_add_device_list(&drives, globbuf.gl_pathv[i], &num_files);
  }
  globfree(&globbuf);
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
cdio_get_default_device_cdrdao(void)
{
  char **drives = cdio_get_devices_nrg();
  char *drive = (drives[0] == NULL) ? NULL : strdup(drives[0]);
  cdio_free_device_list(drives);
  return drive;
}

static bool
get_hwinfo_cdrdao ( const CdIo_t *p_cdio, /*out*/ cdio_hwinfo_t *hw_info)
{
  strncpy(hw_info->psz_vendor, "libcdio",
	 sizeof(hw_info->psz_vendor)-1);
  hw_info->psz_vendor[sizeof(hw_info->psz_vendor)-1] = '\0';
  strncpy(hw_info->psz_model, "cdrdao",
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
_get_track_format_cdrdao(void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;

  if (!p_env->gen.init) return TRACK_FORMAT_ERROR;

  if (i_track > p_env->gen.i_tracks || i_track == 0)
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
_get_track_green_cdrdao(void *user_data, track_t i_track)
{
  _img_private_t *env = user_data;

  if (!env->gen.init) _init_cdrdao(env);

  if (i_track > env->gen.i_tracks || i_track == 0)
    return false;

  return env->tocent[i_track-env->gen.i_first_track].track_green;
}

/**
  Return the starting LSN track number
  i_track in obj.  Track numbers start at 1.
  The "leadout" track is specified either by
  using i_track CDIO_CDROM_LEADOUT_TRACK or the total tracks+1.
  False is returned if there is no track entry.
*/
static lba_t
_get_lba_track_cdrdao(void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;
  _init_cdrdao (p_env);

  if (i_track == CDIO_CDROM_LEADOUT_TRACK)
    i_track = p_env->gen.i_tracks+1;

  if (i_track <= p_env->gen.i_tracks+1 && i_track != 0) {
    return p_env->tocent[i_track-1].start_lba;
  } else
    return CDIO_INVALID_LBA;
}

/**
  Check that a TOC file is valid. We parse the entire file.

*/
bool
cdio_is_tocfile(const char *psz_cue_name)
{
  int   i;

  if (psz_cue_name == NULL) return false;

  i=strlen(psz_cue_name)-strlen("toc");

  if (i>0) {
    if ( (psz_cue_name[i]=='t' && psz_cue_name[i+1]=='o' && psz_cue_name[i+2]=='c')
	 || (psz_cue_name[i]=='T' && psz_cue_name[i+1]=='O' && psz_cue_name[i+2]=='C') ) {
      return parse_tocfile(NULL, psz_cue_name);
    }
  }
  return false;
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_am_cdrdao (const char *psz_source_name, const char *psz_access_mode)
{
  if (psz_access_mode != NULL && strcmp(psz_access_mode, "image"))
    cdio_warn ("there is only one access mode, 'image' for cdrdao. Arg %s ignored",
	       psz_access_mode);
  return cdio_open_cdrdao(psz_source_name);
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_cdrdao (const char *psz_cue_name)
{
  CdIo_t *ret;
  _img_private_t *p_data;

  cdio_funcs_t _funcs;

  memset( &_funcs, 0, sizeof(_funcs) );

  _funcs.audio_read_subchannel = _audio_read_subchannel_cdrdao;
  _funcs.eject_media           = _eject_media_image;
  _funcs.free                  = _free_image;
  _funcs.get_arg               = _get_arg_image;
  _funcs.get_cdtext            = _get_cdtext_image;
  _funcs.get_cdtext_raw        = NULL;
  _funcs.get_default_device    = cdio_get_default_device_cdrdao;
  _funcs.get_device_fd         = NULL;
  _funcs.get_devices           = cdio_get_devices_cdrdao;
  _funcs.get_disc_last_lsn     = get_disc_last_lsn_cdrdao;
  _funcs.get_discmode          = _get_discmode_image;
  _funcs.get_drive_cap         = _get_drive_cap_image;
  _funcs.get_first_track_num   = _get_first_track_num_image;
  _funcs.get_hwinfo            = get_hwinfo_cdrdao;
  _funcs.get_media_changed     = get_media_changed_image;
  _funcs.get_mcn               = _get_mcn_image;
  _funcs.get_num_tracks        = _get_num_tracks_image;
  _funcs.get_track_channels    = get_track_channels_image;
  _funcs.get_track_copy_permit = get_track_copy_permit_image;
  _funcs.get_track_format      = _get_track_format_cdrdao;
  _funcs.get_track_green       = _get_track_green_cdrdao;
  _funcs.get_track_lba         = _get_lba_track_cdrdao;
  _funcs.get_track_msf         = _get_track_msf_image;
  _funcs.get_track_preemphasis = get_track_preemphasis_image;
  _funcs.get_track_pregap_lba  = get_track_pregap_lba_image;
  _funcs.get_track_isrc        = get_track_isrc_image;
  _funcs.lseek                 = _lseek_cdrdao;
  _funcs.read                  = _read_cdrdao;
  _funcs.read_audio_sectors    = _read_audio_sectors_cdrdao;
  _funcs.read_audio_sectors_sub = _read_audio_sectors_sub_cdrdao;
  _funcs.read_data_sectors     = read_data_sectors_image;
  _funcs.read_mode1_sector     = _read_mode1_sector_cdrdao;
  _funcs.read_mode1_sectors    = _read_mode1_sectors_cdrdao;
  _funcs.read_mode2_sector     = _read_mode2_sector_cdrdao;
  _funcs.read_mode2_sectors    = _read_mode2_sectors_cdrdao;
  _funcs.run_mmc_cmd           = NULL;
  _funcs.set_arg               = _set_arg_image;
  _funcs.set_speed             = cdio_generic_unimplemented_set_speed;
  _funcs.set_blocksize         = cdio_generic_unimplemented_set_blocksize;

  if (NULL == psz_cue_name) return NULL;

  p_data                  = calloc(1, sizeof (_cdrdao_private_t));
  if (NULL == p_data) return NULL;

  p_data->gen.init        = false;
  p_data->psz_cue_name    = NULL;
  p_data->gen.data_source = NULL;
  p_data->gen.source_name = NULL;

  ret = cdio_new ((void *)p_data, &_funcs);

  if (ret == NULL) {
    free(p_data);
    return NULL;
  }

  ret->driver_id = DRIVER_CDRDAO;
  if (!cdio_is_tocfile(psz_cue_name)) {
    cdio_debug ("source name %s is not recognized as a TOC file",
		psz_cue_name);
    free(p_data);
    free(ret);
    return NULL;
  }

  _set_arg_image (p_data, "cue", psz_cue_name);
  _set_arg_image (p_data, "source", psz_cue_name);
  _set_arg_image (p_data, "access-mode", "cdrdao");

  if (_init_cdrdao(p_data)) {
    return ret;
  } else {
    _free_image(p_data);
    free(ret);
    return NULL;
  }
}

bool
cdio_have_cdrdao (void)
{
  return true;
}
