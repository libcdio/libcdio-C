/*
  Copyright (C) 2026 Robert Kausch <robert.kausch@freac.org>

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
  Haiku support for libcdio.

  Haiku publishes optical drives as raw devices below /dev/disk, e.g.
  /dev/disk/scsi/0/1/0/raw (ATAPI, AHCI and virtio drives all go through
  the SCSI stack) or /dev/disk/usb/0/0/raw.  The scsi_cd driver accepts
  the BeOS-style CD ioctls from <scsi.h> (B_SCSI_READ_CD, B_SCSI_PLAY_*,
  ...) and B_RAW_DEVICE_COMMAND, which passes an arbitrary CDB to the
  drive.  The latter gives us full SCSI-MMC access, so most of the
  functionality here is implemented on top of libcdio's MMC layer.
*/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#ifdef HAVE_STDBOOL_H
# include <stdbool.h>
#endif

#ifdef HAVE_STRING_H
# include <string.h>
#endif

#include <cdio/sector.h>
#include <cdio/util.h>
#include <cdio/mmc.h>
#include <cdio/mmc_hl_cmds.h>
#include <cdio/mmc_ll_cmds.h>
#include "cdio_assert.h"
#include "cdio_private.h"

#ifdef HAVE_HAIKU_CDROM

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <Drivers.h>
#include <scsi.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Root of the device tree that is scanned for optical drives. */
#define HAIKU_DISK_DEVICE_ROOT "/dev/disk"

/* Maximum directory depth below HAIKU_DISK_DEVICE_ROOT to scan,
   e.g. scsi/<bus>/<target>/<lun>/raw is 5 levels deep. */
#define HAIKU_MAX_SCAN_DEPTH 6

/* Subsystem (CAM) status values from <bus/SCSI.h>, which is a
   driver-kit header and not meant to be included by applications. */
#define HAIKU_CAM_REQ_CMP         0x01 /* request completed w/out error */
#define HAIKU_CAM_DATA_RUN_ERR    0x12 /* data overrun/underrun */
#define HAIKU_CAM_AUTOSNS_VALID   0x80 /* autosense data valid */
#define HAIKU_CAM_STATUS_MASK     0x3f

/* SCSI status byte value of a successful command. */
#define HAIKU_SCSI_STATUS_GOOD    0x00

/* Sense key reported after a reset or a medium change. */
#define HAIKU_SENSE_UNIT_ATTENTION 0x06

/* Number of audio frames transferred per B_SCSI_READ_CD request. */
#define HAIKU_MAX_READ_CD_BLOCKS  32

/* Return true for commands that read sectors. Their reply length is
   fixed by the request, so a short transfer means that the end of the
   buffer was not filled. */
static bool
is_sector_read_haiku(uint8_t opcode)
{
  switch (opcode) {
  case CDIO_MMC_GPCMD_READ_10:
  case CDIO_MMC_GPCMD_READ_12:
  case CDIO_MMC_GPCMD_READ_CD:
  case CDIO_MMC_GPCMD_READ_MSF:
    return true;
  default:
    return false;
  }
}

/* Big-endian fields of MMC replies. */
static uint16_t
get_be16_haiku(const uint8_t *p)
{
  return (uint16_t) ((p[0] << 8) | p[1]);
}

static uint32_t
get_be32_haiku(const uint8_t *p)
{
  return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16)
    | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

typedef enum {
  _AM_NONE,
  _AM_IOCTL,         /* Read audio using B_SCSI_READ_CD, rest via MMC. */
  _AM_READ_CD,       /* Read audio using MMC READ CD. */
  _AM_MMC_RDWR,      /* Like _AM_READ_CD, device opened read-write. */
  _AM_MMC_RDWR_EXCL, /* Like _AM_MMC_RDWR, device opened exclusively. */
} access_mode_t;

typedef struct {
  lba_t   start_lba; /* libcdio LBA, i.e. MMC LBA + CDIO_PREGAP_SECTORS */
  uint8_t control;   /* Q sub-channel CONTROL nibble */
} haiku_toc_entry_t;

typedef struct {
  /* Things common to all drivers like this.
     This must be first. */
  generic_img_private_t gen;

  access_mode_t access_mode;

  /* Entry info for each track, add 1 for leadout. */
  haiku_toc_entry_t tocent[CDIO_CD_MAX_TRACKS + 1];

  /* Disc type (from the full TOC) of the session each track is in:
     0x00 CD-DA or CD-ROM, 0x10 CD-I, 0x20 CD-ROM XA. */
  bool    session_format_valid;
  uint8_t session_format[CDIO_CD_MAX_TRACKS + 1];
} _img_private_t;

static bool read_toc_haiku (void *p_user_data);

static access_mode_t
str_to_access_mode_haiku(const char *psz_access_mode)
{
  const access_mode_t default_access_mode = _AM_IOCTL;

  if (NULL == psz_access_mode) return default_access_mode;

  if (!strcmp(psz_access_mode, "IOCTL"))
    return _AM_IOCTL;
  else if (!strcmp(psz_access_mode, "READ_CD"))
    return _AM_READ_CD;
  else if (!strcmp(psz_access_mode, "MMC_RDWR"))
    return _AM_MMC_RDWR;
  else if (!strcmp(psz_access_mode, "MMC_RDWR_EXCL"))
    return _AM_MMC_RDWR_EXCL;
  else {
    cdio_warn ("unknown access type: %s. Default IOCTL used.",
               psz_access_mode);
    return default_access_mode;
  }
}

