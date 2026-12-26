#include "traffic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "format.h"
#include "i18n.h"
#include "strbuf.h"

#define USEC_PER_SEC 1000000

/* A device's counters as a read gave them. */
typedef struct {
    int64_t time;
    int64_t rx, tx;
    bool late; /* more than TS_TRAFFIC_GAP_MAX after the one before: it starts a run */
} sample;

typedef struct {
    char *id;
    sample *samples; /* oldest first, each after the one before */
    size_t n, cap;
    bool kept; /* listed by the read that forgets the others */
} device;

struct ts_traffic {
    device *devices; /* in strcmp's order of their IDs */
    size_t n, cap;
    int64_t last; /* the latest read's time, or INT64_MIN before any */
};

ts_traffic *ts_traffic_new(void)
{
    ts_traffic *traffic = calloc(1, sizeof *traffic);

    if (traffic != NULL)
        traffic->last = INT64_MIN;
    return traffic;
}

static void device_clear(device *d)
{
    free(d->id);
    free(d->samples);
}

void ts_traffic_free(ts_traffic *traffic)
{
    if (traffic == NULL)
        return;
    for (size_t i = 0; i < traffic->n; i++)
        device_clear(&traffic->devices[i]);
    free(traffic->devices);
    free(traffic);
}

/* The device with this ID, or NULL; *at, unless at is NULL, becomes where it is, or would go. */
static device *find(const ts_traffic *traffic, const char *id, size_t *at)
{
    size_t lo = 0, hi = traffic->n;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int order = strcmp(traffic->devices[mid].id, id);

        if (order == 0) {
            if (at != NULL)
                *at = mid;
            return &traffic->devices[mid];
        }
        if (order < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (at != NULL)
        *at = lo;
    return NULL;
}

/* items, n of size bytes each with room for *cap, given room for one more: moved, or as they were;
 * NULL if memory ran out, which leaves them as they were. */
static void *room_for_one_more(void *items, size_t n, size_t *cap, size_t size)
{
    size_t more = *cap > 0 ? *cap : 8;
    void *grown;

    if (n < *cap)
        return items;
    if (*cap > SIZE_MAX / size - more)
        return NULL;
    grown = realloc(items, (*cap + more) * size);
    if (grown != NULL)
        *cap += more;
    return grown;
}

/* The device with this ID, added without samples if it isn't there yet; NULL if memory ran out. */
static device *find_or_add(ts_traffic *traffic, const char *id)
{
    size_t at;
    device *d = find(traffic, id, &at), *devices;
    char *copy;

    if (d != NULL)
        return d;
    devices = room_for_one_more(traffic->devices, traffic->n, &traffic->cap, sizeof *devices);
    if (devices == NULL)
        return NULL;
    traffic->devices = devices;
    copy = strdup(id);
    if (copy == NULL)
        return NULL;
    memmove(&devices[at + 1], &devices[at], (traffic->n - at) * sizeof *devices);
    devices[at] = (device){.id = copy};
    traffic->n++;
    return &devices[at];
}

static void drop_oldest(device *d, size_t drop)
{
    memmove(d->samples, d->samples + drop, (d->n - drop) * sizeof *d->samples);
    d->n -= drop;
}

/* Drops the samples the hour up to now no longer needs: those before it, but the last of them,
 * which starts its first step. */
static void drop_old(device *d, int64_t now)
{
    size_t drop = 0;

    while (drop + 1 < d->n && d->samples[drop + 1].time <= now - TS_TRAFFIC_SPAN)
        drop++;
    if (drop > 0)
        drop_oldest(d, drop);
}

/* Whether b starts a new run after a: it came late, or one of its counters dropped. */
static bool starts_run(const sample *a, const sample *b)
{
    return b->late || b->rx < a->rx || b->tx < a->tx;
}

bool ts_traffic_sample(ts_traffic *traffic, const char *id, int64_t now, int64_t rx_bytes,
                       int64_t tx_bytes)
{
    sample next = {now, rx_bytes > 0 ? rx_bytes : 0, tx_bytes > 0 ? tx_bytes : 0, false};
    sample *samples, *last;
    device *d;

    if (now < 0 || now > TS_TRAFFIC_TIME_MAX)
        return false;
    if (now > traffic->last)
        traffic->last = now;
    d = find_or_add(traffic, id);
    if (d == NULL || (d->n > 0 && now <= d->samples[d->n - 1].time))
        return false;
    next.late = d->n > 0 && now - d->samples[d->n - 1].time > TS_TRAFFIC_GAP_MAX;
    drop_old(d, now);
    last = d->n > 0 ? &d->samples[d->n - 1] : NULL;
    /* Idle: the counters as at the last two samples, in one run with this, so one step from the
     * first to this says as much, and the last can go. */
    if (d->n >= 2 && !next.late && !last->late && last[-1].rx == last->rx &&
        last[-1].tx == last->tx && next.rx == last->rx && next.tx == last->tx) {
        last->time = now;
        return true;
    }
    if (d->n == TS_TRAFFIC_MAX_SAMPLES)
        drop_oldest(d, 1);
    samples = room_for_one_more(d->samples, d->n, &d->cap, sizeof *samples);
    if (samples == NULL)
        return false;
    d->samples = samples;
    samples[d->n++] = next;
    return true;
}

/* Forgets the devices not marked kept, and unmarks those that are. */
static void forget_unkept(ts_traffic *traffic)
{
    size_t n = 0;

    for (size_t i = 0; i < traffic->n; i++) {
        device *d = &traffic->devices[i];

        if (!d->kept) {
            device_clear(d);
            continue;
        }
        d->kept = false;
        traffic->devices[n++] = *d;
    }
    traffic->n = n;
}

void ts_traffic_keep(ts_traffic *traffic, const char *const *ids, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        device *d = find(traffic, ids[i], NULL);

        if (d != NULL)
            d->kept = true;
    }
    forget_unkept(traffic);
}

