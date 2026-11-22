/* tailscaled's preferences (GET /localapi/v0/prefs) and edits to them (PATCH). */
#ifndef TAILSPIN_PREFS_H
#define TAILSPIN_PREFS_H

#include <stdbool.h>
#include <stddef.h>

#include "prefix.h"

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

/* Whether the prefs hold a login: its node's ID in "Config", which a logout clears, and which an
 * expired key, or a logout that failed partway, keeps. */
bool ts_prefs_hold_login(const ts_prefs *prefs);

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

/* Whether a subnet route this node could offer next can be offered, by ts_prefs_check_route. */
typedef enum {
    TS_ROUTE_OK,
    TS_ROUTE_NOT_PREFIX, /* not ADDRESS/BITS, as ts_prefix_parse reads them */
    TS_ROUTE_HOST_BITS,  /* bits set past its prefix's, as tailscale set refuses */
    TS_ROUTE_DEFAULT,    /* a default route, which with the other makes this node an exit node */
    /* in the 4via6 range, fd7a:115c:a1e0:b1a::/64, but shorter than a /96, or with a site ID, the
     * 32 bits after the range, over 0xffff, as tailscale set refuses */
    TS_ROUTE_BAD_VIA,
    TS_ROUTE_OFFERED, /* offered already */
    /* while offering this node as an exit node is locked: with the routes offered, it would cover
     * every IPv4 address, or every IPv6 one, which they don't yet, as a default route does */
    TS_ROUTE_EXIT_LOCKED,
} ts_route_check;

/*
 * Checks text, without the spaces around it, as a subnet route this node could offer next, as
 * tailscale set --advertise-routes checks one, but for a default route, which Run as Exit Node
 * offers with the other; and, while exit_node_locked, as the administrator's policy can lock Run
 * as Exit Node, for a route that would make this node an exit node all the same, as
 * TS_ROUTE_EXIT_LOCKED says. Writes to route the route as tailscaled writes it: for
 * TS_ROUTE_HOST_BITS, the network the address is in, and for TS_ROUTE_DEFAULT, that default
 * route; "" for TS_ROUTE_NOT_PREFIX.
 */
ts_route_check ts_prefs_check_route(const ts_prefs *prefs, const char *text, bool exit_node_locked,
                                    char route[TS_PREFIX_TEXT_SIZE]);

/* Starts offering route, as ts_prefs_check_route wrote it, keeping the routes offered. */
char *ts_prefs_edit_add_route(const ts_prefs *current, const char *route);

/* Stops offering route, as prefs list it, keeping the others. */
char *ts_prefs_edit_remove_route(const ts_prefs *current, const char *route);

/* Tailscale's control server, as tailscale login names it without --login-server. */
#define TS_TAILSCALE_CONTROL_URL "https://controlplane.tailscale.com"

/* Whether text names a control server Log In could use, by ts_prefs_check_control_url. */
typedef enum {
    TS_CONTROL_URL_OK,        /* another server's https address */
    TS_CONTROL_URL_TAILSCALE, /* one of Tailscale's own addresses */
    TS_CONTROL_URL_BLANK,     /* nothing, or spaces alone */
    TS_CONTROL_URL_NOT_HTTPS, /* not an https:// address */
    /* https://, but not a host, with a port, and a path, at most: as with credentials, a query,
     * a fragment, a space, or longer than TS_CONTROL_URL_MAX */
    TS_CONTROL_URL_BAD,
} ts_control_url_check;

/* The longest control server address ts_prefs_check_control_url takes. */
#define TS_CONTROL_URL_MAX 1024

/*
 * Checks text, without the ASCII whitespace around it, a line break pasted with it too, as a
 * control server's address: "https://", then a host name, an IPv4 address or an IPv6 one in
 * brackets, without a zone, then a port and a path, if any, each percent sign in it followed by
 * two hex digits.
 * For TS_CONTROL_URL_OK, *url is the address with the scheme and host in lowercase and no
 * trailing slash; for TS_CONTROL_URL_TAILSCALE, TS_TAILSCALE_CONTROL_URL; else NULL. malloc'd.
 */
ts_control_url_check ts_prefs_check_control_url(const char *text, char **url);

/* Has tailscaled log in to the control server at url, as ts_prefs_check_control_url wrote it. */
char *ts_prefs_edit_control_url(const char *url);

/* Whether the prefs' control server is url, as ts_prefs_check_control_url wrote it, however the
 * prefs have it: "" for tailscaled's default, Tailspin's, or as typed, which tailscale up keeps,
 * in another case, or with a trailing slash. */
bool ts_prefs_uses_control_url(const ts_prefs *prefs, const char *url);

#endif
