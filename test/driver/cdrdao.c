/*
  Copyright (C) 2004, 2008, 2010, 2011, 2012, 2025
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
   Regression test for cdio_tocfile.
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
#include <cdio/audio.h>
#include <cdio/logging.h>
#include "helper.h"

#ifndef DATA_DIR
#define DATA_DIR "../data"
#endif

#define NUM_GOOD_TOCS 17
#define NUM_BAD_TOCS 11

#define RW_RAW_SECTORS 14
#define RW_RAW_BLOCKSIZE (CDIO_CD_FRAMESIZE_RAW + CDIO_CD_FRAMESIZE_SUB)
#define FORMATTED_Q_BLOCKSIZE (CDIO_CD_FRAMESIZE_RAW + 16)

static uint8_t
to_bcd(int i)
{
  return (uint8_t) ((i / 10) << 4 | i % 10);
}

static void
swap_samples(uint8_t *p, size_t size)
{
  size_t i;

  for (i = 0; i + 1 < size; i += 2) {
    const uint8_t tmp = p[i];
    p[i] = p[i + 1];
    p[i + 1] = tmp;
  }
}

/* Read the image of cdda-rw-raw.toc, opened from outside its directory */
static int
check_rw_raw(void)
{
  const char *toc_name = DATA_DIR "/cdda-rw-raw.toc";
  static uint8_t image[RW_RAW_SECTORS * RW_RAW_BLOCKSIZE];
  static uint8_t buf[RW_RAW_SECTORS * RW_RAW_BLOCKSIZE];
  FILE *bin = fopen(DATA_DIR "/cdda-rw-raw.bin", "rb");
  CdIo_t *p_cdio;
  lsn_t lsn;
  int ret = 0;

  if (!bin || sizeof(image) != fread(image, 1, sizeof(image), bin)) {
    fprintf(stderr, "Unable to read cdda-rw-raw.bin\n");
    if (bin)
      fclose(bin);
    return 1;
  }
  fclose(bin);
  /* The samples in the file are big-endian, those read are not. */
  for (lsn = 0; lsn < RW_RAW_SECTORS; lsn++)
    swap_samples(image + lsn * RW_RAW_BLOCKSIZE, CDIO_CD_FRAMESIZE_RAW);

  p_cdio = cdio_open_cdrdao(toc_name);
  if (!p_cdio) {
    fprintf(stderr, "Incorrect: %s doesn't open.\n", toc_name);
    return 1;
  }

  if (2 != cdio_get_num_tracks(p_cdio) ||
      0 != cdio_get_track_lsn(p_cdio, 1) ||
      6 != cdio_get_track_pregap_lsn(p_cdio, 2) ||
      8 != cdio_get_track_lsn(p_cdio, 2) ||
      RW_RAW_SECTORS != cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK)) {
    fprintf(stderr, "Incorrect: %s track positions.\n", toc_name);
    ret = 1;
    goto out;
  }

  /* Audio sectors leave out the sub-channel data */
  if (DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors(p_cdio, buf, 0, RW_RAW_SECTORS)) {
    fprintf(stderr, "Incorrect: %s audio read failed.\n", toc_name);
    ret = 1;
    goto out;
  }
  for (lsn = 0; lsn < RW_RAW_SECTORS; lsn++) {
    if (memcmp(buf + lsn * CDIO_CD_FRAMESIZE_RAW,
	       image + lsn * RW_RAW_BLOCKSIZE, CDIO_CD_FRAMESIZE_RAW)) {
      fprintf(stderr, "Incorrect: %s audio of LSN %d.\n", toc_name, lsn);
      ret = 1;
      goto out;
    }
  }

  /* Raw P-W sub-channel data comes back as stored */
  if (DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_PW_RAW,
				  RW_RAW_SECTORS) ||
      memcmp(buf, image, sizeof(image))) {
    fprintf(stderr, "Incorrect: %s raw P-W read.\n", toc_name);
    ret = 1;
    goto out;
  }

  /* Formatted Q gives each sector's track, index and position */
  if (DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_Q,
				  RW_RAW_SECTORS)) {
    fprintf(stderr, "Incorrect: %s formatted Q read failed.\n", toc_name);
    ret = 1;
    goto out;
  }
  for (lsn = 0; lsn < RW_RAW_SECTORS; lsn++) {
    const uint8_t *q =
      buf + lsn * FORMATTED_Q_BLOCKSIZE + CDIO_CD_FRAMESIZE_RAW;
    const lba_t lba = cdio_lsn_to_lba(lsn);
    const uint8_t track = lsn < 6 ? 1 : 2;
    const uint8_t index = lsn == 6 || lsn == 7 ? 0 : 1;

    if (memcmp(buf + lsn * FORMATTED_Q_BLOCKSIZE,
	       image + lsn * RW_RAW_BLOCKSIZE, CDIO_CD_FRAMESIZE_RAW) ||
	0x01 != q[0] || to_bcd(track) != q[1] || to_bcd(index) != q[2] ||
	to_bcd(lba / CDIO_CD_FRAMES_PER_MIN) != q[7] ||
	to_bcd(lba / CDIO_CD_FRAMES_PER_SEC % CDIO_CD_SECS_PER_MIN) != q[8] ||
	to_bcd(lba % CDIO_CD_FRAMES_PER_SEC) != q[9] ||
	q[12] || q[13] || q[14] || q[15]) {
      fprintf(stderr, "Incorrect: %s formatted Q of LSN %d.\n",
	      toc_name, lsn);
      ret = 1;
      goto out;
    }
  }

  /* Without sub-channel data, sectors are read as audio sectors */
  if (DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_NONE,
				  RW_RAW_SECTORS) ||
      memcmp(buf, image, CDIO_CD_FRAMESIZE_RAW) ||
      memcmp(buf + CDIO_CD_FRAMESIZE_RAW, image + RW_RAW_BLOCKSIZE,
	     CDIO_CD_FRAMESIZE_RAW)) {
    fprintf(stderr, "Incorrect: %s read without sub-channel.\n", toc_name);
    ret = 1;
    goto out;
  }

  /* The sub-channel is that of the last sector read: in the pregap of
     track 2, then after its index 1 */
  for (lsn = 7; lsn <= 9; lsn += 2) {
    cdio_subchannel_t sub;
    const lba_t lba = cdio_lsn_to_lba(lsn);

    if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, lsn, 1) ||
	DRIVER_OP_SUCCESS != cdio_audio_read_subchannel(p_cdio, &sub) ||
	1 != sub.address || 0 != sub.control || 2 != sub.track ||
	(lsn < 8 ? 0 : 1) != sub.index ||
	to_bcd(lba / CDIO_CD_FRAMES_PER_MIN) != sub.abs_addr.m ||
	to_bcd(lba / CDIO_CD_FRAMES_PER_SEC % CDIO_CD_SECS_PER_MIN) !=
	sub.abs_addr.s ||
	to_bcd(lba % CDIO_CD_FRAMES_PER_SEC) != sub.abs_addr.f) {
      fprintf(stderr, "Incorrect: %s sub-channel after reading LSN %d.\n",
	      toc_name, lsn);
      ret = 1;
      goto out;
    }
  }

 out:
  cdio_destroy(p_cdio);
  return ret;
}

