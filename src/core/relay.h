/* Why another device is reached through a relay rather than directly: the likely reason, from this
 * device's network check. */
#ifndef TAILSPIN_RELAY_H
#define TAILSPIN_RELAY_H

#include <stdbool.h>

#include "netcheck.h"

/* What keeps a connection from being direct, as far as this device's network check tells. */
typedef enum {
    TS_RELAY_UNKNOWN = 0,      /* it can't tell */
    TS_RELAY_UDP_BLOCKED,      /* no STUN request sent over UDP was answered, and direct connections
                                * need UDP */
    TS_RELAY_HARD_NAT,         /* the STUN servers saw this device's IPv4 at different addresses or
                                * ports, and its router, asked, maps no port, though the NAT may be
                                * past it */
    TS_RELAY_HARD_NAT_UNASKED, /* likewise, but no router was asked, as when the gateway isn't a
                                * private address, so that tailscaled maps no port either */
    TS_RELAY_NO_PORT_MAPPING,  /* they saw it at one address and port, two regions' servers or
                                * more, but the router maps no port, the way past a hard NAT at the
                                * other end */
} ts_relay_cause;

/*
 * The likely cause of a relayed connection, from this device's network check,
 * or NULL without one, and whether any reply came over UDP all the same, as
 * through a peer relay:
 * - no STUN answer came: TS_RELAY_UDP_BLOCKED if a STUN request went out and
 *   no reply came over UDP, else TS_RELAY_UNKNOWN;
 * - else TS_RELAY_UNKNOWN if none came over IPv4, as on a network without
 *   IPv4, or the router offers UPnP, NAT-PMP or PCP, through which tailscaled
 *   maps a port past any NAT;
 * - else, if this device's address, or its port, varies with the server,
 *   TS_RELAY_HARD_NAT if the router was asked and offers none of them, else
 *   TS_RELAY_HARD_NAT_UNASKED;
 * - else TS_RELAY_NO_PORT_MAPPING if it doesn't vary, as servers of two
 *   regions or more answered over IPv4, and the router was asked and offers
 *   none of them;
 * - else TS_RELAY_UNKNOWN, as when too few servers answered over IPv4 to tell
 *   whether it varies, the check comparing even one server's answers, or no
 *   router was asked.
 */
ts_relay_cause ts_relay_cause_of(const ts_netcheck_report *report, bool udp_got_through);

/*
 * Whether this device's address, or its port, varies with the server, as report shows it:
 * TS_FOUND_YES as the check found; TS_FOUND_NO only where servers of two regions or more answered
 * over IPv4, as ts_relay_cause_of requires, since the check takes even one server's answers alike
 * for no; else, or without a report, TS_FOUND_UNKNOWN.
 */
ts_found ts_relay_address_varies(const ts_netcheck_report *report);

/* A cause for people: its title, what it means, and what to try, in English, for gettext to
 * translate where they're shown. Never NULL. */
typedef struct {
    const char *title;
    const char *explanation;
    const char *suggestion;
} ts_relay_text;

/* The text of cause; an unknown cause's is TS_RELAY_UNKNOWN's. */
const ts_relay_text *ts_relay_describe(ts_relay_cause cause);

#endif
