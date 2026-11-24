/* Checking the connection to a device from its page: direct or relayed, and through which region,
 * and when relayed, the likely reason, from this device's network check. */
#ifndef TAILSPIN_CONNECTION_CHECK_H
#define TAILSPIN_CONNECTION_CHECK_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "core/netcheck.h"
#include "core/relay.h"
#include "ui/client.h"

/* How many pings a check sends at most, as `tailscale ping` does. */
#ifndef TS_CONNECTION_PINGS
#define TS_CONNECTION_PINGS 10
#endif

typedef enum {
    TS_CONNECTION_PINGING,          /* till a reply comes directly */
    TS_CONNECTION_CHECKING_NETWORK, /* none did, but one came through a relay: why, from this device */
    TS_CONNECTION_DONE,
    TS_CONNECTION_STOPPED,          /* stopped before that */
    TS_CONNECTION_FAILED,           /* tailscaled couldn't be asked, or couldn't ping: see the error */
} TsConnectionState;

typedef struct _TsConnectionCheck TsConnectionCheck;

/* Called on the main loop as each ping ends and as the check moves on, its end too; never after
 * the check is stopped or freed. */
typedef void (*TsConnectionChanged)(TsConnectionCheck *check, gpointer data);

/*
 * Checks the connection to ip, a device's Tailscale address: pings it until a
 * reply comes directly, TS_CONNECTION_PINGS times at most, as `tailscale ping`
 * does; then, if none did, but one came through a relay, checks this device's
 * network as ts_client_netcheck_async does, with options, copied.
 */
TsConnectionCheck *ts_connection_check_start(const ts_localapi_addr *addr,
                                             const ts_netcheck_options *options, const char *ip,
                                             TsConnectionChanged changed, gpointer data);

/* Stops a check under way, at once: the ping or the network check awaited is dropped. */
void ts_connection_check_stop(TsConnectionCheck *check);

/* Stops the check, if it's under way, and frees it. */
void ts_connection_check_free(TsConnectionCheck *check);

TsConnectionState ts_connection_check_get_state(const TsConnectionCheck *check);

/* Whether it's under way: pinging, or checking the network. */
gboolean ts_connection_check_running(const TsConnectionCheck *check);

const char *ts_connection_check_get_ip(const TsConnectionCheck *check);

/* The pings that ended so far. */
guint ts_connection_check_get_pinged(const TsConnectionCheck *check);

/* The reply that tells which way the connection goes: the first that came directly, else the
 * last that came; NULL while none has. */
const TsPinged *ts_connection_check_get_reply(const TsConnectionCheck *check);

/* Whether the pings ended by themselves, a reply having come directly or every ping gone, so that
 * the reply tells the way, though the check was stopped after, as its network was checked. */
gboolean ts_connection_check_pings_ended(const TsConnectionCheck *check);

/* Whether that reply came through a relay, a DERP server or a peer relay. */
gboolean ts_connection_check_relayed(const TsConnectionCheck *check);

/* This device's network check, once it ended; else NULL. */
const TsNetcheck *ts_connection_check_get_network(const TsConnectionCheck *check);

/* The likely reason the connection is relayed, from that network check and whether any reply came
 * over UDP (see ts_relay_cause_of): TS_RELAY_UNKNOWN without one, or with its error. */
ts_relay_cause ts_connection_check_get_cause(const TsConnectionCheck *check);

/* Why a failed check ended, for people; else NULL. */
const char *ts_connection_check_get_error(const TsConnectionCheck *check);

#endif
