#include "format.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"

static bool parse_digits(const char *s, size_t n, int *out)
{
    int value = 0;

    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        value = value * 10 + (s[i] - '0');
    }
    *out = value;
    return true;
}

static bool is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(int year, int month)
{
    static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (month == 2 && is_leap_year(year))
        return 29;
    return days[month - 1];
}

/* Days from 1970-01-01 to the given proleptic Gregorian date. */
static int64_t days_from_civil(int64_t year, int month, int day)
{
    int64_t y = month <= 2 ? year - 1 : year;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t year_of_era = y - era * 400;
    int64_t month_from_march = month > 2 ? month - 3 : month + 9;
    int64_t day_of_year = (153 * month_from_march + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;

    return era * 146097 + day_of_era - 719468;
}

bool ts_time_parse_rfc3339(const char *s, ts_time *out)
{
    size_t len = strlen(s), i;
    int year, month, day, hour, minute, second, offset_hours = 0, offset_minutes = 0;
    int64_t sign = 0, t;

    if (len < 20)
        return false;
    if (!parse_digits(s, 4, &year) || s[4] != '-' || !parse_digits(s + 5, 2, &month) ||
        s[7] != '-' || !parse_digits(s + 8, 2, &day) || (s[10] != 'T' && s[10] != 't') ||
        !parse_digits(s + 11, 2, &hour) || s[13] != ':' || !parse_digits(s + 14, 2, &minute) ||
        s[16] != ':' || !parse_digits(s + 17, 2, &second))
        return false;
    i = 19;
    if (s[i] == '.') {
        size_t first = ++i;
        while (i < len && s[i] >= '0' && s[i] <= '9')
            i++;
        if (i == first)
            return false;
    }
    if (i < len && (s[i] == 'Z' || s[i] == 'z')) {
        i++;
    } else if (i < len && (s[i] == '+' || s[i] == '-')) {
        sign = s[i] == '+' ? 1 : -1;
        if (len - i < 6 || !parse_digits(s + i + 1, 2, &offset_hours) || s[i + 3] != ':' ||
            !parse_digits(s + i + 4, 2, &offset_minutes))
            return false;
        i += 6;
    } else {
        return false;
    }
    if (i != len || month < 1 || month > 12 || day < 1 || day > days_in_month(year, month) ||
        hour > 23 || minute > 59 || second > 60 || offset_hours > 23 || offset_minutes > 59)
        return false;
    if (year <= 1) {
        *out = TS_TIME_NONE;
        return true;
    }
    if (second == 60)
        second = 59; /* a leap second */
    t = days_from_civil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
    *out = t - sign * (offset_hours * 3600 + offset_minutes * 60);
    return true;
}

void ts_format_trim(char *buf, size_t size)
{
    size_t n, start;
    unsigned char lead;

    if (size == 0)
        return;
    n = strlen(buf);
    /* The last character's first byte: past its continuation bytes, three at most. */
    for (start = n; start > 0 && n - start < 3 && ((unsigned char)buf[start - 1] & 0xC0) == 0x80;)
        start--;
    if (start == 0)
        return;
    lead = (unsigned char)buf[--start];
    if (start + (lead >= 0xF0 ? 4u : lead >= 0xE0 ? 3u : lead >= 0xC0 ? 2u : 1u) > n)
        buf[start] = '\0';
}

/* Ends what snprintf wrote in buf[0, size), written being what it returned: "" if it failed, as C
 * lets it for a text longer than INT_MAX bytes, leaving buf as it may; else as ts_format_trim.
 * False if it failed. */
static bool finish(char *buf, size_t size, int written)
{
    if (size > 0 && written < 0)
        buf[0] = '\0';
    ts_format_trim(buf, size);
    return written >= 0;
}

/* As ts_format_bytes; false if snprintf failed. */
static bool format_bytes(int64_t bytes, char *buf, size_t size)
{
    /* Translators: kilobytes, megabytes and so on, a thousand times more each, as in "1.5 kB". */
    static const char *const units[] = {N_("kB"), N_("MB"), N_("GB"), N_("TB"), N_("PB"), N_("EB")};
    uint64_t n = bytes > 0 ? (uint64_t)bytes : 0;
    uint64_t unit = 1000, tenths;
    size_t u = 0;
    int written;

    if (n < 1000)
        /* Translators: a count of bytes, as "512 B". */
        return finish(buf, size, snprintf(buf, size, _("%llu B"), (unsigned long long)n));
    for (;;) {
        tenths = (n + unit / 20) / (unit / 10);
        if (tenths < 10000 || u == 5)
            break;
        unit *= 1000;
        u++;
    }
    /* Translators: a size, its whole number, its tenths, then its unit, as "1.5 kB". */
    written = snprintf(buf, size, _("%llu.%llu %s"), (unsigned long long)(tenths / 10),
                       (unsigned long long)(tenths % 10), _(units[u]));
    return finish(buf, size, written);
}

void ts_format_bytes(int64_t bytes, char *buf, size_t size)
{
    format_bytes(bytes, buf, size);
}

void ts_format_rate(double bytes_per_second, char *buf, size_t size)
{
    char bytes[TS_FORMAT_SIZE];
    int64_t n = 0;
    int written = -1;

    if (bytes_per_second >= 9.2e18)
        n = INT64_MAX;
    else if (bytes_per_second >= 0.5)
        n = (int64_t)(bytes_per_second + 0.5);
    /* A size whose snprintf failed fails the rate too. */
    if (format_bytes(n, bytes, sizeof bytes))
        /* Translators: a rate, a size a second, as "1.5 kB/s". */
        written = snprintf(buf, size, _("%s/s"), bytes);
    finish(buf, size, written);
}

/* A count as ngettext takes it, to choose a plural form: one of a million or more keeps its last
 * six digits, all that plural forms look at, plus a million, so that it fits an unsigned long. */
static unsigned long plural_count(int64_t n)
{
    return n < 1000000 ? (unsigned long)n : (unsigned long)(n % 1000000 + 1000000);
}

void ts_format_ago(ts_time then, ts_time now, char *buf, size_t size)
{
    int64_t elapsed;
    int written;

    if (then == TS_TIME_NONE) {
        finish(buf, size, snprintf(buf, size, _("Never")));
        return;
    }
    if (then >= now)
        elapsed = 0;
    else if (then < 0 && now > INT64_MAX + then)
        elapsed = INT64_MAX;
    else
        elapsed = now - then;
    if (elapsed < 60)
        written = snprintf(buf, size, _("Just now"));
    else if (elapsed < 3600)
        written = snprintf(buf, size, ngettext("%lld minute ago", "%lld minutes ago",
                                               plural_count(elapsed / 60)),
                           (long long)(elapsed / 60));
    else if (elapsed < 86400)
        written = snprintf(buf, size, ngettext("%lld hour ago", "%lld hours ago",
                                               plural_count(elapsed / 3600)),
                           (long long)(elapsed / 3600));
    else
        written = snprintf(buf, size, ngettext("%lld day ago", "%lld days ago",
                                               plural_count(elapsed / 86400)),
                           (long long)(elapsed / 86400));
    finish(buf, size, written);
}
