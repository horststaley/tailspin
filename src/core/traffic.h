/*
 * Each device's traffic over the last hour, from the byte counters tailscaled gives for it,
 * sampled as they're read and kept in memory alone. Status reads feed it now
 * (ts_traffic_read_status); a device's counters can come one at a time too (ts_traffic_sample),
 * with the devices that left said apart (ts_traffic_keep), as an event stream would give them.
 * A device's rate now is only for one sampled at the latest time any was, and a sample long after
 * a device's last breaks its run: a feed samples every device it has counters for at each time it
 * reads them, and reads them at least every TS_TRAFFIC_GAP_MAX.
 */
#ifndef TAILSPIN_TRAFFIC_H
#define TAILSPIN_TRAFFIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "status.h"

/* Times are microseconds on a clock that never goes back, from 0 to this. */
#define TS_TRAFFIC_TIME_MAX (INT64_MAX / 2)

/* How far back a device's traffic goes: an hour. */
#define TS_TRAFFIC_SPAN (INT64_C(3600) * 1000000)

/* The hour is shown in slices of 30 seconds, at whole multiples of 30 seconds of the clock, so that
 * traffic stays in its slice as the hour moves on: the hour's 120, one of them cut in two at its
 * ends unless they fall on a slice's edge. */
#define TS_TRAFFIC_SLICE (INT64_C(30) * 1000000)
#define TS_TRAFFIC_SLICES (TS_TRAFFIC_SPAN / TS_TRAFFIC_SLICE + 1)

/* The most samples a device keeps, past which its oldest go, however often they come. */
#define TS_TRAFFIC_MAX_SAMPLES 4096

/* A sample longer than this after a device's last starts a new run of its own, as the first read
 * after the computer slept does: no read saw the time between, which counts no traffic. Reads
 * come at most a minute apart, and a slow tailscaled's a few minutes at worst. */
#define TS_TRAFFIC_GAP_MAX (INT64_C(300) * 1000000)

/* The rate now is over the last 5 seconds of a device's run of samples, or all of a shorter run,
 * so that a read that comes right after another doesn't make a packet a rate. */
#define TS_TRAFFIC_NOW_SPAN (INT64_C(5) * 1000000)

/* The least time a rate is taken over: a run shorter has no rate now, and a slice its steps cover
 * less of has no rate of its own, though its bytes count. */
#define TS_TRAFFIC_RATE_MIN (INT64_C(1) * 1000000)

typedef struct ts_traffic ts_traffic;

/* An empty history; NULL if memory ran out. */
ts_traffic *ts_traffic_new(void);
void ts_traffic_free(ts_traffic *traffic);

/*
 * Samples a device's counters of the bytes received from it and sent to it, as read at now, the
 * time of the latest read from then on unless one came later. A counter that drops, as when
 * tailscaled restarted or the device reconnected, starts a new run of samples, with no traffic
 * between it and the sample before, as does a sample more than TS_TRAFFIC_GAP_MAX after the
 * device's last; a negative counter counts as 0. A sample that isn't after the device's last is
 * left out, as is one at a time out of range. Samples older than the hour go, but for the last
 * before it, which starts the hour's first step. False if the sample was left out: for its time,
 * which changes nothing; or for want of memory, which leaves every device's samples as they were,
 * though now still becomes the latest read's time unless a later read came, and may leave a device
 * the history didn't have in it, without samples.
 */
bool ts_traffic_sample(ts_traffic *traffic, const char *id, int64_t now, int64_t rx_bytes,
                       int64_t tx_bytes);

/* Forgets the devices whose IDs aren't among the n in ids, which have left the tailnet. */
void ts_traffic_keep(ts_traffic *traffic, const char *const *ids, size_t n);

/*
 * Samples each device a status read lists, at now: its peers, and Mullvad's exit nodes, which
 * have pages too; while tailscaled runs with this device's details, when it lists every device of
 * the tailnet, forgets those it no longer lists. A read in another state, as tailscaled restarts or
 * while it's stopped, forgets none, so that their samples outlast it. False if a sample was left
 * out, as ts_traffic_sample.
 */
bool ts_traffic_read_status(ts_traffic *traffic, const ts_status *status, int64_t now);

/* A slice of the hour and what its samples say went through it. */
typedef struct {
    int64_t start, end; /* the part of it in the hour: start < end */
    double rx, tx;      /* bytes received and sent in it, each step's spread evenly over the step */
    int64_t covered;    /* how much of it steps cover, the time between a run's samples: 0 for none */
} ts_traffic_slice;

/* A device's traffic over the hour up to the latest read. Rates are bytes per second. */
typedef struct {
    int64_t end;    /* the latest read, the hour's end; INT64_MIN before any */
    ts_traffic_slice slices[TS_TRAFFIC_SLICES]; /* oldest first */
    size_t n_slices;
    int64_t since;  /* the earliest time in the hour a step covers; end if none does */
    double rx_total, tx_total; /* bytes received and sent over the hour */
    double rx_peak, tx_peak;   /* the highest rate of a slice (ts_traffic_slice_rate), or the rate
                                * now if it's higher, as at a burst's start, or the average over
                                * the time steps cover, or a second if that's less, as when the
                                * bytes are in a slice without a rate */
    bool have_now;  /* the device's last sample is the latest read's, and its run goes back
                     * TS_TRAFFIC_RATE_MIN or more */
    double rx_now, tx_now;     /* then its rates over TS_TRAFFIC_NOW_SPAN of it, or all of it if
                                * shorter, each step spread evenly, as in the slices */
} ts_traffic_hour;

/* Fills hour with the device's traffic, its slices, end and since too; false before any read, or
 * if the history doesn't have the device, which leaves hour as of a device with no steps. A device
 * it has without samples, as ts_traffic_sample may leave one, gives true, with no steps. */
bool ts_traffic_get_hour(const ts_traffic *traffic, const char *id, ts_traffic_hour *hour);

/* Whether a slice has a rate: steps cover TS_TRAFFIC_RATE_MIN or more of it. */
bool ts_traffic_slice_has_rate(const ts_traffic_slice *slice);

/* A slice's rate of bytes received or sent, over the time steps cover of it: 0 for one without. */
double ts_traffic_slice_rate(const ts_traffic_slice *slice, bool sent);

/* The top of the graph's scale for this peak rate: the least of 1, 2 and 5 times a power of 10,
 * from 1000 bytes per second on, at or over it, but no more than 1e18, 1 EB/s, the largest its
 * labels have: 1e18 for a peak over it, infinity too, and 1000 for one that isn't a number. */
double ts_traffic_scale(double peak);

/* The scale's top as its label says it, a whole number of its unit, as ts_traffic_scale gives
 * it: "1 kB/s", "200 kB/s", "5 MB/s"; one under 1000, or NaN, as 1000. */
void ts_traffic_format_scale(double scale, char *buf, size_t size);

/*
 * What the hour shows, for screen readers: how long it goes back, from since; what was received
 * and sent over that, and at most how fast, the peaks; and how fast now, while have_now says.
 * malloc'd; NULL if memory ran out.
 */
char *ts_traffic_describe(const ts_traffic_hour *hour);

#endif
