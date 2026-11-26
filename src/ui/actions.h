/*
 * Tailspin's actions, the one set its window, menus and tray icon, D-Bus and
 * the command line all run: connecting, disconnecting, using an exit node or
 * stopping, and switching accounts. One runs at a time, in the order asked,
 * holding the default GApplication, as a window does, from its start to its
 * end: Tailspin runs on till tailscaled has answered, though its last window
 * closes meanwhile. GLib alone, so the tests can drive them against the fake
 * tailscaled.
 */
#ifndef TAILSPIN_ACTIONS_H
#define TAILSPIN_ACTIONS_H

#include <gio/gio.h>

#include "core/localapi.h"

typedef enum {
    TS_ACTION_CONNECT,
    TS_ACTION_DISCONNECT,
    /* Turns back on the exit node tailscaled remembers, or else uses the one it
     * recommends, as Use Exit Node does; remembering it chose the exit node
     * itself, only while it recommends one. */
    TS_ACTION_USE_EXIT_NODE,
    /* Uses the device the target names: its name, MagicDNS name, host name,
     * Tailscale address or stable ID; or, for auto:any, has tailscaled choose
     * the exit node itself, as it can from 1.86 on, while it recommends one. */
    TS_ACTION_EXIT_NODE,
    /* Stops using the exit node, which tailscaled then remembers. */
    TS_ACTION_STOP_USING_EXIT_NODE,
    /* Switches to the account the target names: its name, its name and
     * tailnet as the menu lists it, or its ID. */
    TS_ACTION_SWITCH_ACCOUNT,
    TS_N_ACTIONS,
} ts_action;

/* Why an action couldn't be done; each error's message says so for people. */
#define TS_ACTIONS_ERROR (ts_actions_error_quark())
typedef enum {
    TS_ACTIONS_ERROR_FAILED,       /* tailscaled couldn't be reached or read, or memory ran out */
    TS_ACTIONS_ERROR_REFUSED,      /* tailscaled refused it, or can't take it as things are */
    TS_ACTIONS_ERROR_NOT_OPERATOR, /* tailscaled lets only root and its operator do it */
    /* No exit node goes by that, or more than one does, or none is remembered to turn back on
     * nor recommended online, or tailscaled can't choose one itself, now or ever. */
    TS_ACTIONS_ERROR_NO_EXIT_NODE,
    TS_ACTIONS_ERROR_NO_ACCOUNT, /* no account goes by that, or more than one does */
    TS_ACTIONS_ERROR_NOT_LOGGED_IN, /* this device isn't logged in to a tailnet */
    TS_ACTIONS_ERROR_NOT_APPROVED,  /* it waits for an admin of its tailnet to approve it */
    /* The administrator's policy locks or hides it, or couldn't be read (see ui/policy-file.h). */
    TS_ACTIONS_ERROR_LOCKED,
} TsActionsError;

/* Also names the errors on D-Bus, as io.github.horststaley.Tailspin.Error.*. */
GQuark ts_actions_error_quark(void);

/* The action's name, as D-Bus and the command line's options give it: "connect", "exit-node"... */
const char *ts_action_get_name(ts_action action);

/* The action with that name; FALSE if there's none. */
gboolean ts_action_from_name(const char *name, ts_action *action);

/* Whether the action takes a target: a device or an account, as a string. */
gboolean ts_action_takes_target(ts_action action);

/* What failed, as the action's errors begin, before ": " and why: "Couldn't connect". */
const char *ts_action_get_failure(ts_action action);

/* Why the action failed, as message, one of its errors' messages, says it after what failed:
 * past "Couldn't connect: ", as translated, else all of message. */
const char *ts_action_failure_reason(ts_action action, const char *message);

#define TS_TYPE_ACTIONS (ts_actions_get_type())
G_DECLARE_FINAL_TYPE(TsActions, ts_actions, TS, ACTIONS, GObject)

/*
 * The actions, talking to tailscaled at addr. Signals:
 *   "started" (ts_action action, GVariant *platform_data): the action starts,
 *     as soon as it's asked for unless another runs; "done" follows;
 *     platform_data is as for "done".
 *   "sent" (ts_action action): a change goes to tailscaled now for the action
 *     started, after it looked up its target or whether there's anything to do.
 *   "done" (ts_action action, gboolean sent, GError *error, GVariant
 *     *platform_data): the action ended, "sent" emitted for it or not; error
 *     says why it couldn't be done, else it's NULL; platform_data is what the
 *     one who asked for it said of itself, as for ts_actions_run_for.
 */
TsActions *ts_actions_new(const ts_localapi_addr *addr);

/* Runs the action once those asked before have ended; target as the action
 * says, else NULL. callback, which may be NULL, gets how it went. An action
 * the administrator's policy locks or hides, read as the action starts, is
 * refused then, asking nothing of tailscaled. */
void ts_actions_run(TsActions *self, ts_action action, const char *target,
                    GAsyncReadyCallback callback, gpointer user_data);

/*
 * The same, for one who said something of itself, in platform_data (a{sv},
 * its floating reference taken), which "done" passes on, for showing how the
 * action went: "reports-failures" (b), TRUE if it says why the action failed
 * itself; "network-rule" (b), TRUE for a network's rule (ui/networks.h), which
 * the window tells of itself while it lives, and which the notification of a
 * failure stands in for once no window is left, as for others. NULL says
 * nothing.
 */
void ts_actions_run_for(TsActions *self, ts_action action, const char *target,
                        GVariant *platform_data, GAsyncReadyCallback callback,
                        gpointer user_data);

/* FALSE, with error set from TS_ACTIONS_ERROR, if the action couldn't be done. */
gboolean ts_actions_run_finish(TsActions *self, GAsyncResult *result, GError **error);

/* Adds the actions to map as GActions under their names, those with a target
 * taking it as a string: as the application's, GApplication offers them on
 * D-Bus. How each goes comes through the signals. */
void ts_actions_add_to(TsActions *self, GActionMap *map);

#endif
