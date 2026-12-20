#define _DEFAULT_SOURCE /* IFF_UP and IFF_LOOPBACK */

#include "netcheck.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "strbuf.h"
#include "stun.h"

/* tailscale's netcheck's timings. */
#define TRIES 3                 /* STUN requests to a region over each IP version, */
#define RETRY_US 100000         /* this far apart, cycling through its servers */
#define STUN_US 3000000         /* without an answer by then, UDP counts as blocked */
#define REPORT_US 5000000       /* the whole check */
#define PORT_MAP_US 250000      /* the router's time to answer */
#define CAPTIVE_DELAY_US 200000 /* the captive portal check waits, as STUN answers may make it needless, */
#define ENOUGH_REGIONS 3        /* as this many regions answering by then does */
#define CAPTIVE_US 3000000      /* each of its requests' time */
#define CAPTIVE_MAX 5           /* servers it asks at once */

#define STUN_PORT 3478
#define DERP_PORT 443
#define PXP_PORT 5351 /* NAT-PMP's and PCP's */
#define UPNP_PORT 1900
#define HTTP_PORT 80
#define UPNP_GROUP "239.255.255.250"

/* A region's STUN requests over one IP version. */
typedef struct {
    size_t region; /* in the map */
    size_t slot;   /* in the report's latencies */
    bool v6;
    int sent;
    bool done; /* answered, or its next requests wouldn't help, as the region and the report have what
                * they'd give */
} probe_set;

/* A request waiting for its answer. */
typedef struct {
    uint8_t txid[TS_STUN_TXID_LEN];
    size_t set;
    int64_t sent_us;
    bool live;
} pending;

/* What a TCP connection is for. */
typedef enum {
    CONN_CAPTIVE,      /* the captive portal check's request for /generate_204 */
    CONN_HTTP_LATENCY, /* a region's latency over TCP: a request for /generate_204's round trip */
    CONN_CONNECT,      /* a region's connection time over TCP, for when the request isn't answered */
} conn_kind;

/* A TCP connection: a request for /generate_204, or a connection timed. */
typedef struct {
    int fd;
    conn_kind kind;
    bool connected;
    int64_t start_us;
    int64_t sent_us;  /* when all of the request went */
    int64_t first_us; /* when its answer's first bytes came */
    int64_t deadline_us;
    size_t slot;
    char request[256];
    size_t request_len;
    size_t sent;
    char reply[4096];
    size_t reply_len;
    char expect[96]; /* the X-Tailscale-Response a DERP server answers the challenge with */
} conn;

typedef struct {
    const ts_derp_map *map;
    ts_netcheck_report *report;
    int cancel_fd;
    int64_t start_us;
    bool have_v4, have_v6;
    char device[TS_NETCHECK_IFNAME]; /* the default route's interface, or "" */
    uint8_t route_gateway[4];        /* its gateway, or 0.0.0.0 */
    probe_set *sets;
    size_t n_sets;
    pending *pending;
    size_t n_pending;
    int udp4, udp6;
    size_t regions_answered;
    ts_stun_addr v4_mapped; /* the first IPv4 answer's, once global_v4 says it */
    int pm_fd;
    int64_t pm_deadline_us;
    uint16_t pxp_port;
    conn *conns; /* the captive portal check's, then up to three for each region's latency over TCP */
    size_t n_conns, cap_conns;
    int64_t *connect_us; /* each latency's slot's connection time over TCP, or -1 */
    bool captive_decided;
    bool cancel_seen; /* a poll found cancel_fd readable: the check ends cancelled */
    uint16_t http_port;
    struct pollfd *pfd; /* the sockets above, and the cancel fd */
    conn **polled;
    int urandom;
    uint64_t fallback_random;
} check;