/* Marks the devices listed kept, if they're there. */
static void mark_kept(ts_traffic *traffic, const ts_peer *peers, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        device *d = find(traffic, peers[i].id, NULL);

        if (d != NULL)
            d->kept = true;
    }
}

bool ts_traffic_read_status(ts_traffic *traffic, const ts_status *status, int64_t now)
{
    bool all = true;

    for (size_t i = 0; i < status->n_peers; i++) {
        const ts_peer *p = &status->peers[i];

        all = ts_traffic_sample(traffic, p->id, now, p->rx_bytes, p->tx_bytes) && all;
    }
    /* The one in use is among the peers too. */
    for (size_t i = 0; i < status->n_mullvad; i++) {
        const ts_peer *p = &status->mullvad[i];

        if (!p->exit_node)
            all = ts_traffic_sample(traffic, p->id, now, p->rx_bytes, p->tx_bytes) && all;
    }
    /* A read that lists no device is the latest read all the same. */
    if (now >= 0 && now <= TS_TRAFFIC_TIME_MAX && now > traffic->last)
        traffic->last = now;
    if (status->backend_state == TS_BACKEND_RUNNING && status->have_self) {
        mark_kept(traffic, status->peers, status->n_peers);
        mark_kept(traffic, status->mullvad, status->n_mullvad);
        forget_unkept(traffic);
    }
    return all;
}

/* a divided by b, b > 0, rounded down. */
static int64_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;

    return q * b > a ? q - 1 : q;
}

/* Spreads the bytes of a step from a to b over the slices of the hour it covers, evenly over its
 * time. */
static void spread(ts_traffic_hour *hour, const sample *a, const sample *b)
{
    int64_t start = hour->slices[0].start;
    int64_t from = a->time > start ? a->time : start;
    int64_t to = b->time < hour->end ? b->time : hour->end;
    double length = (double)(b->time - a->time);
    size_t i;

    if (from >= to)
        return;
    if (from < hour->since)
        hour->since = from;
    i = (size_t)(floor_div(from, TS_TRAFFIC_SLICE) - floor_div(start, TS_TRAFFIC_SLICE));
    for (; i < hour->n_slices && hour->slices[i].start < to; i++) {
        ts_traffic_slice *s = &hour->slices[i];
        int64_t in_from = from > s->start ? from : s->start;
        int64_t in_to = to < s->end ? to : s->end;

        if (in_from >= in_to)
            continue;
        s->rx += (double)(b->rx - a->rx) * (double)(in_to - in_from) / length;
        s->tx += (double)(b->tx - a->tx) * (double)(in_to - in_from) / length;
        s->covered += in_to - in_from;
    }
}

/* The device's rates over the last TS_TRAFFIC_NOW_SPAN of its last run, or all of a shorter run,
 * up to end, each step spread evenly over its time; false unless its last sample is at end and
 * the run goes back TS_TRAFFIC_RATE_MIN or more. */
