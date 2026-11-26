/* The preferences window: the tray icon, how often the window reads tailscaled's state, saving
 * received files as they come, and, on a page of their own, the networks marked trusted or
 * untrusted, and the exit node for untrusted ones. */
#ifndef TAILSPIN_PREFERENCES_H
#define TAILSPIN_PREFERENCES_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/settings.h"
#include "ui/window.h"

#define TS_PREFERENCES_TITLE _("Preferences")
/* Its page of networks, and the row there that chooses the exit node for untrusted ones. */
#define TS_PREFERENCES_NETWORKS _("Networks")
#define TS_PREFERENCES_EXIT_NODE _("Exit Node on Untrusted Networks")
/* What a network's row offers, by ts_trust. */
#define TS_PREFERENCES_NO_RULE _("No Rule")
#define TS_PREFERENCES_TRUSTED _("Trusted")
#define TS_PREFERENCES_UNTRUSTED _("Untrusted")

/* A dialog showing settings as they are, for window to present; its changes go through the
 * window, which keeps them in settings. */
AdwDialog *ts_preferences_new(TsWindow *window, TsSettings *settings);

/* Shows the settings again, as a change made elsewhere, or one that couldn't be kept, left
 * them. */
void ts_preferences_update(AdwDialog *dialog);

#endif