/**
  Return true if the device at fd is a CD/DVD drive.
*/
static bool
is_cdrom_haiku(int fd)
{
  device_geometry geometry;
  int i;

  /* scsi_cd reports B_DEV_MEDIA_CHANGED once after a medium change. */
  for (i = 0; i < 2; i++) {
    memset(&geometry, 0, sizeof(geometry));
    if (ioctl(fd, B_GET_GEOMETRY, &geometry, sizeof(geometry)) == 0)
      return geometry.device_type == B_CD
        || geometry.device_type == B_WORM;
  }
  return false;
}

/**
  Run a SCSI MMC command.

  p_user_data   internal CD structure.
  i_timeout_ms  time in milliseconds we will wait for the command
                to complete.
  i_cdb         Size of p_cdb
  p_cdb         CDB bytes.
  e_direction   direction the transfer is to go.
  i_buf         Size of buffer
  p_buf         Buffer for data, both sending and receiving
 */
static driver_return_code_t
run_mmc_cmd_haiku(void *p_user_data, unsigned int i_timeout_ms,
                  unsigned int i_cdb, const mmc_cdb_t *p_cdb,
                  cdio_mmc_direction_t e_direction,
                  unsigned int i_buf, /*in/out*/ void *p_buf)
{
  _img_private_t *p_env = p_user_data;
  raw_device_command cmd;
  uint8_t sense[sizeof(p_env->gen.scsi_mmc_sense)];
  int i_try;

  if (i_cdb > sizeof(cmd.command)) return DRIVER_OP_BAD_PARAMETER;

  /* A command fails with UNIT ATTENTION after a medium change or bus
     reset. Unlike the block I/O path, B_RAW_DEVICE_COMMAND does no error
     recovery, so retry once in that case. */
  for (i_try = 0; i_try < 2; i_try++) {
    uint8_t cam_status;

    /* Do not keep the sense data of a first try that is retried. */
    p_env->gen.scsi_mmc_sense_valid = 0;

    memset(&cmd, 0, sizeof(cmd));
    memset(sense, 0, sizeof(sense));

    memcpy(cmd.command, p_cdb->field, i_cdb);
    cmd.command_length = i_cdb;
    /* B_RAW_DEVICE_REPORT_RESIDUAL makes the driver return the number of
       bytes actually transferred in data_length and the number of sense
       bytes actually received in sense_data_length. */
    cmd.flags = B_RAW_DEVICE_REPORT_RESIDUAL;
    if (SCSI_MMC_DATA_READ == e_direction)
      cmd.flags |= B_RAW_DEVICE_DATA_IN;
    if (SCSI_MMC_DATA_NONE != e_direction && 0 != i_buf) {
      cmd.data = p_buf;
      cmd.data_length = i_buf;
    }
    cmd.sense_data = sense;
    cmd.sense_data_length = sizeof(sense);
    cmd.timeout = (bigtime_t) i_timeout_ms * 1000;

    if (ioctl(p_env->gen.fd, B_RAW_DEVICE_COMMAND, &cmd, sizeof(cmd)) != 0) {
      cdio_info("B_RAW_DEVICE_COMMAND 0x%02x failed: %s",
                p_cdb->field[0], strerror(errno));
      return DRIVER_OP_ERROR;
    }

    cam_status = cmd.cam_status & HAIKU_CAM_STATUS_MASK;
    if (HAIKU_SCSI_STATUS_GOOD == cmd.scsi_status
        && (HAIKU_CAM_REQ_CMP == cam_status
            || HAIKU_CAM_DATA_RUN_ERR == cam_status)) {
      /* A short transfer (less data than the allocation length) is
         fine for replies whose length varies, like READ TOC or MODE
         SENSE, but not for sector reads: the end of the buffer would
         still hold old data. */
      if (SCSI_MMC_DATA_READ == e_direction && cmd.data_length < i_buf
          && is_sector_read_haiku(p_cdb->field[0])) {
        cdio_info("MMC command 0x%02x transferred only %lu of %u bytes",
                  p_cdb->field[0], (unsigned long) cmd.data_length, i_buf);
        return DRIVER_OP_ERROR;
      }
      return DRIVER_OP_SUCCESS;
    }

    /* Haiku may flag the sense data as valid without having received any
       (seen with ATAPI drives on AHCI), so check the length and the
       response code (fixed format) before using it. */
    if ((cmd.cam_status & HAIKU_CAM_AUTOSNS_VALID)
        && cmd.sense_data_length >= 8
        && cmd.sense_data_length <= sizeof(sense)
        && (0x70 == (sense[0] & 0x7f) || 0x71 == (sense[0] & 0x7f))) {
      /* Fixed format sense data: 8 bytes + additional sense length */
      int i_sense = 8 + sense[7];
      if (i_sense > (int) cmd.sense_data_length)
        i_sense = cmd.sense_data_length;
      memcpy(p_env->gen.scsi_mmc_sense, sense, i_sense);
      p_env->gen.scsi_mmc_sense_valid = i_sense;

      if (0 == i_try && HAIKU_SENSE_UNIT_ATTENTION == (sense[2] & 0x0f))
        continue;
    }

    cdio_info("MMC command %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x "
              "failed: cam status 0x%02x, scsi status 0x%02x, "
              "sense %x/%02x/%02x%s",
              p_cdb->field[0], p_cdb->field[1], p_cdb->field[2],
              p_cdb->field[3], p_cdb->field[4], p_cdb->field[5],
              p_cdb->field[6], p_cdb->field[7], p_cdb->field[8],
              p_cdb->field[9], cmd.cam_status, cmd.scsi_status,
              sense[2] & 0x0f, sense[12], sense[13],
              p_env->gen.scsi_mmc_sense_valid ? "" : " (no sense data)");
    break;
  }

  return DRIVER_OP_ERROR;
}

