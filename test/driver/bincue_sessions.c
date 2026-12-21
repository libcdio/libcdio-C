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
   BIN/CUE: a disc's sessions, as REM SESSION lines give them, and
   EAC's placeholder for an Enhanced CD's data track.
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

#include <cdio/cdio.h>
#include <cdio/logging.h>
#include "bincue_helper.h"

/* Sessions, as REM SESSION gives them: an Enhanced CD's audio, 300
   sectors in the first, and its data track in the second. Between them
   the disc has the first session's lead-out (6750 sectors), the
   second's lead-in (4500) and the data track's pregap (150), unless
   REM LEAD-OUT, REM LEAD-IN and REM PREGAP give others. Track 2, its
   pregap, track 1's length (to track 2, as a drive's TOC has it), the
   lead-out and the last session are @t2, @pregap, @t1_count, @leadout
   and @last. */
static int
check_session_toc(CdIo_t *p_cdio, const char *what, lsn_t t2, lsn_t pregap,
                  lsn_t t1_count, lsn_t leadout, lsn_t last)
{
  lsn_t got_last = CDIO_INVALID_LSN;
  driver_return_code_t rc = cdio_get_last_session(p_cdio, &got_last);

  if (cdio_get_track_lsn(p_cdio, 2) != t2
      || cdio_get_track_pregap_lsn(p_cdio, 2) != pregap
      || (lsn_t) cdio_get_track_sec_count(p_cdio, 1) != t1_count
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != leadout
      || (last >= 0 ? DRIVER_OP_SUCCESS != rc || got_last != last
          : DRIVER_OP_UNSUPPORTED != rc)) {
    printf("Incorrect: %s: track 2 at %ld, its pregap at %ld, track 1 %u "
           "sectors, the lead-out at %ld, the last session at %ld (%d); not "
           "%ld, %ld, %ld, %ld and %ld.\n", what,
           (long) cdio_get_track_lsn(p_cdio, 2),
           (long) cdio_get_track_pregap_lsn(p_cdio, 2),
           cdio_get_track_sec_count(p_cdio, 1),
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK),
           (long) got_last, (int) rc, (long) t2, (long) pregap,
           (long) t1_count, (long) leadout, (long) last);
    return 1;
  }
  return 0;
}

/* A FILE a track, so that no FILE holds what is between the sessions:
   as Redump's dumpers write it (REM SESSION 01 first, the standard
   lengths given), with other lengths, with no lengths at all, and with
   the data track's pregap in its FILE (an INDEX 00). */