static int64_t now_us(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int64_t since_start(const check *c)
{
    return now_us() - c->start_us;
}

static bool cancelled(int cancel_fd)
{
    struct pollfd pfd = {.fd = cancel_fd, .events = POLLIN, .revents = 0};

    return cancel_fd >= 0 && poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0;
}

static void random_bytes(check *c, uint8_t *out, size_t n)
{
    size_t got = 0;

    while (c->urandom >= 0 && got < n) {
        ssize_t r = read(c->urandom, out + got, n - got);
        if (r <= 0 && errno != EINTR)
            break;
        if (r > 0)
            got += (size_t)r;
    }
    for (; got < n; got++) { /* no /dev/urandom: transaction IDs need only differ */
        c->fallback_random ^= c->fallback_random << 13;
        c->fallback_random ^= c->fallback_random >> 7;
        c->fallback_random ^= c->fallback_random << 17;
        out[got] = (uint8_t)c->fallback_random;
    }
}

int ts_netcheck_address_version(const char *ifname, bool up, bool loopback, const struct sockaddr *addr)
{
    /* Tailscale's own interface, whose addresses reach only the tailnet, as tailscale's netmon has it. */
    if (addr == NULL || !up || loopback || strncmp(ifname, "tailscale", 9) == 0)
        return 0;
    if (addr->sa_family == AF_INET) {
        const uint8_t *a = (const uint8_t *)&((const struct sockaddr_in *)(const void *)addr)->sin_addr;
        return a[0] != 127 && !(a[0] == 169 && a[1] == 254) ? 4 : 0;
    }
    if (addr->sa_family == AF_INET6) {
        static const uint8_t tailscale_ula[6] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
        const uint8_t *a = ((const struct sockaddr_in6 *)(const void *)addr)->sin6_addr.s6_addr;
        /* global unicast, 2000::/3, or a unique local one, fc00::/7, but Tailscale's fd7a:115c:a1e0::/48 */
        if ((a[0] & 0xE0) == 0x20 || ((a[0] & 0xFE) == 0xFC && memcmp(a, tailscale_ula, 6) != 0))
            return 6;
        return 0;
    }
    return 0;
}

/* Whether the system has an address of each version that STUN requests may go out from. */
static void interface_state(bool *v4, bool *v6)
{
    struct ifaddrs *list, *i;

    *v4 = *v6 = false;
    if (getifaddrs(&list) != 0)
        return;
    for (i = list; i != NULL; i = i->ifa_next) {
        int version = ts_netcheck_address_version(i->ifa_name, (i->ifa_flags & IFF_UP) != 0,
                                                  (i->ifa_flags & IFF_LOOPBACK) != 0, i->ifa_addr);
        *v4 = *v4 || version == 4;
        *v6 = *v6 || version == 6;
    }
    freeifaddrs(list);
}

static bool os_has_ipv6(void)
{
    struct sockaddr_in6 sin6;
    int fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    bool ok;

    if (fd < 0)
        return false;
    memset(&sin6, 0, sizeof sin6);
    sin6.sin6_family = AF_INET6;
    sin6.sin6_addr = in6addr_loopback;
    ok = bind(fd, (struct sockaddr *)&sin6, sizeof sin6) == 0;
    close(fd);
    return ok;
}

/*
 * text as an address of its version, into sa. The address is built as its own
 * type and its bytes copied in, and of sa only its own ss_family is read back:
 * no object is read or written as another struct type, which strict aliasing
 * makes undefined.
 */
static bool parse_ip(const char *text, bool v6, struct sockaddr_storage *sa, socklen_t *len)
{
    memset(sa, 0, sizeof *sa);
    if (v6) {
        struct sockaddr_in6 sin6 = {.sin6_family = AF_INET6};
        if (inet_pton(AF_INET6, text, &sin6.sin6_addr) != 1)
            return false;
        memcpy(sa, &sin6, sizeof sin6);
        *len = sizeof sin6;
    } else {
        struct sockaddr_in sin = {.sin_family = AF_INET};
        if (inet_pton(AF_INET, text, &sin.sin_addr) != 1)
            return false;
        memcpy(sa, &sin, sizeof sin);
        *len = sizeof sin;
    }
    return true;
}

/* The port into sa, an address parse_ip gave, as bytes, as parse_ip writes it. */
static void set_port(struct sockaddr_storage *sa, uint16_t port)
{
    uint16_t net = htons(port);
    size_t at = sa->ss_family == AF_INET6 ? offsetof(struct sockaddr_in6, sin6_port)
                                          : offsetof(struct sockaddr_in, sin_port);

    memcpy((unsigned char *)sa + at, &net, sizeof net);
}

/* A server's address over one IP version, its IPv4 or IPv6 field: none for "none", "", or another version's. */
static bool node_address(const ts_derp_node *n, bool v6, struct sockaddr_storage *sa, socklen_t *len)
{
    return parse_ip(v6 ? n->ipv6 : n->ipv4, v6, sa, len);
}

/* A server for tests, whose STUN requests go out whatever the system's addresses, as tailscale's do. */
static bool test_node(const ts_derp_node *n)
{
    return n->stun_test_ip[0] != '\0' || strcmp(n->ipv4, "127.0.0.1") == 0;
}

/* Where a server's STUN requests over the version go: its test address, or its address; false for none. */
static bool stun_address(const ts_derp_node *n, bool v6, struct sockaddr_storage *sa, socklen_t *len)
{
    if (n->stun_port < 0 || n->stun_port > 65535)
        return false;
    if (n->stun_test_ip[0] != '\0' ? !parse_ip(n->stun_test_ip, v6, sa, len) : !node_address(n, v6, sa, len))
        return false;
    set_port(sa, n->stun_port == 0 ? STUN_PORT : (uint16_t)n->stun_port);
    return true;
}

/*
 * Where the region's attempt'th STUN request over the version goes, if it goes
 * out: to its server attempt % n_nodes, one with an address of the version,
 * where the system has one too, or a test's, as tailscale's
 * makeProbePlanInitial has it.
 */
static bool planned_address(const check *c, const ts_derp_region *r, int attempt, bool v6,
                            struct sockaddr_storage *sa, socklen_t *len)
{
    const ts_derp_node *n = &r->nodes[(size_t)attempt % r->n_nodes];

    return stun_address(n, v6, sa, len) && ((v6 ? c->have_v6 : c->have_v4) || test_node(n));
}

static int udp_socket(bool v6)
{
    int fd = socket(v6 ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    int one = 1;

    if (fd >= 0 && v6)
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
    return fd;
}

static void send_probe(check *c, size_t s, const struct sockaddr_storage *sa, socklen_t len)
{
    probe_set *set = &c->sets[s];
    pending *p = &c->pending[c->n_pending];
    uint8_t request[TS_STUN_REQUEST_LEN];
    int fd = set->v6 ? c->udp6 : c->udp4;

    if (fd < 0)
        return;
    c->report->stun_sent = true;
    random_bytes(c, p->txid, sizeof p->txid);
    ts_stun_request(p->txid, request);
    p->set = s;
    p->sent_us = since_start(c);
    p->live = true;
    c->n_pending++;
    while (sendto(fd, request, sizeof request, 0, (const struct sockaddr *)sa, len) < 0 && errno == EINTR)
        ;
}

/*
 * Whether a set's next request would tell more, as tailscale's probeWouldHelp
 * has it: while its region has no latency, while no region answered over
 * IPv6 for an IPv6 request, or while too few IPv4 answers came to tell whether
 * the mapping varies, for an IPv4 one.
 */
static bool would_help(const check *c, const probe_set *set)
{
    if (c->report->latencies[set->slot].latency_us < 0)
        return true;
    return set->v6 ? !c->report->ipv6 : c->report->mapping_varies_by_dest_ip == TS_FOUND_UNKNOWN;
}

/* Sends what's due by now, and the time the next is due, else INT64_MAX. */
static int64_t send_due(check *c, int64_t now)
{
    int64_t next = INT64_MAX;

    for (size_t s = 0; s < c->n_sets; s++) {
        probe_set *set = &c->sets[s];
        const ts_derp_region *r = &c->map->regions[set->region];

        while (!set->done && set->sent < TRIES && (int64_t)set->sent * RETRY_US <= now) {
            int attempt = set->sent++;
            struct sockaddr_storage sa;
            socklen_t len;

            if (!would_help(c, set))
                set->done = true;
            else if (planned_address(c, r, attempt, set->v6, &sa, &len))
                send_probe(c, s, &sa, len);
        }
        if (!set->done && set->sent < TRIES && (int64_t)set->sent * RETRY_US < next)
            next = (int64_t)set->sent * RETRY_US;
    }
    return next;
}

static void min_latency(int64_t *at, int64_t us)
{
    if (*at < 0 || us < *at)
        *at = us;
}

static bool same_address(const ts_stun_addr *a, const ts_stun_addr *b)
{
    return a->is_v6 == b->is_v6 && a->port == b->port &&
           memcmp(a->addr, b->addr, a->is_v6 ? 16 : 4) == 0;
}

static void record_answer(check *c, size_t s, const ts_stun_addr *mapped, int64_t rtt)
{
    probe_set *set = &c->sets[s];
    ts_netcheck_latency *lat = &c->report->latencies[set->slot];
    ts_netcheck_report *r = c->report;

    if (lat->latency_us < 0)
        c->regions_answered++;
    set->done = true;
    r->udp = true;
    min_latency(&lat->latency_us, rtt);
    if (set->v6) {
        r->ipv6 = true;
        min_latency(&lat->v6_us, rtt);
        if (r->global_v6[0] == '\0')
            ts_stun_addr_format(mapped, r->global_v6, sizeof r->global_v6);
        return;
    }
    r->ipv4 = true;
    min_latency(&lat->v4_us, rtt);
    if (r->global_v4[0] == '\0') {
        c->v4_mapped = *mapped;
        ts_stun_addr_format(mapped, r->global_v4, sizeof r->global_v4);
    } else if (!same_address(&c->v4_mapped, mapped)) {
        r->mapping_varies_by_dest_ip = TS_FOUND_YES;
    } else if (r->mapping_varies_by_dest_ip == TS_FOUND_UNKNOWN) {
        r->mapping_varies_by_dest_ip = TS_FOUND_NO;
    }
}

static void receive_stun(check *c, int fd)
{
    uint8_t buf[1500];
    ts_stun_addr mapped;
    uint8_t txid[TS_STUN_TXID_LEN];

    for (;;) {
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return;
        if (ts_stun_parse_response(buf, (size_t)n, txid, &mapped) != TS_STUN_OK)
            continue;
        for (size_t i = 0; i < c->n_pending; i++) {
            pending *p = &c->pending[i];
            if (p->live && memcmp(p->txid, txid, sizeof txid) == 0) {
                p->live = false;
                record_answer(c, p->set, &mapped, since_start(c) - p->sent_us);
                break;
            }
        }
    }
}

/* ---- Port mapping ---- */

bool ts_netcheck_private_ipv4(const uint8_t a[4])
{
    return a[0] == 10 || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168);
}

/* Tailscale's or WireGuard's interfaces, whose default routes tailscale's netmon doesn't take. */
static bool tunnel_interface(const char *name)
{
    return strncmp(name, "tailscale", 9) == 0 || strncmp(name, "wg", 2) == 0;
}

/* The line at *at, without its line feed, into text, or "" if it's longer; moves *at past it. False at
 * the end. */
static bool next_line(const char **at, char text[256])
{
    const char *line = *at, *end;
    size_t n;

    if (line == NULL || *line == '\0')
        return false;
    end = strchr(line, '\n');
    n = end != NULL ? (size_t)(end - line) : strlen(line);
    if (n >= 256)
        n = 0;
    memcpy(text, line, n);
    text[n] = '\0';
    *at = end != NULL ? end + 1 : NULL;
    return true;
}

/* Cuts line at its whitespace into up to n fields, the words sscanf's %s would read, ending each with a NUL
 * in place. The number of fields, n if there are more. */
static size_t route_fields(char *line, char *fields[], size_t n)
{
    static const char space[] = " \t\n\v\f\r";
    size_t count = 0;

    for (line += strspn(line, space); *line != '\0' && count < n; line += strspn(line, space)) {
        fields[count++] = line;
        line += strcspn(line, space);
        if (*line != '\0')
            *line++ = '\0';
    }
    return count;
}

/*
 * A route table's number: digits alone, in base 16 or 10, or where the kernel writes the field with %d, a
 * minus sign and digits, read as strtoul reads them. False for any other text, or if the digits' value is
 * above max, so that every field reads as a defined number or as none: sscanf's numbers leave a value too
 * large for their variable undefined. out may be NULL, for a field that is only checked.
 */
static bool route_number(const char *field, int base, bool sign, unsigned long max, unsigned long *out)
{
    const char *digits = field + (sign && field[0] == '-');
    unsigned long n;

    if (digits[0] == '\0' ||
        digits[strspn(digits, base == 16 ? "0123456789abcdefABCDEF" : "0123456789")] != '\0')
        return false;
    errno = 0;
    n = strtoul(digits, NULL, base);
    if (errno == ERANGE || n > max)
        return false;
    if (out != NULL)
        *out = digits != field ? 0UL - n : n;
    return true;
}

bool ts_netcheck_default_route(const char *table, char ifname[TS_NETCHECK_IFNAME], uint8_t gateway[4])
{
    unsigned long best_metric = ULONG_MAX;
    bool found = false;
    char text[256];

    for (const char *at = table; next_line(&at, text);) {
        char *f[8]; /* Iface, Destination, Gateway, Flags, RefCnt, Use, Metric and Mask; the rest unread */
        unsigned long flags, metric;

        /* RTF_UP, to 0.0.0.0/0, the lowest metric, not through tailscale's or WireGuard's interfaces */
        if (route_fields(text, f, 8) == 8 && strcmp(f[1], "00000000") == 0 && strlen(f[2]) == 8 &&
            strspn(f[2], "0123456789abcdefABCDEF") == 8 && route_number(f[3], 16, false, UINT_MAX, &flags) &&
            route_number(f[4], 10, true, UINT_MAX, NULL) && route_number(f[5], 10, false, UINT_MAX, NULL) &&
            route_number(f[6], 10, true, ULONG_MAX, &metric) && strcmp(f[7], "00000000") == 0 &&
            (flags & 0x1) != 0 && strlen(f[0]) < TS_NETCHECK_IFNAME && !tunnel_interface(f[0]) &&
            metric < best_metric) {
            /* the gateway's bytes, as the kernel holds them, if RTF_GATEWAY says there's one */
            uint32_t held = (flags & 0x2) != 0 ? (uint32_t)strtoul(f[2], NULL, 16) : 0;
            best_metric = metric;
            memcpy(gateway, &held, 4);
            memcpy(ifname, f[0], strlen(f[0]) + 1); /* shorter than TS_NETCHECK_IFNAME */
            found = true;
        }
    }
    return found;
}

bool ts_netcheck_default_route6(const char *table, char ifname[TS_NETCHECK_IFNAME])
{
    unsigned long best_metric = ULONG_MAX;
    bool found = false;
    char text[256];

    for (const char *at = table; next_line(&at, text);) {
        /* destination, its prefix length, source, its prefix length, next hop, metric, reference count, use,
         * flags and the interface's name */
        char *f[10];
        unsigned long metric, flags;

        /* ::/0, RTF_UP and not RTF_REJECT, the lowest metric, not loopback's, tailscale's or WireGuard's */
        if (route_fields(text, f, 10) == 10 && strcmp(f[0], "00000000000000000000000000000000") == 0 &&
            strcmp(f[1], "00") == 0 && route_number(f[5], 16, false, ULONG_MAX, &metric) &&
            route_number(f[6], 16, false, ULONG_MAX, NULL) && route_number(f[7], 16, false, ULONG_MAX, NULL) &&
            route_number(f[8], 16, false, ULONG_MAX, &flags) && (flags & 0x1) != 0 && (flags & 0x200) == 0 &&
            strlen(f[9]) < TS_NETCHECK_IFNAME && strcmp(f[9], "lo") != 0 && !tunnel_interface(f[9]) &&
            metric < best_metric) {
            best_metric = metric;
            memcpy(ifname, f[9], strlen(f[9]) + 1); /* shorter than TS_NETCHECK_IFNAME */
            found = true;
        }
    }
    return found;
}

/* A file's whole text, however long, in memory the caller frees: "" if it can't be opened, NULL if
 * memory runs out. */
static char *read_text(const char *path)
{
    char chunk[16384];
    ts_strbuf text;
    int fd = open(path, O_RDONLY | O_CLOEXEC);

    ts_strbuf_init(&text);
    while (fd >= 0) {
        ssize_t n = read(fd, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        ts_strbuf_append(&text, chunk, (size_t)n);
    }
    if (fd >= 0)
        close(fd);
    return ts_strbuf_finish(&text, NULL);
}

bool ts_netcheck_default_route_files(const char *route, const char *route6, char ifname[TS_NETCHECK_IFNAME],
                                     uint8_t gateway[4])
{
    char *table = read_text(route);
    bool found = table != NULL && ts_netcheck_default_route(table, ifname, gateway);

    free(table);
    if (found)
        return true;
    memset(gateway, 0, 4);
    table = read_text(route6);
    found = table != NULL && ts_netcheck_default_route6(table, ifname);
    free(table);
    return found;
}

/*
 * The default route: IPv4's, from /proc/net/route, the main table, which
 * tailscaled's own routes aren't in; else, as on a network with IPv6 alone,
 * IPv6's, from /proc/net/ipv6_route, whose routes through tailscale0 the
 * interface's name rules out.
 */
static void default_route(check *c)
{
    if (!ts_netcheck_default_route_files("/proc/net/route", "/proc/net/ipv6_route", c->device,
                                         c->route_gateway)) {
        c->device[0] = '\0';
        memset(c->route_gateway, 0, sizeof c->route_gateway);
    }
}

/*
 * Whether sa, a sockaddr_in, or a sockaddr_storage parse_ip filled, is a
 * loopback address. Read by copying its bytes out, as it may be of either
 * type: never as a struct type it isn't.
 */
static bool is_loopback(const void *sa)
{
    sa_family_t family;

    memcpy(&family, (const unsigned char *)sa + offsetof(struct sockaddr, sa_family),
           sizeof family);
    if (family == AF_INET) {
        struct sockaddr_in sin;
        memcpy(&sin, sa, sizeof sin);
        return ((const uint8_t *)&sin.sin_addr)[0] == 127;
    }
    if (family == AF_INET6) {
        struct sockaddr_in6 sin6;
        memcpy(&sin6, sa, sizeof sin6);
        return IN6_IS_ADDR_LOOPBACK(&sin6.sin6_addr);
    }
    return false;
}

/*
 * Binds a socket to the default route's interface, as tailscale's netns does
 * for a user who isn't root: with an exit node in use, tailscaled's routes
 * would otherwise take the probes through the tunnel, and the check would
 * measure the exit node's network. Not for loopback, where tests' servers
 * are; a kernel that refuses (before Linux 5.7, without CAP_NET_RAW) leaves
 * the socket as it was.
 */
static void bind_device(const check *c, int fd, const void *to)
{
    if (c->device[0] != '\0' && !is_loopback(to))
        (void)setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, c->device, (socklen_t)strlen(c->device));
}

/* This device's address on the way to the router, for PCP's request. */
static bool own_address(const check *c, const struct sockaddr_in *gateway, struct in_addr *out)
{
    struct sockaddr_in self;
    socklen_t len = sizeof self;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    bool ok;

    if (fd < 0)
        return false;
    bind_device(c, fd, gateway);
    ok = connect(fd, (const struct sockaddr *)gateway, sizeof *gateway) == 0 &&
         getsockname(fd, (struct sockaddr *)&self, &len) == 0 && self.sin_family == AF_INET;
    if (ok)
        *out = self.sin_addr;
    close(fd);
    return ok;
}

static void send_to(int fd, const void *data, size_t len, struct in_addr addr, uint16_t port)
{
    struct sockaddr_in to;

    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr = addr;
    to.sin_port = htons(port);
    while (sendto(fd, data, len, 0, (struct sockaddr *)&to, sizeof to) < 0 && errno == EINTR)
        ;
}

/* Asks the router about NAT-PMP (RFC 6886), PCP (RFC 6887) and UPnP's Internet gateway device. */
static void port_map_start(check *c, const ts_netcheck_options *o)
{
    static const uint8_t pmp_request[2] = {0, 0}; /* version 0, the external address */
    static const char upnp_search[] = "M-SEARCH * HTTP/1.1\r\n"
                                      "HOST: 239.255.255.250:1900\r\n"
                                      "MAN: \"ssdp:discover\"\r\n"
                                      "MX: 2\r\n"
                                      "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                                      "\r\n";
    uint8_t pcp_request[24];
    struct sockaddr_in router = {.sin_family = AF_INET};
    struct in_addr gw, self, group = o->upnp_group;
    uint16_t upnp_port = o->upnp_port != 0 ? o->upnp_port : UPNP_PORT;

    if (o->no_router)
        return;
    c->pxp_port = o->pxp_port != 0 ? o->pxp_port : PXP_PORT;
    if (o->gateway.s_addr != 0)
        gw = o->gateway;
    else if (ts_netcheck_private_ipv4(c->route_gateway)) /* as a home router's is */
        memcpy(&gw, c->route_gateway, 4);
    else
        return;
    if (group.s_addr == 0)
        inet_pton(AF_INET, UPNP_GROUP, &group);
    router.sin_addr = gw;
    router.sin_port = htons(c->pxp_port);
    /* this device's address toward the router: private too, unless a test named the router */
    if (!own_address(c, &router, &self) ||
        (o->gateway.s_addr == 0 && !ts_netcheck_private_ipv4((const uint8_t *)&self)))
        return;
    c->pm_fd = udp_socket(false);
    if (c->pm_fd < 0)
        return;
    /* Unknown till now: no router was asked. */
    c->report->upnp = c->report->nat_pmp = c->report->pcp = TS_FOUND_NO;
    bind_device(c, c->pm_fd, &router);
    /* PCP's ANNOUNCE: version 2, its opcode 0, a lifetime of 0 and this device's address, IPv4 in IPv6. */
    memset(pcp_request, 0, sizeof pcp_request);
    pcp_request[0] = 2;
    pcp_request[18] = pcp_request[19] = 0xFF;
    memcpy(pcp_request + 20, &self, 4);
    send_to(c->pm_fd, pmp_request, sizeof pmp_request, gw, c->pxp_port);
    send_to(c->pm_fd, pcp_request, sizeof pcp_request, gw, c->pxp_port);
    send_to(c->pm_fd, upnp_search, sizeof upnp_search - 1, gw, upnp_port);
    send_to(c->pm_fd, upnp_search, sizeof upnp_search - 1, group, upnp_port);
    c->pm_deadline_us = since_start(c) + PORT_MAP_US;
}

static bool contains(const uint8_t *buf, size_t len, const char *s)
{
    size_t n = strlen(s);

    for (size_t i = 0; n <= len && i <= len - n; i++) {
        if (memcmp(buf + i, s, n) == 0)
            return true;
    }
    return false;
}

static void receive_port_map(check *c)
{
    uint8_t buf[1500];

    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        ssize_t got = recvfrom(c->pm_fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &from_len);
        size_t n;

        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
            return;
        n = (size_t)got;
        if (from_len >= sizeof from && from.sin_family == AF_INET && ntohs(from.sin_port) == c->pxp_port) {
            /* PCP: version 2, a reply (128) to ANNOUNCE (0), result 0, success */
            if (n >= 24 && buf[0] == 2 && buf[1] == 128 && buf[3] == 0)
                c->report->pcp = TS_FOUND_YES;
            /* NAT-PMP: version 0, a reply (128) to the external address's request (0), result 0, success */
            if (n == 12 && buf[0] == 0 && buf[1] == 128 && buf[2] == 0 && buf[3] == 0)
                c->report->nat_pmp = TS_FOUND_YES;
        }
        if (contains(buf, n, ":InternetGatewayDevice:"))
            c->report->upnp = TS_FOUND_YES;
    }
}