/**
   Reads audio sectors from CD device into data starting from lsn.
   Returns 0 if no error.
*/
static driver_return_code_t
read_audio_sectors_haiku (void *p_user_data, void *p_buf, lsn_t i_lsn,
                          unsigned int i_blocks)
{
  _img_private_t *p_env = p_user_data;

  if (_AM_IOCTL == p_env->access_mode) {
    uint8_t *p_dest = p_buf;
    lsn_t    lsn = i_lsn;
    unsigned int i_left = i_blocks;

    while (i_left > 0) {
      const unsigned int i_count = (i_left > HAIKU_MAX_READ_CD_BLOCKS)
        ? HAIKU_MAX_READ_CD_BLOCKS : i_left;
      /* B_SCSI_READ_CD expects an absolute MSF, i.e. it subtracts the
         2 second pregap itself. */
      const lba_t lba = cdio_lsn_to_lba(lsn);
      scsi_read_cd read_cd;

      memset(&read_cd, 0, sizeof(read_cd));
      read_cd.start_m  = lba / (CDIO_CD_SECS_PER_MIN * CDIO_CD_FRAMES_PER_SEC);
      read_cd.start_s  = (lba / CDIO_CD_FRAMES_PER_SEC) % CDIO_CD_SECS_PER_MIN;
      read_cd.start_f  = lba % CDIO_CD_FRAMES_PER_SEC;
      read_cd.length_m = i_count / (CDIO_CD_SECS_PER_MIN * CDIO_CD_FRAMES_PER_SEC);
      read_cd.length_s = (i_count / CDIO_CD_FRAMES_PER_SEC) % CDIO_CD_SECS_PER_MIN;
      read_cd.length_f = i_count % CDIO_CD_FRAMES_PER_SEC;
      read_cd.buffer_length = i_count * CDIO_CD_FRAMESIZE_RAW;
      read_cd.buffer = (char *) p_dest;
      read_cd.play = false;

      if (ioctl(p_env->gen.fd, B_SCSI_READ_CD, &read_cd,
                sizeof(read_cd)) != 0) {
        cdio_info("B_SCSI_READ_CD of lsn %d failed: %s; trying MMC READ CD",
                  lsn, strerror(errno));
        break;
      }

      p_dest += i_count * CDIO_CD_FRAMESIZE_RAW;
      lsn    += i_count;
      i_left -= i_count;
    }

    if (0 == i_left) return DRIVER_OP_SUCCESS;

    /* Fall back to MMC for what is left. */
    p_buf    = p_dest;
    i_lsn    = lsn;
    i_blocks = i_left;
  }

  return mmc_read_cd(p_env->gen.cdio, p_buf, i_lsn,
                     CDIO_MMC_READ_TYPE_CDDA,
                     false,  /* digital audio play */
                     false,  /* sync */
                     0,      /* header codes: none */
                     true,   /* user data */
                     false,  /* EDC/ECC */
                     0,      /* C2 error information */
                     0,      /* no sub-channel data */
                     CDIO_CD_FRAMESIZE_RAW, i_blocks);
}

/**
   Reads i_blocks of mode1 sectors from cd device into data starting
   from lsn.  Returns 0 if no error.
 */
static driver_return_code_t
read_mode1_sectors_haiku (void *p_user_data, void *p_buf, lsn_t i_lsn,
                          bool b_form2, unsigned int i_blocks)
{
  _img_private_t *p_env = p_user_data;

  return mmc_read_cd(p_env->gen.cdio, p_buf, i_lsn,
                     CDIO_MMC_READ_TYPE_MODE1,
                     false,   /* digital audio play */
                     false,   /* sync */
                     0,       /* header codes: none */
                     true,    /* user data */
                     b_form2, /* EDC/ECC */
                     0,       /* C2 error information */
                     0,       /* no sub-channel data */
                     b_form2 ? M2RAW_SECTOR_SIZE : CDIO_CD_FRAMESIZE,
                     i_blocks);
}

/**
   Reads a single mode1 sector from cd device into data starting
   from lsn.  Returns 0 if no error.
 */
static driver_return_code_t
read_mode1_sector_haiku (void *p_user_data, void *p_buf, lsn_t i_lsn,
                         bool b_form2)
{
  return read_mode1_sectors_haiku(p_user_data, p_buf, i_lsn, b_form2, 1);
}

/**
   Reads i_blocks of mode2 sectors from cd device into data starting
   from lsn.  Returns 0 if no error.
 */
static driver_return_code_t
read_mode2_sectors_haiku (void *p_user_data, void *p_buf, lsn_t i_lsn,
                          bool b_form2, unsigned int i_blocks)
{
  _img_private_t *p_env = p_user_data;
  driver_return_code_t rc;
  uint8_t *p_raw;
  unsigned int i;

  /* Read sub-header + user data + EDC/ECC (2336 bytes) for each sector. */
  if (b_form2)
    return mmc_read_cd(p_env->gen.cdio, p_buf, i_lsn,
                       CDIO_MMC_READ_TYPE_ANY,
                       false, false, 2, true, true, 0, 0,
                       M2RAW_SECTOR_SIZE, i_blocks);

  /* Form 1: strip the 8 byte sub-header and the EDC/ECC. */
  p_raw = malloc((size_t) M2RAW_SECTOR_SIZE * i_blocks);
  if (NULL == p_raw) return DRIVER_OP_ERROR;

  rc = mmc_read_cd(p_env->gen.cdio, p_raw, i_lsn,
                   CDIO_MMC_READ_TYPE_ANY,
                   false, false, 2, true, true, 0, 0,
                   M2RAW_SECTOR_SIZE, i_blocks);
  if (DRIVER_OP_SUCCESS == rc) {
    for (i = 0; i < i_blocks; i++)
      memcpy((uint8_t *) p_buf + (size_t) i * CDIO_CD_FRAMESIZE,
             p_raw + (size_t) i * M2RAW_SECTOR_SIZE + CDIO_CD_SUBHEADER_SIZE,
             CDIO_CD_FRAMESIZE);
  }

  free(p_raw);
  return rc;
}

