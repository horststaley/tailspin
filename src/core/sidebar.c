#include "sidebar.h"

#include <string.h>

#include "i18n.h"

ts_section ts_sidebar_section(const ts_peer *peer)
{
    if (peer->exit_node || peer->exit_node_option)
        return TS_SECTION_EXIT_NODES;
    return peer->online ? TS_SECTION_ONLINE : TS_SECTION_OFFLINE;
}

int ts_compare_ignoring_case(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z')
            ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb || ca == '\0')
            return (int)ca - (int)cb;
    }
}

/* Orders peer rows by section, the recommended exit node first, then place among the pinned, name,
 * stable ID, then position. */
static int compare_rows(const ts_status *status, const ts_sidebar_entry *x,
                        const ts_sidebar_entry *y)
{
    const ts_peer *a = &status->peers[x->peer];
    const ts_peer *b = &status->peers[y->peer];
    int c;

    if (x->section != y->section)
        return x->section < y->section ? -1 : 1;
    if (x->recommended != y->recommended)
        return x->recommended ? -1 : 1;
    if (x->pin != y->pin)
        return x->pin < y->pin ? -1 : 1;
    c = ts_compare_ignoring_case(a->name, b->name);
    if (c == 0)
        c = strcmp(a->id, b->id);
    if (c == 0 && x->peer != y->peer)
        c = x->peer < y->peer ? -1 : 1;
    return c;
}

/* Puts row at at, the rows after it moving down, the last making way when they're full; none when
 * at is cap or more. Returns how many rows there are. */
static size_t insert_row(ts_sidebar_entry *entries, size_t n, size_t cap, size_t at,
                         ts_sidebar_entry row)
{
    if (at >= cap)
        return n;
    if (n == cap)
        n--;
    memmove(&entries[at + 1], &entries[at], (n - at) * sizeof *entries);
    entries[at] = row;
    return n + 1;
}

static ts_sidebar_entry service_row(size_t service, size_t pin)
{
    return (ts_sidebar_entry){TS_SECTION_SERVICES, TS_SIDEBAR_SERVICE, service, pin, 0, false};
}

/* Whether the node is the exit node recommended: it has that ID, and offers to be an exit node. */
static bool is_recommended(const ts_peer *node, const char *recommended)
{
    return recommended != NULL && recommended[0] != '\0' && node->exit_node_option &&
           strcmp(node->id, recommended) == 0;
}

/* The index in status->mullvad of the recommended node, if it's one of Mullvad's the status lists
 * apart and not among the peers, as the one in use is; else SIZE_MAX. */
static size_t recommended_mullvad_node(const ts_status *status, const char *recommended)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        if (is_recommended(&status->peers[i], recommended))
            return SIZE_MAX;
    }
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (is_recommended(&status->mullvad[i], recommended))
            return i;
    }
    return SIZE_MAX;
}

size_t ts_sidebar_build(const ts_status *status, const ts_services *services, const ts_pins *pins,
                        const char *recommended, bool automatic, ts_sidebar_entry *entries,
                        size_t cap)
{
    static const ts_pins none = {NULL, 0};
    size_t n = 0, first_peer, at, node = recommended_mullvad_node(status, recommended);
    bool exits;

    if (pins == NULL)
        pins = &none;
    if (status->have_self && n < cap)
        entries[n++] =
            (ts_sidebar_entry){TS_SECTION_SELF, TS_SIDEBAR_SELF, 0, TS_PINS_NONE, 0, false};
    first_peer = n;
    for (size_t i = 0; i < status->n_peers && n < cap; i++) {
        const ts_peer *peer = &status->peers[i];
        ts_sidebar_entry row = {ts_sidebar_section(peer), i, 0,
                                ts_pins_rank(pins->pinned, pins->n, peer->id), 0,
                                is_recommended(peer, recommended)};
        size_t j = n;
        while (j > first_peer && compare_rows(status, &entries[j - 1], &row) > 0) {
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = row;
        n++;
    }
    exits = (n > first_peer && entries[first_peer].section == TS_SECTION_EXIT_NODES) ||
            status->n_mullvad > 0;
    at = first_peer;
    if (automatic && exits)
        n = insert_row(entries, n, cap, at++,
                       (ts_sidebar_entry){TS_SECTION_EXIT_NODES, TS_SIDEBAR_AUTOMATIC, 0,
                                          TS_PINS_NONE, 0, false});
    if (node != SIZE_MAX)
        n = insert_row(entries, n, cap, at++,
                       (ts_sidebar_entry){TS_SECTION_EXIT_NODES, TS_SIDEBAR_MULLVAD_NODE, 0,
                                          ts_pins_rank(pins->pinned, pins->n,
                                                       status->mullvad[node].id),
                                          node, true});
    while (at < n && entries[at].section <= TS_SECTION_EXIT_NODES)
        at++;
    if (status->n_mullvad > 0) {
        ts_sidebar_entry mullvad = {TS_SECTION_EXIT_NODES, TS_SIDEBAR_MULLVAD, 0, TS_PINS_NONE, 0,
                                    false};

        n = insert_row(entries, n, cap, at++, mullvad);
    }
    if (services == NULL)
        return n;
    /* The pinned services the list has, each where it's first pinned, then the others. */
    for (size_t p = 0; p < pins->n && at < cap; p++) {
        const ts_service *service = ts_services_find(services, pins->pinned[p]);

        if (service != NULL && ts_pins_rank(pins->pinned, p, service->name) == TS_PINS_NONE)
            n = insert_row(entries, n, cap, at++,
                           service_row((size_t)(service - services->services), p));
    }
    for (size_t i = 0; i < services->n_services && at < cap; i++) {
        const char *name = services->services[i].name;

        if (ts_pins_rank(pins->pinned, pins->n, name) == TS_PINS_NONE)
            n = insert_row(entries, n, cap, at++, service_row(i, TS_PINS_NONE));
    }
    return n;
}

void ts_sidebar_search_order(const ts_sidebar_entry *rows, size_t n, size_t *places)
{
    size_t pinned = 0, others;

    for (size_t i = 0; i < n; i++)
        pinned += rows[i].pin != TS_PINS_NONE;
    others = pinned;
    for (size_t i = 0; i < n; i++) {
        if (rows[i].pin == TS_PINS_NONE) {
            places[i] = others++;
            continue;
        }
        /* After the rows pinned before it, and, as a status may list one stable ID twice, after
         * the rows before it with its place among the pinned. */
        places[i] = 0;
        for (size_t j = 0; j < n; j++) {
            if (rows[j].pin != TS_PINS_NONE &&
                (rows[j].pin < rows[i].pin || (rows[j].pin == rows[i].pin && j < i)))
                places[i]++;
        }
    }
}

const char *ts_section_title(ts_section section)
{
    switch (section) {
    case TS_SECTION_PINNED:
        return _("Pinned");
    case TS_SECTION_SELF:
        return _("This Device");
    case TS_SECTION_EXIT_NODES:
        return _("Exit Nodes");
    case TS_SECTION_SERVICES:
        return _("Services");
    case TS_SECTION_ONLINE:
        return _("Online Devices");
    case TS_SECTION_OFFLINE:
    default:
        return _("Offline Devices");
    }
}
