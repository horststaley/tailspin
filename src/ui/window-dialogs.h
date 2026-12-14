/*
 * The window's dialogs, each one at a time, and the handlers of their "closed" and "response"
 * signals, which only these functions connect.
 */
#ifndef TAILSPIN_WINDOW_DIALOGS_H
#define TAILSPIN_WINDOW_DIALOGS_H

#include <adwaita.h>

#include "ui/client.h"
#include "ui/window.h"

typedef struct _TsWindowDialogs TsWindowDialogs;

TsWindowDialogs *ts_window_dialogs_new(void);
void ts_window_dialogs_free(TsWindowDialogs *dialogs);

/* A command for the user to run, which they can select and copy. */
GtkWidget *ts_window_command_label(const char *text);

/* Says that tailscaled lets only root and the operator the current account's settings name change
 * them, in a dialog presented on parent, with the command that makes the user it; nothing while
 * one is open. */
void ts_window_dialogs_show_operator(TsWindowDialogs *dialogs, GtkWidget *parent,
                                     const char *heading, const char *body);

/*
 * Asks whether to log out, saying body, in the full window: Log Out, as the response, then calls
 * ts_window_logout_confirmed with account, the ID of the account current as it asked, or NULL
 * when the read didn't show the accounts; Cancel, or closing it, does nothing.
 */
void ts_window_dialogs_ask_logout(TsWindow *window, const char *body, const char *account);

/* window.c's: the user confirmed a logout ts_window_dialogs_ask_logout asked of. */
void ts_window_logout_confirmed(TsWindow *window, const char *account);

/* The window's About window, made with snapshot and error, as ts_about_dialog_new, unless one is
 * open, and kept as long as the application runs, as its Save As… needs. */
AdwDialog *ts_window_dialogs_about(TsWindowDialogs *dialogs, TsWindow *window,
                                   const TsSnapshot *snapshot, const char *error);

/* The window's preferences, offer of a route, sharing of a port and change of the control
 * server, made unless one is open. */
AdwDialog *ts_window_dialogs_preferences(TsWindowDialogs *dialogs, TsWindow *window,
                                         TsSettings *settings);
AdwDialog *ts_window_dialogs_offer_route(TsWindowDialogs *dialogs, TsWindow *window);
AdwDialog *ts_window_dialogs_share_port(TsWindowDialogs *dialogs, TsWindow *window);
AdwDialog *ts_window_dialogs_control_server(TsWindowDialogs *dialogs, TsWindow *window);

/* Shows the preferences again, if they're open, as what they show changed. */
void ts_window_dialogs_update_preferences(TsWindowDialogs *dialogs);

#endif
