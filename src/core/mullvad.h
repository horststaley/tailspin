/* Mullvad's exit nodes by country and city, as the Mullvad page lists them. */
#ifndef TAILSPIN_MULLVAD_H
#define TAILSPIN_MULLVAD_H

#include <stdbool.h>
#include <stddef.h>

#include "status.h"

/* No node: see ts_mullvad_city.in_use_node. */
#define TS_MULLVAD_NONE SIZE_MAX

/* A city's exit nodes, those ts_mullvad_build lists; nodes are indexes into the status's mullvad. */
typedef struct {
    const char *name;   /* its name, else its code, else its one node's name */
    size_t node;        /* the node choosing the city uses: see ts_mullvad_build */
    size_t in_use_node; /* the exit node in use, if it's one of the city's, else TS_MULLVAD_NONE */
    size_t n_nodes;     /* of the nodes listed, each stable ID once */
} ts_mullvad_city;

typedef struct {
    const char *name; /* its name, else its code, else "Other" */
    size_t first_city; /* its cities are list->cities[first_city .. first_city + n_cities - 1] */
    size_t n_cities;
    size_t in_use_city; /* of list->cities, the one holding the exit node in use, else TS_MULLVAD_NONE */
} ts_mullvad_country;

/* Strings point into the status, or are static: the list is good while the status is. */
typedef struct {
    ts_mullvad_country *countries;
    size_t n_countries;
    ts_mullvad_city *cities; /* country by country */
    size_t n_cities;
} ts_mullvad_list;

/*
 * Lists the status's Mullvad exit nodes by country and city, as `tailscale
 * exit-node list` groups them by their codes: each node ts_status_lists_first
 * says is first with its stable ID, so that an ID listed twice is listed
 * once, and one is left out when the first peer with its ID isn't Mullvad's.
 * With every node left out, the list has no countries or cities. A node in
 * use that's left out makes no city in use. Here a country is told apart by
 * its name and code together, and a city within its country likewise; one
 * lacking either goes by the other, a country lacking both is Other, and a
 * node whose city lacks both is a city of its own, named after the node.
 * Countries, and the cities in each, are sorted by name ignoring ASCII case.
 * Choosing a city uses its online node with the highest priority, else its
 * node with the highest priority, the first by MagicDNS name among equals.
 * The exit node in use is the one the status says, or else the one
 * exit_node_id names (the prefs' choice; NULL or "" for none). On failure,
 * when memory runs out, returns false and leaves *out empty.
 */
bool ts_mullvad_build(const ts_status *status, const char *exit_node_id, ts_mullvad_list *out);
void ts_mullvad_clear(ts_mullvad_list *list);

#endif
