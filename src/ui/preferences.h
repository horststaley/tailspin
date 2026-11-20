/* The preferences window: the tray icon, how often the window reads tailscaled's state, and
 * saving received files as they come. */
#ifndef TAILSPIN_PREFERENCES_H
#define TAILSPIN_PREFERENCES_H

#include <adwaita.h>

#include "ui/settings.h"
#include "ui/window.h"

#define TS_PREFERENCES_TITLE "Preferences"

/* A dialog showing settings as they are, for window to present; its changes go through the
 * window, which keeps them in settings. */
AdwDialog *ts_preferences_new(TsWindow *window, TsSettings *settings);

/* Shows the settings again, as a change made elsewhere, or one that couldn't be kept, left
 * them. */
void ts_preferences_update(AdwDialog *dialog);

#endif
