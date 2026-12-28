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

/* Whether the peer is the first the status lists with its stable ID, as ts_status_find_peer gives:
 * a stable ID listed twice is the first peer's alone, in the rows and in the groups. */
static bool first_with_id(const ts_status *status, const ts_peer *peer)
{
    return ts_status_find_peer(status, peer->id) == peer;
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
 * apart and not among the peers that offer to be an exit node, as the one in use is; else
 * SIZE_MAX. */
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
        if (!first_with_id(status, peer))
            continue;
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

const char *ts_person_name(const ts_peer *peer)
{
    return peer->owner_name[0] != '\0' ? peer->owner_name : peer->owner;
}

/* Where a device's group comes among the groups: this device's owner's first, then the other
 * people's, the tagged devices' and the unknown group. */
typedef enum {
    GROUP_OWN,
    GROUP_PEOPLE,
    GROUP_TAGGED,
    GROUP_UNKNOWN,
} group_class;

/* Whether the status names a node's owner, by display name or login name. */
static bool owner_named(const ts_peer *node)
{
    return node->owner[0] != '\0' || node->owner_name[0] != '\0';
}

/* Whether two nodes have the same person's name, login name and user ID. */
static bool same_person(const ts_peer *a, const ts_peer *b)
{
    return strcmp(ts_person_name(a), ts_person_name(b)) == 0 && strcmp(a->owner, b->owner) == 0 &&
           a->user_id == b->user_id;
}

static group_class class_of(const ts_status *status, const ts_peer *peer)
{
    if (peer->tagged)
        return GROUP_TAGGED;
    if (!owner_named(peer))
        return GROUP_UNKNOWN;
    if (status->have_self && !status->self.tagged && owner_named(&status->self) &&
        same_person(peer, &status->self))
        return GROUP_OWN;
    return GROUP_PEOPLE;
}

/* Orders two devices by their groups, as ts_sidebar_groups lists them: 0 for the same group. */
static int compare_groups(const ts_status *status, const ts_peer *a, const ts_peer *b)
{
    group_class x = class_of(status, a), y = class_of(status, b);
    int c;

    if (x != y)
        return x < y ? -1 : 1;
    if (x == GROUP_TAGGED || x == GROUP_UNKNOWN)
        return 0;
    c = ts_compare_ignoring_case(ts_person_name(a), ts_person_name(b));
    if (c == 0)
        c = strcmp(ts_person_name(a), ts_person_name(b));
    if (c == 0)
        c = strcmp(a->owner, b->owner);
    if (c == 0 && a->user_id != b->user_id)
        c = a->user_id < b->user_id ? -1 : 1;
    return c;
}

/* Where peer's group is, or would go, among the n groups ts_sidebar_groups has listed so far, in
 * order: the first not before it. */
static size_t group_search(const ts_status *status, const ts_group *groups, size_t n,
                           const ts_peer *peer)
{
    size_t lo = 0, hi = n;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;

        if (compare_groups(status, &status->peers[groups[mid].peer], peer) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* Whether a person's group other than peer's has peer's name, ignoring ASCII case: the group of a
 * device the sidebar groups, listed or not. */
static bool name_shared(const ts_status *status, const ts_peer *peer)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        const ts_peer *other = &status->peers[i];
        group_class class;

        /* The names first, which most devices' tell apart in a byte or two. */
        if (ts_compare_ignoring_case(ts_person_name(other), ts_person_name(peer)) != 0 ||
            ts_sidebar_section(other) == TS_SECTION_EXIT_NODES || !first_with_id(status, other))
            continue;
        class = class_of(status, other);
        if ((class == GROUP_OWN || class == GROUP_PEOPLE) && compare_groups(status, other, peer) != 0)
            return true;
    }
    return false;
}

size_t ts_sidebar_groups(const ts_status *status, ts_group *groups, size_t cap)
{
    size_t n = 0;

    for (size_t i = 0; i < status->n_peers; i++) {
        const ts_peer *peer = &status->peers[i];
        size_t at;
        group_class class;

        if (ts_sidebar_section(peer) == TS_SECTION_EXIT_NODES || !first_with_id(status, peer))
            continue;
        at = group_search(status, groups, n, peer);
        /* Listed by an earlier device; or after the cap groups listed, which only get earlier. */
        if ((at < n && compare_groups(status, &status->peers[groups[at].peer], peer) == 0) ||
            at >= cap)
            continue;
        if (n == cap)
            n--; /* the last makes way */
        memmove(&groups[at + 1], &groups[at], (n - at) * sizeof *groups);
        class = class_of(status, peer);
        groups[at] = (ts_group){class == GROUP_TAGGED    ? TS_GROUP_TAGGED
                                : class == GROUP_UNKNOWN ? TS_GROUP_UNKNOWN
                                                         : TS_GROUP_PERSON,
                                i, false};
        n++;
    }
    for (size_t g = 0; g < n; g++)
        groups[g].same_name = groups[g].kind == TS_GROUP_PERSON &&
                              name_shared(status, &status->peers[groups[g].peer]);
    return n;
}

/* Whether a row is a device's in the group an entry of groups stands for: the tagged devices', the
 * unknown group, or the person's its device's name, login name and user ID name. An entry whose
 * device isn't in the status, or of another kind, stands for none; an exit node is in none, as
 * ts_sidebar_groups has it, whatever its row's section. */
static bool row_in_group(const ts_status *status, const ts_group *group,
                         const ts_sidebar_entry *row)
{
    const ts_peer *peer;

    if ((row->section != TS_SECTION_ONLINE && row->section != TS_SECTION_OFFLINE) ||
        row->peer >= status->n_peers || group->peer >= status->n_peers)
        return false;
    peer = &status->peers[row->peer];
    if (ts_sidebar_section(peer) == TS_SECTION_EXIT_NODES)
        return false;
    switch (group->kind) {
    case TS_GROUP_TAGGED:
        return peer->tagged;
    case TS_GROUP_UNKNOWN:
        return !peer->tagged && !owner_named(peer);
    case TS_GROUP_PERSON:
        return !peer->tagged && owner_named(peer) &&
               same_person(&status->peers[group->peer], peer);
    default:
        return false;
    }
}

void ts_sidebar_group_rows(const ts_status *status, const ts_group *groups, size_t n_groups,
                           ts_sidebar_entry *rows, size_t n, size_t *row_groups)
{
    size_t placed = 0;

    while (placed < n && rows[placed].section != TS_SECTION_ONLINE &&
           rows[placed].section != TS_SECTION_OFFLINE)
        placed++;
    for (size_t i = 0; row_groups != NULL && i < n; i++)
        row_groups[i] = TS_SIDEBAR_NO_GROUP;
    /* Group by group, each one's rows, in their order, after those placed before: a stable sort by
     * the place of each row's group, the first that's its own, the rows in none left last. */
    for (size_t g = 0; g < n_groups && placed < n; g++) {
        for (size_t i = placed; i < n; i++) {
            ts_sidebar_entry row = rows[i];

            if (!row_in_group(status, &groups[g], &row))
                continue;
            memmove(&rows[placed + 1], &rows[placed], (i - placed) * sizeof *rows);
            rows[placed] = row;
            if (row_groups != NULL)
                row_groups[placed] = g;
            placed++;
        }
    }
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
    case TS_SECTION_OFFLINE:
    default:
        return NULL;
    }
}
