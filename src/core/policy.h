/*
 * What an administrator's policy can lock or hide in Tailspin, and what of the
 * same tailscaled's own system policy sets (GET /localapi/v0/policy/), which
 * tailscaled enforces itself: Tailspin shows that, and leaves refusing it to
 * tailscaled.
 */
#ifndef TAILSPIN_POLICY_H
#define TAILSPIN_POLICY_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"

/* What a policy can lock or hide; the policy file names each by its key (ts_policy_key). */
typedef enum {
    TS_POLICY_EXIT_NODES,    /* choosing the exit node, and turning it on or off */
    TS_POLICY_ACCOUNTS,      /* switching accounts, and adding one */
    TS_POLICY_LOG_OUT,       /* logging out */
    TS_POLICY_ADMIN_CONSOLE, /* opening the admin console */
    TS_POLICY_TAILDROP,      /* sending files, and saving or deleting those received */
    TS_POLICY_RUN_EXIT_NODE, /* this device's page: offering it as an exit node */
    TS_POLICY_OFFER_ROUTES,  /* this device's page: offering subnet routes, and stopping */
    TS_POLICY_LAN_ACCESS,    /* this device's page: reaching the local network through an exit node */
    TS_POLICY_SUBNET_ROUTES, /* this device's page: using the subnet routes other devices offer */
    TS_POLICY_TAILSCALE_DNS, /* this device's page: using the tailnet's DNS settings */
    TS_POLICY_CONTROL_SERVER, /* the login page: changing the control server Log In uses */
    /* Preferences: marking networks trusted or untrusted, and the exit node for untrusted ones */
    TS_POLICY_TRUSTED_NETWORKS,
    TS_POLICY_SERVE,          /* the Web Sharing page: sharing a port, and stopping a share */
    TS_POLICY_FUNNEL,         /* the Web Sharing page: sharing with the internet, and stopping it */
    TS_POLICY_SSH,            /* another device's page: opening a terminal with ssh to it */
    TS_POLICY_TAILDRIVE,      /* the File Sharing page: sharing folders, renaming and removing them */
    TS_POLICY_N_ITEMS,
} ts_policy_item;

/* What the policy file says of an item. */
typedef enum {
    TS_POLICY_SHOW, /* "show": as without a policy */
    TS_POLICY_LOCK, /* "lock": shown, but it can't be changed */
    TS_POLICY_HIDE, /* "hide": not shown, and it can't be changed */
} ts_policy_value;

typedef enum {
    TS_POLICY_NONE,   /* there's no policy file */
    TS_POLICY_READ,   /* the file was read */
    TS_POLICY_FAILED, /* the file is there, but couldn't be read, or is malformed */
} ts_policy_state;

typedef struct {
    ts_policy_state state;
    /* The file's values, when read: TS_POLICY_SHOW for the items it leaves out. */
    ts_policy_value values[TS_POLICY_N_ITEMS];
} ts_policy;

/* The key an item goes by in the policy file, such as "ExitNodesPicker"; NULL for no item. */
const char *ts_policy_key(ts_policy_item item);

/* The item a key names, exactly, case and all; false if it names none. */
bool ts_policy_item_from_key(const char *key, ts_policy_item *item);

/* A value as the file writes it: "show", "lock" or "hide", exactly; false for anything else. */
bool ts_policy_value_parse(const char *text, ts_policy_value *value);

/*
 * What the policy makes of an item: TS_POLICY_SHOW without a policy file, the
 * file's value once it's read, and TS_POLICY_LOCK for every item when it
 * couldn't be read or is malformed, so that a mistake in it never lifts a lock.
 * Anything else, such as an item or a state out of range, is locked too.
 */
ts_policy_value ts_policy_get(const ts_policy *policy, ts_policy_item item);

/* Whether the policy lets the user change the item: only while it's shown as without one. */
bool ts_policy_allows(const ts_policy *policy, ts_policy_item item);

/* What tailscaled's system policy says of a preference: "always" or "never", else the user decides. */
typedef enum {
    TS_DAEMON_USER_DECIDES,
    TS_DAEMON_ALWAYS,
    TS_DAEMON_NEVER,
} ts_daemon_choice;

/*
 * The settings of tailscaled's effective system policy that set what Tailspin's
 * policy can lock, each as tailscaled reads it: a setting with an error, or a
 * value of another kind, counts as unset, but for the exit node's, which
 * tailscaled counts as set however they read.
 */
typedef struct {
    bool exit_node_id;              /* ExitNodeID: tailscaled picks the exit node */
    bool exit_node_ip;              /* ExitNodeIP: so does it, when ExitNodeID is unset */
    bool exit_node_override;        /* ExitNode.AllowOverride: the user may pick another, though */
    bool always_on;                 /* AlwaysOn.Enabled: it refuses to disconnect, or log out */
    ts_daemon_choice run_exit_node; /* AdvertiseExitNode */
    ts_daemon_choice lan_access;    /* ExitNodeAllowLANAccess */
    ts_daemon_choice subnet_routes; /* UseTailscaleSubnets */
    ts_daemon_choice tailscale_dns; /* UseTailscaleDNSSettings */
    bool login_url;                 /* LoginURL: tailscaled logs in to the control server it names */
} ts_daemon_policy;

/* tailscaled's effective system policy, as it applies to the user asking; on Linux, the
 * device's. A tailscaled without it answers 404. */
#define TS_DAEMON_POLICY_PATH "/localapi/v0/policy/"

/*
 * Parses that answer, {"Settings": {KEY: {"Value": VALUE, "Error": TEXT}, ...}},
 * or null, which sets nothing. False, with *out setting nothing, if it's
 * neither.
 */
bool ts_daemon_policy_parse(const char *json, size_t len, ts_daemon_policy *out);

/*
 * The key of tailscaled's policy that sets the item, as tailscaled enforces
 * it while its prefs are prefs: the exit node, unless the user may override
 * it; logging out while connected; the four switches of this device's page,
 * "always" or "never"; the control server. NULL if it sets none, as it never
 * sets the others.
 */
const char *ts_daemon_policy_sets(const ts_daemon_policy *daemon, ts_policy_item item,
                                  const ts_prefs *prefs);

/* How an item shows, given both policies. */
typedef enum {
    TS_ITEM_SHOWN,    /* shown, and the user may change it */
    TS_ITEM_LOCKED,   /* shown, but Tailspin's policy locks it, or couldn't be read */
    TS_ITEM_ENFORCED, /* shown, but tailscaled's policy sets it: see ts_daemon_policy_sets */
    TS_ITEM_HIDDEN,   /* not shown, as Tailspin's policy hides it */
} ts_item_state;

/*
 * How an item shows: hidden as Tailspin's policy hides it; else as
 * tailscaled's policy sets it, which tailscaled enforces; else locked as
 * Tailspin's policy, read or not, locks it; else shown. daemon NULL sets
 * nothing.
 */
ts_item_state ts_policy_item_state(const ts_policy *policy, const ts_daemon_policy *daemon,
                                   ts_policy_item item, const ts_prefs *prefs);

#endif
