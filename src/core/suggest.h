/*
 * The exit node tailscaled recommends, as GET /localapi/v0/suggest-exit-node
 * gives it, and tailscaled's choosing the exit node itself (auto:any).
 */
#ifndef TAILSPIN_SUGGEST_H
#define TAILSPIN_SUGGEST_H

#include <stdbool.h>
#include <stddef.h>

#include "status.h"

/* tailscaled 1.66 and newer answer it, as `tailscale exit-node suggest` asks: 500, with a JSON
 * error, while it can't recommend one yet, such as before it has a network map. Older ones
 * answer 404. */
#define TS_SUGGEST_PATH "/localapi/v0/suggest-exit-node"

/* The exit node tailscaled chooses itself, the one it recommends, as `tailscale set --exit-node`
 * and tailscaled's own prefs spell it. */
#define TS_AUTO_EXIT_NODE "auto:any"

/* tailscaled's answer: apitype.ExitNodeSuggestionResponse. Strings are never NULL. */
typedef struct {
    char *id;   /* the node's stable ID, or "" when tailscaled has none to recommend */
    char *name; /* its MagicDNS name as tailscaled gives it, with a dot at its end, or "" */
} ts_suggestion;

/*
 * Parses tailscaled's answer. An ID or a name that's missing, null or no
 * string reads as "", and an answer without an ID as no node to recommend.
 * On failure, when the answer isn't a JSON object or memory runs out, returns
 * false and leaves *out empty.
 */
bool ts_suggestion_parse(const char *json, size_t len, ts_suggestion *out);
void ts_suggestion_clear(ts_suggestion *suggestion);

/*
 * The node recommended, if the status lists it as offering to be an exit
 * node: among the peers, else among Mullvad's nodes, which the status lists
 * apart but for the one in use. NULL without one.
 */
const ts_peer *ts_suggestion_find(const ts_suggestion *suggestion, const ts_status *status);

/*
 * Whether Use Exit Node has an exit node to turn off or on: one is in use;
 * tailscaled remembers one to turn back on; or it recommends one
 * (ts_suggestion_find), which Use Exit Node turns on when it remembers none,
 * and without which it can't choose one itself again when it remembers that
 * it did, but would block internet traffic till it could.
 */
bool ts_use_exit_node_available(const ts_prefs *prefs, const ts_status *status,
                                const ts_suggestion *suggestion);

/*
 * Whether a tailscaled version, as its status gives it ("1.86.2-t1a2b3c4d5-
 * g6e7f8a9b0"), is major.minor or newer. False for one that doesn't start
 * with two numbers and a dot between them.
 */
bool ts_version_at_least(const char *version, unsigned major, unsigned minor);

/* Whether tailscaled of this version can choose the exit node itself: 1.86 and newer can. */
bool ts_auto_exit_node_supported(const char *version);

/* Whether a target names the exit node tailscaled chooses itself: TS_AUTO_EXIT_NODE, in any
 * case. */
bool ts_is_auto_exit_node(const char *target);

#endif
