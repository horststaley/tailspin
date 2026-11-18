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
 * error set, if it couldn't, the setting then as it was. A folder whose name isn't UTF-8 is
 * kept as a file: URI, as a key file holds UTF-8 alone. A file there that couldn't be read,
 * or isn't a key file, is never written over: setting the folder fails, saying so. */
gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error);

#endif
