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

/**
   @file audio_decoder.h

   @brief Decoders a program supplies for the compressed audio files
   (FLAC, WavPack, ...) that a CUE sheet or a cdrdao TOC file names.
   libcdio has none of its own, and needs no codec library.
*/
#ifndef CDIO_AUDIO_DECODER_H_
#define CDIO_AUDIO_DECODER_H_

#include <cdio/export.h>
#include <cdio/cdio.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/** An open file, and what its audio is. It must be CD audio: 2 channels
    of 16 bits at 44100 Hz. A file of anything else is refused, not
    converted.

    The decoder allocates it, normally as the first member of a larger
    struct with what it needs to read the file. libcdio reads these
    members when the file is opened, and changes none of them. */
typedef struct {
  uint32_t sample_rate; /**< Frames a second. */
  uint32_t channels;    /**< Samples a frame. */
  uint32_t bits;        /**< Bits a sample. */
  uint64_t frames;      /**< The file's length, exactly: where the next
                             file's sectors begin depends on it. */
} cdio_audio_file_t;

/** What a decoder's open() made of a file. */
typedef enum {
  CDIO_AUDIO_OPENED,    /**< Opened: the file is set. */
  CDIO_AUDIO_NOT_MINE,  /**< Not this decoder's format: try the next. */
  CDIO_AUDIO_ERROR      /**< This decoder's format, but it can't be
                             read: the image does not open. */
} cdio_audio_open_t;

typedef struct cdio_audio_decoder_s cdio_audio_decoder_t;

/**
   A decoder. Each function is given the decoder itself, so a program
   with data of its own to keep can make this the first member of a
   larger struct.

   An image's files are all open at once, each with its own
   cdio_audio_file_t.
   libcdio takes no locks: a program that reads one CdIo_t from several
   threads must do so one at a time, as with any other image.
*/
struct cdio_audio_decoder_s {
  const char *name;     /**< The decoder's name, for messages. */

  /** Open a file, if it is of this decoder's format, going by what is
      in it: CUE sheets call FLAC files WAVE.
      @param psz_path the file, in UTF-8 on Windows.
      @param pp_file set to the open file, which the other functions are
      given. On other than CDIO_AUDIO_OPENED it is not used, and close()
      is not called. */
  cdio_audio_open_t (*open)(const cdio_audio_decoder_t *p_self,
                            const char *psz_path,
                            /*out*/ cdio_audio_file_t **pp_file);

  /** Decode the next @p i_frames frames: interleaved samples, left
      first, in the host's byte order.
      @return how many were decoded. Fewer than asked for is an error,
      as libcdio never asks for any past the end. */
  size_t (*read)(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
                 /*out*/ int16_t *p_samples, size_t i_frames);

  /** Go to a frame, counted from 0, for the next read(); also called
      after a read() that failed.
      @return true if it did. */
  bool (*seek)(const cdio_audio_decoder_t *p_self, cdio_audio_file_t *p_file,
               uint64_t i_frame);

  /** Close the file and free @p p_file. */
  void (*close)(const cdio_audio_decoder_t *p_self,
                cdio_audio_file_t *p_file);
};

/**
   Add a decoder for the audio files that libcdio can't read itself, for
   the whole program: however a disc image is opened after this,
   cdio_open() included, its audio files may be of the decoder's format.
   CUE sheets and cdrdao's TOC files use decoders; no other image names
   audio files.

   A CUE sheet's FILE of a type other than BINARY and MOTOROLA, or a TOC
   file's FILE of an audio track, that is not a WAVE file libcdio reads is
   offered to the decoders in turn, in the order they were added, until
   one takes it. If none does the CUE sheet does not open; a TOC file's is
   raw samples, unless it is seen to be of another format.

   Decoders are to be added before other threads open images: libcdio
   takes no lock for this.

   @param p_decoder the decoder. It is not copied, and can't be removed,
   so it must last as long as the program.

   @return true if it was added, or had been before; false if it lacks
   one of its functions, or there are too many decoders.
*/
CDIO_PUBLIC bool
cdio_register_audio_decoder(const cdio_audio_decoder_t *p_decoder);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CDIO_AUDIO_DECODER_H_ */
