/* The preferences window: the tray icon, how often the window reads tailscaled's state, saving
 * received files as they come, and, on a page of their own, the networks marked trusted or
 * untrusted, and the exit node for untrusted ones. */
#ifndef TAILSPIN_PREFERENCES_H
#define TAILSPIN_PREFERENCES_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/settings.h"
#include "ui/window.h"

/* Each translated from its variable's English. */
#define TS_PREFERENCES_TITLE _(ts_preferences_title)
/* Its page of networks, and the row there that chooses the exit node for untrusted ones. */
#define TS_PREFERENCES_NETWORKS _(ts_preferences_networks)
#define TS_PREFERENCES_EXIT_NODE _(ts_preferences_exit_node)
/* What a network's row offers, by ts_trust. */
#define TS_PREFERENCES_NO_RULE _(ts_preferences_no_rule)
#define TS_PREFERENCES_TRUSTED _(ts_preferences_trusted)
#define TS_PREFERENCES_UNTRUSTED _(ts_preferences_untrusted)
extern const char *const ts_preferences_title, *const ts_preferences_networks,
    *const ts_preferences_exit_node, *const ts_preferences_no_rule, *const ts_preferences_trusted,
    *const ts_preferences_untrusted;

/* A dialog showing settings as they are, for window to present; its changes go through the
 * window, which keeps them in settings. */
AdwDialog *ts_preferences_new(TsWindow *window, TsSettings *settings);

/* Shows the settings again, as a change made elsewhere, or one that couldn't be kept, left
 * them. */
void ts_preferences_update(AdwDialog *dialog);

#endif
