/* Pinging a device through tailscaled, as `tailscale ping` does: POST /localapi/v0/ping. */
#ifndef TAILSPIN_PING_H
#define TAILSPIN_PING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The longest round trip a reply is taken to have, in microseconds: an hour. */
#define TS_PING_MAX_LATENCY_US (3600LL * 1000 * 1000)

/* Which way a reply came. */
typedef enum {
    TS_PING_VIA_UNKNOWN,    /* tailscaled didn't say */
    TS_PING_VIA_DIRECT,     /* straight from the device: endpoint is where from */
    TS_PING_VIA_PEER_RELAY, /* through a peer relay: endpoint is the relay's IP:PORT:vni:N */
    TS_PING_VIA_DERP,       /* through a DERP server of region derp_region */
} ts_ping_via;

/* tailscaled's answer to a ping, its ipnstate.PingResult. Strings are never NULL. */
typedef struct {
    char *err;           /* why there's no reply, such as "no matching peer"; "" when there's one */
    bool local_ip;       /* the address pinged is this device's own */
    int64_t latency_us;  /* a reply's round trip, rounded to the microsecond */
    ts_ping_via via;
    char *endpoint;      /* TS_PING_VIA_DIRECT and TS_PING_VIA_PEER_RELAY's, else "" */
    int64_t derp_region; /* TS_PING_VIA_DERP: the region's ID, more than 0 */
    char *derp_code;     /* TS_PING_VIA_DERP: the region's code, such as "fra", or "" */
} ts_ping_result;

/*
 * The path that pings ip, a numeric IPv4 or IPv6 address, once, with a disco
 * ping, as `tailscale ping` does by default:
 * /localapi/v0/ping?ip=IP&size=0&type=disco, with the address's colons
 * escaped. malloc'd; NULL if ip isn't such an address, or memory runs out.
 */
char *ts_ping_path(const char *ip);

/*
 * Parses tailscaled's answer to a ping. One whose Err is missing, null or ""
 * is a reply, read for Err, IsLocalIP, its latency and the way it came; one
 * whose Err is another string, saying why there's no reply, is read only for
 * Err and IsLocalIP. False, leaving *out empty, if it isn't a JSON object, a
 * field Tailspin reads has another type or holds U+0000, a reply's latency
 * isn't a number of seconds that ts_ping_parse_seconds reads as at most an
 * hour, a reply's DERP region's ID is less than 0, or memory runs out.
 */
bool ts_ping_parse(const char *json, size_t len, ts_ping_result *out);
void ts_ping_result_clear(ts_ping_result *r);

/*
 * Reads s[0, n), a JSON number of seconds, as whole microseconds, rounded
 * half up exactly. False if it isn't a JSON number, or is longer than 256
 * characters, less than 0, or more than max_us microseconds once rounded.
 */
bool ts_ping_parse_seconds(const char *s, size_t n, int64_t max_us, int64_t *out_us);

#endif