/* An image without sub-channel data only reads without it, and has no
   sub-channel position */
static int
check_no_subchannel(void)
{
  const char *toc_name = DATA_DIR "/cdda.toc";
  static uint8_t audio[CDIO_CD_FRAMESIZE_RAW];
  static uint8_t buf[RW_RAW_BLOCKSIZE];
  CdIo_t *p_cdio = cdio_open_cdrdao(toc_name);
  int ret = 0;

  if (!p_cdio) {
    fprintf(stderr, "Incorrect: %s doesn't open.\n", toc_name);
    return 1;
  }

  if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, audio, 0, 1) ||
      DRIVER_OP_SUCCESS !=
      cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_NONE, 1) ||
      memcmp(buf, audio, sizeof(audio))) {
    fprintf(stderr, "Incorrect: %s read without sub-channel.\n", toc_name);
    ret = 1;
  } else if (DRIVER_OP_UNSUPPORTED !=
	     cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_PW_RAW,
					 1) ||
	     DRIVER_OP_UNSUPPORTED !=
	     cdio_read_audio_sectors_sub(p_cdio, buf, 0, CDIO_READ_SUB_Q, 1)) {
    fprintf(stderr, "Incorrect: %s read with sub-channel.\n", toc_name);
    ret = 1;
  } else {
    cdio_subchannel_t sub;

    if (DRIVER_OP_UNSUPPORTED != cdio_audio_read_subchannel(p_cdio, &sub)) {
      fprintf(stderr, "Incorrect: %s sub-channel position.\n", toc_name);
      ret = 1;
    }
  }

  cdio_destroy(p_cdio);
  return ret;
}

static int
check_no_tracks(void)
{
  const char *toc_name = "cdrdao-no-tracks.toc";
  FILE *toc = fopen(toc_name, "w");
  CdIo_t *p_cdio;

  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    return 1;
  }
  fclose(toc);

  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (p_cdio) {
    fprintf(stderr, "Incorrect: %s with no tracks opened.\n", toc_name);
    cdio_destroy(p_cdio);
    return 1;
  }
  return 0;
}

static int
check_track_without_mode(void)
{
  const char *toc_name = "cdrdao-track-without-mode.toc";
  FILE *toc = fopen(toc_name, "w");
  CdIo_t *p_cdio;

  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    return 1;
  }
  fprintf(toc, "TRACK\nFILE \"%s/cdda.bin\" 00:00:00\n", DATA_DIR);
  fclose(toc);

  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (p_cdio) {
    fprintf(stderr, "Incorrect: %s without a mode opened.\n", toc_name);
    cdio_destroy(p_cdio);
    return 1;
  }
  return 0;
}

/* Create a file of size zero bytes in the current directory. TOC files
   written by the tests refer to their data files by a relative name: an
   absolute DATA_DIR may start with a drive letter, which file names in a
   TOC can't. Returns 0 if no error. */
static int
write_zeros(const char *psz_name, long size)
{
  FILE *fp = fopen(psz_name, "wb");
  long i;

  if (!fp) {
    fprintf(stderr, "Unable to create %s\n", psz_name);
    return 1;
  }
  for (i = 0; i < size; i++)
    fputc(0, fp);
  if (fclose(fp)) {
    fprintf(stderr, "Unable to write %s\n", psz_name);
    remove(psz_name);
    return 1;
  }
  return 0;
}

/* A DATAFILE without a length takes up the rest of its file, which is
   counted in sectors of the track mode's size in the file. */
static int
check_datafile_mode(const char *psz_mode, unsigned int blocksize)
{
  const char *toc_name = "cdrdao-datafile-mode.toc";
  const char *bin_name = "cdrdao-datafile-mode.bin";
  /* Not a whole number of sectors of any size */
  const long size = 100 * CDIO_CD_FRAMESIZE_RAW + 1000;
  FILE *toc;
  CdIo_t *p_cdio;
  unsigned int sec_count;
  int ret = 1;

  if (write_zeros(bin_name, size))
    return 1;
  toc = fopen(toc_name, "w");
  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    remove(bin_name);
    return 1;
  }
  fprintf(toc, "CD_ROM_XA\nTRACK %s\nDATAFILE \"%s\"\n", psz_mode, bin_name);
  fclose(toc);

  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (!p_cdio) {
    fprintf(stderr, "Can't open a %s DATAFILE track\n", psz_mode);
    remove(bin_name);
    return 1;
  }
  /* Round up a partial last sector */
  sec_count = cdio_get_track_sec_count(p_cdio, 1);
  if (sec_count == (size + blocksize - 1) / blocksize)
    ret = 0;
  else
    fprintf(stderr, "%s DATAFILE track has %u sectors, not %lu\n", psz_mode,
            sec_count, (size + blocksize - 1) / blocksize);
  cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