/* ---- Connections: the captive portal check, and latency over TCP ---- */

static conn *conn_open(check *c, const struct sockaddr_storage *sa, socklen_t len, int64_t deadline_us)
{
    conn *k;
    int fd;

    if (c->n_conns >= c->cap_conns)
        return NULL;
    fd = socket(sa->ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return NULL;
    bind_device(c, fd, sa);
    if (connect(fd, (const struct sockaddr *)sa, len) != 0 && errno != EINPROGRESS) {
        close(fd);
        return NULL;
    }
    k = &c->conns[c->n_conns++];
    memset(k, 0, sizeof *k);
    k->fd = fd;
    k->start_us = since_start(c);
    k->deadline_us = deadline_us;
    return k;
}

static void conn_close(conn *k)
{
    if (k->fd >= 0)
        close(k->fd);
    k->fd = -1;
}

/*
 * Opens a request for /generate_204 to a DERP server that answers plain HTTP,
 * with tailscale's challenge, X-Tailscale-Challenge "ts_HOST", which the
 * server answers with X-Tailscale-Response "response ts_HOST"; NULL for a
 * server that doesn't, or a connection that can't open.
 */
static conn *generate_204(check *c, const ts_derp_node *n, conn_kind kind, size_t slot, int64_t deadline_us)
{
    struct sockaddr_storage sa;
    socklen_t len;
    char host[INET_ADDRSTRLEN + 8];
    conn *k;
    int n_request;

    if (!n->can_port80 || !parse_ip(n->ipv4, false, &sa, &len))
        return NULL;
    set_port(&sa, c->http_port);
    k = conn_open(c, &sa, len, deadline_us);
    if (k == NULL)
        return NULL;
    if (c->http_port == HTTP_PORT)
        snprintf(host, sizeof host, "%s", n->ipv4);
    else
        snprintf(host, sizeof host, "%s:%u", n->ipv4, (unsigned)c->http_port);
    k->kind = kind;
    k->slot = slot;
    snprintf(k->expect, sizeof k->expect, "response ts_%s", host);
    n_request = snprintf(
        k->request, sizeof k->request,
        "GET /generate_204?t=%lld HTTP/1.1\r\nHost: %s\r\n"
        "Cache-Control: no-cache, no-store, must-revalidate, no-transform, max-age=0\r\n"
        "X-Tailscale-Challenge: ts_%s\r\nConnection: close\r\n\r\n",
        (long long)time(NULL), host, host);
    /* a request snprintf failed on, or cut, is never sent: nothing past its end goes. Its
     * connection, the last opened, gives its slot back, as one that can't open takes none. */
    if (n_request < 0 || (size_t)n_request >= sizeof k->request) {
        conn_close(k);
        c->n_conns--;
        return NULL;
    }
    k->request_len = (size_t)n_request;
    return k;
}

/*
 * Asks DERP servers with a plain HTTP server for /generate_204, as tailscale
 * does: one that answers otherwise than with 204 and the challenge's response
 * sits behind a captive portal. Servers that don't answer don't count.
 */
static void captive_start(check *c)
{
    size_t asked = 0;

    for (size_t r = 0; r < c->map->n_regions && asked < CAPTIVE_MAX; r++) {
        const ts_derp_region *region = &c->map->regions[r];
        if (region->avoid || region->no_measure_no_home)
            continue;
        for (size_t i = 0; i < region->n_nodes && asked < CAPTIVE_MAX; i++) {
            /* a STUN server alone answers no HTTP, as tcp_start has it too */
            const ts_derp_node *node = &region->nodes[i];
            if (!node->stun_only &&
                generate_204(c, node, CONN_CAPTIVE, 0, since_start(c) + CAPTIVE_US) != NULL)
                asked++;
        }
    }
    /* None asked, as no server answers plain HTTP: unknown, not none found. */
    if (asked > 0)
        c->report->captive_portal = TS_FOUND_NO;
}

/* A line of buf from p, up to its line feed, without the carriage return before it: its length, or -1 if
 * no line feed has come. */
static ptrdiff_t line_at(const char *buf, size_t len, const char *p)
{
    const char *lf = memchr(p, '\n', (size_t)(buf + len - p));
    ptrdiff_t n;

    if (lf == NULL)
        return -1;
    n = lf - p;
    return n > 0 && p[n - 1] == '\r' ? n - 1 : n;
}

/*
 * What an answer to /generate_204 in buf[0, len) says, once it can, read
 * leniently, as Go's HTTP client reads one: its status, from the status line,
 * which a line feed may end alone, so that a captive portal's answer is told
 * from it however long its head; and, for 204, whether the head has the
 * challenge's response, expect, as the first X-Tailscale-Response. False while
 * more is needed; once ended (the connection's end, or a full buffer), it says
 * what it can: status 0 for no answer.
 */
static bool reply_known(const char *buf, size_t len, bool ended, const char *expect, int *status,
                        bool *answered)
{
    const char *p;
    ptrdiff_t n = line_at(buf, len, buf);
    bool seen = false;

    *status = 0;
    *answered = false;
    if (n < 0)
        return ended;
    if (n < 12 || memcmp(buf, "HTTP/1.", 7) != 0 || buf[7] < '0' || buf[7] > '9' || buf[8] != ' ' ||
        buf[9] < '1' || buf[9] > '5' || buf[10] < '0' || buf[10] > '9' || buf[11] < '0' || buf[11] > '9' ||
        (n > 12 && buf[12] != ' '))
        return true; /* not HTTP: no answer */
    *status = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');
    if (*status != 204)
        return true;
    for (p = (const char *)memchr(buf, '\n', len) + 1; (n = line_at(buf, len, p)) >= 0; p += n + 1 + (p[n] == '\r')) {
        static const char name[] = "X-Tailscale-Response";
        const char *colon = memchr(p, ':', (size_t)n), *v, *v_end = p + n;

        if (n == 0) /* the head's end */
            return true;
        if (seen || colon == NULL || colon - p != (ptrdiff_t)(sizeof name - 1) ||
            strncasecmp(p, name, sizeof name - 1) != 0)
            continue;
        seen = true;
        for (v = colon + 1; v < v_end && (*v == ' ' || *v == '\t'); v++)
            ;
        while (v_end > v && (v_end[-1] == ' ' || v_end[-1] == '\t'))
            v_end--;
        *answered = (size_t)(v_end - v) == strlen(expect) && memcmp(v, expect, (size_t)(v_end - v)) == 0;
    }
    if (!ended)
        return false;
    *status = 0; /* the head never ended */
    *answered = false;
    return true;
}

/* What a request's answer says, for what the request was for. */
static void answered(check *c, conn *k, int status, bool challenge_answered)
{
    if (k->kind == CONN_CAPTIVE) {
        if (status != 0 && (status != 204 || !challenge_answered))
            c->report->captive_portal = TS_FOUND_YES;
    } else if (status == 204 && challenge_answered) {
        /* from the request's going to the answer's first bytes: tailscale times its request likewise, on a
         * connection it has made */
        min_latency(&c->report->latencies[k->slot].latency_us, k->first_us - k->sent_us);
    }
}

/* Reads a request's answer: true once it has done. */
static bool reply_read(check *c, conn *k)
{
    for (;;) {
        ssize_t n = recv(k->fd, k->reply + k->reply_len, sizeof k->reply - k->reply_len, 0);
        int status;
        bool ended, challenge_answered;

        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return false;
        if (n > 0 && k->reply_len == 0)
            k->first_us = since_start(c);
        if (n > 0)
            k->reply_len += (size_t)n;
        ended = n <= 0 || k->reply_len == sizeof k->reply; /* its end, a reset, or a full buffer */
        if (!reply_known(k->reply, k->reply_len, ended, k->expect, &status, &challenge_answered))
            continue;
        answered(c, k, status, challenge_answered);
        return true;
    }
}

/* Moves a connection along: true once it has done. */
static bool conn_step(check *c, conn *k)
{
    if (!k->connected) {
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(k->fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0)
            return true;
        k->connected = true;
        if (k->kind == CONN_CONNECT) {
            min_latency(&c->connect_us[k->slot], since_start(c) - k->start_us);
            return true;
        }
    }
    while (k->sent < k->request_len) {
        ssize_t n = send(k->fd, k->request + k->sent, k->request_len - k->sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return errno != EAGAIN && errno != EWOULDBLOCK;
        k->sent += (size_t)n;
        if (k->sent == k->request_len)
            k->sent_us = since_start(c);
    }
    return reply_read(c, k);
}

/*
 * With no STUN answer, each region's latency over TCP: the round trip of a
 * request for /generate_204 to its first server that answers plain HTTP, as
 * tailscale times a request over HTTPS, which needs TLS, which the core has
 * not; counted only when the server answers the challenge, as a captive
 * portal, or another box on the way, may answer for it. That's over IPv4, as
 * the challenge can't name an IPv6 address. Each region's first DERP server
 * that can be reached is also connected to, over IPv4 and IPv6 at once, as
 * tailscale's DERP client dials both, and the faster connection timed, for a
 * region whose request isn't answered: such a box may answer that too, so the
 * report marks the latency as a connection's, and doesn't prefer a region by
 * it.
 */
static void tcp_start(check *c)
{
    c->report->over_tcp = true;
    for (size_t slot = 0; slot < c->report->n_latencies; slot++) {
        const ts_derp_region *region;

        if (cancelled(c->cancel_fd)) { /* the check ends cancelled, as ts_netcheck_run sees */
            c->cancel_seen = true;
            return;
        }
        region = ts_derp_map_find(c->map, c->report->latencies[slot].region_id);
        if (region->avoid)
            continue;
        for (size_t i = 0; i < region->n_nodes; i++) {
            if (!region->nodes[i].stun_only &&
                generate_204(c, &region->nodes[i], CONN_HTTP_LATENCY, slot, REPORT_US) != NULL)
                break;
        }
        for (size_t i = 0; i < region->n_nodes; i++) {
            const ts_derp_node *n = &region->nodes[i];
            bool opened = false;

            for (int v6 = 0; v6 <= 1 && !n->stun_only; v6++) {
                struct sockaddr_storage sa;
                socklen_t len;
                conn *k;

                if (!node_address(n, v6 != 0, &sa, &len))
                    continue;
                set_port(&sa, n->derp_port > 0 && n->derp_port <= 65535 ? (uint16_t)n->derp_port : DERP_PORT);
                k = conn_open(c, &sa, len, REPORT_US);
                if (k != NULL) {
                    k->kind = CONN_CONNECT;
                    k->slot = slot;
                    opened = true;
                }
            }
            if (opened) /* else, as no route goes to it, the next */
                break;
        }
    }
}

/* ---- The report ---- */

static int compare_latencies(const void *a, const void *b)
{
    const ts_netcheck_latency *x = a, *y = b;

    if ((x->latency_us < 0) != (y->latency_us < 0))
        return x->latency_us < 0 ? 1 : -1;
    if (x->latency_us != y->latency_us && x->latency_us >= 0)
        return x->latency_us < y->latency_us ? -1 : 1;
    return (x->region_id > y->region_id) - (x->region_id < y->region_id);
}

static void finish(check *c)
{
    ts_netcheck_report *r = c->report;
    double best = 0;

    for (size_t i = 0; i < r->n_latencies; i++) {
        ts_netcheck_latency *lat = &r->latencies[i];
        const ts_derp_region *region = ts_derp_map_find(c->map, lat->region_id);
        double scaled;

        /* a connection's time alone, where no answer came: never the preferred region's */
        if (lat->latency_us < 0) {
            lat->latency_us = c->connect_us[i];
            lat->by_connect = c->connect_us[i] >= 0;
            continue;
        }
        scaled = (double)lat->latency_us * (region->score > 0 ? region->score : 1.0);
        if (r->preferred_region == 0 || scaled < best ||
            (scaled == best && lat->region_id < r->preferred_region)) {
            best = scaled;
            r->preferred_region = lat->region_id;
        }
    }
    qsort(r->latencies, r->n_latencies, sizeof *r->latencies, compare_latencies);
}

void ts_netcheck_report_clear(ts_netcheck_report *report)
{
    free(report->latencies);
    memset(report, 0, sizeof *report);
}

static void check_free(check *c)
{
    free(c->sets);
    free(c->pending);
    free(c->pfd);
    free(c->polled);
    if (c->udp4 >= 0)
        close(c->udp4);
    if (c->udp6 >= 0)
        close(c->udp6);
    if (c->pm_fd >= 0)
        close(c->pm_fd);
    for (size_t i = 0; i < c->n_conns; i++)
        conn_close(&c->conns[i]);
    free(c->conns);
    free(c->connect_us);
    if (c->urandom >= 0)
        close(c->urandom);
}

/* Plans the regions' STUN requests; false if memory runs out. */
static bool plan(check *c)
{
    const ts_derp_map *map = c->map;
    size_t slot = 0;

    for (size_t r = 0; r < map->n_regions; r++) {
        if (!map->regions[r].no_measure_no_home && map->regions[r].n_nodes > 0)
            c->report->n_latencies++;
    }
    c->report->latencies = calloc(c->report->n_latencies + 1, sizeof *c->report->latencies);
    c->sets = calloc(c->report->n_latencies * 2 + 1, sizeof *c->sets);
    c->pending = calloc(c->report->n_latencies * 2 * TRIES + 1, sizeof *c->pending);
    c->cap_conns = CAPTIVE_MAX + 3 * c->report->n_latencies;
    c->conns = calloc(c->cap_conns, sizeof *c->conns);
    c->connect_us = calloc(c->report->n_latencies + 1, sizeof *c->connect_us);
    c->pfd = calloc(c->cap_conns + 4, sizeof *c->pfd);
    c->polled = calloc(c->cap_conns, sizeof *c->polled);
    if (c->report->latencies == NULL || c->sets == NULL || c->pending == NULL ||
        c->conns == NULL || c->connect_us == NULL || c->pfd == NULL || c->polled == NULL)
        return false;
    for (size_t r = 0; r < map->n_regions; r++) {
        const ts_derp_region *region = &map->regions[r];
        ts_netcheck_latency *lat;

        if (region->no_measure_no_home || region->n_nodes == 0)
            continue;
        lat = &c->report->latencies[slot];
        lat->region_id = region->id;
        lat->latency_us = lat->v4_us = lat->v6_us = c->connect_us[slot] = -1;
        for (int v6 = 0; v6 <= 1; v6++) {
            for (int attempt = 0; attempt < TRIES; attempt++) {
                struct sockaddr_storage sa;
                socklen_t len;

                if (planned_address(c, region, attempt, v6 != 0, &sa, &len)) {
                    probe_set *set = &c->sets[c->n_sets++];
                    set->region = r;
                    set->slot = slot;
                    set->v6 = v6 != 0;
                    break;
                }
            }
        }
        slot++;
    }
    return true;
}

/* Ends a check that made no report: err. */
static ts_netcheck_error abandon(check *c, ts_netcheck_error err)
{
    check_free(c);
    ts_netcheck_report_clear(c->report);
    return err;
}

ts_netcheck_error ts_netcheck_run(const ts_derp_map *map, const ts_netcheck_options *options,
                                  int cancel_fd, ts_netcheck_report *report)
{
    static const ts_netcheck_options defaults; /* zeros: the real places */
    check c;
    bool need_v4 = false, need_v6 = false;
    ts_netcheck_error result = TS_NETCHECK_OK;

    if (options == NULL)
        options = &defaults;
    memset(report, 0, sizeof *report);
    memset(&c, 0, sizeof c);
    c.map = map;
    c.report = report;
    c.cancel_fd = cancel_fd;
    c.udp4 = c.udp6 = c.pm_fd = c.urandom = -1;
    c.http_port = options->http_port != 0 ? options->http_port : HTTP_PORT;
    c.fallback_random = (uint64_t)now_us() | 1;
    interface_state(&c.have_v4, &c.have_v6);
    if (options->system_v4 != TS_FOUND_UNKNOWN)
        c.have_v4 = options->system_v4 == TS_FOUND_YES;
    if (options->system_v6 != TS_FOUND_UNKNOWN)
        c.have_v6 = options->system_v6 == TS_FOUND_YES;
    default_route(&c);
    report->os_has_ipv6 = os_has_ipv6();
    if (!plan(&c))
        return abandon(&c, TS_NETCHECK_NOMEM);
    if (report->n_latencies == 0)
        return abandon(&c, TS_NETCHECK_NO_REGIONS);
    for (size_t s = 0; s < c.n_sets; s++) {
        need_v4 = need_v4 || !c.sets[s].v6;
        need_v6 = need_v6 || c.sets[s].v6;
    }
    c.urandom = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    c.udp4 = need_v4 ? udp_socket(false) : -1;
    c.udp6 = need_v6 ? udp_socket(true) : -1;
    /* Bound to the default route's interface, unless every server is on loopback, as tests' are. */
    for (size_t s = 0; s < c.n_sets; s++) {
        const ts_derp_region *r = &map->regions[c.sets[s].region];
        int fd = c.sets[s].v6 ? c.udp6 : c.udp4;

        for (int attempt = 0; fd >= 0 && attempt < TRIES; attempt++) {
            struct sockaddr_storage sa;
            socklen_t len;

            if (planned_address(&c, r, attempt, c.sets[s].v6, &sa, &len))
                bind_device(&c, fd, &sa);
        }
    }
    if (cancelled(c.cancel_fd)) /* before anything goes out */
        return abandon(&c, TS_NETCHECK_CANCELLED);
    c.start_us = now_us();
    port_map_start(&c, options);

    for (;;) {
        struct pollfd *pfd = c.pfd;
        conn **polled = c.polled;
        size_t n_pfd = 0, n_polled = 0;
        int64_t now = since_start(&c), next, wait;
        bool stun_over, pm_over, conns_over = true;

        next = send_due(&c, now);
        stun_over = true;
        for (size_t s = 0; s < c.n_sets && stun_over; s++)
            stun_over = c.sets[s].done;
        stun_over = stun_over || now >= STUN_US;
        if (!c.captive_decided) {
            if (c.regions_answered >= ENOUGH_REGIONS || (stun_over && report->udp)) {
                c.captive_decided = true; /* no need: STUN gets through */
            } else if (now >= CAPTIVE_DELAY_US) {
                c.captive_decided = true;
                captive_start(&c);
            }
        }
        if (stun_over && !report->udp && !report->over_tcp)
            tcp_start(&c);
        if (c.cancel_seen) { /* by tcp_start, before the check could end as if it weren't */
            result = TS_NETCHECK_CANCELLED;
            break;
        }
        pm_over = c.pm_fd < 0 || now >= c.pm_deadline_us ||
                  (report->upnp == TS_FOUND_YES && report->nat_pmp == TS_FOUND_YES &&
                   report->pcp == TS_FOUND_YES);
        for (size_t i = 0; i < c.n_conns; i++) {
            conn *k = &c.conns[i];
            if (k->fd >= 0 && now >= k->deadline_us)
                conn_close(k);
            if (k->fd < 0)
                continue;
            conns_over = false;
            polled[n_polled++] = k;
            if (k->deadline_us < next)
                next = k->deadline_us;
        }
        if ((stun_over && pm_over && c.captive_decided && conns_over) || now >= REPORT_US)
            break;
        if (!stun_over && STUN_US < next)
            next = STUN_US;
        if (!pm_over && c.pm_deadline_us < next)
            next = c.pm_deadline_us;
        if (!c.captive_decided && CAPTIVE_DELAY_US < next)
            next = CAPTIVE_DELAY_US;
        if (REPORT_US < next)
            next = REPORT_US;
        wait = next > now ? (next - now + 999) / 1000 : 0;

        if (c.udp4 >= 0 && !stun_over)
            pfd[n_pfd++] = (struct pollfd){.fd = c.udp4, .events = POLLIN};
        if (c.udp6 >= 0 && !stun_over)
            pfd[n_pfd++] = (struct pollfd){.fd = c.udp6, .events = POLLIN};
        if (!pm_over)
            pfd[n_pfd++] = (struct pollfd){.fd = c.pm_fd, .events = POLLIN};
        if (c.cancel_fd >= 0)
            pfd[n_pfd++] = (struct pollfd){.fd = c.cancel_fd, .events = POLLIN};
        for (size_t i = 0; i < n_polled; i++) {
            const conn *k = polled[i];
            pfd[n_pfd++] = (struct pollfd){
                .fd = k->fd, .events = (short)(!k->connected || k->sent < k->request_len ? POLLOUT : POLLIN)};
        }
        if (poll(pfd, (nfds_t)n_pfd, (int)(wait > INT_MAX ? INT_MAX : wait)) < 0 && errno != EINTR)
            break;
        if (cancelled(c.cancel_fd)) {
            result = TS_NETCHECK_CANCELLED;
            break;
        }
        for (size_t i = 0; i < n_pfd; i++) {
            if (pfd[i].revents == 0)
                continue;
            if (pfd[i].fd == c.udp4 || pfd[i].fd == c.udp6)
                receive_stun(&c, pfd[i].fd);
            else if (pfd[i].fd == c.pm_fd)
                receive_port_map(&c);
        }
        for (size_t i = 0; i < n_polled; i++) {
            size_t at = n_pfd - n_polled + i;
            if (pfd[at].revents != 0 && conn_step(&c, polled[i]))
                conn_close(polled[i]);
        }
    }
    if (result != TS_NETCHECK_OK)
        return abandon(&c, result);
    finish(&c);
    check_free(&c);
    return TS_NETCHECK_OK;
}