static int
check_sessions_in_files(void)
{
  static const struct {
    const char *what, *cue;
    lsn_t data;  /* the data track's FILE's first sector */
    lsn_t t2, pregap;
  } c[] = {
    { "Redump's sessions",
      "REM SESSION 01\n"
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM LEAD-OUT 01:30:00\n"
      "REM SESSION 02\n"
      "REM LEAD-IN 01:00:00\n"
      "REM PREGAP 00:02:00\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    INDEX 01 00:00:00\n", 11700, 11700, 11550 },
    { "sessions with other lengths",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM LEAD-OUT 00:10:00\n"
      "REM SESSION 02\n"
      "REM LEAD-IN 00:20:00\n"
      "REM PREGAP 00:01:00\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    INDEX 01 00:00:00\n", 2625, 2625, 2550 },
    { "REM SESSION alone",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM SESSION 02\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    INDEX 01 00:00:00\n", 11700, 11700, 11550 },
    { "a session's pregap in its FILE",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM SESSION 02\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    INDEX 00 00:00:00\n"
      "    INDEX 01 00:02:00\n", 11550, 11700, 11550 },
    { "a REM PREGAP and a PREGAP, which is one pregap",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM SESSION 02\n"
      "REM PREGAP 00:02:00\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    PREGAP 00:02:00\n"
      "    INDEX 01 00:00:00\n", 11700, 11700, 11550 },
    { "the last session's REM LEAD-OUT, a length",
      "FILE \"bincue-1.bin\" BINARY\n"
      "  TRACK 01 AUDIO\n"
      "    INDEX 01 00:00:00\n"
      "REM SESSION 02\n"
      "FILE \"bincue-2.bin\" BINARY\n"
      "  TRACK 02 MODE1/2352\n"
      "    INDEX 01 00:00:00\n"
      "REM LEAD-OUT 00:01:00\n", 11700, 11700, 11550 },
  };
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;
  size_t k;

  for (k = 0; k < sizeof(c) / sizeof(c[0]); k++) {
    CdIo_t *p_cdio;
    lsn_t end = c[k].t2 + 200;

    if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
        || write_sectors("bincue-2.bin", c[k].data, end - c[k].data, RAW_LE,
                         false))
      return 1;
    if (!(p_cdio = open_cue(c[k].cue))) {
      printf("Incorrect: %s don't open.\n", c[k].what);
      remove_files();
      return 1;
    }
    if (check_session_toc(p_cdio, c[k].what, c[k].t2, c[k].pregap, c[k].t2,
                          end, c[k].t2))
      ret = 1;
    /* The first session's last sector and the second's first; nothing
       between them but the pregap, which is silence if no FILE has it. */
    if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 299, 1)
        || holds_sector(buf, sizeof(buf), 299, c[k].what)
        || DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 300, 1)
        || DRIVER_OP_SUCCESS
           == cdio_read_audio_sectors(p_cdio, buf, c[k].pregap - 1, 1)
        || (c[k].data == c[k].pregap
            ? DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf,
                                                           c[k].pregap, 1)
              || holds_sector(buf, sizeof(buf), c[k].pregap, c[k].what)
            : reads_silence(p_cdio, c[k].pregap, c[k].t2 - c[k].pregap,
                            c[k].what))
        || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf,
                                                         c[k].t2, 1)
        || holds_sector(buf, sizeof(buf), c[k].t2, c[k].what)) {
      printf("Incorrect: reads of %s.\n", c[k].what);
      ret = 1;
    }
    cdio_destroy(p_cdio);
    remove_files();
  }
  return ret;
}

/* One FILE for the disc, which holds what is between the sessions, as
   IsoBuster writes it: its sectors are the disc's, and a REM LEAD-OUT
   after the last session is where the disc ends, the FILE holding its
   lead-out after it. */
static int
check_sessions_in_one_file(void)
{
  static const char *cue[] = {
    "REM SESSION 01\n"
    "FILE \"bincue-1.bin\" BINARY\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "REM LEAD-OUT 00:04:00\n"
    "REM SESSION 02\n"
    "  TRACK 02 MODE1/2352\n"
    "    INDEX 01 02:36:00\n"
    "REM LEAD-OUT 02:38:50\n",
    /* The FILE holds the lead-in and pregap too; and a lead-out before
       the last INDEX is none. */
    "FILE \"bincue-1.bin\" BINARY\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "REM SESSION 02\n"
    "REM LEAD-IN 01:00:00\n"
    "REM PREGAP 00:02:00\n"
    "  TRACK 02 MODE1/2352\n"
    "    INDEX 01 02:36:00\n"
    "    INDEX 02 02:37:00\n"
    "REM LEAD-OUT 02:36:50\n",
    "FILE \"bincue-1.bin\" BINARY\n"
    "  TRACK 01 AUDIO\n"
    "    INDEX 01 00:00:00\n"
    "REM SESSION 02\n"
    "  TRACK 02 MODE1/2352\n"
    "    INDEX 01 02:36:00\n",
  };
  static const lsn_t leadout[] = { 11900, 12000, 12000 };
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;
  size_t k;

  for (k = 0; k < sizeof(cue) / sizeof(cue[0]); k++) {
    CdIo_t *p_cdio;

    if (write_sectors("bincue-1.bin", 0, 12000, RAW_LE, false))
      return 1;
    if (!(p_cdio = open_cue(cue[k]))) {
      printf("Incorrect: sessions in one FILE don't open.\n");
      remove_files();
      return 1;
    }
    if (check_session_toc(p_cdio, "sessions in one FILE", 11700,
                          CDIO_INVALID_LSN, 11700, leadout[k], 11700))
      ret = 1;
    /* The FILE's sectors are the disc's, the gap's too. */
    if (DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 300, 1)
        || holds_sector(buf, sizeof(buf), 300, "sessions in one FILE")
        || DRIVER_OP_SUCCESS != cdio_read_audio_sectors(p_cdio, buf, 11700, 1)
        || holds_sector(buf, sizeof(buf), 11700, "sessions in one FILE")) {
      printf("Incorrect: reads of sessions in one FILE.\n");
      ret = 1;
    }
    cdio_destroy(p_cdio);
    remove_files();
  }
  return ret;
}