/* Reading several Mode 2 sectors at once gives each one after the
   other, as reading them one by one does */
static int
check_mode2_sectors(void)
{
  const char *toc_name = DATA_DIR "/isofs-m1.toc";
  enum { LSN = 16, NBLOCKS = 4 };
  static uint8_t buf[NBLOCKS * M2RAW_SECTOR_SIZE];
  static uint8_t one[M2RAW_SECTOR_SIZE];
  CdIo_t *p_cdio = cdio_open_cdrdao(toc_name);
  unsigned int form2, i;
  int ret = 0;

  if (!p_cdio) {
    fprintf(stderr, "Incorrect: %s doesn't open.\n", toc_name);
    return 1;
  }
  for (form2 = 0; form2 <= 1 && !ret; form2++) {
    const unsigned int size = form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE;

    memset(buf, 0xff, sizeof(buf));
    if (DRIVER_OP_SUCCESS !=
	cdio_read_mode2_sectors(p_cdio, buf, LSN, form2, NBLOCKS)) {
      fprintf(stderr, "Incorrect: %s mode 2 read failed.\n", toc_name);
      ret = 1;
      break;
    }
    for (i = 0; i < NBLOCKS; i++) {
      if (DRIVER_OP_SUCCESS !=
	  cdio_read_mode2_sector(p_cdio, one, LSN + i, form2) ||
	  memcmp(buf + i * size, one, size)) {
	fprintf(stderr, "Incorrect: %s mode 2 form %u sector %u of %u.\n",
		toc_name, form2 + 1, i + 1, NBLOCKS);
	ret = 1;
	break;
      }
    }
  }
  cdio_destroy(p_cdio);
  return ret;
}

/* The byte at pos of the raw sector of a data track sector, in the test
   pattern of check_data_sectors */
static uint8_t
pattern(unsigned int sector, unsigned int pos)
{
  return (uint8_t) (sector * 37 + pos * 7 + pos / 256);
}

/* Read the data sectors of a track in a mode, stored as cdrdao stores
   them: size bytes from offset in each raw sector, followed by 96 bytes
   of sub-channel data if psz_sub isn't NULL */
static int
check_mode_sectors(const char *psz_mode, unsigned int offset,
		   unsigned int size, bool b_datafile, const char *psz_sub)
{
  enum { SECTORS = 8 };
  const char *toc_name = "cdrdao-data-sectors.toc";
  const char *bin_name = "cdrdao-data-sectors.bin";
  const char *audio_name = "cdrdao-data-sectors-audio.bin";
  uint8_t raw[CDIO_CD_FRAMESIZE_RAW];
  uint8_t buf[M2RAW_SECTOR_SIZE];
  FILE *bin = fopen(bin_name, "wb");
  FILE *toc = fopen(toc_name, "w");
  CdIo_t *p_cdio = NULL;
  unsigned int k, pos;
  lsn_t lsn = 0;
  int ret = 1;

  if (!bin || !toc) {
    fprintf(stderr, "Unable to create %s or %s\n", bin_name, toc_name);
    goto out;
  }
  if (b_datafile && write_zeros(audio_name, 4 * CDIO_CD_FRAMESIZE_RAW))
    goto out;
  for (k = 0; k < SECTORS; k++) {
    for (pos = offset; pos < offset + size; pos++)
      fputc(pattern(k, pos), bin);
    /* Sub-channel data that mustn't be read as part of the sector */
    if (psz_sub)
      for (pos = 0; pos < CDIO_CD_FRAMESIZE_SUB; pos++)
	fputc(~pattern(k, pos), bin);
  }
  fclose(bin);
  bin = NULL;
  if (b_datafile)
    fprintf(toc, "CD_ROM_XA\nTRACK AUDIO\nDATAFILE \"%s\"\n"
	    "TRACK %s %s\nDATAFILE \"%s\"\n", audio_name, psz_mode,
	    psz_sub ? psz_sub : "", bin_name);
  else
    fprintf(toc, "CD_ROM_XA\nTRACK %s %s\nFILE \"%s\" 00:00:00\n",
	    psz_mode, psz_sub ? psz_sub : "", bin_name);
  fclose(toc);
  toc = NULL;

  p_cdio = cdio_open_cdrdao(toc_name);
  if (!p_cdio) {
    fprintf(stderr, "Incorrect: %s %s track in %s doesn't open.\n",
	    psz_mode, psz_sub ? psz_sub : "", b_datafile ? "a DATAFILE" : "a FILE");
    goto out;
  }
  lsn = cdio_get_track_lsn(p_cdio, b_datafile ? 2 : 1);

  for (k = 0; k < SECTORS; k++) {
    /* The raw sector, with what isn't stored as zeros */
    memset(raw, 0, sizeof(raw));
    for (pos = offset; pos < offset + size; pos++)
      raw[pos] = pattern(k, pos);

    if (DRIVER_OP_SUCCESS !=
	cdio_read_mode1_sector(p_cdio, buf, lsn + k, false) ||
	memcmp(buf, raw + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
	       CDIO_CD_FRAMESIZE) ||
	DRIVER_OP_SUCCESS !=
	cdio_read_mode1_sector(p_cdio, buf, lsn + k, true) ||
	memcmp(buf, raw + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
	       M2RAW_SECTOR_SIZE) ||
	DRIVER_OP_SUCCESS !=
	cdio_read_mode2_sector(p_cdio, buf, lsn + k, false) ||
	memcmp(buf, raw + CDIO_CD_XA_SYNC_HEADER, CDIO_CD_FRAMESIZE) ||
	DRIVER_OP_SUCCESS !=
	cdio_read_mode2_sector(p_cdio, buf, lsn + k, true) ||
	memcmp(buf, raw + CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
	       M2RAW_SECTOR_SIZE)) {
      fprintf(stderr, "Incorrect: sector %u of a %s %s track in %s.\n", k,
	      psz_mode, psz_sub ? psz_sub : "",
	      b_datafile ? "a DATAFILE" : "a FILE");
      goto out;
    }
  }
  ret = 0;

 out:
  if (p_cdio)
    cdio_destroy(p_cdio);
  if (bin)
    fclose(bin);
  if (toc)
    fclose(toc);
  remove(bin_name);
  remove(audio_name);
  remove(toc_name);
  return ret;
}

