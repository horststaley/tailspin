/*
 * What this device shares through Tailscale Serve, with the tailnet, and Funnel, with the internet:
 * tailscaled's serve configuration (ipn.ServeConfig), as GET /localapi/v0/serve-config gives it,
 * read into shares; and the edits that share a local port, or stop a share, which keep the rest of
 * it as it is, what other clients shared, such as the tailscale command, among it. tailscaled has
 * it from 1.34 on: it shows it to any user from 1.36 on, to root and its operator alone before,
 * and takes it back, with POST, from root and its operator alone.
 */
#ifndef TAILSPIN_SERVE_H
#define TAILSPIN_SERVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "status.h"

#define TS_SERVE_CONFIG_PATH "/localapi/v0/serve-config"

/* The HTTPS ports a share Tailspin makes takes one of, with the tailnet or the internet: the
 * three Funnel can take. */
#define TS_SERVE_N_PORTS 3
extern const uint16_t ts_serve_ports[TS_SERVE_N_PORTS];

/* What a share serves. A web share's handler serves the first of its text, redirect, file or
 * folder, and proxy that's set, as tailscaled does; one with none of them serves only errors, and
 * isn't listed. */
typedef enum {
    TS_SHARE_PROXY,    /* proxies to target, a local address: "http://127.0.0.1:3000" */
    TS_SHARE_FILES,    /* serves the file or folder target */
    TS_SHARE_TEXT,     /* answers with the text target */
    TS_SHARE_REDIRECT, /* redirects to target, which may start with a status: "301:https://..." */
    TS_SHARE_TCP,      /* forwards TCP connections to target: "127.0.0.1:22" */
} ts_share_kind;

/* A share. Strings are never NULL. */
typedef struct {
    ts_share_kind kind;
    uint16_t port; /* the port it takes at this device's Tailscale addresses */
    char *host;    /* the name a web share answers to, or a TCP share's TLS, which it decrypts
                    * first; else "" */
    char *mount;   /* a web share's path: "/", "/docs"; else "" */
    char *target;
    bool https;    /* a web share over HTTPS, not plain HTTP */
    bool funnel;   /* the internet reaches it too, through Funnel */
    /* Made by a `tailscale serve` or `tailscale funnel` that runs in a terminal without --bg: it
     * lasts as long as that command, which holds it. */
    bool foreground;
} ts_share;

typedef struct {
    ts_share *shares; /* by port, the background ones first, then by name and path */
    size_t n_shares;
    uint16_t *taken; /* the ports anything takes, in order: see ts_shares_port_taken */
    size_t n_taken;
} ts_shares;

/*
 * Parses tailscaled's serve configuration: null, as without one, shares nothing. Its Tailscale
 * Services, which this device hosts for others, aren't its own shares, and aren't read. False,
 * leaving *out empty, when it's malformed: not an object, a map that isn't an object or null, a
 * port that isn't a number from 1 to 65535 as Go writes it, a name and port that isn't one, a
 * field of the wrong type, a member named twice, or a string holding U+0000; or when memory runs
 * out.
 */
bool ts_shares_parse(const char *json, size_t len, ts_shares *out);
void ts_shares_clear(ts_shares *shares);

/*
 * Whether something takes the port, so that a share Tailspin made there would meet it: a share,
 * in the background or a terminal's, listed or not; a web server's configuration, though no share
 * serves it; or a terminal's Funnel for it, which would reach a share made there from the internet.
 */
bool ts_shares_port_taken(const ts_shares *shares, uint16_t port);

/*
 * The address people reach a share at: "https://HOST", "https://HOST:8443/docs" or
 * "http://HOST:8080" for a web share, its port left out when it's the scheme's own; "HOST:PORT" for
 * a TCP share, HOST being its TLS's name, else fallback_host, "" if NULL. malloc'd; NULL if memory
 * runs out.
 */
char *ts_share_link(const ts_share *share, const char *fallback_host);

