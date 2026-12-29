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

#ifndef CDIO_DRIVER_AUDIO_FILE_H_
#define CDIO_DRIVER_AUDIO_FILE_H_

#include <cdio/audio_decoder.h>
#include <cdio/logging.h>
#include "_cdio_stdio.h"

/* Open an audio file that a disc image names: a WAVE file, or one that a
   decoder the program registered takes. On CDIO_AUDIO_OPENED, *pp_source
   is its samples as a CD has them, without any header.
   CDIO_AUDIO_NOT_MINE is a file that is neither, which is not logged;
   why it is an error is. */
CDIO_PRIVATE cdio_audio_open_t
cdio_open_audio_file(const char *psz_file, CdioDataSource_t **pp_source,
                     cdio_log_level_t log_level);

/* Why a file is no WAVE file that libcdio reads, for a message. */
CDIO_PRIVATE const char *cdio_why_not_wave(const char *psz_file);

/* The name of the format of a file that is audio but not raw samples, or
   NULL. It knows the more common ones only. */
CDIO_PRIVATE const char *cdio_audio_file_format(const char *psz_file);

#endif /* CDIO_DRIVER_AUDIO_FILE_H_ */