/* Read data sectors of each mode, from a track's own file, without and
   with sub-channel data */
static int
check_data_sectors(void)
{
  static const char *subs[] = { NULL, "RW", "RW_RAW" };
  static const struct {
    const char *mode;
    unsigned int offset, size;
  } modes[] = {
    /* Where the stored bytes are in the raw sector */
    { "MODE1",          CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
                        CDIO_CD_FRAMESIZE },
    { "MODE1_RAW",      0, CDIO_CD_FRAMESIZE_RAW },
    { "MODE2",          CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
                        M2RAW_SECTOR_SIZE },
    { "MODE2_FORM1",    CDIO_CD_XA_SYNC_HEADER, CDIO_CD_FRAMESIZE },
    { "MODE2_FORM2",    CDIO_CD_XA_SYNC_HEADER, M2F2_SECTOR_SIZE },
    { "MODE2_FORM_MIX", CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE,
                        M2RAW_SECTOR_SIZE },
    { "MODE2_RAW",      0, CDIO_CD_FRAMESIZE_RAW },
  };
  unsigned int i, j;
  int ret = 0;

  for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
    for (j = 0; j < sizeof(subs) / sizeof(subs[0]); j++) {
      if (check_mode_sectors(modes[i].mode, modes[i].offset, modes[i].size,
			     true, subs[j]))
	ret = 1;
      if (check_mode_sectors(modes[i].mode, modes[i].offset, modes[i].size,
			     false, subs[j]))
	ret = 1;
    }
  }
  return ret;
}

/* Each track has the format of its own mode */
static int
check_track_formats(void)
{
  static const struct {
    const char *mode;
    track_format_t format;
  } tracks[] = {
    { "MODE1_RAW",   TRACK_FORMAT_DATA },
    { "AUDIO",       TRACK_FORMAT_AUDIO },
    { "MODE2_FORM1", TRACK_FORMAT_XA },
    { "AUDIO",       TRACK_FORMAT_AUDIO },
  };
  const char *toc_name = "cdrdao-track-formats.toc";
  const char *bin_name = "cdrdao-track-formats.bin";
  FILE *toc;
  CdIo_t *p_cdio;
  unsigned int i;
  int ret = 0;

  if (write_zeros(bin_name, 10 * CDIO_CD_FRAMESIZE_RAW))
    return 1;
  toc = fopen(toc_name, "w");
  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    remove(bin_name);
    return 1;
  }
  for (i = 0; i < sizeof(tracks) / sizeof(tracks[0]); i++)
    fprintf(toc, "TRACK %s\nFILE \"%s\" 00:00:00 00:00:10\n",
	    tracks[i].mode, bin_name);
  fclose(toc);

  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (!p_cdio) {
    fprintf(stderr, "Incorrect: %s doesn't open.\n", toc_name);
    remove(bin_name);
    return 1;
  }
  for (i = 0; i < sizeof(tracks) / sizeof(tracks[0]); i++) {
    if (tracks[i].format != cdio_get_track_format(p_cdio, i + 1)) {
      fprintf(stderr, "Incorrect: %s track %u (%s) format.\n",
	      toc_name, i + 1, tracks[i].mode);
      ret = 1;
    }
  }
  cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

/* Write a TOC with an audio track of its own data file, followed by
   psz_keyword with psz_msf, and check whether it parses and opens */
static int
check_msf_toc(const char *psz_keyword, const char *psz_msf, bool b_valid)
{
  const char *toc_name = "cdrdao-bad-msf.toc";
  const char *bin_name = "cdrdao-bad-msf.bin";
  FILE *toc;
  CdIo_t *p_cdio;
  int ret = 0;

  if (write_zeros(bin_name, 4 * CDIO_CD_FRAMESIZE_RAW))
    return 1;
  toc = fopen(toc_name, "w");
  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    remove(bin_name);
    return 1;
  }
  fprintf(toc, "CD_DA\nTRACK AUDIO\nDATAFILE \"%s\"\n%s %s\n",
          bin_name, psz_keyword, psz_msf);
  fclose(toc);

  if (b_valid != cdio_is_tocfile(toc_name)) {
    fprintf(stderr, "Incorrect: %s %s %s.\n", psz_keyword, psz_msf,
            b_valid ? "doesn't parse" : "parses");
    ret = 1;
  }
  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (b_valid != (NULL != p_cdio)) {
    fprintf(stderr, "Incorrect: %s %s %s.\n", psz_keyword, psz_msf,
            b_valid ? "doesn't open" : "opened");
    ret = 1;
  }
  if (p_cdio)
    cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

/* MSF strings that must be rejected */
static const char *const bad_msf[] = {
  "xx",
  "00:00:x",            /* frames not a digit */
  "00:x:00",
  "x:00:00",
  "477218:00:00",       /* the LBA doesn't fit in an lba_t */
  "954437:10:43",       /* used to wrap around to a negative LBA */
  "99999999999999999999:00:00",
  "00:60:00",
  "00:00:75",
  "00:00:000",
  "00:000:00",
  "00:00",
  "",
};

