/*
 * The Tailscale Services this device can reach, as GET /localapi/v0/services
 * gives them: tailcfg.ServiceDetails, keyed by name. tailscaled 1.98 and newer
 * reads them from this device's node in its network map, and answers 503
 * before it has one; older ones answer 404.
 */
#ifndef TAILSPIN_SERVICES_H
#define TAILSPIN_SERVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "status.h"

#define TS_SERVICES_PATH "/localapi/v0/services"

/* ts_service_hosts' index of this device. */
#define TS_SERVICE_HOST_SELF SIZE_MAX

/* A service. Strings are never NULL. */
typedef struct {
    char *name;  /* the name tailscaled knows it by: "svc:web" */
    char *label; /* what people call it: its display name, else its name without "svc:" */
    char **addrs; /* its IPv4 and IPv6 addresses */
    size_t n_addrs;
    char **ports; /* the protocols and ports it takes, as tailscaled writes them: "tcp:443" */
    size_t n_ports;
} ts_service;

typedef struct {
    ts_service *services; /* by label ignoring ASCII case, then exactly, then by name */
    size_t n_services;
} ts_services;

/*
 * Parses tailscaled's answer; null reads as none. An entry's name is its
 * Name, else its key; entries that aren't objects or have no name are left
 * out, as is each entry after the first of a name, and addresses and ports
 * that aren't strings, or are empty. On failure, when the answer isn't an
 * object or null, or memory runs out, returns false and leaves *out empty.
 */
bool ts_services_parse(const char *json, size_t len, ts_services *out);
void ts_services_clear(ts_services *services);

/* The service with this name, or NULL, as for a NULL name. */
const ts_service *ts_services_find(const ts_services *services, const char *name);

/*
 * The service's MagicDNS name, as `tailscale service list` gives it: its
 * name without "svc:", a dot, and the tailnet's MagicDNS domain without the
 * dots around it; malloc'd. NULL if the name doesn't start with "svc:" and
 * a label, the domain is empty, or memory runs out.
 */
char *ts_service_dns_name(const ts_service *service, const char *magic_dns_suffix);

/*
 * Whether the node hosts the service for this device: one of the prefixes
 * allowed to route to it is one of the service's addresses alone, as the
 * control server routes a service's traffic to the device it picks among
 * those that host it.
 */
bool ts_peer_hosts_service(const ts_peer *peer, const ts_service *service);

/*
 * Whether a route is one Tailscale address alone: "ADDR/32" in 100.64.0.0/10
 * but for ChromeOS's 100.115.92.0/23, or "ADDR/128" in fd7a:115c:a1e0::/48.
 * Tailscale's own code takes no such route for a subnet: it's the node's own
 * address, or a service's that the control server routes to it.
 */
bool ts_route_is_tailscale_address(const char *route);

/*
 * Writes the nodes that host the service for this device, at most cap, and
 * returns how many there are: this device first, as TS_SERVICE_HOST_SELF,
 * then indexes into status->peers, by name ignoring ASCII case, then by
 * stable ID; of the peers listed with one stable ID, only the first, as
 * ts_status_lists_first says, and only if it hosts the service.
 */
size_t ts_service_hosts(const ts_status *status, const ts_service *service, size_t *hosts,
                        size_t cap);

#endif
