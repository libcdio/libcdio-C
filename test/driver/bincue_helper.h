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
   What the BIN/CUE driver's tests share: files of sectors that say which
   sector they are, written and read back, and CUE sheets of them.
   Each sector of a test file holds its disc LSN in its first four
   bytes, little-endian, and in the rest the low byte of it, so a read
   shows which sector it got.
*/

#ifndef CDIO_TEST_BINCUE_HELPER_H_
#define CDIO_TEST_BINCUE_HELPER_H_

#include <stdbool.h>
#include <stddef.h>
#include <cdio/cdio.h>

enum file_kind { RAW_LE, RAW_BE, COOKED_2048, COOKED_2336 };

/* A WAVE header, with a chunk before "fmt ", as some writers put. */
static const unsigned char wave_head[] = {
  'R','I','F','F', 0,0,0,0, 'W','A','V','E',
  'L','I','S','T', 4,0,0,0, 'I','N','F','O',
  'f','m','t',' ', 16,0,0,0, 1,0, 2,0, 0x44,0xAC,0,0,
  0x10,0xB1,2,0, 4,0, 16,0,
  'd','a','t','a', 0,0,0,0 };

/* Work in a directory of @name's own, made if it isn't there, so that
   tests run at once don't write each other's files. 0 on success. */
int enter_test_dir(const char *name);

/* @count sectors from @lsn into @name, after @head_size bytes of
   @head: whole frames, their samples big-endian for RAW_BE, or the
   2048 or 2336 bytes of user data a cooked file holds. */
int write_file(const char *name, const unsigned char *head,
               size_t head_size, lsn_t lsn, int count, enum file_kind kind);

/* As write_file(), with the WAVE header when @wave. */
int write_sectors(const char *name, lsn_t lsn, int count,
                  enum file_kind kind, bool wave);

/* @buf's @size bytes are all @lsn's low byte: user data past the start
   of a frame, where it holds its LSN. */
int filled_with(const unsigned char *buf, size_t size, lsn_t lsn,
                const char *what);

/* @buf, @size bytes read, holds sector @lsn's bytes from its start. */
int holds_sector(const unsigned char *buf, size_t size, lsn_t lsn,
                 const char *what);

/* Write @psz_cue to bincue-files.cue and open it. */
CdIo_t *open_cue(const char *psz_cue);

/* Remove bincue-files.cue and the files the tests write for it. */
void remove_files(void);

/* @n sectors from @lsn read as zeros: silence no FILE holds. */
int reads_silence(CdIo_t *p_cdio, lsn_t lsn, int n, const char *what);

#endif /* CDIO_TEST_BINCUE_HELPER_H_ */