/**
   Reads a single mode2 sector from cd device into data starting
   from lsn.  Returns 0 if no error.
 */
static driver_return_code_t
read_mode2_sector_haiku (void *p_user_data, void *p_buf, lsn_t i_lsn,
                         bool b_form2)
{
  return read_mode2_sectors_haiku(p_user_data, p_buf, i_lsn, b_form2, 1);
}

/**
  Read and cache the CD's Track Table of Contents and track info
  via a SCSI MMC READ TOC (format 0).
  Return true if successful or false if an error.
*/
static bool
read_toc_haiku (void *p_user_data)
{
  _img_private_t *p_env = p_user_data;
  mmc_cdb_t cdb = {{0, }};
  /* Header + one descriptor for each track and the lead-out. */
  uint8_t buf[4 + 8 * (CDIO_CD_MAX_TRACKS + 1)];
  unsigned int i_length, i_descriptors, i;
  track_t i_first, i_last;
  bool b_seen[CDIO_CD_MAX_TRACKS + 1];

  p_env->gen.toc_init = false;
  p_env->session_format_valid = false;

  memset(buf, 0, sizeof(buf));
  CDIO_MMC_SET_COMMAND(cdb.field, CDIO_MMC_GPCMD_READ_TOC);
  cdb.field[1] = 0x00; /* LBA addressing */
  cdb.field[2] = CDIO_MMC_READTOC_FMT_TOC;
  cdb.field[6] = 0;    /* starting track: all of them */
  CDIO_MMC_SET_READ_LENGTH16(cdb.field, sizeof(buf));

  if (DRIVER_OP_SUCCESS !=
      run_mmc_cmd_haiku(p_env, mmc_timeout_ms,
                        mmc_get_cmd_len(cdb.field[0]), &cdb,
                        SCSI_MMC_DATA_READ, sizeof(buf), buf)) {
    cdio_warn("unable to read the TOC of %s", p_env->gen.source_name);
    return false;
  }

  i_length = get_be16_haiku(buf) + 2;
  if (i_length > sizeof(buf)) i_length = sizeof(buf);
  i_first = buf[2];
  i_last  = buf[3];

  if (i_first < CDIO_CD_MIN_TRACK_NO || i_last > CDIO_CD_MAX_TRACKS
      || i_first > i_last || i_length < 4) {
    cdio_warn("invalid TOC: first track %u, last track %u, length %u",
              i_first, i_last, i_length);
    return false;
  }

  p_env->gen.i_first_track = i_first;
  p_env->gen.i_tracks      = i_last - i_first + 1;

  memset(b_seen, 0, sizeof(b_seen));
  i_descriptors = (i_length - 4) / 8;

  for (i = 0; i < i_descriptors; i++) {
    const uint8_t *p_desc = buf + 4 + 8 * i;
    const track_t  i_track = p_desc[2];
    const uint8_t  control = p_desc[1] & 0x0f;
    const int32_t  mmc_lba = (int32_t) get_be32_haiku(p_desc + 4);
    unsigned int   i_index;

    if (CDIO_CDROM_LEADOUT_TRACK == i_track)
      i_index = p_env->gen.i_tracks;
    else if (i_track >= i_first && i_track <= i_last)
      i_index = i_track - i_first;
    else
      continue;

    p_env->tocent[i_index].start_lba = cdio_lsn_to_lba(mmc_lba);
    p_env->tocent[i_index].control   = control;
    b_seen[i_index] = true;

    if (CDIO_CDROM_LEADOUT_TRACK != i_track)
      set_track_flags(&(p_env->gen.track_flags[i_track]), control);

    cdio_debug("TOC: track %u, control 0x%x, lba %d", i_track, control,
               p_env->tocent[i_index].start_lba);
  }

  for (i = 0; i <= p_env->gen.i_tracks; i++) {
    if (!b_seen[i]) {
      cdio_warn("TOC entry for %s %u missing",
                i == p_env->gen.i_tracks ? "lead-out of track" : "track",
                i + i_first);
      return false;
    }
  }

  p_env->gen.toc_init = true;
  return true;
}

