/*
  Copyright (C) 2013 Rocky Bernstein
  <rocky@gnu.org>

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

/* Tests reading ISO 9660 info from an ISO 9660 image.  */

#ifndef DATA_DIR
#define DATA_DIR "./data"
#endif
/* Set up a CD-DA image to test on which is in the libcdio distribution. */
#define ISO9660_IMAGE_PATH DATA_DIR "/"
#define ISO9660_IMAGE    ISO9660_IMAGE_PATH "copying.iso"
#define ISO9660_IMAGE_RR ISO9660_IMAGE_PATH "copying-rr.iso"

#define SKIP_TEST_RC 77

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
#ifdef HAVE_STDINT_H
#include <stdint.h>
#endif
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#ifdef HAVE_SYS_TYPES_H
#include <sys/types.h>
#endif

#include <cdio/cdio.h>
#include <cdio/iso9660.h>

static void
put_733(uint8_t *p, uint32_t value)
{
  p[0] = value;
  p[1] = value >> 8;
  p[2] = value >> 16;
  p[3] = value >> 24;
  p[4] = value >> 24;
  p[5] = value >> 16;
  p[6] = value >> 8;
  p[7] = value;
}

static unsigned
add_cycle_record(uint8_t *dir, unsigned offset, char name, uint32_t extent,
                 int child_link)
{
  const unsigned length = child_link ? 46 : 34;
  uint8_t *record = dir + offset;

  memset(record, 0, length);
  record[0] = length;
  put_733(record + 2, extent);
  put_733(record + 10, ISO_BLOCKSIZE);
  record[25] = child_link ? 0 : ISO_DIRECTORY;
  record[32] = 1;
  record[33] = name;
  if (child_link) {
    record[34] = 'C';
    record[35] = 'L';
    record[36] = 12;
    record[37] = 1;
    put_733(record + 38, 888);
  }
  return offset + length;
}

static int
check_rock_ridge_cycle(void)
{
  uint8_t pvd[ISO_BLOCKSIZE] = {0};
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  unsigned offset = 0;
  iso9660_t *p_iso = NULL;
  CdioISO9660FileList_t *entries = NULL;
  FILE *fp = NULL;
  int ret = 1;
#ifdef HAVE_MKSTEMP
  char psz_tmp[] = "libcdio-rock-cycle-XXXXXX";
  int fd = mkstemp(psz_tmp);
  if (fd < 0)
    return 1;
  fp = fdopen(fd, "wb");
#else
  char *psz_tmp = tmpnam(NULL);
  if (psz_tmp)
    fp = fopen(psz_tmp, "wb");
#endif

  if (!fp)
    goto out;
  if (fseek(fp, 21 * ISO_BLOCKSIZE - 1, SEEK_SET) != 0
      || fputc(0, fp) == EOF)
    goto out;

  pvd[0] = 1;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  put_733(&pvd[80], 21);
  pvd[128] = 0;
  pvd[129] = 8;
  pvd[156] = 34;
  put_733(&pvd[158], 20);
  put_733(&pvd[166], ISO_BLOCKSIZE);
  pvd[181] = 2;
  pvd[188] = 1;

  offset = add_cycle_record(dir, offset, '\0', 20, 0);
  offset = add_cycle_record(dir, offset, '\1', 20, 0);
  offset = add_cycle_record(dir, offset, 'A', 20, 0);
  add_cycle_record(dir, offset, 'X', 999, 1);

  if (fseek(fp, 16 * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd))
    goto out;
  memset(pvd, 0, sizeof(pvd));
  pvd[0] = 255;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  if (fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd)
      || fseek(fp, 20 * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fwrite(dir, 1, sizeof(dir), fp) != sizeof(dir)
      || fclose(fp) != 0)
    goto out;
  fp = NULL;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  if (!entries)
    goto out;
  iso9660_filelist_free(entries);
  entries = NULL;
  ret = 0;

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  if (fp)
    fclose(fp);
  remove(psz_tmp);
  return ret;
}

static unsigned
add_directory_record(uint8_t *dir, unsigned offset, uint32_t extent,
                     uint8_t flags, uint8_t name)
{
  uint8_t *record = dir + offset;

  memset(record, 0, 34);
  record[0] = 34;
  put_733(record + 2, extent);
  put_733(record + 10, ISO_BLOCKSIZE);
  record[25] = flags;
  record[28] = 1;
  record[32] = 1;
  record[33] = name;
  return offset + 34;
}