/* What an edit of the serve configuration came to. */
typedef enum {
    TS_SERVE_EDITED,    /* the edited configuration is in *out */
    TS_SERVE_MALFORMED, /* the configuration couldn't be read: see ts_shares_parse */
    TS_SERVE_TAKEN,     /* sharing: something takes the port (ts_shares_port_taken) */
    TS_SERVE_GONE,      /* stopping: the share isn't there, as when something else stopped it */
    TS_SERVE_CHANGED,   /* stopping: another share is in its place, as when something else changed
                         * what it serves, or whether the internet reaches it */
    TS_SERVE_HELD,      /* stopping: a terminal's command holds the share (ts_share.foreground) */
    TS_SERVE_INVALID,   /* sharing: no name, or a port that's 0 */
    TS_SERVE_NOMEM,
} ts_serve_edit;

/* The local address a share Tailspin makes proxies to: "http://127.0.0.1:" and the port, as
 * `tailscale serve PORT` proxies; malloc'd, NULL if memory runs out. */
char *ts_serve_local_target(uint16_t local_port);

/* Reads a port people give: decimal digits from 1 to 65535, with spaces around them or not. */
bool ts_serve_parse_port(const char *text, uint16_t *port);

/*
 * The serve configuration json, len bytes, with host, this device's MagicDNS name, sharing
 * ts_serve_local_target(local_port) over HTTPS at port, at its root, with the tailnet, and the
 * internet too if funnel, as `tailscale serve --bg --https=PORT LOCAL_PORT` and `tailscale funnel`
 * do, unless something takes the port. Sharing with the tailnet alone, it drops a Funnel left for
 * the port, so that the internet doesn't reach it. *out, malloc'd, is the configuration to send
 * back, every other part of it as it was, when the result is TS_SERVE_EDITED; else NULL.
 */
ts_serve_edit ts_serve_share_port(const char *json, size_t len, const char *host, uint16_t port,
                                  uint16_t local_port, bool funnel, char **out);

/*
 * The serve configuration json, len bytes, without share, as ts_shares_parse read it from that
 * configuration or one before it: a web share's path at its name and port, and that name and
 * port's Funnel with its last path, and the port with the last name's; a TCP share's port, and
 * Funnel for it. A share in its place that serves otherwise, another target, another way or with
 * another TLS, or that the internet reaches or no longer does, as when another app changed it
 * since, isn't share, and stays: TS_SERVE_CHANGED. *out as ts_serve_share_port.
 */
ts_serve_edit ts_serve_stop_share(const char *json, size_t len, const ts_share *share, char **out);

/* Why this device can't share. */
typedef enum {
    TS_SHARE_ALLOWED,
    TS_SHARE_NO_NAME,     /* it has no MagicDNS name to share at */
    TS_SHARE_NO_HTTPS,    /* the tailnet hasn't HTTPS certificates on */
    TS_SHARE_NO_FUNNEL,   /* with the internet: the tailnet's policy doesn't let it use Funnel */
    TS_SHARE_FUNNEL_PORT, /* with the internet: the tailnet lets Funnel take other ports alone */
} ts_share_check;

/*
 * Whether this device can share over HTTPS at port, with the tailnet, or the internet too if
 * funnel, as status has its MagicDNS name and capabilities, and tailscaled's version, and as
 * `tailscale serve` and `tailscale funnel` of that version check before they share, since
 * tailscaled doesn't. From 1.48 on, HTTPS certificates are on with the "https" capability, and
 * the tailnet lets the device use Funnel with the "funnel" attribute. Before, tailscaled had no
 * name for the "https" capability, and its command went by the tailnet's warnings: HTTPS
 * certificates are on unless it warns they're off
 * ("https://tailscale.com/cap/warn-funnel-no-https"), and Funnel needs the "funnel" attribute
 * without the warning that the tailnet hasn't turned it on
 * ("https://tailscale.com/cap/warn-funnel-no-invite"). A version that can't be read is taken for a
 * new one.
 */
ts_share_check ts_share_allowed(const ts_status *status, bool funnel, uint16_t port);

/* The ports the tailnet lets Funnel take, as the capability that lists them writes them:
 * "443,8443,10000"; malloc'd, NULL without one, or if memory runs out. */
char *ts_funnel_ports(char *const *caps, size_t n_caps);

#endif
