/* Pinging a device from its page: a few pings, one at a time, as `tailscale ping` sends them. */
#ifndef TAILSPIN_PING_RUN_H
#define TAILSPIN_PING_RUN_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "ui/client.h"

/* How many pings a run sends. */
#define TS_PING_COUNT 4
/* How long each waits for its answer, as tailscale ping does. */
#ifndef TS_PING_TIMEOUT_MS
#define TS_PING_TIMEOUT_MS 5000
#endif
/* How long after a reply the next ping goes, as tailscale ping waits; after none, it goes at once. */
#ifndef TS_PING_INTERVAL_MS
#define TS_PING_INTERVAL_MS 1000
#endif

typedef enum {
    TS_PING_RUNNING,
    TS_PING_DONE,    /* every ping went, answered or not */
    TS_PING_STOPPED, /* stopped before that */
    TS_PING_FAILED,  /* tailscaled couldn't be asked, or couldn't ping: see the error */
} TsPingState;

typedef struct _TsPingRun TsPingRun;

/* Called on the main loop as each ping ends, the last one ending the run; never after the run is
 * stopped or freed. */
typedef void (*TsPingChanged)(TsPingRun *run, gpointer data);

/* Starts pinging ip, a device's Tailscale address, TS_PING_COUNT times, each ping on a worker
 * thread. */
TsPingRun *ts_ping_run_start(const ts_localapi_addr *addr, const char *ip, TsPingChanged changed,
                             gpointer data);

/* Starts pinging ip as ts_ping_run_start does, but up to count times, and done at the first reply
 * that comes directly, as `tailscale ping` stops. */
TsPingRun *ts_ping_run_start_until_direct(const ts_localapi_addr *addr, const char *ip, guint count,
                                          TsPingChanged changed, gpointer data);

/* Stops a run under way, at once: the ping awaiting its answer is dropped. */
void ts_ping_run_stop(TsPingRun *run);

/* Stops the run, if it's under way, and frees it. */
void ts_ping_run_free(TsPingRun *run);

TsPingState ts_ping_run_get_state(const TsPingRun *run);
const char *ts_ping_run_get_ip(const TsPingRun *run);

/* The pings that ended, in order: TsPinged *s, each a reply, or timed out. */
const GPtrArray *ts_ping_run_get_pings(const TsPingRun *run);

/* Why a failed run ended, for people; else NULL. */
const char *ts_ping_run_get_error(const TsPingRun *run);

#endif
