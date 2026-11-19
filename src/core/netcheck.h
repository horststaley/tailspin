/*
 * A network check, as tailscale's netcheck makes one: STUN probes to the
 * tailnet's DERP servers from this device, its router asked about port
 * mapping, and a look for a captive portal.
 */
#ifndef TAILSPIN_NETCHECK_H
#define TAILSPIN_NETCHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include "derpmap.h"

/* What a check found of something: unknown when it wasn't looked for. */
typedef enum {
    TS_FOUND_UNKNOWN = 0,
    TS_FOUND_NO,
    TS_FOUND_YES,
} ts_found;

/* A region's round trip times, in microseconds, -1 for none. */
typedef struct {
    int64_t region_id;
    int64_t latency_us; /* the shorter of IPv4's and IPv6's, or the TCP connection's */
    int64_t v4_us;
    int64_t v6_us;
} ts_netcheck_latency;

typedef struct {
    bool udp;            /* a STUN answer came */
    bool ipv4;           /* one came over IPv4 */
    bool ipv6;           /* one came over IPv6 */
    bool os_has_ipv6;    /* the system can make an IPv6 socket */
    bool over_tcp;       /* no STUN answer came, so latencies are TCP connections' to the DERP servers */
    ts_found mapping_varies_by_dest_ip; /* STUN servers saw this device's IPv4 at different addresses */
    ts_found upnp;
    ts_found nat_pmp;
    ts_found pcp;
    ts_found captive_portal;
    char global_v4[64];       /* where the first IPv4 STUN answer said this device is, or "" */
    char global_v6[64];       /* likewise for IPv6 */
    int64_t preferred_region; /* the region with the shortest latency, scaled by its score; 0 for none */
    ts_netcheck_latency *latencies; /* every region measured: those that answered, shortest first, then the rest by ID */
    size_t n_latencies;
} ts_netcheck_report;

/* Where probes go other than the DERP map's servers: 0 or NULL for the real places, else for tests. */
typedef struct {
    int cancel_fd;          /* stops the check once readable, unless -1 */
    ts_found system_v4;     /* whether the system has an IPv4 address to probe from; unknown: look */
    ts_found system_v6;     /* likewise, IPv6 */
    const char *gateway;    /* the router's IPv4 address; NULL: the default route's */
    uint16_t pxp_port;      /* NAT-PMP's and PCP's, else 5351 */
    uint16_t upnp_port;     /* UPnP's discovery, else 1900 */
    const char *upnp_group; /* the address UPnP's discovery is multicast to, else 239.255.255.250 */
    uint16_t http_port;     /* the DERP servers' plain HTTP, for the captive portal check, else 80 */
} ts_netcheck_options;

typedef enum {
    TS_NETCHECK_OK = 0,
    TS_NETCHECK_NO_REGIONS, /* the map has no region to measure */
    TS_NETCHECK_CANCELLED,
    TS_NETCHECK_NOMEM,
} ts_netcheck_error;

/*
 * Checks the network against map's regions, but those not to be measured, in
 * at most about five seconds. A server is reached at its IPv4 or IPv6
 * address: names aren't looked up, so the caller fills in the addresses of
 * servers the map names alone. Probes go out by the default route's
 * interface, as tailscale's do, so that tailscaled's own routes, through an
 * exit node, don't take them. options may be NULL. On TS_NETCHECK_OK, clear
 * the report with ts_netcheck_report_clear.
 */
ts_netcheck_error ts_netcheck_run(const ts_derp_map *map, const ts_netcheck_options *options,
                                  ts_netcheck_report *report);

void ts_netcheck_report_clear(ts_netcheck_report *report);

/*
 * 4 or 6 if an interface's address shows the system has an address of that
 * version STUN requests may go out from, else 0, as tailscale's netmon has
 * it: not loopback's nor a link-local IPv4 one; for IPv6, a global unicast or
 * a unique local one but Tailscale's own fd7a:115c:a1e0::/48; and not on
 * Tailscale's own interfaces (tailscale*), which reach only the tailnet.
 */
int ts_netcheck_address_version(const char *ifname, bool up, bool loopback, const struct sockaddr *addr);

/* An interface's name, as long as Linux's may be with its NUL. */
#define TS_NETCHECK_IFNAME 16

/*
 * The IPv4 default route in route table text, as Linux's /proc/net/route gives
 * the main table: the lowest metric's, but through tailscale's or WireGuard's
 * interfaces (tailscale*, wg*), as tailscale's netmon has it. Its interface
 * goes to ifname, and its gateway, if it has one, to gateway, else 0.0.0.0.
 * False if there's none.
 */
bool ts_netcheck_default_route(const char *table, char ifname[TS_NETCHECK_IFNAME], uint8_t gateway[4]);

/* Whether an IPv4 address is private, as a home router's is: 10/8, 172.16/12 or 192.168/16. */
bool ts_netcheck_private_ipv4(const uint8_t addr[4]);

#endif
