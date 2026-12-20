/* The sidebar's rows: this device, exit nodes, the Automatic choice and Mullvad's, services, online
 * and offline peers. */
#ifndef TAILSPIN_SIDEBAR_H
#define TAILSPIN_SIDEBAR_H

#include <stdbool.h>
#include <stddef.h>

#include "pins.h"
#include "services.h"
#include "status.h"

typedef enum {
    TS_SECTION_PINNED, /* a search's pinned results, above the others: see ts_sidebar_search_order */
    TS_SECTION_SELF,
    TS_SECTION_EXIT_NODES,
    TS_SECTION_SERVICES,
    TS_SECTION_ONLINE,
    TS_SECTION_OFFLINE,
} ts_section;

/* ts_sidebar_entry.peer of this device's row. */
#define TS_SIDEBAR_SELF SIZE_MAX
/* ts_sidebar_entry.peer of the row that leads to Mullvad's exit nodes. */
#define TS_SIDEBAR_MULLVAD (SIZE_MAX - 1)
/* ts_sidebar_entry.peer of a service's row. */
#define TS_SIDEBAR_SERVICE (SIZE_MAX - 2)
/* ts_sidebar_entry.peer of the Automatic choice's row: tailscaled chooses the exit node itself. */
#define TS_SIDEBAR_AUTOMATIC (SIZE_MAX - 3)
/* ts_sidebar_entry.peer of the row of one of Mullvad's exit nodes the status lists apart, when
 * tailscaled recommends it. */
#define TS_SIDEBAR_MULLVAD_NODE (SIZE_MAX - 4)
/* ts_sidebar_entry.peer of the Web Sharing page's row, which the window puts under this device's:
 * ts_sidebar_build writes none. */
#define TS_SIDEBAR_SHARING (SIZE_MAX - 5)
/* ts_sidebar_entry.peer of the File Sharing page's row, which the window puts under the Web
 * Sharing page's: ts_sidebar_build writes none. */
#define TS_SIDEBAR_FILE_SHARING (SIZE_MAX - 6)

/* How many rows ts_sidebar_build may write besides the peers' and the services'. */
#define TS_SIDEBAR_EXTRA_ROWS 4

typedef struct {
    ts_section section;
    /* index into status->peers, or TS_SIDEBAR_SELF, TS_SIDEBAR_MULLVAD, TS_SIDEBAR_SERVICE,
     * TS_SIDEBAR_AUTOMATIC, TS_SIDEBAR_MULLVAD_NODE, TS_SIDEBAR_SHARING or
     * TS_SIDEBAR_FILE_SHARING */
    size_t peer;
    size_t service; /* a service's row: the service's index in its list */
    size_t pin; /* a pinned peer's or service's place among the pinned, else TS_PINS_NONE */
    size_t node;    /* a TS_SIDEBAR_MULLVAD_NODE row: the node's index in status->mullvad */
    bool recommended; /* the row of the exit node tailscaled recommends */
} ts_sidebar_entry;

/* Exit nodes (offered or in use) go under Exit Nodes, whether online or not. */
ts_section ts_sidebar_section(const ts_peer *peer);

/*
 * Writes the rows in display order and returns how many it wrote: this
 * device when known, then the peers by section, the pinned first in each, in
 * the order pinned, then the others by name ignoring ASCII case, a stable ID
 * the status lists twice getting the first such peer's row alone; the row of
 * Mullvad's exit nodes last among the exit nodes when the status lists any;
 * and a row for each service after the exit nodes, the pinned first, in the
 * order pinned, then the others in their list's order. The exit node with
 * the stable ID recommended (NULL or "" for none) comes first among the exit
 * nodes, before the pinned, marked so, if the status lists it as offering to
 * be one: one of Mullvad's the status lists apart gets a row of its own. With
 * automatic, the Automatic choice's row comes before them all, while there's
 * any exit node to choose from. services and pins may be NULL, for none.
 * entries must have room for status->n_peers + the services +
 * TS_SIDEBAR_EXTRA_ROWS rows; with less, the rows are cut short at cap.
 */
size_t ts_sidebar_build(const ts_status *status, const ts_services *services, const ts_pins *pins,
                        const char *recommended, bool automatic, ts_sidebar_entry *entries,
                        size_t cap);

/*
 * The order a search lists rows in, as ts_sidebar_build wrote them: the
 * pinned first, as the Pinned section, in the order pinned, then the others
 * in the order they're in, in their sections. Writes each row's place in it
 * to places[i].
 */
void ts_sidebar_search_order(const ts_sidebar_entry *rows, size_t n, size_t *places);

/* Compares two strings ignoring ASCII case, as the sidebar orders names. */
int ts_compare_ignoring_case(const char *a, const char *b);

/* What a group of the sidebar's devices gathers: see ts_sidebar_groups. */
typedef enum {
    TS_GROUP_PERSON,  /* a person's devices */
    TS_GROUP_TAGGED,  /* the tagged devices, whoever's user owns them */
    TS_GROUP_UNKNOWN, /* the devices whose owner the status doesn't name */
} ts_group_kind;

typedef struct {
    ts_group_kind kind;
    size_t peer; /* its first device in status->peers, whose owner fields name a person's group */
    /* A person's group whose name another person's group has too, ignoring ASCII case. */
    bool same_name;
} ts_group;

/* ts_sidebar_group_rows's place for a row in no group. */
#define TS_SIDEBAR_NO_GROUP SIZE_MAX

/* The name a person's group goes by: the display name of the device's owner, else their login
 * name. */
const char *ts_person_name(const ts_peer *peer);

/*
 * Writes the groups the sidebar lists its devices in, in the order it lists
 * them, and returns how many it wrote. The devices grouped are the peers
 * listed outside the exit nodes (ts_sidebar_section), a stable ID listed
 * twice counting as its first peer alone, as in ts_sidebar_build's rows:
 * tagged ones in the tagged devices' group; else those whose owner the
 * status names neither by display name nor by login name in the unknown
 * group; else each in a person's, one for each name (ts_person_name), login
 * name and user ID. The
 * person who owns this device leads, unless it's tagged or its owner isn't
 * named; then the other people by name ignoring ASCII case, then its bytes,
 * login name and user ID; then the tagged devices, then the unknown group.
 * A group is listed only with a device in it. groups must have room for
 * status->n_peers groups; with less, they're the first cap of them, each as
 * it would be in the whole list.
 */
size_t ts_sidebar_groups(const ts_status *status, ts_group *groups, size_t cap);

/*
 * Sorts the devices' rows ts_sidebar_build wrote for status, from the first
 * of section TS_SECTION_ONLINE or TS_SECTION_OFFLINE on, by their groups'
 * places in groups, as ts_sidebar_groups wrote them for status: stably, so
 * that each group lists its devices online first, then those offline, each
 * the pinned first, then by name. A row in no group, or in one groups
 * doesn't list, comes after them. Writes each row's group's place in groups
 * to row_groups[i], unless it's NULL, or TS_SIDEBAR_NO_GROUP for none. An
 * entry of groups whose device isn't in the status, or of none of the three
 * kinds, stands for no group.
 */
void ts_sidebar_group_rows(const ts_status *status, const ts_group *groups, size_t n_groups,
                           ts_sidebar_entry *rows, size_t n, size_t *row_groups);

/* A section's heading in the sidebar; NULL for the devices online and offline, which their groups'
 * headings stand over instead (see ts_sidebar_groups). */
const char *ts_section_title(ts_section section);

#endif