/**
  Read the session disc types from the full TOC (READ TOC format 2).
  Each track entry tells which session the track is in; the A0 point of a
  session holds its disc type. Return true if successful.
*/
static bool
read_session_formats_haiku (_img_private_t *p_env)
{
  mmc_cdb_t cdb = {{0, }};
  uint8_t buf[4 + 11 * (CDIO_CD_MAX_TRACKS + 3 * CDIO_CD_MAX_SESSIONS)];
  uint8_t disc_type[CDIO_CD_MAX_SESSIONS + 1];
  uint8_t track_session[CDIO_CD_MAX_TRACKS + 1];
  unsigned int i_length, i, i_track;

  memset(buf, 0, sizeof(buf));
  memset(disc_type, 0, sizeof(disc_type));
  memset(track_session, 0, sizeof(track_session));

  CDIO_MMC_SET_COMMAND(cdb.field, CDIO_MMC_GPCMD_READ_TOC);
  cdb.field[1] = 0x02; /* MSF, required by some drives for the full TOC */
  cdb.field[2] = CDIO_MMC_READTOC_FMT_FULTOC;
  cdb.field[6] = 1;    /* first session */
  CDIO_MMC_SET_READ_LENGTH16(cdb.field, sizeof(buf));

  if (DRIVER_OP_SUCCESS !=
      run_mmc_cmd_haiku(p_env, mmc_timeout_ms,
                        mmc_get_cmd_len(cdb.field[0]), &cdb,
                        SCSI_MMC_DATA_READ, sizeof(buf), buf))
    return false;

  i_length = get_be16_haiku(buf) + 2;
  if (i_length > sizeof(buf)) i_length = sizeof(buf);

  for (i = 4; i + 11 <= i_length; i += 11) {
    const uint8_t i_session = buf[i];
    const uint8_t point     = buf[i + 3];

    if (i_session > CDIO_CD_MAX_SESSIONS) continue;

    if (0xA0 == point)
      disc_type[i_session] = buf[i + 9]; /* PSEC */
    else if (point >= CDIO_CD_MIN_TRACK_NO && point <= CDIO_CD_MAX_TRACKS)
      track_session[point] = i_session;
  }

  for (i_track = CDIO_CD_MIN_TRACK_NO; i_track <= CDIO_CD_MAX_TRACKS;
       i_track++)
    p_env->session_format[i_track] = disc_type[track_session[i_track]];

  p_env->session_format_valid = true;
  return true;
}

/**
  Return the starting LBA for track number i_track in p_user_data.
  Track numbers usually start at something greater than 0, usually 1.

  The "leadout" track is specified either by using i_track
  CDIO_CDROM_LEADOUT_TRACK or the total tracks+1.
  CDIO_INVALID_LBA is returned on error.
*/
static lba_t
get_track_lba_haiku (void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;

  if (!p_env->gen.toc_init) read_toc_haiku (p_env);
  if (!p_env->gen.toc_init) return CDIO_INVALID_LBA;

  if (CDIO_CDROM_LEADOUT_TRACK == i_track)
    i_track = p_env->gen.i_first_track + p_env->gen.i_tracks;

  if (i_track < p_env->gen.i_first_track
      || i_track > p_env->gen.i_first_track + p_env->gen.i_tracks)
    return CDIO_INVALID_LBA;

  return p_env->tocent[i_track - p_env->gen.i_first_track].start_lba;
}

/**
   Return the size of the CD in logical block address (LBA) units.
   @return the lsn. On error return CDIO_INVALID_LSN.
 */
static lsn_t
get_disc_last_lsn_haiku (void *p_user_data)
{
  lba_t lba = get_track_lba_haiku(p_user_data, CDIO_CDROM_LEADOUT_TRACK);

  if (CDIO_INVALID_LBA == lba) return CDIO_INVALID_LSN;
  return cdio_lba_to_lsn(lba);
}

/**
  Get format of track.
*/
static track_format_t
get_track_format_haiku (void *p_user_data, track_t i_track)
{
  _img_private_t *p_env = p_user_data;

  if (!p_env->gen.toc_init) read_toc_haiku (p_env);
  if (!p_env->gen.toc_init) return TRACK_FORMAT_ERROR;

  if (i_track < p_env->gen.i_first_track
      || i_track >= p_env->gen.i_first_track + p_env->gen.i_tracks)
    return TRACK_FORMAT_ERROR;

  if (!(p_env->tocent[i_track - p_env->gen.i_first_track].control
        & CDIO_CDROM_DATA_TRACK))
    return TRACK_FORMAT_AUDIO;

  if (!p_env->session_format_valid
      && !read_session_formats_haiku(p_env))
    return TRACK_FORMAT_DATA;

  switch (p_env->session_format[i_track]) {
  case 0x10:
    return TRACK_FORMAT_CDI;
  case 0x20:
    return TRACK_FORMAT_XA;
  default:
    return TRACK_FORMAT_DATA;
  }
}

/**
  Return true if we have XA data (green, mode2 form1) or
  XA data (green, mode2 form2). That is track begins:
  sync - header - subheader
  12     4      -  8
*/
static bool
get_track_green_haiku (void *p_user_data, track_t i_track)
{
  return TRACK_FORMAT_XA == get_track_format_haiku(p_user_data, i_track);
}

/**
  Get the LSN of the first track of the last session.
*/
static driver_return_code_t
get_last_session_haiku (void *p_user_data, /*out*/ lsn_t *i_last_session)
{
  _img_private_t *p_env = p_user_data;
  mmc_cdb_t cdb = {{0, }};
  uint8_t buf[12];
  driver_return_code_t rc;

  memset(buf, 0, sizeof(buf));
  CDIO_MMC_SET_COMMAND(cdb.field, CDIO_MMC_GPCMD_READ_TOC);
  cdb.field[1] = 0x00; /* LBA addressing */
  cdb.field[2] = CDIO_MMC_READTOC_FMT_SESSION;
  CDIO_MMC_SET_READ_LENGTH16(cdb.field, sizeof(buf));

  rc = run_mmc_cmd_haiku(p_env, mmc_timeout_ms,
                         mmc_get_cmd_len(cdb.field[0]), &cdb,
                         SCSI_MMC_DATA_READ, sizeof(buf), buf);
  if (DRIVER_OP_SUCCESS != rc) return rc;

  *i_last_session = (lsn_t) (int32_t) get_be32_haiku(buf + 8);
  return DRIVER_OP_SUCCESS;
}

