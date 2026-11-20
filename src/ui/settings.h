/* Tailspin's own settings, in a key file: $XDG_CONFIG_HOME/tailspin/settings.ini. GLib alone. */
#ifndef TAILSPIN_SETTINGS_H
#define TAILSPIN_SETTINGS_H

#include <glib.h>

typedef struct _TsSettings TsSettings;

/* Where the settings are kept: tailspin/settings.ini in the user's configuration folder. */
char *ts_settings_default_path(void);

/*
 * The settings in the file at path, or none if it's missing or unreadable.
 * With path NULL they're kept in memory alone, as --screenshot keeps them.
 */
TsSettings *ts_settings_new(const char *path);
void ts_settings_free(TsSettings *settings);

/* The folder received files are saved into as they come, or NULL when they wait to be saved. */
const char *ts_settings_get_receive_folder(TsSettings *settings);

/* Sets that folder, an absolute path, or NULL for none, and writes the settings: FALSE, with
 * error set, if it couldn't, the setting then as it was. Writing reads the file again, so that
 * what another Tailspin, or the user, changed in it stays, and changes just this setting. A
 * folder whose name isn't UTF-8 is kept as a file: URI, as a key file holds UTF-8 alone. A file
 * there that couldn't be read, or isn't a key file, is never written over: setting the folder
 * fails, saying so. */
gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error);

/*
 * The settings below are TRUE, or TS_SETTINGS_REFRESH_DEFAULT, unless the file
 * holds another value of their kind, which a number of seconds outside the
 * range is brought into. Each setter writes the settings as setting the
 * folder does: on failure, FALSE, with error set, and the setting as it was.
 */

/* Whether Tailspin's icon goes in the desktop's tray. */
gboolean ts_settings_get_tray_icon(TsSettings *settings);
gboolean ts_settings_set_tray_icon(TsSettings *settings, gboolean shown, GError **error);

/* How many seconds apart the window reads tailscaled's state. */
#define TS_SETTINGS_REFRESH_MIN 1
#define TS_SETTINGS_REFRESH_MAX 60
#define TS_SETTINGS_REFRESH_DEFAULT 5
guint ts_settings_get_refresh_seconds(TsSettings *settings);
gboolean ts_settings_set_refresh_seconds(TsSettings *settings, guint seconds, GError **error);

/* Whether the sidebar shows its Offline Devices section. */
gboolean ts_settings_get_show_offline(TsSettings *settings);
gboolean ts_settings_set_show_offline(TsSettings *settings, gboolean shown, GError **error);

#endif
