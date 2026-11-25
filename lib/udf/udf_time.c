/*
  Copyright (C) 2005, 2008, 2011 Rocky Bernstein <rocky@gnu.org>
  Copyright (C) 1993, 1994, 1995, 1996, 1997 Free Software Foundation, Inc.

  Modified From part of the GNU C Library.
  Contributed by Paul Eggert.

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

/* Some history from the GNU/Linux kernel from which this is also taken...
   dgb 10/02/98: ripped this from glibc source to help convert
                 timestamps to unix time

       10/04/98: added new table-based lookup after seeing how ugly the
                 gnu code is

   blf 09/27/99: ripped out all the old code and inserted new table from
                 John Brockmeyer (without leap second corrections)
                 rewrote udf_stamp_to_time and fixed timezone
                 accounting in udf_timespec_to_stamp.
*/

/*
 * We don't take into account leap seconds. This may be correct or incorrect.
 * For more NIST information (especially dealing with leap seconds), see:
 *  http://www.boulder.nist.gov/timefreq/pubs/bulletin/leapsecond.htm
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
# define __CDIO_CONFIG_H__ 1
#endif

#ifdef NEED_TIMEZONEVAR
#define timezonevar 1
#endif

#include "udf_private.h"
#include <cdio/bytesex.h>
#include <cdio/udf.h>

/**
   Imagine the below enum values as #define'd or constant values
   rather than distinct values of an enum.
*/
UDF_PUBLIC enum {
  HOURS_PER_DAY    =   24,
  SECS_PER_MINUTE  =   60,
  DAYS_PER_YEAR    =  365,  /* That is, in most of the years. */
  EPOCH_YEAR       = 1970,
  MIN_YEAR         =    1,  /* ECMA 167 1/7.3.2 */
  MAX_YEAR         = 9999,
  MAX_TZ_OFFSET    = 1440,  /* ECMA 167 1/7.3.1, in minutes */
  SECS_PER_HOUR	   = (60 * SECS_PER_MINUTE),
  SECS_PER_DAY	   = SECS_PER_HOUR * HOURS_PER_DAY
} debug_udf_time_enum;

#ifndef __isleap
/* Nonzero if YEAR is a leap year (every 4 years,
   except every 100th isn't, and every 400th is).  */
#define	__isleap(year)	\
  ((year) % 4 == 0 && ((year) % 100 != 0 || (year) % 400 == 0))
#endif

/* Division rounded down, and the number of leap years from year 1 to
   the end of year Y, in the proleptic Gregorian calendar.  */
#define DIV(a,b) ((a) / (b) - ((a) % (b) < 0))
#define LEAPS_THRU_END_OF(y) (DIV (y, 4) - DIV (y, 100) + DIV (y, 400))

/* How many days come before each month (0-12).  */
static const unsigned short int __mon_yday[2][13] =
  {
    /* Normal years.  */
    { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, DAYS_PER_YEAR },
    /* Leap years.  */
    { 0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335, DAYS_PER_YEAR+1 }
  };

/* <time.h> declares timezone on most systems that have it. */
#if defined(HAVE_TIMEZONE_VAR) && !defined(_WIN32) && \
    !(defined(HAVE_DECL_TIMEZONE) && HAVE_DECL_TIMEZONE)
extern long timezone;
#endif

time_t *
udf_stamp_to_time(time_t *dest, long int *dest_usec,
		  const udf_timestamp_t src)
{
  int64_t year = src.year;
  int64_t days, secs;
  uint8_t type = src.type_tz >> 12;
  int16_t offset;

  /* ECMA 167 1/7.3.1: type 0 is UTC, type 1 is local time with an
     offset from UTC in minutes, and type 2 is subject to agreement, so
     its time is taken as it is. Types 3 to 15 are reserved. */
  if (type > 2)
    goto bad_stamp;
  if (type == 1) {
    offset = src.type_tz << 4;
    /* sign extent offset */
    offset = (offset >> 4);
    /* -2047 means the offset isn't specified, which OSTA UDF 2.1.4.1
       says to take as UTC, and so is an offset out of range. */
    if (offset < -MAX_TZ_OFFSET || offset > MAX_TZ_OFFSET)
      offset = 0;
  }
  else
    offset = 0;

  /* The month indexes __mon_yday[], so check it with the other fields
     against the ranges of ECMA 167 1/7.3.2 to 1/7.3.10. A second of 60,
     for a leap second, is only allowed with type 2. */
  if ((year < MIN_YEAR) || (year > MAX_YEAR) ||
      (src.month < 1) || (src.month > 12) ||
      (src.day < 1) || (src.day > 31) ||
      (src.hour > 23) || (src.minute > 59) ||
      (src.second > (type == 2 ? 60 : 59)) ||
      (src.centiseconds > 99) || (src.hundreds_of_microseconds > 99) ||
      (src.microseconds > 99))
    goto bad_stamp;

  /* Days from 1 January 1970 to the date, which are negative before
     it. The arithmetic is done in 64 bits, so it can't overflow for
     any year from 1 to 9999. */
  days = (year - EPOCH_YEAR) * DAYS_PER_YEAR
    + LEAPS_THRU_END_OF (year - 1) - LEAPS_THRU_END_OF (EPOCH_YEAR - 1)
    + __mon_yday[__isleap (year)][src.month-1] + (src.day-1);
  secs = ((days * HOURS_PER_DAY + src.hour) * 60 + src.minute)
    * SECS_PER_MINUTE + src.second
    - (int64_t) offset * SECS_PER_MINUTE;

  /* Reject a time that doesn't fit in time_t, such as a year after 2038
     with a 32-bit time_t. */
  *dest = (time_t) secs;
  if ((int64_t) *dest != secs)
    goto bad_stamp;

  *dest_usec = src.microseconds
    + (src.centiseconds * 10000)
    + (src.hundreds_of_microseconds * 100);
  return dest;

 bad_stamp:
  *dest = -1;
  *dest_usec = -1;
  return NULL;
}

