#include "sidebar.h"

#include <string.h>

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

/* Orders peer rows by section, name, stable ID, then position. */
static int compare_rows(const ts_status *status, const ts_sidebar_entry *x,
                        const ts_sidebar_entry *y)
{
    const ts_peer *a = &status->peers[x->peer];
    const ts_peer *b = &status->peers[y->peer];
    int c;

    if (x->section != y->section)
        return x->section < y->section ? -1 : 1;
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

size_t ts_sidebar_build(const ts_status *status, size_t n_services, ts_sidebar_entry *entries,
                        size_t cap)
{
    size_t n = 0, first_peer, at;

    if (status->have_self && n < cap) {
        entries[n].section = TS_SECTION_SELF;
        entries[n].peer = TS_SIDEBAR_SELF;
        entries[n].service = 0;
        n++;
    }
    first_peer = n;
    for (size_t i = 0; i < status->n_peers && n < cap; i++) {
        ts_sidebar_entry row = {ts_sidebar_section(&status->peers[i]), i, 0};
        size_t j = n;
        while (j > first_peer && compare_rows(status, &entries[j - 1], &row) > 0) {
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = row;
        n++;
    }
    at = first_peer;
    while (at < n && entries[at].section <= TS_SECTION_EXIT_NODES)
        at++;
    if (status->n_mullvad > 0)
        n = insert_row(entries, n, cap, at++,
                       (ts_sidebar_entry){TS_SECTION_EXIT_NODES, TS_SIDEBAR_MULLVAD, 0});
    for (size_t i = 0; i < n_services && at < cap; i++)
        n = insert_row(entries, n, cap, at++,
                       (ts_sidebar_entry){TS_SECTION_SERVICES, TS_SIDEBAR_SERVICE, i});
    return n;
}

const char *ts_section_title(ts_section section)
{
    switch (section) {
    case TS_SECTION_SELF:
        return "This Device";
    case TS_SECTION_EXIT_NODES:
        return "Exit Nodes";
    case TS_SECTION_SERVICES:
        return "Services";
    case TS_SECTION_ONLINE:
        return "Online Devices";
    case TS_SECTION_OFFLINE:
    default:
        return "Offline Devices";
    }
}