static int
check_excessive_path_depth(void)
{
  enum { depth = 300 };  /* a constant expression, so path is not a VLA */
  uint8_t pvd[ISO_BLOCKSIZE] = {0};
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  char path[depth * 2];
  unsigned i;
  unsigned offset;
  iso9660_t *p_iso = NULL;
  iso9660_stat_t *p_stat = NULL;
  FILE *fp = NULL;
  int ret = 1;
#ifdef HAVE_MKSTEMP
  char psz_tmp[] = "libcdio-iso-depth-XXXXXX";
  int fd = mkstemp(psz_tmp);
  if (fd < 0)
    return 1;
  fp = fdopen(fd, "wb");
#else
  char *psz_tmp = tmpnam(NULL);
  if (psz_tmp)
    fp = fopen(psz_tmp, "wb");
#endif

  if (!fp)
    goto out;
  if (fseek(fp, (22 + depth) * ISO_BLOCKSIZE - 1, SEEK_SET) != 0
      || fputc(0, fp) == EOF)
    goto out;

  pvd[0] = 1;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  put_733(&pvd[80], 22 + depth);
  pvd[128] = 0;
  pvd[129] = 8;
  pvd[156] = 34;
  put_733(&pvd[158], 20);
  put_733(&pvd[166], ISO_BLOCKSIZE);
  pvd[181] = ISO_DIRECTORY;
  pvd[188] = 1;
  pvd[189] = 0;

  if (fseek(fp, 16 * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd))
    goto out;
  memset(pvd, 0, sizeof(pvd));
  pvd[0] = 255;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  if (fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd))
    goto out;

  for (i = 0; i <= depth; i++) {
    offset = 0;
    memset(dir, 0, sizeof(dir));
    offset = add_directory_record(dir, offset, 20 + i, ISO_DIRECTORY, 0);
    offset = add_directory_record(dir, offset, i ? 19 + i : 20,
                                  ISO_DIRECTORY, 1);
    add_directory_record(dir, offset, 21 + i, ISO_DIRECTORY, 'D');
    if (fseek(fp, (20 + i) * ISO_BLOCKSIZE, SEEK_SET) != 0
        || fwrite(dir, 1, sizeof(dir), fp) != sizeof(dir))
      goto out;
  }
  if (fclose(fp) != 0)
    goto out;
  fp = NULL;

  for (i = 0; i < depth; i++) {
    path[2 * i] = 'D';
    path[2 * i + 1] = '/';
  }
  path[2 * depth - 1] = '\0';

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_NONE);
  if (!p_iso)
    goto out;
  p_stat = iso9660_ifs_stat(p_iso, path);
  if (p_stat)
    iso9660_stat_free(p_stat);
  else
    ret = 0;

out:
  if (p_iso)
    iso9660_close(p_iso);
  if (fp)
    fclose(fp);
  remove(psz_tmp);
  return ret;
}

/* Opens a new temporary file for writing. psz_tmp receives its name. */
static FILE *
open_temp(char *psz_tmp, const char *psz_template)
{
#ifdef HAVE_MKSTEMP
  int fd;
  FILE *fp;

  strcpy(psz_tmp, psz_template);
  fd = mkstemp(psz_tmp);
  if (fd < 0)
    return NULL;
  fp = fdopen(fd, "wb");
  if (!fp)
    close(fd);
  return fp;
#else
  (void) psz_template;
  if (!tmpnam(psz_tmp))
    return NULL;
  return fopen(psz_tmp, "wb");
#endif
}

