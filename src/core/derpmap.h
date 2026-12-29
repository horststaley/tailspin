/* The tailnet's DERP servers, as GET /localapi/v0/derpmap gives them (tailcfg.DERPMap). */
#ifndef TAILSPIN_DERPMAP_H
#define TAILSPIN_DERPMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TS_DERP_MAP_PATH "/localapi/v0/derpmap"

/* A server of a region. Strings are never NULL. */
typedef struct {
    char *host_name;
    char *ipv4;         /* "" to look host_name up, "none" for no IPv4 */
    char *ipv6;         /* likewise */
    char *stun_test_ip; /* the address a test's STUN server listens on, else "" */
    int64_t stun_port;  /* 0 for 3478, negative for no STUN */
    int64_t derp_port;  /* 0 for 443 */
    bool stun_only;     /* a STUN server alone, without DERP */
    bool can_port80;    /* answers plain HTTP on port 80 */
} ts_derp_node;

typedef struct {
    int64_t id; /* more than 0 */
    char *code; /* such as "fra"; never NULL */
    char *name; /* such as "Frankfurt"; never NULL */
    bool avoid;
    bool no_measure_no_home; /* not to be measured, nor chosen */
    double score;            /* the map's RegionScore, which scales its latency when one is preferred; 0 for none */
    ts_derp_node *nodes;
    size_t n_nodes;
} ts_derp_region;

typedef struct {
    ts_derp_region *regions; /* by ID */
    size_t n_regions;
} ts_derp_map;

/*
 * Parses a DERP map. null, which tailscaled answers before it has a netmap,
 * is a map without regions. A region is left out unless its key is an integer
 * from 1 to 2^53 - 1, the largest ID tailscale takes, and its value an object;
 * of members whose keys read as one ID, the first whose value is an object is
 * kept. False if it isn't a DERP map, or memory runs out. *out mustn't overlap
 * json's len bytes, as it's zeroed before they're read.
 */
bool ts_derp_map_parse(const char *json, size_t len, ts_derp_map *out);
void ts_derp_map_clear(ts_derp_map *map);

/* The region with ID id, or NULL. */
const ts_derp_region *ts_derp_map_find(const ts_derp_map *map, int64_t id);

#endif