static bool rates_now(const device *d, int64_t end, double *rx, double *tx)
{
    size_t k;
    int64_t from;
    double rx_bytes = 0, tx_bytes = 0;

    if (d->n == 0 || d->samples[d->n - 1].time != end)
        return false;
    /* Back to the step the span starts in, or the run's first sample. */
    k = d->n - 1;
    while (k > 0 && d->samples[k].time > end - TS_TRAFFIC_NOW_SPAN &&
           !starts_run(&d->samples[k - 1], &d->samples[k]))
        k--;
    from = d->samples[k].time > end - TS_TRAFFIC_NOW_SPAN ? d->samples[k].time
                                                           : end - TS_TRAFFIC_NOW_SPAN;
    if (end - from < TS_TRAFFIC_RATE_MIN)
        return false;
    for (size_t i = k + 1; i < d->n; i++) {
        const sample *a = &d->samples[i - 1], *b = &d->samples[i];
        double share = (double)(b->time - (a->time > from ? a->time : from)) /
                       (double)(b->time - a->time);

        rx_bytes += (double)(b->rx - a->rx) * share;
        tx_bytes += (double)(b->tx - a->tx) * share;
    }
    *rx = rx_bytes * USEC_PER_SEC / (double)(end - from);
    *tx = tx_bytes * USEC_PER_SEC / (double)(end - from);
    return true;
}

bool ts_traffic_get_hour(const ts_traffic *traffic, const char *id, ts_traffic_hour *hour)
{
    const device *d = find(traffic, id, NULL);
    int64_t start, covered = 0;

    memset(hour, 0, sizeof *hour);
    hour->end = traffic->last;
    hour->since = traffic->last;
    if (traffic->last == INT64_MIN)
        return false;
    start = traffic->last - TS_TRAFFIC_SPAN;
    for (int64_t k = floor_div(start, TS_TRAFFIC_SLICE);
         hour->n_slices < TS_TRAFFIC_SLICES && k * TS_TRAFFIC_SLICE < hour->end; k++) {
        ts_traffic_slice *s = &hour->slices[hour->n_slices++];

        s->start = k * TS_TRAFFIC_SLICE > start ? k * TS_TRAFFIC_SLICE : start;
        s->end = (k + 1) * TS_TRAFFIC_SLICE < hour->end ? (k + 1) * TS_TRAFFIC_SLICE : hour->end;
    }
    if (d == NULL)
        return false;
    for (size_t i = 1; i < d->n; i++) {
        if (!starts_run(&d->samples[i - 1], &d->samples[i]))
            spread(hour, &d->samples[i - 1], &d->samples[i]);
    }
    for (size_t i = 0; i < hour->n_slices; i++) {
        double rx = ts_traffic_slice_rate(&hour->slices[i], false);
        double tx = ts_traffic_slice_rate(&hour->slices[i], true);

        hour->rx_total += hour->slices[i].rx;
        hour->tx_total += hour->slices[i].tx;
        hour->rx_peak = rx > hour->rx_peak ? rx : hour->rx_peak;
        hour->tx_peak = tx > hour->tx_peak ? tx : hour->tx_peak;
        covered += hour->slices[i].covered;
    }
    /* Never under the hour's average, taken over a second at least, as any rate: bytes only in
     * slices too briefly covered to have a rate would else leave the peak at 0. */
    if (covered > 0) {
        double over = (double)(covered > TS_TRAFFIC_RATE_MIN ? covered : TS_TRAFFIC_RATE_MIN);
        double rx = hour->rx_total * USEC_PER_SEC / over;
        double tx = hour->tx_total * USEC_PER_SEC / over;

        hour->rx_peak = rx > hour->rx_peak ? rx : hour->rx_peak;
        hour->tx_peak = tx > hour->tx_peak ? tx : hour->tx_peak;
    }
    if (rates_now(d, hour->end, &hour->rx_now, &hour->tx_now)) {
        hour->have_now = true;
        /* The rate now may be faster than its slice, which averages it with what came before. */
        hour->rx_peak = hour->rx_now > hour->rx_peak ? hour->rx_now : hour->rx_peak;
        hour->tx_peak = hour->tx_now > hour->tx_peak ? hour->tx_now : hour->tx_peak;
    }
    return true;
}

bool ts_traffic_slice_has_rate(const ts_traffic_slice *slice)
{
    return slice->covered >= TS_TRAFFIC_RATE_MIN;
}

double ts_traffic_slice_rate(const ts_traffic_slice *slice, bool sent)
{
    if (!ts_traffic_slice_has_rate(slice))
        return 0;
    return (sent ? slice->tx : slice->rx) * USEC_PER_SEC / (double)slice->covered;
}

double ts_traffic_scale(double peak)
{
    double scale = 1000;

    /* 1000, 2000, 5000, 10000, 20000, 50000, ...: each step doubles, but every third, which
     * goes from 2 to 5. */
    for (int step = 0; scale < peak && scale < 1e18; step++)
        scale *= step % 3 == 1 ? 2.5 : 2;
    return scale;
}

/* Ends what snprintf wrote in buf[0, size), written being what it returned: "" if it failed, as C
 * lets it for a text longer than INT_MAX bytes, leaving buf as it may; else as ts_format_trim. */