/* A track keyword given an invalid MSF string must be rejected, and the
   same TOC with a valid one accepted */
static int
check_bad_msf(const char *psz_keyword)
{
  int ret = check_msf_toc(psz_keyword, "00:00:00", true);
  unsigned int i;

  /* More minutes than a CD holds, as an offset into a long file can
     have, and the largest MSF whose LBA fits in an lba_t */
  if (check_msf_toc(psz_keyword, "180:00:00", true)
      || check_msf_toc(psz_keyword, "477217:59:74", true))
    ret = 1;

  for (i = 0; i < sizeof(bad_msf) / sizeof(bad_msf[0]); i++)
    if (bad_msf[i][0] && check_msf_toc(psz_keyword, bad_msf[i], false))
      ret = 1;
  return ret;
}

/* The length of a DATAFILE given as an invalid MSF string must be
   rejected. A length whose frames aren't digits used to be accepted as
   -1 sectors */
static int
check_bad_datafile_length(void)
{
  const char *toc_name = "cdrdao-bad-length.toc";
  const char *bin_name = "cdrdao-bad-length.bin";
  unsigned int i;
  int ret = 0;

  if (write_zeros(bin_name, 4 * CDIO_CD_FRAMESIZE_RAW))
    return 1;
  for (i = 0; i < sizeof(bad_msf) / sizeof(bad_msf[0]); i++) {
    FILE *toc;
    CdIo_t *p_cdio;

    if (!bad_msf[i][0])
      continue;
    toc = fopen(toc_name, "w");
    if (!toc) {
      fprintf(stderr, "Unable to create %s\n", toc_name);
      ret = 1;
      break;
    }
    fprintf(toc, "CD_DA\nTRACK AUDIO\nDATAFILE \"%s\" %s\n"
            "TRACK AUDIO\nDATAFILE \"%s\"\n", bin_name, bad_msf[i], bin_name);
    fclose(toc);
    p_cdio = cdio_open_cdrdao(toc_name);
    remove(toc_name);
    if (p_cdio) {
      fprintf(stderr, "Incorrect: DATAFILE length %s opened.\n", bad_msf[i]);
      cdio_destroy(p_cdio);
      ret = 1;
    }
  }
  remove(bin_name);
  return ret;
}

/* cdio_read() past the end of the image stops in the last track: it
   used to go on into the lead-out entry, which has no data, and from
   there past the end of tocent[]. Only a memory checker sees that */
static int
check_read_past_end(void)
{
  const char *toc_name = "cdrdao-read-past-end.toc";
  const char *bin_name = "cdrdao-read-past-end.bin";
  const size_t i_size = 4 * CDIO_CD_FRAMESIZE_RAW;
  char *buf;
  FILE *toc;
  CdIo_t *p_cdio;
  ssize_t i_read;
  int ret = 0;

  if (write_zeros(bin_name, i_size))
    return 1;
  buf = malloc(2 * i_size);
  toc = fopen(toc_name, "w");
  if (!buf || !toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    free(buf);
    if (toc)
      fclose(toc);
    remove(bin_name);
    return 1;
  }
  fprintf(toc, "CD_DA\nTRACK AUDIO\nFILE \"%s\" 0\n", bin_name);
  fclose(toc);

  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  if (!p_cdio) {
    fprintf(stderr, "Can't open %s\n", toc_name);
    free(buf);
    remove(bin_name);
    return 1;
  }
  if (cdio_lseek(p_cdio, 0, SEEK_SET) < 0) {
    fprintf(stderr, "Can't seek in %s\n", toc_name);
    ret = 1;
  } else {
    i_read = cdio_read(p_cdio, buf, 2 * i_size);
    if (i_read < 0 || (size_t) i_read > i_size) {
      fprintf(stderr, "Incorrect: read %ld bytes past the end of %s\n",
              (long) i_read, toc_name);
      ret = 1;
    }
  }
  cdio_destroy(p_cdio);
  free(buf);
  remove(bin_name);
  return ret;
}

/* Write psz_body to a TOC file next to a 4-sector data file and open
   it. Both files are removed again. */
static CdIo_t *
open_toc(const char *psz_body)
{
  const char *toc_name = "cdrdao-keywords.toc";
  FILE *toc = fopen(toc_name, "w");
  CdIo_t *p_cdio;

  if (!toc) {
    fprintf(stderr, "Unable to create %s\n", toc_name);
    return NULL;
  }
  fprintf(toc, "%s", psz_body);
  fclose(toc);
  p_cdio = cdio_open_cdrdao(toc_name);
  remove(toc_name);
  return p_cdio;
}

/* A keyword given twice replaces the first value, and a TOC file that
   fails after its first track is rejected. The first value, and the
   tracks read before the error, used to be leaked, which only a memory
   checker sees */