#ifdef HAVE_STRUCT_TIMESPEC
/* Return the offset of local time from UTC at time t, in minutes, or
   -2047 if it isn't known. */
static int
udf_local_offset(time_t t)
{
#if defined(HAVE_TM_GMTOFF) && defined(HAVE_LOCALTIME_R)
  struct tm tm;

  if (localtime_r(&t, &tm))
    return tm.tm_gmtoff / SECS_PER_MINUTE;
  return -2047;
#elif defined(HAVE_TIMEZONE_VAR)
  (void) t;
# ifdef HAVE_TZSET
  tzset();
# endif
  /* timezone is in seconds west of UTC. */
  return -timezone / SECS_PER_MINUTE;
#else
  (void) t;
  return -2047;
#endif
}

/**
  Convert a time to a UDF timestamp in local time, recording the time
  zone offset when it's known, as OSTA UDF 2.1.4.1 requires. The return
  value is the same as dest, or NULL if dest is NULL, ts.tv_nsec is out
  of range or the date is outside the years 1 to 9999. */
udf_timestamp_t *
udf_timespec_to_stamp(const struct timespec ts, udf_timestamp_t *dest)
{
  int64_t secs, days, rem, y;
  const unsigned short int *ip;
  int offset;
  long int usec;

  if (!dest || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L)
    return NULL;

  /* Reject a time well outside the years 1 to 9999 before adding the
     offset to it, so the addition can't overflow. The exact limits are
     checked once the local year is known. */
  if ((int64_t) ts.tv_sec < INT64_C(-62135596800) - SECS_PER_DAY ||
      (int64_t) ts.tv_sec > INT64_C(253402300799) + SECS_PER_DAY)
    return NULL;

  /* With an unknown offset, record UTC, as OSTA UDF 2.1.4.1 says a
     reader should take an unspecified time zone to be. */
  offset = udf_local_offset(ts.tv_sec);
  secs = (int64_t) ts.tv_sec;
  if (offset != -2047)
    secs += (int64_t) offset * SECS_PER_MINUTE;

  days = DIV (secs, SECS_PER_DAY);
  rem  = secs - days * SECS_PER_DAY;
  y    = EPOCH_YEAR;

  while (days < 0 || days >= (__isleap(y) ? DAYS_PER_YEAR+1 : DAYS_PER_YEAR)) {
    int64_t yg = y + DIV (days, DAYS_PER_YEAR);

    /* Adjust DAYS and Y to match the guessed year.  */
    days -= ((yg - y) * DAYS_PER_YEAR
	     + LEAPS_THRU_END_OF (yg - 1)
	     - LEAPS_THRU_END_OF (y - 1));
    y = yg;
  }
  if (y < MIN_YEAR || y > MAX_YEAR)
    return NULL;

  dest->type_tz = 0x1000 | (offset & 0x0FFF);
  dest->year    = (udf_Int16_t) y;
  ip = __mon_yday[__isleap(y)];
  for (y = 11; days < (int64_t) ip[y]; --y)
    continue;
  days -= ip[y];
  dest->month  = (udf_Uint8_t) (y + 1);
  dest->day    = (udf_Uint8_t) (days + 1);
  dest->hour   = (udf_Uint8_t) (rem / SECS_PER_HOUR);
  rem         %= SECS_PER_HOUR;
  dest->minute = (udf_Uint8_t) (rem / SECS_PER_MINUTE);
  dest->second = (udf_Uint8_t) (rem % SECS_PER_MINUTE);

  usec = ts.tv_nsec / 1000;
  dest->centiseconds             = (udf_Uint8_t) (usec / 10000);
  dest->hundreds_of_microseconds = (udf_Uint8_t) (usec / 100 % 100);
  dest->microseconds             = (udf_Uint8_t) (usec % 100);
  return dest;
}
#endif

/**
  Convert a timestamp read from a File Entry, whose fields are in
  little-endian order, to a time_t. Return -1 if it isn't valid.
 */
static time_t
udf_fe_stamp_to_time(const udf_timestamp_t *p_stamp)
{
  udf_timestamp_t stamp = *p_stamp;
  time_t ret_time;
  long int usec;

  stamp.type_tz = uint16_from_le(stamp.type_tz);
  stamp.year    = (udf_Int16_t) uint16_from_le((uint16_t) stamp.year);
  if (!udf_stamp_to_time(&ret_time, &usec, stamp))
    return (time_t) -1;
  return ret_time;
}

/**
  Return the modification time of the file.
 */
time_t
udf_get_modification_time(const udf_dirent_t *p_udf_dirent)
{
  if (p_udf_dirent)
    return udf_fe_stamp_to_time(&p_udf_dirent->fe.modification_time);
  return 0;
}

/**
  Return the access time of the file.
 */
time_t
udf_get_access_time(const udf_dirent_t *p_udf_dirent)
{
  if (p_udf_dirent)
    return udf_fe_stamp_to_time(&p_udf_dirent->fe.access_time);
  return 0;
}

/**
  Return the attribute (most recent create or access) time of the file
 */
time_t
udf_get_attribute_time(const udf_dirent_t *p_udf_dirent)
{
  if (p_udf_dirent)
    return udf_fe_stamp_to_time(&p_udf_dirent->fe.attribute_time);
  return 0;
}