/* A POSTGAP of the first session's last track is in that session, right
   after the track: before the lead-out, not after the lead-in. */
static int
check_postgap_before_session(void)
{
  CdIo_t *p_cdio;
  unsigned char buf[CDIO_CD_FRAMESIZE_RAW];
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 11775, 200, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "    POSTGAP 00:01:00\n"
                    "REM SESSION 02\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n");
  if (!p_cdio) {
    printf("Incorrect: a POSTGAP before a session doesn't open.\n");
    remove_files();
    return 1;
  }
  if (check_session_toc(p_cdio, "a POSTGAP before a session", 11775, 11625,
                        11775, 11975, 11775)
      || reads_silence(p_cdio, 300, 75, "a POSTGAP before a session")
      || DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 375, 1)
      || DRIVER_OP_SUCCESS == cdio_read_audio_sectors(p_cdio, buf, 11624, 1)
      || reads_silence(p_cdio, 11625, 150, "a pregap after a POSTGAP")) {
    printf("Incorrect: a POSTGAP before a session.\n");
    ret = 1;
  }
  cdio_destroy(p_cdio);
  remove_files();
  return ret;
}

/* REM SESSION lines that do not follow each other are remarks, as all
   REM lines were: one session. A REM SESSION with no track after it is
   not a CUE sheet. */
static int
check_bad_sessions(void)
{
  CdIo_t *p_cdio;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 500, RAW_LE, false))
    return 1;
  p_cdio = open_cue("REM SESSION 02\n"
                    "FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "REM SESSION 03\n"
                    "REM SESSION x\n"
                    "REM LEAD-IN 99:99:99\n"
                    "  TRACK 02 AUDIO\n"
                    "    INDEX 01 00:04:00\n");
  if (!p_cdio) {
    printf("Incorrect: REM SESSION lines out of order don't open.\n");
    remove_files();
    return 1;
  }
  if (check_session_toc(p_cdio, "REM SESSION out of order", 300,
                        CDIO_INVALID_LSN, 300, 500, -1))
    ret = 1;
  cdio_destroy(p_cdio);
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "REM SESSION 02\n");
  if (p_cdio) {
    printf("Incorrect: a REM SESSION without a track opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  /* Lengths whose sum is more than an lsn_t has. */
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "REM LEAD-OUT 470000:00:00\n"
                    "REM SESSION 02\n"
                    "REM LEAD-IN 470000:00:00\n"
                    "FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 02 MODE1/2352\n"
                    "    INDEX 01 00:00:00\n");
  if (p_cdio) {
    printf("Incorrect: a gap longer than a disc opens.\n");
    cdio_destroy(p_cdio);
    ret = 1;
  }
  remove_files();
  return ret;
}

/* EAC's placeholder for an Enhanced CD's data track it did not
   extract, TRACK MODEx/2xxx with an INDEX 00 at the end of the last
   FILE: dropped, with the lines after it, so the disc is its audio. A
   TRACK or FILE after it is refused. */