/**
  Eject media in CD drive.
 */
static driver_return_code_t
eject_media_haiku (void *p_user_data)
{
  _img_private_t *p_env = p_user_data;

  if (p_env->gen.fd < 0) return DRIVER_OP_UNINIT;

  if (ioctl(p_env->gen.fd, B_EJECT_DEVICE, NULL, 0) == 0)
    return DRIVER_OP_SUCCESS;

  cdio_info("B_EJECT_DEVICE failed: %s; trying MMC", strerror(errno));
  return mmc_eject_media(p_env->gen.cdio);
}

/**
  Return the international standard recording code ISRC.

  Note: string is malloc'd so caller should free() then returned
  string when done with it.
 */
static char *
get_track_isrc_haiku (const void *p_user_data, track_t i_track)
{
  const _img_private_t *p_env = p_user_data;
  return mmc_get_track_isrc(p_env->gen.cdio, i_track);
}

/* Audio control via the scsi_cd ioctls. */

static driver_return_code_t
audio_ioctl_haiku (const _img_private_t *p_env, int op, void *p_data,
                   size_t i_size, const char *psz_name)
{
  if (ioctl(p_env->gen.fd, op, p_data, i_size) == 0)
    return DRIVER_OP_SUCCESS;

  cdio_info("%s failed: %s", psz_name, strerror(errno));
  return DRIVER_OP_ERROR;
}

static driver_return_code_t
audio_play_msf_haiku (void *p_user_data, msf_t *p_start_msf,
                      msf_t *p_end_msf)
{
  scsi_play_position position;

  position.start_m = cdio_from_bcd8(p_start_msf->m);
  position.start_s = cdio_from_bcd8(p_start_msf->s);
  position.start_f = cdio_from_bcd8(p_start_msf->f);
  position.end_m   = cdio_from_bcd8(p_end_msf->m);
  position.end_s   = cdio_from_bcd8(p_end_msf->s);
  position.end_f   = cdio_from_bcd8(p_end_msf->f);

  return audio_ioctl_haiku(p_user_data, B_SCSI_PLAY_POSITION, &position,
                           sizeof(position), "B_SCSI_PLAY_POSITION");
}

static driver_return_code_t
audio_play_track_index_haiku (void *p_user_data,
                              cdio_track_index_t *p_track_index)
{
  scsi_play_track track;

  track.start_track = p_track_index->i_start_track;
  track.start_index = p_track_index->i_start_index;
  track.end_track   = p_track_index->i_end_track;
  track.end_index   = p_track_index->i_end_index;

  return audio_ioctl_haiku(p_user_data, B_SCSI_PLAY_TRACK, &track,
                           sizeof(track), "B_SCSI_PLAY_TRACK");
}

static driver_return_code_t
audio_pause_haiku (void *p_user_data)
{
  return audio_ioctl_haiku(p_user_data, B_SCSI_PAUSE_AUDIO, NULL, 0,
                           "B_SCSI_PAUSE_AUDIO");
}

static driver_return_code_t
audio_resume_haiku (void *p_user_data)
{
  return audio_ioctl_haiku(p_user_data, B_SCSI_RESUME_AUDIO, NULL, 0,
                           "B_SCSI_RESUME_AUDIO");
}

static driver_return_code_t
audio_stop_haiku (void *p_user_data)
{
  return audio_ioctl_haiku(p_user_data, B_SCSI_STOP_AUDIO, NULL, 0,
                           "B_SCSI_STOP_AUDIO");
}

static driver_return_code_t
audio_get_volume_haiku (void *p_user_data,
                        /*out*/ cdio_audio_volume_t *p_volume)
{
  scsi_volume volume;
  driver_return_code_t rc;

  memset(&volume, 0, sizeof(volume));
  rc = audio_ioctl_haiku(p_user_data, B_SCSI_GET_VOLUME, &volume,
                         sizeof(volume), "B_SCSI_GET_VOLUME");
  if (DRIVER_OP_SUCCESS != rc) return rc;

  p_volume->level[0] = volume.port0_volume;
  p_volume->level[1] = volume.port1_volume;
  p_volume->level[2] = volume.port2_volume;
  p_volume->level[3] = volume.port3_volume;
  return DRIVER_OP_SUCCESS;
}

static driver_return_code_t
audio_set_volume_haiku (void *p_user_data, cdio_audio_volume_t *p_volume)
{
  scsi_volume volume;

  memset(&volume, 0, sizeof(volume));
  volume.flags = B_SCSI_PORT0_VOLUME | B_SCSI_PORT1_VOLUME
    | B_SCSI_PORT2_VOLUME | B_SCSI_PORT3_VOLUME;
  volume.port0_volume = p_volume->level[0];
  volume.port1_volume = p_volume->level[1];
  volume.port2_volume = p_volume->level[2];
  volume.port3_volume = p_volume->level[3];

  return audio_ioctl_haiku(p_user_data, B_SCSI_SET_VOLUME, &volume,
                           sizeof(volume), "B_SCSI_SET_VOLUME");
}

/**
  Set the arg "key" with "value" in the source device.
*/
static driver_return_code_t
set_arg_haiku (void *p_user_data, const char key[], const char value[])
{
  _img_private_t *p_env = p_user_data;

  if (!strcmp (key, "source")) {
    if (!value) return DRIVER_OP_ERROR;
    free (p_env->gen.source_name);
    p_env->gen.source_name = strdup (value);
  } else if (!strcmp (key, "access-mode")) {
    p_env->access_mode = str_to_access_mode_haiku(value);
  } else
    return DRIVER_OP_ERROR;

  return DRIVER_OP_SUCCESS;
}

