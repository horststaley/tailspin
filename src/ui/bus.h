/*
 * tailscaled's event stream (core/ipnbus.h), watched on a thread of its own, which watches again
 * after the stream fails or ends, a second later, then twice as long each time, up to a minute
 * (ts_ipnbus_backoff_ms), or a minute later for a tailscaled too old for it. It asks for
 * tailscaled's rate limit, and without it once tailscaled refuses it, as from 1.102 on. What the
 * stream tells, and its coming up and going down, come to the main loop. GLib alone.
 */
#ifndef TAILSPIN_BUS_H
#define TAILSPIN_BUS_H

#include <glib.h>

#include "core/ipnbus.h"
#include "core/localapi.h"

typedef struct _TsBus TsBus;

/*
 * Called on the main loop as the stream comes up, its first message come, which is handed on
 * after: up TRUE, why NULL; and as it goes down, or can't come up: up FALSE, why being why, for
 * people, such as a tailscaled too old for it.
 */
typedef void (*TsBusChanged)(gboolean up, const char *why, gpointer data);

/* Called on the main loop with each message the stream brings, in order. */
typedef void (*TsBusNotified)(const ts_notify *notify, gpointer data);

/* Watches tailscaled at addr: neither callback is called after ts_bus_free. */
TsBus *ts_bus_new(const ts_localapi_addr *addr, TsBusChanged changed, TsBusNotified notified,
                  gpointer data);

/*
 * Watches again at once, if it waits to after a failure, as when tailscaled answers again. A call
 * while a watch runs is kept: the wait after that watch ends at once.
 */
void ts_bus_retry(TsBus *bus);

/*
 * Stops watching, and frees the bus; its thread ends once its watch, or its wait, notices. Call
 * ts_bus_free on the thread that runs the main context ts_bus_new took, the thread-default one
 * then; a callback may call it.
 */
void ts_bus_free(TsBus *bus);

#endif
