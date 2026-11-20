/* tailscaled's preferences (GET /localapi/v0/prefs) and edits to them (PATCH). */
#ifndef TAILSPIN_PREFS_H
#define TAILSPIN_PREFS_H

#include <stdbool.h>
#include <stddef.h>

/* Strings are never NULL. */
typedef struct {
    bool want_running;
    bool route_all; /* accept subnet routes other nodes advertise */
    bool corp_dns;  /* use the tailnet's DNS settings */
    bool exit_node_allow_lan_access;
    bool logged_out;
    char *exit_node_id; /* stable ID of the chosen exit node, or "" */
    char *exit_node_ip;
    /* The exit node tailscaled turns back on (InternalExitNodePrior), or "": it
     * remembers one turned off through ts_prefs_use_exit_node_path, and forgets
     * it when an edit clears the exit node. */
    char *exit_node_prior;
    /* How tailscaled chooses the exit node itself (AutoExitNode), from 1.86 on: "any", or "" while
     * it doesn't. It then sets the exit node ID to the node it recommends; while it recommends
     * none, it keeps the one it has, or "auto:any" before it has one. */
    char *auto_exit_node;
    char *operator_user;
    char *control_url; /* the control server, "" for tailscaled's default */
    char *node_id;     /* the stable ID of the node logged in as, kept with the login, or "" */
    char **advertise_routes;
    size_t n_advertise_routes;
} ts_prefs;

/* Parses a prefs response. On failure returns false and leaves *out empty. */
bool ts_prefs_parse(const char *json, size_t len, ts_prefs *out);
void ts_prefs_clear(ts_prefs *prefs);

/* Whether the node's control server is Tailscale's own: tailscaled's default, at either address
 * it has had. */
bool ts_prefs_tailscale_control(const ts_prefs *prefs);

/*
 * The web address of the admin console for the node's control server, when
 * that is Tailscale's own; NULL for other control servers, such as Headscale,
 * which have no such console.
 */
const char *ts_prefs_admin_console_url(const ts_prefs *prefs);

/* Whether a route is one of the two default routes that make a node an exit node. */
bool ts_route_is_exit(const char *route);

/* Whether this node offers to be an exit node: it advertises both default routes. */
bool ts_prefs_advertises_exit_node(const ts_prefs *prefs);

/* Whether this node uses an exit node. */
bool ts_prefs_uses_exit_node(const ts_prefs *prefs);

/* Whether ts_prefs_use_exit_node_path can change that: it turns off the exit
 * node in use, or turns on the one tailscaled remembers. */
bool ts_prefs_can_toggle_exit_node(const ts_prefs *prefs);

/*
 * Whether tailscaled chooses the exit node itself: with AutoExitNode, or with
 * an exit node ID of "auto:" and how, as before it has chosen one. Its system
 * policy's "auto:any" sets AutoExitNode from 1.86 on; from 1.70 to 1.85, it
 * makes the exit node ID the node tailscaled recommended last, which can't be
 * told from one chosen by hand, and "auto:any" only while it recommends none.
 */
bool ts_prefs_uses_auto_exit_node(const ts_prefs *prefs);

/* Whether the exit node tailscaled remembers to turn back on is its own choosing ("auto:" and
 * how), as it remembers when it was turned off while it chose the exit node itself. */
bool ts_prefs_remembers_auto_exit_node(const ts_prefs *prefs);

/* The request path that turns using an exit node on or off (POST): off, tailscaled
 * remembers it; on, it uses the one it remembers. */
const char *ts_prefs_use_exit_node_path(bool use);

typedef enum {
    TS_PREF_WANT_RUNNING,
    TS_PREF_ROUTE_ALL,
    TS_PREF_CORP_DNS,
    TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS,
} ts_pref_flag;

/*
 * JSON bodies for PATCH /localapi/v0/prefs, which takes an ipn.MaskedPrefs:
 * each field to change, plus "<field>Set": true. malloc'd; NULL on no memory.
 */
char *ts_prefs_edit_flag(ts_pref_flag flag, bool value);

/* Uses the node with this stable ID as exit node; NULL or "" stops using one. */
char *ts_prefs_edit_exit_node(const char *id);

/* Has tailscaled choose the exit node itself, the one it recommends, which it changes as
 * conditions change: tailscaled 1.86 and newer can (see ts_auto_exit_node_supported). Choosing a
 * node, or stopping, ends it. */
char *ts_prefs_edit_auto_exit_node(void);

/* Starts or stops offering this node as an exit node, keeping its other routes. */
char *ts_prefs_edit_advertise_exit_node(const ts_prefs *current, bool advertise);

#endif