/**
  Return the value associated with the key "arg".
*/
static const char *
get_arg_haiku (void *p_user_data, const char key[])
{
  _img_private_t *p_env = p_user_data;

  if (!strcmp (key, "source")) {
    return p_env->gen.source_name;
  } else if (!strcmp (key, "access-mode")) {
    switch (p_env->access_mode) {
    case _AM_IOCTL:
      return "IOCTL";
    case _AM_READ_CD:
      return "READ_CD";
    case _AM_MMC_RDWR:
      return "MMC_RDWR";
    case _AM_MMC_RDWR_EXCL:
      return "MMC_RDWR_EXCL";
    case _AM_NONE:
      return "no access method";
    }
  } else if (!strcmp (key, "mmc-supported?")) {
    return (_AM_NONE == p_env->access_mode) ? "false" : "true";
  } else if (!strcmp (key, "scsi-tuple")) {
    return p_env->gen.scsi_tuple;
  }
  return NULL;
}

/**
  Set the cdrecord style SCSI address "bus,target,lun" for devices
  published as /dev/disk/scsi/<bus>/<target>/<lun>/raw. Other devices
  (e.g. USB drives) get an empty string, meaning there is no such
  address.
*/
static void
set_scsi_tuple_haiku (_img_private_t *p_env)
{
  unsigned int i_bus, i_target, i_lun;
  char psz_rest[8];
  char psz_tuple[32];

  free(p_env->gen.scsi_tuple);

  if (4 == sscanf(p_env->gen.source_name, "/dev/disk/scsi/%u/%u/%u/%7s",
                  &i_bus, &i_target, &i_lun, psz_rest)
      && !strcmp(psz_rest, "raw")) {
    snprintf(psz_tuple, sizeof(psz_tuple), "%u,%u,%u",
             i_bus, i_target, i_lun);
    p_env->gen.scsi_tuple = strdup(psz_tuple);
  } else
    p_env->gen.scsi_tuple = strdup("");
}

/**
  Recursively look for optical drives below psz_dir and add them to
  ppsz_drives.
*/
static void
scan_devices_haiku (const char *psz_dir, int i_depth,
                    char **ppsz_drives[], unsigned int *pi_drives)
{
  DIR *p_dir;
  struct dirent *p_entry;

  if (i_depth > HAIKU_MAX_SCAN_DEPTH) return;

  p_dir = opendir(psz_dir);
  if (NULL == p_dir) return;

  while (NULL != (p_entry = readdir(p_dir))) {
    char psz_path[PATH_MAX];
    struct stat st;

    if (!strcmp(p_entry->d_name, ".") || !strcmp(p_entry->d_name, ".."))
      continue;

    if (snprintf(psz_path, sizeof(psz_path), "%s/%s", psz_dir,
                 p_entry->d_name) >= (int) sizeof(psz_path))
      continue;

    if (0 != stat(psz_path, &st)) continue;

    if (S_ISDIR(st.st_mode)) {
      scan_devices_haiku(psz_path, i_depth + 1, ppsz_drives, pi_drives);
    } else if (!strcmp(p_entry->d_name, "raw")
               && (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode))) {
      int fd = open(psz_path, O_RDONLY);
      if (fd < 0) continue;
      if (is_cdrom_haiku(fd))
        cdio_add_device_list(ppsz_drives, psz_path, pi_drives);
      close(fd);
    }
  }

  closedir(p_dir);
}

#endif /* HAVE_HAIKU_CDROM */

/**
  Return an array of strings giving possible CD devices.
 */
char **
cdio_get_devices_haiku (void)
{
#ifndef HAVE_HAIKU_CDROM
  return NULL;
#else
  char **ppsz_drives = NULL;
  unsigned int i_drives = 0;

  scan_devices_haiku(HAIKU_DISK_DEVICE_ROOT, 0, &ppsz_drives, &i_drives);
  cdio_add_device_list(&ppsz_drives, NULL, &i_drives);
  return ppsz_drives;
#endif /* HAVE_HAIKU_CDROM */
}

/**
  Return a string containing the default CD device, i.e. the first
  optical drive found. NULL is returned if there is none.
 */
char *
cdio_get_default_device_haiku (void)
{
#ifndef HAVE_HAIKU_CDROM
  return NULL;
#else
  char **ppsz_drives = cdio_get_devices_haiku();
  char *psz_drive = NULL;

  if (NULL == ppsz_drives) return NULL;
  if (NULL != ppsz_drives[0]) psz_drive = strdup(ppsz_drives[0]);
  cdio_free_device_list(ppsz_drives);
  return psz_drive;
#endif /* HAVE_HAIKU_CDROM */
}

