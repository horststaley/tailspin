#include "mullvad.h"

#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "sidebar.h"

/* A node, with the names and keys of its country and city. */
typedef struct {
    const ts_peer *peer;
    size_t node; /* index into the status's mullvad */
    const char *country;
    const char *country_key;
    const char *city;
    const char *city_key;
} Entry;

static const char *first_set(const char *a, const char *b, const char *fallback)
{
    return a[0] != '\0' ? a : b[0] != '\0' ? b : fallback;
}

/* Orders names ignoring ASCII case, then exactly, so that the order is total. */
static int compare_names(const char *a, const char *b)
{
    int c = ts_compare_ignoring_case(a, b);

    return c != 0 ? c : strcmp(a, b);
}

/* Orders a city's nodes as choosing it prefers them: see ts_mullvad_build. */
static int compare_preference(const Entry *x, const Entry *y)
{
    const ts_peer *a = x->peer, *b = y->peer;
    int c;

    if (a->online != b->online)
        return a->online ? -1 : 1;
    if (a->location.priority != b->location.priority)
        return a->location.priority > b->location.priority ? -1 : 1;
    c = strcmp(a->dns_name, b->dns_name);
    if (c == 0)
        c = strcmp(a->id, b->id);
    if (c == 0 && x->node != y->node)
        c = x->node < y->node ? -1 : 1;
    return c;
}

static bool same_country(const Entry *x, const Entry *y)
{
    return strcmp(x->country, y->country) == 0 && strcmp(x->country_key, y->country_key) == 0;
}

static bool same_city(const Entry *x, const Entry *y)
{
    return strcmp(x->city, y->city) == 0 && strcmp(x->city_key, y->city_key) == 0;
}

/* By country, then city, each by name then key, then by preference. */
static int compare_entries(const void *p, const void *q)
{
    const Entry *x = p, *y = q;
    int c = compare_names(x->country, y->country);

    if (c == 0)
        c = strcmp(x->country_key, y->country_key);
    if (c == 0)
        c = compare_names(x->city, y->city);
    if (c == 0)
        c = strcmp(x->city_key, y->city_key);
    return c != 0 ? c : compare_preference(x, y);
}

/* The exit node in use among Mullvad's, as an index into the status's mullvad. */
static size_t node_in_use(const ts_status *status, const char *exit_node_id)
{
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (status->mullvad[i].exit_node)
            return i;
    }
    for (size_t i = 0; exit_node_id != NULL && exit_node_id[0] != '\0' && i < status->n_mullvad;
         i++) {
        if (strcmp(status->mullvad[i].id, exit_node_id) == 0)
            return i;
    }
    return TS_MULLVAD_NONE;
}

bool ts_mullvad_build(const ts_status *status, const char *exit_node_id, ts_mullvad_list *out)
{
    size_t n = status->n_mullvad, in_use = node_in_use(status, exit_node_id), m = 0;
    Entry *entries;

    memset(out, 0, sizeof *out);
    if (n == 0)
        return true;
    entries = calloc(n, sizeof *entries);
    out->countries = calloc(n, sizeof *out->countries);
    out->cities = calloc(n, sizeof *out->cities);
    if (entries == NULL || out->countries == NULL || out->cities == NULL) {
        free(entries);
        ts_mullvad_clear(out);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const ts_peer *p = &status->mullvad[i];
        const ts_location *loc = &p->location;

        /* A stable ID listed twice is the first node's alone, as everywhere else. */
        if (!ts_status_lists_first(status, p))
            continue;
        entries[m].peer = p;
        entries[m].node = i;
        /* Translators: the country of Mullvad's servers whose country isn't known. */
        entries[m].country = first_set(loc->country, loc->country_code, _("Other"));
        entries[m].country_key = first_set(loc->country_code, loc->country, "");
        entries[m].city = first_set(loc->city, loc->city_code, p->name);
        entries[m].city_key = first_set(loc->city_code, loc->city, p->id);
        m++;
    }
    qsort(entries, m, sizeof *entries, compare_entries);

    for (size_t k = 0; k < m; k++) {
        const Entry *e = &entries[k];
        bool new_country = k == 0 || !same_country(e, &entries[k - 1]);
        ts_mullvad_country *country;
        ts_mullvad_city *city;

        if (new_country) {
            country = &out->countries[out->n_countries++];
            country->name = e->country;
            country->first_city = out->n_cities;
            country->in_use_city = TS_MULLVAD_NONE;
        }
        country = &out->countries[out->n_countries - 1];
        if (new_country || !same_city(e, &entries[k - 1])) {
            city = &out->cities[out->n_cities++];
            city->name = e->city;
            city->node = e->node; /* the first is the one preferred */
            city->in_use_node = TS_MULLVAD_NONE;
            country->n_cities++;
        }
        city = &out->cities[out->n_cities - 1];
        city->n_nodes++;
        if (e->node == in_use) {
            city->in_use_node = e->node;
            country->in_use_city = out->n_cities - 1;
        }
    }
    free(entries);
    return true;
}

void ts_mullvad_clear(ts_mullvad_list *list)
{
    free(list->countries);
    free(list->cities);
    memset(list, 0, sizeof *list);
}