static int
check_eac_data_placeholder(void)
{
  static const char *const after[] = {
    "  TRACK 03 AUDIO\n    INDEX 01 00:00:00\n",
    "FILE \"bincue-1.bin\" BINARY\n",
  };
  CdIo_t *p_cdio;
  const char *psz_title;
  char cue[512];
  size_t k;
  int ret = 0;

  if (write_sectors("bincue-1.bin", 0, 300, RAW_LE, false)
      || write_sectors("bincue-2.bin", 300, 200, RAW_LE, false))
    return 1;
  p_cdio = open_cue("FILE \"bincue-1.bin\" BINARY\n"
                    "  TRACK 01 AUDIO\n"
                    "    INDEX 01 00:00:00\n"
                    "FILE \"bincue-2.bin\" BINARY\n"
                    "  TRACK 02 AUDIO\n"
                    "    TITLE \"Two\"\n"
                    "    INDEX 01 00:00:00\n"
                    "  TRACK 03 MODEx/2xxx\n"
                    "    TITLE \"Data\"\n"
                    "    FLAGS DCP\n"
                    "    INDEX 00 00:02:50\n");
  if (!p_cdio) {
    printf("Incorrect: a sheet with EAC's MODEx/2xxx track doesn't open.\n");
    remove_files();
    return 1;
  }
  psz_title = cdtext_get_const(cdio_get_cdtext(p_cdio), CDTEXT_FIELD_TITLE,
                               2);
  if (cdio_get_num_tracks(p_cdio) != 2
      || cdio_get_track_lsn(p_cdio, 2) != 300
      || cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK) != 500
      || cdio_get_discmode(p_cdio) != CDIO_DISC_MODE_CD_DA
      || !psz_title || strcmp(psz_title, "Two")
      || cdio_get_track_copy_permit(p_cdio, 2) != CDIO_TRACK_FLAG_FALSE) {
    printf("Incorrect: EAC's MODEx/2xxx track: %d tracks, track 2 at %ld "
           "titled %s, the lead-out at %ld; not 2, 300, Two and 500, "
           "or its FLAGS or disc mode.\n",
           (int) cdio_get_num_tracks(p_cdio),
           (long) cdio_get_track_lsn(p_cdio, 2),
           psz_title ? psz_title : "(none)",
           (long) cdio_get_track_lsn(p_cdio, CDIO_CDROM_LEADOUT_TRACK));
    ret = 1;
  }
  cdio_destroy(p_cdio);
  for (k = 0; k < sizeof(after) / sizeof(after[0]); k++) {
    snprintf(cue, sizeof(cue),
             "FILE \"bincue-1.bin\" BINARY\n"
             "  TRACK 01 AUDIO\n"
             "    INDEX 01 00:00:00\n"
             "  TRACK 02 MODEx/2xxx\n"
             "    INDEX 00 00:04:00\n"
             "%s", after[k]);
    p_cdio = open_cue(cue);
    if (p_cdio) {
      printf("Incorrect: a sheet with a line after EAC's MODEx/2xxx "
             "track opens: %s", after[k]);
      cdio_destroy(p_cdio);
      ret = 1;
    }
  }
  remove_files();
  return ret;
}

int
main(int argc, const char *argv[])
{
  int ret = 0;

  (void) argv;
  cdio_loglevel_default = (argc > 1) ? CDIO_LOG_DEBUG : CDIO_LOG_WARN;
  if (enter_test_dir("bincue_sessions.d"))
    return 1;
  if (check_sessions_in_files())
    ret = 1;
  if (check_sessions_in_one_file())
    ret = 1;
  if (check_postgap_before_session())
    ret = 1;
  if (check_bad_sessions())
    ret = 1;
  if (check_eac_data_placeholder())
    ret = 1;
  return ret;
}