static int
check_repeated_keywords(void)
{
  const char *bin_name = "cdrdao-keywords.bin";
  CdIo_t *p_cdio;
  char *psz;
  int ret = 0;

  if (write_zeros(bin_name, 4 * CDIO_CD_FRAMESIZE_RAW))
    return 1;
  p_cdio = open_toc("CD_DA\n"
                    "CATALOG \"0000000000001\"\n"
                    "CATALOG \"0000000000002\"\n"
                    "TRACK AUDIO\n"
                    "ISRC \"USAAA0000001\"\n"
                    "ISRC \"USAAA0000002\"\n"
                    "FILE \"cdrdao-keywords.bin\" 0\n"
                    "DATAFILE \"cdrdao-keywords.bin\"\n");
  if (!p_cdio) {
    fprintf(stderr,
            "Incorrect: repeated CATALOG, FILE and ISRC don't open.\n");
    remove(bin_name);
    return 1;
  }
  psz = cdio_get_track_isrc(p_cdio, 1);
  if (!psz || strcmp(psz, "USAAA0000002")) {
    fprintf(stderr, "Incorrect: ISRC is %s, not the last one given.\n",
            psz ? psz : "(none)");
    ret = 1;
  }
  free(psz);
  psz = cdio_get_mcn(p_cdio);
  if (!psz || strcmp(psz, "0000000000002")) {
    fprintf(stderr, "Incorrect: CATALOG is %s, not the last one given.\n",
            psz ? psz : "(none)");
    ret = 1;
  }
  free(psz);
  cdio_destroy(p_cdio);

  /* The second track is longer than the file */
  p_cdio = open_toc("CD_DA\n"
                    "TRACK AUDIO\n"
                    "ISRC \"USAAA0000001\"\n"
                    "FILE \"cdrdao-keywords.bin\" 0\n"
                    "TRACK AUDIO\n"
                    "FILE \"cdrdao-keywords.bin\" 0 50:00:00\n");
  if (p_cdio) {
    fprintf(stderr, "Incorrect: a track longer than its file opened.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  remove(bin_name);
  return ret;
}

/* @count audio sectors, all bytes of each its number from @first on. */
static int
write_numbered(const char *name, int first, int count)
{
  FILE *f = fopen(name, "wb");
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW];
  int i;

  if (!f) {
    fprintf(stderr, "Unable to create %s\n", name);
    return 1;
  }
  for (i = 0; i < count; i++) {
    memset(buf, first + i, sizeof(buf));
    fwrite(buf, 1, sizeof(buf), f);
  }
  fclose(f);
  return 0;
}

/* Tracks from several files follow each other on the disc, wherever in
   their files they begin, and are read from their own file. */
static int
check_several_files(void)
{
  static const char *const toc[] = {
    "FILE \"cdrdao-a.bin\" 0\n",            /* 10 sectors, 0 to 9 */
    "FILE \"cdrdao-b.bin\" 00:00:05\n",     /* its 5 on, 15 to 29 */
    "FILE \"cdrdao-b.bin\" 00:00:12\n",     /* its 12 on, 22 to 29 */
    "FILE \"cdrdao-c.bin\" 0 00:00:08\nSTART 00:00:03\n" };
  /* Sector n of the disc is number n, or n + 5 from file b on. */
  static const lsn_t start[] = { 0, 10, 17, 28, 33 };
  char text[400] = "CD_DA\n";
  uint8_t buf[CDIO_CD_FRAMESIZE_RAW];
  CdIo_t *p_cdio;
  int i, ret = 0;

  if (write_numbered("cdrdao-a.bin", 0, 10)
      || write_numbered("cdrdao-b.bin", 10, 20)
      || write_numbered("cdrdao-c.bin", 30, 10))
    return 1;
  for (i = 0; i < 4; i++) {
    strcat(text, "TRACK AUDIO\n");
    strcat(text, toc[i]);
  }
  p_cdio = open_toc(text);
  if (!p_cdio) {
    fprintf(stderr, "Incorrect: a TOC of several files doesn't open.\n");
    ret = 1;
    goto done;
  }
  for (i = 0; i < 5; i++) {
    lsn_t lsn = cdio_get_track_lsn(p_cdio, i < 4 ? i + 1
                                   : CDIO_CDROM_LEADOUT_TRACK);
    if (start[i] != lsn) {
      fprintf(stderr, "Incorrect: several files: track %d at %ld, not %ld.\n",
              i + 1, (long) lsn, (long) start[i]);
      ret = 1;
    }
  }
  for (i = 0; i < 33; i++) {
    const int want = i < 10 ? i : i + 5;
    if (DRIVER_OP_SUCCESS != cdio_read_audio_sector(p_cdio, buf, i)
        || want != buf[0] || want != buf[sizeof(buf) - 1]) {
      fprintf(stderr, "Incorrect: several files: sector %d is %d, not %d.\n",
              i, buf[0], want);
      ret = 1;
      break;
    }
  }
  /* The second track's first bytes, through lseek() and read(). */
  if (0 > cdio_lseek(p_cdio, 10 * CDIO_CD_FRAMESIZE_RAW + 1, SEEK_SET)) {
    fprintf(stderr, "Incorrect: several files: no seek to track 2.\n");
    ret = 1;
  } else if (7 != cdio_read(p_cdio, buf, 7) || 15 != buf[0] || 15 != buf[6]) {
    fprintf(stderr, "Incorrect: several files: track 2 reads %d.\n", buf[0]);
    ret = 1;
  }
  cdio_destroy(p_cdio);

  /* A pregap in the file, and no length: the disc ends where it does. */
  p_cdio = open_toc("CD_DA\nTRACK AUDIO\nFILE \"cdrdao-a.bin\" 0\n"
                    "START 00:00:03\n");
  if (!p_cdio || 3 != cdio_get_track_lsn(p_cdio, 1)
      || 10 != cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK)) {
    fprintf(stderr, "Incorrect: the lead-out of a file with a pregap.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);

 done:
  remove("cdrdao-a.bin");
  remove("cdrdao-b.bin");
  remove("cdrdao-c.bin");
  return ret;
}

/* Raw audio is big-endian in cdrdao's files, unless SWAP says otherwise;
   a WAVE file is not. Data and sub-channels are as they are. */
static int
check_byte_order(void)
{
  static const struct {
    const char *name, *toc;
    unsigned int skip;		/* bytes after each sector */
    int wave, swapped;
  } cases[] = {
    { "FILE",      "TRACK AUDIO\nFILE \"cdrdao-order.bin\" 0\n", 0, 0, 1 },
    { "AUDIOFILE", "TRACK AUDIO\nAUDIOFILE \"cdrdao-order.bin\" 0\n", 0, 0, 1 },
    { "a length",  "TRACK AUDIO\nFILE \"cdrdao-order.bin\" 0 00:00:03\n",
      0, 0, 1 },
    { "SWAP", "TRACK AUDIO\nFILE \"cdrdao-order.bin\" SWAP 0\n", 0, 0, 0 },
    { "DATAFILE",  "TRACK AUDIO\nDATAFILE \"cdrdao-order.bin\"\n", 0, 0, 1 },
    { "RW_RAW", "TRACK AUDIO RW_RAW\nDATAFILE \"cdrdao-order.bin\"\n",
      CDIO_CD_FRAMESIZE_SUB, 0, 1 },
    /* In a FILE it would have to be a whole one. */
    { "a WAVE file", "TRACK AUDIO\nDATAFILE \"cdrdao-order.bin\"\n", 0, 1, 0 },
    { "data", "TRACK MODE1_RAW\nDATAFILE \"cdrdao-order.bin\"\n", 0, 0, 0 } };
  static uint8_t image[3 * RW_RAW_BLOCKSIZE], want[sizeof(image)];
  uint8_t buf[RW_RAW_BLOCKSIZE];
  char text[200];
  unsigned int i, j;
  int ret = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const size_t block = CDIO_CD_FRAMESIZE_RAW + cases[i].skip;
    FILE *f = fopen("cdrdao-order.bin", "wb");
    CdIo_t *p_cdio;

    if (!f) {
      fprintf(stderr, "Unable to create cdrdao-order.bin\n");
      return 1;
    }
    for (j = 0; j < sizeof(image); j++)
      image[j] = (uint8_t) (j * 7 + j / 256);
    if (cases[i].wave) {
      memcpy(image, "RIFF", 4);
      memcpy(image + 8, "WAVE", 4);
    }
    fwrite(image, block, 3, f);
    fclose(f);
    memcpy(want, image, sizeof(image));
    for (j = 0; cases[i].swapped && j < 3; j++)
      swap_samples(want + j * block, CDIO_CD_FRAMESIZE_RAW);

    snprintf(text, sizeof(text), "CD_DA\n%s", cases[i].toc);
    p_cdio = open_toc(text);
    if (!p_cdio) {
      fprintf(stderr, "Incorrect: byte order: %s doesn't open.\n",
              cases[i].name);
      ret = 1;
      continue;
    }
    for (j = 0; j < 3; j++)
      if (DRIVER_OP_SUCCESS != cdio_read_audio_sector(p_cdio, buf, (lsn_t) j)
          || memcmp(buf, want + j * block, CDIO_CD_FRAMESIZE_RAW)) {
        fprintf(stderr, "Incorrect: byte order: %s, sector %u.\n",
                cases[i].name, j);
        ret = 1;
      }
    if (cases[i].skip
        && (DRIVER_OP_SUCCESS
            != cdio_read_audio_sectors_sub(p_cdio, buf, 1,
                                           CDIO_READ_SUB_PW_RAW, 1)
            || memcmp(buf, want + block, block))) {
      fprintf(stderr, "Incorrect: byte order: %s, sub-channel.\n",
              cases[i].name);
      ret = 1;
    }
    /* From within a sample, and on from there. */
    if (0 == cases[i].skip && strncmp(cases[i].toc, "TRACK MODE", 10)) {
      const size_t at = CDIO_CD_FRAMESIZE_RAW + 5;
      if (0 > cdio_lseek(p_cdio, (off_t) at, SEEK_SET)
          || 4 != cdio_read(p_cdio, buf, 4) || 3 != cdio_read(p_cdio, buf + 4, 3)
          || memcmp(buf, want + at, 7)) {
        fprintf(stderr, "Incorrect: byte order: %s, cdio_read().\n",
                cases[i].name);
        ret = 1;
      }
    }
    cdio_destroy(p_cdio);
  }
  remove("cdrdao-order.bin");
  return ret;
}

/* CD-TEXT the way cdrdao read-toc writes it: a LANGUAGE_MAP and binary
   items (SIZE_INFO, TOC_INFO1, GENRE) in braces, over several lines */
static int
check_cdrdao_cdtext(void)
{
  const char *bin_name = "cdrdao-keywords.bin";
  CdIo_t *p_cdio;
  cdtext_t *p_cdtext;
  const char *psz;
  int ret = 0;

  if (write_zeros(bin_name, 4 * CDIO_CD_FRAMESIZE_RAW))
    return 1;
  p_cdio = open_toc("CD_DA\n"
                    "\n"
                    "CD_TEXT {\n"
                    "  LANGUAGE_MAP {\n"
                    "    0: 9\n"
                    "  }\n"
                    "  LANGUAGE 0 {\n"
                    "    TITLE \"Album\"\n"
                    "    PERFORMER \"Artist\"\n"
                    "    GENRE { 0,  0,  0}\n"
                    "    TOC_INFO1\n"
                    "    { 1,  1,  1,  0}\n"
                    "    SIZE_INFO { 0,  1,  1,  0,  2,  2,  0,  0,  0,  0,  0,  0,\n"
                    "                0,  0,  0,  0,  0,  0,  0,  3,  3,  0,  0,  0,\n"
                    "                0,  0,  0,  0,  9,  0,  0,  0,  0,  0,  0,  0}\n"
                    "  }\n"
                    "}\n"
                    "\n"
                    "TRACK AUDIO\n"
                    "CD_TEXT {\n"
                    "  LANGUAGE 0 {\n"
                    "    TITLE \"Song\"\n"
                    "    PERFORMER \"Singer\"\n"
                    "  }\n"
                    "}\n"
                    "FILE \"cdrdao-keywords.bin\" 0\n");
  if (!p_cdio) {
    fprintf(stderr, "Incorrect: cdrdao's CD-TEXT doesn't open.\n");
    remove(bin_name);
    return 1;
  }

  p_cdtext = cdio_get_cdtext(p_cdio);
  if (!p_cdtext) {
    fprintf(stderr, "Incorrect: cdrdao's CD-TEXT isn't read.\n");
    ret = 1;
  } else {
    const struct { cdtext_field_t field; track_t track; const char *value; }
      expect[] = {
        { CDTEXT_FIELD_TITLE, 0, "Album" },
        { CDTEXT_FIELD_PERFORMER, 0, "Artist" },
        { CDTEXT_FIELD_TITLE, 1, "Song" },
        { CDTEXT_FIELD_PERFORMER, 1, "Singer" },
      };
    unsigned int i;

    for (i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
      psz = cdtext_get_const(p_cdtext, expect[i].field, expect[i].track);
      if (!psz || strcmp(psz, expect[i].value)) {
        fprintf(stderr, "Incorrect: CD-TEXT %s of track %d is %s, not %s.\n",
                cdtext_field2str(expect[i].field), expect[i].track,
                psz ? psz : "(none)", expect[i].value);
        ret = 1;
      }
    }
    /* The binary GENRE is not kept, rather than kept as text */
    psz = cdtext_get_const(p_cdtext, CDTEXT_FIELD_GENRE, 0);
    if (psz) {
      fprintf(stderr, "Incorrect: binary GENRE read as \"%s\".\n", psz);
      ret = 1;
    }
  }
  cdio_destroy(p_cdio);
  remove(bin_name);
  return ret;
}

int
main(int argc, const char *argv[])
{
  const char *toc_file[NUM_GOOD_TOCS] = {
    "cdtext.toc",
    "t1.toc",
    "t2.toc",
    "t3.toc",
    "t4.toc",
    "t5.toc",
    "t6.toc",
    "t7.toc",
    "t8.toc",
    "t9.toc",
    "t10.toc",
    "data1.toc",
    "data2.toc",
    "data5.toc",
    "data6.toc",
    "data7.toc",
    "vcd2.toc",
  };

  const char *badtoc_file[NUM_BAD_TOCS] = {
    "bad-msf-1.toc",
    "bad-msf-2.toc",
    "bad-msf-3.toc",
    "bad-cat1.toc",
    "bad-cat2.toc",
    "bad-cat3.toc",
    "bad-file.toc",
    "bad-mode1.toc",
    "bad-tracknum-exceeded.toc",
    "bad-tracknum-overflow.toc",
    "bad-pretrack-isrc.toc",
  };
  int ret=0;
  unsigned int i;
  char psz_tocfile[500];
  unsigned int verbose = (argc > 1);

  if (check_no_tracks() || check_track_without_mode() || check_rw_raw() ||
      check_no_subchannel() || check_track_formats() ||
      check_mode2_sectors() || check_data_sectors())
    ret = 1;
  if (check_datafile_mode("AUDIO", 2352)
      || check_datafile_mode("MODE1", 2048)
      || check_datafile_mode("MODE1_RAW", 2352)
      || check_datafile_mode("MODE2", 2336)
      || check_datafile_mode("MODE2_FORM1", 2048)
      || check_datafile_mode("MODE2_FORM2", 2324)
      || check_datafile_mode("MODE2_FORM_MIX", 2336)
      || check_datafile_mode("MODE2_RAW", 2352))
    ret = 1;

  if (check_bad_msf("START") || check_bad_msf("PREGAP")
      || check_bad_msf("SILENCE"))
    ret = 1;
  if (check_bad_datafile_length() || check_read_past_end())
    ret = 1;
  if (check_several_files() || check_byte_order())
    ret = 1;
  if (check_repeated_keywords() || check_cdrdao_cdtext())
    ret = 1;
#ifdef HAVE_CHDIR
      if (0 == chdir(DATA_DIR))
#endif
      {
          psz_tocfile[sizeof(psz_tocfile)-1] = '\0';

          cdio_loglevel_default = verbose ? CDIO_LOG_DEBUG : CDIO_LOG_WARN;
          for (i=0; i<NUM_GOOD_TOCS; i++) {
              CdIo_t *p_cdio;
              snprintf(psz_tocfile, sizeof(psz_tocfile)-1,
                       "%s/%s", DATA_DIR, toc_file[i]);
              if (!cdio_is_tocfile(psz_tocfile) ||
                  !(p_cdio = cdio_open_cdrdao(psz_tocfile))) {
                  fprintf(stderr,
                          "Incorrect: %s doesn't parse as a cdrdao TOC file.\n",                         toc_file[i]);
                  ret=i+1;
              } else {
                  cdio_destroy(p_cdio);
                  if (verbose)
                      printf("Correct: %s parses as a cdrdao TOC file.\n",
                             toc_file[i]);
              }
          }

          for (i=0; i<NUM_BAD_TOCS; i++) {
              snprintf(psz_tocfile, sizeof(psz_tocfile)-1,
                       "%s/%s", DATA_DIR, badtoc_file[i]);
              if (!cdio_is_tocfile(psz_tocfile)) {
                  if (verbose)
                      printf("Correct: %s doesn't parse as a cdrdao TOC file.\n",
                         badtoc_file[i]);
              } else {
                  fprintf(stderr,
                          "Incorrect: %s parses as a cdrdao TOC file.\n",
                          badtoc_file[i]);
                  ret+=50*i+1;
                  break;
              }
          }

          /*
          {
              CdIo_t *p_cdio;
              snprintf(psz_tocfile, sizeof(psz_tocfile)-1,
                       "%s/%s", DATA_DIR, "cdda.toc");

              p_cdio = cdio_open (psz_tocfile, DRIVER_CDRDAO);
              if (!p_cdio) {
                  fprintf(stderr, "Can't open %s as a cdrdao TOC file.\n",
                          psz_tocfile);
                  exit(5);
              }

              check_mmc_supported(p_cdio, 1);
              check_access_mode(p_cdio, "image");
              check_get_arg_source(p_cdio, psz_tocfile);
              cdio_destroy(p_cdio);
          }
          */


      }

  return ret;
}
