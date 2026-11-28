/* Times and byte counts: parsing tailscaled's timestamps and formatting both for people. */
#ifndef TAILSPIN_FORMAT_H
#define TAILSPIN_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Seconds since the Unix epoch. */
typedef int64_t ts_time;

/* A missing time, or Go's zero time. */
#define TS_TIME_NONE INT64_MIN

/*
 * Parses an RFC 3339 date-time, as Go writes time.Time in JSON:
 * "2024-05-06T07:08:09.123456789Z" or with an offset like "+02:00".
 * Times in year 0 or 1 (Go's zero time is 0001-01-01) give TS_TIME_NONE.
 */
bool ts_time_parse_rfc3339(const char *s, ts_time *out);

/* Room for what ts_format_bytes, ts_format_rate and ts_format_ago write, as a translation longer
 * than English has it too. */
#define TS_FORMAT_SIZE 128

/*
 * Ends the text that snprintf wrote in buf[0, size) before the last character, if the text was
 * cut short in the middle of it, so that UTF-8 stays UTF-8; as these functions do. Nothing for a
 * size of 0, as snprintf wrote nothing.
 */
void ts_format_trim(char *buf, size_t size);

/* Each of the three below writes, given room for a byte or more, a NUL-terminated string, cut
 * short to fit as ts_format_trim cuts it, or "" if an snprintf it makes fails, as C lets it for a
 * text longer than INT_MAX bytes. */

/* "512 B", "1.5 kB", "12.3 MB", ...: SI units with one decimal. Negative counts give "0 B". */
void ts_format_bytes(int64_t bytes, char *buf, size_t size);

/* A rate in bytes per second, rounded, as ts_format_bytes gives it and "/s": "1.5 kB/s". Rates
 * under half a byte a second, and NaN, give "0 B/s". */
void ts_format_rate(double bytes_per_second, char *buf, size_t size);

/* "Just now", "5 minutes ago", "3 hours ago", "2 days ago", or "Never" for TS_TIME_NONE. */
void ts_format_ago(ts_time then, ts_time now, char *buf, size_t size);

#endif