static int
check_malformed_record(void)
{
  const char *source_name = DATA_DIR "/bad-dir.iso";
  char temp_name[64 + L_tmpnam];
  FILE *source = NULL;
  FILE *temp = NULL;
  iso9660_t *p_iso = NULL;
  uint8_t buffer[4096];
  size_t nread;
  int result = 1;

  temp_name[0] = '\0';
  source = fopen(source_name, "rb");
  if (!source)
    goto out;
  temp = open_temp(temp_name, "libcdio-malformed-rr-XXXXXX");
  if (!temp)
    goto out;

  while ((nread = fread(buffer, 1, sizeof(buffer), source)) != 0) {
    if (fwrite(buffer, 1, nread, temp) != nread)
      goto out;
  }
  if (fseek(temp, 23 * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fputc(1, temp) == EOF)
    goto out;
  if (fclose(temp) != 0) {
    temp = NULL;
    goto out;
  }
  temp = NULL;

  p_iso = iso9660_open_ext(temp_name, ISO_EXTENSION_ROCK_RIDGE);
  if (!p_iso || iso9660_have_rr(p_iso, 0) != dunno)
    goto out;
  result = 0;

out:
  if (p_iso)
    iso9660_close(p_iso);
  if (temp)
    fclose(temp);
  if (source)
    fclose(source);
  remove(temp_name);
  return result;
}

#define TEST_IMAGE_BLOCKS 40
#define TEST_ROOT_LSN     20

/* Writes a 40-block image whose root directory, at block 20, is dir. */
static int
write_test_image(char *psz_tmp, const char *psz_template,
                 const uint8_t dir[ISO_BLOCKSIZE])
{
  uint8_t pvd[ISO_BLOCKSIZE] = {0};
  FILE *fp = open_temp(psz_tmp, psz_template);

  if (!fp)
    return 1;

  pvd[0] = 1;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  put_733(&pvd[80], TEST_IMAGE_BLOCKS);
  pvd[128] = 0;
  pvd[129] = 8;
  pvd[156] = 34;
  put_733(&pvd[158], TEST_ROOT_LSN);
  put_733(&pvd[166], ISO_BLOCKSIZE);
  pvd[181] = ISO_DIRECTORY;
  pvd[188] = 1;

  if (fseek(fp, TEST_IMAGE_BLOCKS * ISO_BLOCKSIZE - 1, SEEK_SET) != 0
      || fputc(0, fp) == EOF
      || fseek(fp, 16 * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd))
    goto fail;
  memset(pvd, 0, sizeof(pvd));
  pvd[0] = 255;
  memcpy(&pvd[1], "CD001", 5);
  pvd[6] = 1;
  if (fwrite(pvd, 1, sizeof(pvd), fp) != sizeof(pvd)
      || fseek(fp, TEST_ROOT_LSN * ISO_BLOCKSIZE, SEEK_SET) != 0
      || fwrite(dir, 1, ISO_BLOCKSIZE, fp) != ISO_BLOCKSIZE)
    goto fail;
  return fclose(fp) != 0;

fail:
  fclose(fp);
  return 1;
}

/* Adds a directory record with an optional System Use area. */
static unsigned
add_su_record(uint8_t *dir, unsigned offset, uint32_t extent, uint32_t size,
              uint8_t flags, const char *name, unsigned name_len,
              const uint8_t *su, unsigned su_len)
{
  uint8_t *record = dir + offset;
  unsigned length = 33 + name_len;

  if (length % 2)
    length++;
  memset(record, 0, length + su_len);
  record[0] = length + su_len;
  put_733(record + 2, extent);
  put_733(record + 10, size);
  record[25] = flags;
  record[28] = 1;
  record[32] = name_len;
  memcpy(record + 33, name, name_len);
  if (su_len)
    memcpy(record + length, su, su_len);
  return offset + length + su_len;
}

/* Adds the "." and ".." records of the root directory. */
static unsigned
add_root_dots(uint8_t *dir)
{
  unsigned offset = add_su_record(dir, 0, TEST_ROOT_LSN, ISO_BLOCKSIZE,
                                  ISO_DIRECTORY, "\0", 1, NULL, 0);
  return add_su_record(dir, offset, TEST_ROOT_LSN, ISO_BLOCKSIZE,
                       ISO_DIRECTORY, "\1", 1, NULL, 0);
}

/* A Rock Ridge SL entry for the one-component link "x". */
static const uint8_t sl_x[] = { 'S', 'L', 8, 1, 0, 0, 1, 'x' };

/* The stat that iso9660_ifs_find_lsn() returns owns its symlink. */
static int
check_find_lsn_symlink(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  iso9660_stat_t *p_stat = NULL;
  int ret = 1;

  add_su_record(dir, add_root_dots(dir), 31, 0, 0, "L;1", 3,
                sl_x, sizeof(sl_x));
  if (write_test_image(psz_tmp, "libcdio-rr-lsn-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  p_stat = iso9660_ifs_find_lsn(p_iso, 31);
  if (p_stat && p_stat->rr.psz_symlink
      && 0 == strcmp(p_stat->rr.psz_symlink, "x"))
    ret = 0;

out:
  if (p_stat)
    iso9660_stat_free(p_stat);
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* A Rock Ridge CL entry takes the symlink of the entry it points to. */
static int
check_child_link_symlink(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  uint8_t cl[12] = { 'C', 'L', 12, 1 };
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  CdioISO9660FileList_t *entries = NULL;
  CdioListNode_t *node;
  unsigned offset;
  int links = 0;
  int ret = 1;

  put_733(cl + 4, 31);
  offset = add_su_record(dir, add_root_dots(dir), 30, 0, 0, "C;1", 3,
                         cl, sizeof(cl));
  add_su_record(dir, offset, 31, 0, 0, "L;1", 3, sl_x, sizeof(sl_x));
  if (write_test_image(psz_tmp, "libcdio-rr-cl-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  if (!entries)
    goto out;
  _CDIO_LIST_FOREACH (node, entries) {
    iso9660_stat_t *p_stat = _cdio_list_node_data(node);
    if (p_stat->rr.psz_symlink && 0 == strcmp(p_stat->rr.psz_symlink, "x"))
      links++;
  }
  /* Both the link and the entry that points to it. */
  if (links == 2)
    ret = 0;

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* Whether the listing has one symlink, to psz_target. Frees the listing. */
static bool
has_symlink(CdioISO9660FileList_t *entries, const char *psz_target)
{
  CdioListNode_t *node;
  int links = 0;
  bool b_match = false;

  if (!entries)
    return false;
  _CDIO_LIST_FOREACH (node, entries) {
    iso9660_stat_t *p_stat = _cdio_list_node_data(node);
    if (p_stat->rr.psz_symlink) {
      links++;
      b_match = 0 == strcmp(p_stat->rr.psz_symlink, psz_target);
    }
  }
  iso9660_filelist_free(entries);
  return b_match && links == 1;
}

/* A CE entry's block is read from an ISO 9660 image and from a CD image. */
static int
check_continuation(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  uint8_t ce[28] = { 'C', 'E', 28, 1 };
  char psz_tmp[64 + L_tmpnam];
  char psz_cue[sizeof(psz_tmp) + 4] = "";
  iso9660_t *p_iso = NULL;
  CdIo_t *p_cdio = NULL;
  FILE *fp = NULL;
  unsigned offset;
  int ret = 1;

  put_733(ce + 4, 30);
  put_733(ce + 12, 100);
  put_733(ce + 20, sizeof(sl_x));
  offset = add_su_record(dir, add_root_dots(dir), 31, 0, 0, "L;1", 3,
                         ce, sizeof(ce));
  /* This one's block is past the end of the image. */
  put_733(ce + 4, 0xfffffff0U);
  add_su_record(dir, offset, 31, 0, 0, "M;1", 3, ce, sizeof(ce));
  if (write_test_image(psz_tmp, "libcdio-rr-ce-XXXXXX", dir) != 0)
    goto out;

  fp = fopen(psz_tmp, "r+b");
  if (!fp || fseek(fp, 30 * ISO_BLOCKSIZE + 100, SEEK_SET) != 0
      || fwrite(sl_x, 1, sizeof(sl_x), fp) != sizeof(sl_x))
    goto out;
  fclose(fp);

  snprintf(psz_cue, sizeof(psz_cue), "%s.cue", psz_tmp);
  fp = fopen(psz_cue, "w");
  if (!fp || fprintf(fp, "FILE \"%s\" BINARY\n  TRACK 01 MODE1/2048\n"
                     "    INDEX 01 00:00:00\n", psz_tmp) < 0)
    goto out;
  fclose(fp);
  fp = NULL;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  p_cdio = cdio_open(psz_cue, DRIVER_BINCUE);
  if (p_iso && p_cdio
      && has_symlink(iso9660_ifs_readdir(p_iso, "/"), "x")
      && has_symlink(iso9660_fs_readdir(p_cdio, "/"), "x"))
    ret = 0;

out:
  if (fp)
    fclose(fp);
  if (p_cdio)
    cdio_destroy(p_cdio);
  if (p_iso)
    iso9660_close(p_iso);
  if (*psz_cue)
    remove(psz_cue);
  remove(psz_tmp);
  return ret;
}

/* The components of a link are separated where one SL entry ends and the
   next begins, unless the component itself is continued or is the root. */
static int
check_split_symlink(void)
{
  static const struct {
    uint8_t su[24];
    unsigned len;
    const char *psz_target;
  } tests[] = {
    { { 'S', 'L', 9, 1, 1, 0, 2, 'a', 'b', 'S', 'L', 8, 1, 0, 0, 1, 'c' },
      17, "ab/c" },
    { { 'S', 'L', 9, 1, 1, 1, 2, 'a', 'b', 'S', 'L', 8, 1, 0, 0, 1, 'c' },
      17, "abc" },
    { { 'S', 'L', 7, 1, 1, 8, 0, 'S', 'L', 8, 1, 0, 0, 1, 'c' },
      15, "/c" },
    { { 'S', 'L', 7, 1, 1, 4, 0, 'S', 'L', 8, 1, 0, 0, 1, 'c' },
      15, "../c" },
  };
  unsigned i;

  for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
    uint8_t dir[ISO_BLOCKSIZE] = {0};
    char psz_tmp[64 + L_tmpnam];
    iso9660_t *p_iso;
    bool b_ok = false;

    add_su_record(dir, add_root_dots(dir), 31, 0, 0, "L;1", 3,
                  tests[i].su, tests[i].len);
    if (write_test_image(psz_tmp, "libcdio-rr-split-XXXXXX", dir) == 0) {
      p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
      if (p_iso) {
        b_ok = has_symlink(iso9660_ifs_readdir(p_iso, "/"),
                           tests[i].psz_target);
        iso9660_close(p_iso);
      }
    }
    remove(psz_tmp);
    if (!b_ok) {
      fprintf(stderr, "Did not read the link to %s\n", tests[i].psz_target);
      return 1;
    }
  }
  return 0;
}

/* An SL entry whose only component has an unknown flag stores nothing. */
static int
check_unknown_symlink_component(void)
{
  static const uint8_t sl[] = { 'S', 'L', 7, 1, 1, 0x10, 0 };
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  CdioISO9660FileList_t *entries = NULL;
  int ret = 1;

  add_su_record(dir, add_root_dots(dir), 30, 0, 0, "A;1", 3, sl, sizeof(sl));
  if (write_test_image(psz_tmp, "libcdio-rr-sl-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  if (entries)
    ret = 0;

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

static int
check_device_number(iso9660_t *p_iso, const char *psz_path,
                    uint32_t i_major, uint32_t i_minor)
{
  iso9660_stat_t *p_stat = iso9660_ifs_stat(p_iso, psz_path);
  int ret = 1;

  if (p_stat) {
    if ((p_stat->rr.u_su_fields & ISO_ROCK_SUF_PN)
        && p_stat->rr.i_rdev_major == i_major
        && p_stat->rr.i_rdev_minor == i_minor)
      ret = 0;
    iso9660_stat_free(p_stat);
  }
  return ret;
}

static int
check_device_numbers(void)
{
  iso9660_t *p_iso = iso9660_open_ext(ISO9660_IMAGE_RR, ISO_EXTENSION_ROCK_RIDGE);
  iso9660_stat_t *p_stat;
  int ret = 1;

  if (!p_iso)
    return 1;

  if (check_device_number(p_iso, "/fd0", 2, 0) == 0
      && check_device_number(p_iso, "/zero", 1, 5) == 0) {
    p_stat = iso9660_ifs_stat(p_iso, "/COPYING");
    if (p_stat) {
      if (!(p_stat->rr.u_su_fields & ISO_ROCK_SUF_PN))
        ret = 0;
      iso9660_stat_free(p_stat);
    }
  }

  iso9660_close(p_iso);
  return ret;
}

static unsigned
add_px_entry(uint8_t *p, uint32_t mode)
{
  p[0] = 'P';
  p[1] = 'X';
  p[2] = 36;
  p[3] = 1;
  put_733(p + 4, mode);
  put_733(p + 12, 1);
  put_733(p + 20, 0);
  put_733(p + 28, 0);
  return 36;
}

static unsigned
add_pn_entry(uint8_t *p, uint32_t major, uint32_t minor)
{
  p[0] = 'P';
  p[1] = 'N';
  p[2] = 20;
  p[3] = 1;
  put_733(p + 4, major);
  put_733(p + 12, minor);
  return 20;
}

static int
check_pn_flag(iso9660_t *p_iso, const char *psz_path, int i_expected)
{
  iso9660_stat_t *p_stat = iso9660_ifs_stat(p_iso, psz_path);
  int ret = 1;

  if (p_stat) {
    int i_set = (p_stat->rr.u_su_fields & ISO_ROCK_SUF_PN) != 0;
    if (i_set == i_expected
        && (i_set || (0 == p_stat->rr.i_rdev_major
                      && 0 == p_stat->rr.i_rdev_minor)))
      ret = 0;
    iso9660_stat_free(p_stat);
  }
  return ret;
}

static int
check_pn_needs_device(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  uint8_t su[64];
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  unsigned offset = add_root_dots(dir);
  unsigned len;
  int ret = 1;

  len = add_px_entry(su, ISO_ROCK_ISCHR | 0644);
  len += add_pn_entry(su + len, 4, 7);
  offset = add_su_record(dir, offset, 31, 0, 0, "A;1", 3, su, len);

  len = add_px_entry(su, ISO_ROCK_ISREG | 0644);
  len += add_pn_entry(su + len, 4, 7);
  offset = add_su_record(dir, offset, 32, 0, 0, "B;1", 3, su, len);

  len = add_pn_entry(su, 4, 7);
  offset = add_su_record(dir, offset, 33, 0, 0, "C;1", 3, su, len);

  len = add_pn_entry(su, 4, 7);
  len += add_px_entry(su + len, ISO_ROCK_ISBLK | 0644);
  offset = add_su_record(dir, offset, 34, 0, 0, "D;1", 3, su, len);

  if (write_test_image(psz_tmp, "libcdio-rr-pn-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;

  if (check_pn_flag(p_iso, "/A;1", 1) == 0
      && check_pn_flag(p_iso, "/B;1", 0) == 0
      && check_pn_flag(p_iso, "/C;1", 0) == 0
      && check_pn_flag(p_iso, "/D;1", 1) == 0)
    ret = 0;

out:
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

static int
check_pn_dev_t_encoding(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  uint8_t su[64];
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  unsigned offset = add_root_dots(dir);
  unsigned len;
  int ret = 1;

  len = add_px_entry(su, ISO_ROCK_ISCHR | 0666);
  len += add_pn_entry(su + len, 0, 259);
  offset = add_su_record(dir, offset, 31, 0, 0, "A;1", 3, su, len);

  len = add_px_entry(su, ISO_ROCK_ISBLK | 0660);
  len += add_pn_entry(su + len, 0, 0x10082c);
  offset = add_su_record(dir, offset, 32, 0, 0, "B;1", 3, su, len);

  len = add_px_entry(su, ISO_ROCK_ISBLK | 0660);
  len += add_pn_entry(su + len, 0, 5);
  offset = add_su_record(dir, offset, 33, 0, 0, "C;1", 3, su, len);

  len = add_px_entry(su, ISO_ROCK_ISCHR | 0666);
  len += add_pn_entry(su + len, 1, 3);
  offset = add_su_record(dir, offset, 34, 0, 0, "D;1", 3, su, len);

  if (write_test_image(psz_tmp, "libcdio-rr-dev-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;

  if (check_device_number(p_iso, "/A;1", 1, 3) == 0
      && check_device_number(p_iso, "/B;1", 8, 300) == 0
      && check_device_number(p_iso, "/C;1", 0, 5) == 0
      && check_device_number(p_iso, "/D;1", 1, 3) == 0)
    ret = 0;

out:
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* Looking for an LSN goes past a directory that can't be read. */
static int
check_find_lsn_unreadable_directory(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  iso9660_stat_t *p_stat = NULL;
  unsigned offset;
  int ret = 1;

  /* A directory of length 0, then a file after it. */
  offset = add_su_record(dir, add_root_dots(dir), 19, 0, ISO_DIRECTORY,
                         "D", 1, NULL, 0);
  add_su_record(dir, offset, 32, 0, 0, "F;1", 3, NULL, 0);
  if (write_test_image(psz_tmp, "libcdio-rr-dir-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  /* Not on the image: every directory is searched. */
  p_stat = iso9660_ifs_find_lsn(p_iso, 35);
  if (p_stat)
    goto out;
  p_stat = iso9660_ifs_find_lsn(p_iso, 32);
  if (p_stat)
    ret = 0;

out:
  if (p_stat)
    iso9660_stat_free(p_stat);
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* Records shorter than their fixed part at the end of the last block of
   a directory aren't read past the block. Only a memory checker sees
   the difference. */
static int
check_short_record_at_block_end(void)
{
  uint8_t dir[ISO_BLOCKSIZE] = {0};
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  CdioISO9660FileList_t *entries = NULL;
  unsigned offset = add_root_dots(dir);
  int ret = 1;

  memset(dir + offset, 1, ISO_BLOCKSIZE - offset);
  if (write_test_image(psz_tmp, "libcdio-rr-short-XXXXXX", dir) != 0)
    goto out;

  p_iso = iso9660_open_ext(psz_tmp, ISO_EXTENSION_ALL);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  ret = 0;

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* The fuzzy search for a PVD doesn't read past a frame that holds no
   NUL. Only a memory checker sees the difference. */
static int
check_fuzzy_frame_without_nul(void)
{
  uint8_t frame[CDIO_CD_FRAMESIZE_RAW];
  char psz_tmp[64 + L_tmpnam];
  iso9660_t *p_iso = NULL;
  FILE *fp = open_temp(psz_tmp, "libcdio-rr-fuzzy-XXXXXX");
  int i;
  int ret = 1;

  if (!fp)
    return 1;
  memset(frame, 'C', sizeof(frame));
  for (i = 0; i < 24; i++)
    if (fwrite(frame, 1, sizeof(frame), fp) != sizeof(frame)) {
      fclose(fp);
      goto out;
    }
  if (fclose(fp) != 0)
    goto out;

  p_iso = iso9660_open_fuzzy_ext(psz_tmp, ISO_EXTENSION_ALL, 20);
  if (!p_iso)
    ret = 0;

out:
  if (p_iso)
    iso9660_close(p_iso);
  remove(psz_tmp);
  return ret;
}

/* A fuzzy open finds the frame size, and so the files, of joliet.iso
   after i_shift empty frames; b_raw has it in raw Mode 1 frames. */
static int
check_fuzzy_shift(unsigned int i_shift, bool b_raw)
{
  const size_t i_framesize = b_raw ? CDIO_CD_FRAMESIZE_RAW : ISO_BLOCKSIZE;
  const size_t i_data = b_raw ? CDIO_CD_SYNC_SIZE + CDIO_CD_HEADER_SIZE : 0;
  uint8_t frame[CDIO_CD_FRAMESIZE_RAW] = {0};
  char psz_tmp[64 + L_tmpnam];
  CdioISO9660FileList_t *entries = NULL;
  CdioListNode_t *entry;
  iso9660_t *p_iso = NULL;
  FILE *source = fopen(DATA_DIR "/joliet.iso", "rb");
  FILE *temp;
  unsigned int i;
  int ret = 1;

  if (!source)
    return 1;
  temp = open_temp(psz_tmp, "libcdio-rr-shift-XXXXXX");
  if (!temp) {
    fclose(source);
    return 1;
  }

  for (i = 0; i < i_shift; i++)
    if (fwrite(frame, 1, i_framesize, temp) != i_framesize)
      goto out;
  for (i = 0; fread(frame + i_data, 1, ISO_BLOCKSIZE, source)
         == ISO_BLOCKSIZE; i++) {
    if (b_raw) {
      msf_t msf;
      cdio_lsn_to_msf(i, &msf);
      memset(frame + 1, 0xff, CDIO_CD_SYNC_SIZE - 2);
      frame[12] = msf.m;
      frame[13] = msf.s;
      frame[14] = msf.f;
      frame[15] = 1;
    }
    if (fwrite(frame, 1, i_framesize, temp) != i_framesize)
      goto out;
  }
  if (fclose(temp) != 0) {
    temp = NULL;
    goto out;
  }
  temp = NULL;

  p_iso = iso9660_open_fuzzy(psz_tmp, 20);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  if (!entries)
    goto out;
  _CDIO_LIST_FOREACH(entry, entries) {
    const iso9660_stat_t *p_stat = _cdio_list_node_data(entry);
    if (strcmp(p_stat->filename, "LIBCDIO") == 0)
      ret = 0;
  }

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  if (temp)
    fclose(temp);
  fclose(source);
  remove(psz_tmp);
  return ret;
}

/* Changes to multi_extent_8k.iso, whose one file has seven extents */
enum multiextent_change {
  /* The name of the first extent cut to "M", and a NUL after the "M" in
     the name of every following one. The names still compare equal as C
     strings, but the following records' raw names are longer than the
     buffer allocated for the first one, so they must not be copied into
     it. The file is read, as "M". */
  MULTIEXTENT_NAME_LENGTH,
  /* The last extent's size set to 0. The file is refused. */
  MULTIEXTENT_EMPTY_LAST,
  /* As MULTIEXTENT_NAME_LENGTH, read with Rock Ridge: the last extent's
     Rock Ridge name, "multi_extent_file", doesn't fit in the buffer of
     the first one's name, which is reallocated. */
  MULTIEXTENT_NAME_LENGTH_RR,
  /* multi_extent_8k_joliet.iso, the second extent's Joliet name starting
     with a lone UTF-16 surrogate, which UCS-2 has no character for. The
     file is refused. */
  MULTIEXTENT_JOLIET_BAD_NAME
};

static int
check_multiextent(enum multiextent_change change)
{
  static const char iso_name[] = "MULTI_EXTENT_FILE.;1";
  static const char rr_name[] = "multi_extent_file";
  /* Joliet's name, in UCS-2, big-endian */
  char joliet_name[2 * (sizeof(rr_name) - 1)];
  const bool joliet = change == MULTIEXTENT_JOLIET_BAD_NAME;
  const char *name = joliet ? joliet_name : iso_name;
  const size_t name_len = joliet ? sizeof(joliet_name) : sizeof(iso_name) - 1;
  const char *source_name = joliet ? DATA_DIR "/multi_extent_8k_joliet.iso"
    : DATA_DIR "/multi_extent_8k.iso";
  char psz_tmp[64 + L_tmpnam];
  FILE *source = NULL;
  FILE *temp = NULL;
  iso9660_t *p_iso = NULL;
  CdioISO9660FileList_t *entries = NULL;
  CdioListNode_t *entry;
  uint8_t *image = NULL;
  long size = 0, i, last = 0;
  unsigned int records = 0;
  int found = 0;
  int created = 0;
  int result = 1;

  for (i = 0; i < (long) sizeof(rr_name) - 1; i++) {
    joliet_name[2 * i] = 0;
    joliet_name[2 * i + 1] = rr_name[i];
  }
  source = fopen(source_name, "rb");
  if (!source || fseek(source, 0, SEEK_END) || (size = ftell(source)) <= 0
      || fseek(source, 0, SEEK_SET))
    goto out;
  image = malloc(size);
  if (!image || fread(image, 1, size, source) != (size_t) size)
    goto out;

  /* A directory record's name starts 33 bytes in, after its length */
  for (i = 33; i + (long) name_len <= size; i++) {
    if (image[i - 1] != name_len || memcmp(image + i, name, name_len))
      continue;
    if (change == MULTIEXTENT_NAME_LENGTH
        || change == MULTIEXTENT_NAME_LENGTH_RR) {
      if (records == 0)
        image[i - 1] = 1;
      else
        image[i + 1] = 0;
    }
    if (joliet && records == 1) {
      image[i] = 0xD8;
      image[i + 1] = 0;
    }
    records++;
    last = i - 33;
  }
  if (records < 2) {
    fprintf(stderr, "No multi-extent file in %s\n", source_name);
    goto out;
  }
  /* The data length, both-endian, 10 bytes into the record */
  if (change == MULTIEXTENT_EMPTY_LAST)
    memset(image + last + 10, 0, 8);

  temp = open_temp(psz_tmp, "libcdio-multiextent-XXXXXX");
  if (!temp)
    goto out;
  created = 1;
  if (fwrite(image, 1, size, temp) != (size_t) size)
    goto out;
  if (fclose(temp) != 0) {
    temp = NULL;
    goto out;
  }
  temp = NULL;

  /* Without Rock Ridge, so the ISO 9660 names are used, unless asked */
  p_iso = iso9660_open_ext(psz_tmp, change == MULTIEXTENT_NAME_LENGTH_RR
                           ? ISO_EXTENSION_ROCK_RIDGE
                           : joliet ? ISO_EXTENSION_JOLIET_LEVEL3
                           : ISO_EXTENSION_NONE);
  if (!p_iso)
    goto out;
  entries = iso9660_ifs_readdir(p_iso, "/");
  if (!entries)
    goto out;
  _CDIO_LIST_FOREACH(entry, entries) {
    iso9660_stat_t *p_stat = _cdio_list_node_data(entry);

    if (change == MULTIEXTENT_NAME_LENGTH
        && 0 == strcmp(p_stat->filename, "M")
        && p_stat->total_size == 6 * 8192 + 5153)
      found = 1;
    if (change == MULTIEXTENT_NAME_LENGTH_RR
        && 0 == strcmp(p_stat->filename, rr_name)
        && p_stat->total_size == 6 * 8192 + 5153)
      found = 1;
    if (change == MULTIEXTENT_EMPTY_LAST
        && 0 == strcmp(p_stat->filename, iso_name))
      found = 1;
    if (change == MULTIEXTENT_JOLIET_BAD_NAME
        && 0 == strcmp(p_stat->filename, rr_name))
      found = 1;
  }
  if (change == MULTIEXTENT_NAME_LENGTH
      || change == MULTIEXTENT_NAME_LENGTH_RR) {
    result = !found;
    if (result)
      fprintf(stderr, "Multi-extent file not found in %s\n", source_name);
  } else {
    result = found;
    if (result)
      fprintf(stderr, "Multi-extent file read: %s\n",
              joliet ? "a Joliet name not UCS-2" : "an empty extent");
  }

out:
  if (entries)
    iso9660_filelist_free(entries);
  if (p_iso)
    iso9660_close(p_iso);
  if (temp)
    fclose(temp);
  if (source)
    fclose(source);
  free(image);
  if (created)
    remove(psz_tmp);
  return result;
}

int
main(int argc, const char *argv[])
{
  char const *psz_fname;
  iso9660_t *p_iso;

  psz_fname = ISO9660_IMAGE;
  p_iso = iso9660_open_ext(psz_fname, ISO_EXTENSION_ROCK_RIDGE);

  if (NULL == p_iso) {
    fprintf(stderr, "Sorry, couldn't open %s as an ISO-9660 image\n",
	    psz_fname);
    return 1;
  }

  if (iso9660_have_rr(p_iso, 0) != nope) {
    fprintf(stderr, "-- Should not find Rock Ridge for %s\n", psz_fname);
    return 2;
  } else {
    printf("-- Good! Did not find Rock Ridge in %s\n", psz_fname);
  }

  iso9660_close(p_iso);

  psz_fname = ISO9660_IMAGE_RR;
  p_iso = iso9660_open_ext(psz_fname, ISO_EXTENSION_ROCK_RIDGE);

  if (NULL == p_iso) {
    fprintf(stderr, "Sorry, couldn't open %s as an ISO-9660 image\n",
	    psz_fname);
    return 3;
  }

  if (iso9660_have_rr(p_iso, 0) == yep) {
      printf("-- Good! found Rock Ridge in %s\n", psz_fname);
  } else {
    fprintf(stderr, "-- Should have found Rock Ridge for %s\n", psz_fname);
    return 2;
  }

  if (iso9660_have_rr(p_iso, 3) == yep) {
      printf("-- Good! Found Rock Ridge again in %s\n", psz_fname);
  } else {
    fprintf(stderr, "-- Should have found Rock Ridge for %s\n", psz_fname);
    return 3;
  }

  iso9660_close(p_iso);

  if (check_rock_ridge_cycle() != 0) {
    fprintf(stderr, "Rock Ridge deep-directory cycle was not rejected\n");
    return 4;
  }

  if (check_excessive_path_depth() != 0) {
    fprintf(stderr, "Excessive ISO path depth was not rejected\n");
    return 5;
  }

  if (check_malformed_record() != 0) {
    fprintf(stderr, "Malformed directory record was not rejected\n");
    return 6;
  }

  if (check_find_lsn_symlink() != 0) {
    fprintf(stderr, "Symlink of a stat found by LSN is wrong\n");
    return 7;
  }

  if (check_child_link_symlink() != 0) {
    fprintf(stderr, "Symlink of a Rock Ridge child link is wrong\n");
    return 8;
  }

  if (check_unknown_symlink_component() != 0) {
    fprintf(stderr, "Unknown symlink component was not handled\n");
    return 9;
  }

  if (check_find_lsn_unreadable_directory() != 0) {
    fprintf(stderr, "Unreadable directory stopped the LSN search\n");
    return 10;
  }

  if (check_short_record_at_block_end() != 0) {
    fprintf(stderr, "Short records at the end of a block were not read\n");
    return 11;
  }

  if (check_fuzzy_frame_without_nul() != 0) {
    fprintf(stderr, "Fuzzy open found a PVD in a frame without one\n");
    return 12;
  }

  {
    unsigned int i;
    for (i = 0; i < 20; i++)
      if (check_fuzzy_shift(i / 2, i % 2) != 0) {
        fprintf(stderr, "A fuzzy open didn't read an image after %u empty "
                "%s frames\n", i / 2, i % 2 ? "raw" : "2048-byte");
        return 17;
      }
  }

  if (check_multiextent(MULTIEXTENT_NAME_LENGTH) != 0) {
    fprintf(stderr, "Mishandled multi-extent names of different lengths\n");
    return 13;
  }

  if (check_multiextent(MULTIEXTENT_EMPTY_LAST) != 0) {
    fprintf(stderr, "Read a multi-extent file with an empty extent\n");
    return 14;
  }

  if (check_multiextent(MULTIEXTENT_NAME_LENGTH_RR) != 0) {
    fprintf(stderr, "Mishandled a multi-extent file's Rock Ridge name\n");
    return 15;
  }

#ifdef HAVE_JOLIET
  if (check_multiextent(MULTIEXTENT_JOLIET_BAD_NAME) != 0) {
    fprintf(stderr, "Read a multi-extent file with a bad Joliet name\n");
    return 16;
  }
#endif

  if (check_device_numbers() != 0) {
    fprintf(stderr, "Rock Ridge device numbers were not read\n");
    return 18;
  }

  if (check_pn_needs_device() != 0) {
    fprintf(stderr, "A PN entry was accepted for a file that is not a device\n");
    return 19;
  }

  if (check_pn_dev_t_encoding() != 0) {
    fprintf(stderr, "A PN entry written as a dev_t was not decoded\n");
    return 20;
  }

  if (check_continuation() != 0) {
    fprintf(stderr, "A Rock Ridge continuation block was not read\n");
    return 21;
  }

  if (check_split_symlink() != 0) {
    fprintf(stderr, "A symlink split over SL entries is wrong\n");
    return 22;
  }

  return 0;
}