/**
  Close tray on CD-ROM.

  @param psz_device the CD-ROM drive to be closed.
*/
driver_return_code_t
close_tray_haiku (const char *psz_device)
{
#ifdef HAVE_HAIKU_CDROM
  char *psz_default = NULL;
  driver_return_code_t rc = DRIVER_OP_SUCCESS;
  int fd;

  if (NULL == psz_device || '\0' == *psz_device) {
    psz_default = cdio_get_default_device_haiku();
    if (NULL == psz_default) return DRIVER_OP_NO_DRIVER;
    psz_device = psz_default;
  }

  fd = open(psz_device, O_RDONLY);
  if (fd < 0) {
    cdio_warn("open(%s) failed: %s", psz_device, strerror(errno));
    free(psz_default);
    return DRIVER_OP_ERROR;
  }

  if (ioctl(fd, B_LOAD_MEDIA, NULL, 0) != 0) {
    cdio_warn("B_LOAD_MEDIA failed: %s", strerror(errno));
    rc = DRIVER_OP_ERROR;
  }

  close(fd);
  free(psz_default);
  return rc;
#else
  return DRIVER_OP_NO_DRIVER;
#endif /* HAVE_HAIKU_CDROM */
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_am_haiku (const char *psz_orig_source, const char *psz_access_mode)
{
#ifdef HAVE_HAIKU_CDROM
  CdIo_t *ret;
  _img_private_t *_data;
  char *psz_source;
  int open_access_mode;  /* Access mode passed to cdio_generic_init. */

  cdio_funcs_t _funcs = {
    .audio_get_volume      = audio_get_volume_haiku,
    .audio_pause           = audio_pause_haiku,
    .audio_play_msf        = audio_play_msf_haiku,
    .audio_play_track_index= audio_play_track_index_haiku,
    .audio_read_subchannel = audio_read_subchannel_mmc,
    .audio_resume          = audio_resume_haiku,
    .audio_set_volume      = audio_set_volume_haiku,
    .audio_stop            = audio_stop_haiku,
    .eject_media           = eject_media_haiku,
    .free                  = cdio_generic_free,
    .get_arg               = get_arg_haiku,
    .get_blocksize         = get_blocksize_mmc,
    .get_cdtext            = get_cdtext_generic,
    .get_cdtext_raw        = read_cdtext_generic,
    .get_default_device    = cdio_get_default_device_haiku,
    .get_device_fd         = get_device_fd_generic,
    .get_devices           = cdio_get_devices_haiku,
    .get_disc_last_lsn     = get_disc_last_lsn_haiku,
    .get_discmode          = get_discmode_generic,
    .get_drive_cap         = get_drive_cap_mmc,
    .get_first_track_num   = get_first_track_num_generic,
    .get_hwinfo            = NULL, /* cdio_get_hwinfo() falls back to MMC */
    .get_last_session      = get_last_session_haiku,
    .get_media_changed     = get_media_changed_mmc,
    .get_mcn               = get_mcn_mmc,
    .get_num_tracks        = get_num_tracks_generic,
    .get_track_channels    = get_track_channels_generic,
    .get_track_copy_permit = get_track_copy_permit_generic,
    .get_track_format      = get_track_format_haiku,
    .get_track_green       = get_track_green_haiku,
    .get_track_lba         = get_track_lba_haiku,
    .get_track_preemphasis = get_track_preemphasis_generic,
    .get_track_msf         = NULL, /* derived from get_track_lba */
    .get_track_isrc        = get_track_isrc_haiku,
    .lseek                 = cdio_generic_lseek,
    .read                  = cdio_generic_read,
    .read_audio_sectors    = read_audio_sectors_haiku,
    .read_data_sectors     = read_data_sectors_mmc,
    .read_mode1_sector     = read_mode1_sector_haiku,
    .read_mode1_sectors    = read_mode1_sectors_haiku,
    .read_mode2_sector     = read_mode2_sector_haiku,
    .read_mode2_sectors    = read_mode2_sectors_haiku,
    .read_toc              = read_toc_haiku,
    .run_mmc_cmd           = run_mmc_cmd_haiku,
    .set_arg               = set_arg_haiku,
    .set_blocksize         = set_blocksize_mmc,
    .set_speed             = set_drive_speed_mmc,
  };

  _data = calloc(1, sizeof(_img_private_t));
  if (NULL == _data) return NULL;

  _data->access_mode        = str_to_access_mode_haiku(psz_access_mode);
  _data->gen.init           = false;
  _data->gen.toc_init       = false;
  _data->gen.fd             = -1;
  _data->gen.b_cdtext_error = false;

  if (NULL == psz_orig_source) {
    psz_source = cdio_get_default_device_haiku();
    if (NULL == psz_source) goto err_exit;
    set_arg_haiku(_data, "source", psz_source);
    free(psz_source);
  } else {
    if (!cdio_is_device_generic(psz_orig_source)) goto err_exit;
    set_arg_haiku(_data, "source", psz_orig_source);
  }

  ret = cdio_new((void *)_data, &_funcs);
  if (NULL == ret) goto err_exit;

  ret->driver_id = DRIVER_HAIKU;

  if (_AM_MMC_RDWR == _data->access_mode)
    open_access_mode = O_RDWR;
  else if (_AM_MMC_RDWR_EXCL == _data->access_mode)
    open_access_mode = O_RDWR | O_EXCL;
  else
    open_access_mode = O_RDONLY;

  if (cdio_generic_init(_data, open_access_mode)) {
    if (is_cdrom_haiku(_data->gen.fd)) {
      set_scsi_tuple_haiku(_data);
      return ret;
    }
    cdio_info("%s is not a CD-ROM drive", _data->gen.source_name);
  }
  free(ret);

 err_exit:
  cdio_generic_free(_data);
  return NULL;

#else
  return NULL;
#endif /* HAVE_HAIKU_CDROM */
}

/**
  Initialization routine. This is the only thing that doesn't
  get called via a function pointer. In fact *we* are the
  ones to set that up.
 */
CdIo_t *
cdio_open_haiku (const char *psz_source)
{
  return cdio_open_am_haiku(psz_source, NULL);
}

bool
cdio_have_haiku (void)
{
#ifdef HAVE_HAIKU_CDROM
  return true;
#else
  return false;
#endif /* HAVE_HAIKU_CDROM */
}


/*
 * Local variables:
 *  c-file-style: "gnu"
 *  tab-width: 8
 *  indent-tabs-mode: nil
 * End:
 */
