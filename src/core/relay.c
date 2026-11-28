#include "relay.h"

#include "i18n.h"

static const ts_relay_text texts[] = {
    [TS_RELAY_UNKNOWN] = {
        N_("Can't tell why from this device"),
        N_("This device's network check doesn't show what keeps the connection from being direct: "
           "the cause may be on the device's own network."),
        N_("Check the network on the device itself too."),
    },
    [TS_RELAY_UDP_BLOCKED] = {
        N_("UDP is blocked"),
        N_("No DERP server answered this device over UDP, which direct connections need."),
        N_("Allow outgoing UDP on this device's firewall and its network's."),
    },
    [TS_RELAY_HARD_NAT] = {
        N_("This device is behind a hard NAT"),
        N_("The DERP servers it talks to see it at different addresses or ports, so other devices "
           "can't tell where to reach it, and its router offers no port mapping to get past that."),
        N_("Turn on UPnP or NAT-PMP on the router, so that Tailscale can map a port through it; if "
           "the NAT is your provider's, beyond the router, that won't help."),
    },
    [TS_RELAY_HARD_NAT_UNASKED] = {
        N_("This device is behind a hard NAT"),
        N_("The DERP servers it talks to see it at different addresses or ports, so other devices "
           "can't tell where to reach it, and no router was found at a private address, as a home "
           "router's is, the only kind Tailscale maps a port through."),
        N_("From another network, behind a router with UPnP or NAT-PMP, or with IPv6 on both "
           "devices, the connection may be direct."),
    },
    [TS_RELAY_NO_PORT_MAPPING] = {
        N_("No port mapping on the router"),
        N_("This device's address and port don't vary with the server, but its router offers no "
           "UPnP, NAT-PMP or PCP, through which a device behind a hard NAT could still reach it "
           "directly."),
        N_("Turn on UPnP or NAT-PMP on the router, so that Tailscale can map a port through it, "
           "and check the network on the device too."),
    },
};

/* The regions whose servers answered over IPv4: with two or more, the address was compared
 * between servers, not just between one server's answers. */
static size_t regions_v4(const ts_netcheck_report *report)
{
    size_t n = 0;

    for (size_t i = 0; report->latencies != NULL && i < report->n_latencies; i++) {
        if (report->latencies[i].v4_us >= 0)
            n++;
    }
    return n;
}

ts_relay_cause ts_relay_cause_of(const ts_netcheck_report *report, bool udp_got_through)
{
    bool asked; /* the router was asked about port mapping, and offers none */

    if (report == NULL)
        return TS_RELAY_UNKNOWN;
    /* Without a request, or with a reply over UDP, no STUN answer doesn't mean UDP is blocked. */
    if (!report->udp)
        return report->stun_sent && !udp_got_through ? TS_RELAY_UDP_BLOCKED : TS_RELAY_UNKNOWN;
    if (!report->ipv4 || report->upnp == TS_FOUND_YES || report->nat_pmp == TS_FOUND_YES ||
        report->pcp == TS_FOUND_YES)
        return TS_RELAY_UNKNOWN;
    /* Each is unknown unless the router was asked. */
    asked = report->upnp == TS_FOUND_NO && report->nat_pmp == TS_FOUND_NO && report->pcp == TS_FOUND_NO;
    if (report->mapping_varies_by_dest_ip == TS_FOUND_YES)
        return asked ? TS_RELAY_HARD_NAT : TS_RELAY_HARD_NAT_UNASKED;
    if (report->mapping_varies_by_dest_ip == TS_FOUND_NO && asked && regions_v4(report) >= 2)
        return TS_RELAY_NO_PORT_MAPPING;
    return TS_RELAY_UNKNOWN;
}

ts_found ts_relay_address_varies(const ts_netcheck_report *report)
{
    if (report == NULL ||
        (report->mapping_varies_by_dest_ip == TS_FOUND_NO && regions_v4(report) < 2))
        return TS_FOUND_UNKNOWN;
    return report->mapping_varies_by_dest_ip;
}

const ts_relay_text *ts_relay_describe(ts_relay_cause cause)
{
    if ((unsigned)cause >= sizeof texts / sizeof texts[0])
        cause = TS_RELAY_UNKNOWN;
    return &texts[cause];
}
