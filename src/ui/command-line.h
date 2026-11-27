/*
 * The actions on the command line, as --connect and the others: each goes to
 * the Tailspin running for the same tailscaled, over D-Bus, which runs it and
 * answers once it's done; with none running, it runs here, without a display.
 * GLib alone, so the tests can run it on a bus of their own.
 */
#ifndef TAILSPIN_COMMAND_LINE_H
#define TAILSPIN_COMMAND_LINE_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "ui/actions.h"

/* Adds each action's option to app's command line, under the action's name:
 * --connect, --exit-node=DEVICE and so on. */
void ts_command_line_add_options(GApplication *app);

/*
 * The action the parsed options ask for: *found says whether they ask for
 * one, then *action and *target (a copy, or NULL) say which, and *notify
 * whether a failure goes to a desktop notification too (--notify). FALSE,
 * with error set, if they ask for more than one action, give an empty target,
 * or --notify without an action.
 */
gboolean ts_command_line_get_action(GVariantDict *options, gboolean *found, ts_action *action,
                                    char **target, gboolean *notify, GError **error);

/*
 * Runs the action: hands it to the Tailspin that owns app_id on the session
 * bus, which answers once it's done, or, if none does, does it here through
 * tailscaled at addr. Prints why it couldn't be done, and with notify also
 * says it in a desktop notification, or, when the desktop shows none, leaves
 * it to the window of the Tailspin running. Returns the exit status.
 */
int ts_command_line_run(const char *app_id, const ts_localapi_addr *addr, ts_action action,
                        const char *target, gboolean notify);

/*
 * Says why the action failed, as error does, in a desktop notification, as
 * --notify does, through the desktop's notification server on bus, or in a
 * Flatpak its notification portal, waiting for its answer; best effort, and
 * nothing if the desktop shows none.
 */
void ts_command_line_notify_failure(GDBusConnection *bus, ts_action action, const GError *error);

typedef struct _TsCommandLineService TsCommandLineService;

/*
 * Answers the command line's requests on app's D-Bus connection, once app is
 * registered, at its object path: runs each with actions, holding app till
 * it's done. The command line finds it under app's ID, which a non-unique app
 * doesn't own. NULL without a session bus, or if it can't, which it says.
 */
TsCommandLineService *ts_command_line_service_new(GApplication *app, TsActions *actions);
void ts_command_line_service_free(TsCommandLineService *service);

#endif