static void finish(char *buf, size_t size, int written)
{
    if (size > 0 && written < 0)
        buf[0] = '\0';
    ts_format_trim(buf, size);
}

void ts_traffic_format_scale(double scale, char *buf, size_t size)
{
    static const char *const units[] = {N_("kB"), N_("MB"), N_("GB"), N_("TB"), N_("PB"), N_("EB")};
    double whole = scale >= 1000 ? scale / 1000 : 1;
    size_t u = 0;

    while (whole >= 1000 && u + 1 < sizeof units / sizeof units[0]) {
        whole /= 1000;
        u++;
    }
    /* Translators: the traffic graph's scale, a whole number and its unit a second, as "5 kB/s". */
    finish(buf, size, snprintf(buf, size, _("%.0f %s/s"), whole, _(units[u])));
}

/* A count of bytes, rounded, for ts_format_bytes. */
static int64_t whole_bytes(double bytes)
{
    if (!(bytes >= 0.5))
        return 0;
    return bytes < 9.2e18 ? (int64_t)(bytes + 0.5) : INT64_MAX;
}

/* How far back the hour's samples go, since before its end: "the last hour", "the last 5
 * minutes", "the last minute", "the last 30 seconds" or "the last second". */
static void span_text(const ts_traffic_hour *hour, char *buf, size_t size)
{
    int64_t span, seconds, minutes;
    int written;

    /* since may be too far before end to subtract: far more than an hour. */
    if (hour->since < 0 && hour->end > INT64_MAX + hour->since) {
        /* Translators: a span, as "Nothing received or sent over %s." takes it. */
        finish(buf, size, snprintf(buf, size, _("the last hour")));
        return;
    }
    span = hour->end - hour->since;
    seconds = span / USEC_PER_SEC + (span % USEC_PER_SEC >= USEC_PER_SEC / 2);
    minutes = (seconds + 30) / 60;
    if (minutes >= 60)
        written = snprintf(buf, size, _("the last hour"));
    else if (seconds >= 60 && minutes > 1)
        written = snprintf(buf, size, ngettext("the last %d minute", "the last %d minutes",
                                               (unsigned long)minutes),
                           (int)minutes);
    else if (seconds >= 60)
        written = snprintf(buf, size, _("the last minute"));
    else if (seconds > 1)
        written = snprintf(buf, size, ngettext("the last %d second", "the last %d seconds",
                                               (unsigned long)seconds),
                           (int)seconds);
    else
        written = snprintf(buf, size, _("the last second"));
    finish(buf, size, written);
}

char *ts_traffic_describe(const ts_traffic_hour *hour)
{
    /* Room for a translation's longer sentences, in more bytes a letter than English's. */
    char span[128], rx[TS_FORMAT_SIZE], tx[TS_FORMAT_SIZE], rx_peak[TS_FORMAT_SIZE],
        tx_peak[TS_FORMAT_SIZE], text[1024];
    ts_strbuf b;
    int written;

    ts_strbuf_init(&b);
    if (hour->since >= hour->end) {
        ts_strbuf_append_str(&b, _("No traffic measured yet."));
        return ts_strbuf_finish(&b, NULL);
    }
    span_text(hour, span, sizeof span);
    if (whole_bytes(hour->rx_total) == 0 && whole_bytes(hour->tx_total) == 0) {
        /* Translators: %s is a span, as "the last hour". */
        written = snprintf(text, sizeof text, _("Nothing received or sent over %s."), span);
    } else {
        ts_format_bytes(whole_bytes(hour->rx_total), rx, sizeof rx);
        ts_format_bytes(whole_bytes(hour->tx_total), tx, sizeof tx);
        ts_format_rate(hour->rx_peak, rx_peak, sizeof rx_peak);
        ts_format_rate(hour->tx_peak, tx_peak, sizeof tx_peak);
        /* Translators: a span, then the size and fastest rate received, then those sent. */
        written = snprintf(text, sizeof text, _("Over %s, received %s, at most %s, and sent %s, at most %s."),
                           span, rx, rx_peak, tx, tx_peak);
    }
    finish(text, sizeof text, written);
    ts_strbuf_append_str(&b, text);
    if (hour->have_now) {
        ts_format_rate(hour->rx_now, rx, sizeof rx);
        ts_format_rate(hour->tx_now, tx, sizeof tx);
        /* Translators: a sentence after the one before, with its space; two rates, as "12 kB/s". */
        written = snprintf(text, sizeof text, _(" Now receiving %s and sending %s."), rx, tx);
        finish(text, sizeof text, written);
        ts_strbuf_append_str(&b, text);
    }
    return ts_strbuf_finish(&b, NULL);
}
