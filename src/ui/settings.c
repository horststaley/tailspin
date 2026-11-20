#include "ui/settings.h"

#include <errno.h>
#include <glib/gstdio.h>

#define TAILDROP "Taildrop"
#define RECEIVE_FOLDER "ReceiveFolder"
#define GENERAL "General"
#define TRAY_ICON "TrayIcon"
#define REFRESH_SECONDS "RefreshSeconds"
#define SHOW_OFFLINE "ShowOfflineDevices"

struct _TsSettings {
    char *path; /* NULL: in memory alone */
    GKeyFile *keys;
    char *receive_folder;
    gboolean tray_icon;
    guint refresh_seconds;
    gboolean show_offline;
    GError *unreadable; /* why the file, there, couldn't be read: it's left as it is */
};

char *ts_settings_default_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "tailspin", "settings.ini", NULL);
}

/* A boolean key's value, or fallback when it's missing or of another kind. */
static gboolean read_boolean(GKeyFile *keys, const char *group, const char *key, gboolean fallback)
{
    GError *error = NULL;
    gboolean value = g_key_file_get_boolean(keys, group, key, &error);

    if (error == NULL)
        return value;
    g_error_free(error);
    return fallback;
}

static guint clamp_refresh(gint64 seconds)
{
    return (guint)CLAMP(seconds, TS_SETTINGS_REFRESH_MIN, TS_SETTINGS_REFRESH_MAX);
}

/* The General group's settings, as the file holds them, else their defaults. */
static void read_general(TsSettings *settings)
{
    char *value = g_key_file_get_value(settings->keys, GENERAL, REFRESH_SECONDS, NULL);
    gint64 seconds;

    /* Spaces around the number, as around a boolean, are let be. */
    if (value != NULL &&
        g_ascii_string_to_signed(g_strstrip(value), 10, G_MININT64, G_MAXINT64, &seconds, NULL))
        settings->refresh_seconds = clamp_refresh(seconds);
    g_free(value);
    settings->tray_icon = read_boolean(settings->keys, GENERAL, TRAY_ICON, TRUE);
    settings->show_offline = read_boolean(settings->keys, GENERAL, SHOW_OFFLINE, TRUE);
}

TsSettings *ts_settings_new(const char *path)
{
    TsSettings *settings = g_new0(TsSettings, 1);

    settings->path = g_strdup(path);
    settings->keys = g_key_file_new();
    settings->tray_icon = TRUE;
    settings->refresh_seconds = TS_SETTINGS_REFRESH_DEFAULT;
    settings->show_offline = TRUE;
    /* Missing: the defaults. There but unreadable, as with a line that isn't a
     * key's: the defaults too, and the file isn't written over, so what it
     * holds isn't lost. Comments the user wrote stay. */
    if (path != NULL) {
        GError *error = NULL;

        if (g_key_file_load_from_file(settings->keys, path, G_KEY_FILE_KEEP_COMMENTS, &error)) {
            char *value = g_key_file_get_string(settings->keys, TAILDROP, RECEIVE_FOLDER, NULL);
            char *folder = NULL, *host = NULL;

            /* A path, or a file: URI for one whose name isn't UTF-8. */
            if (value != NULL && g_str_has_prefix(value, "file:"))
                folder = g_filename_from_uri(value, &host, NULL);
            else
                folder = g_strdup(value);
            if (folder != NULL && host == NULL && g_path_is_absolute(folder))
                settings->receive_folder = g_steal_pointer(&folder);
            g_free(folder);
            g_free(host);
            g_free(value);
            read_general(settings);
        } else if (g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
            g_clear_error(&error);
        } else {
            settings->unreadable = error;
        }
    }
    return settings;
}

void ts_settings_free(TsSettings *settings)
{
    if (settings == NULL)
        return;
    g_free(settings->path);
    g_key_file_unref(settings->keys);
    g_free(settings->receive_folder);
    g_clear_error(&settings->unreadable);
    g_free(settings);
}

const char *ts_settings_get_receive_folder(TsSettings *settings)
{
    return settings->receive_folder;
}

/* "PATH couldn't be read, so it's left as it is: WHY", in error. */
static void left_as_it_is(GError **error, const char *path, const GError *why)
{
    char *shown = g_filename_display_name(path);

    g_set_error(error, why->domain, why->code, "%s couldn't be read, so it's left as it is: %s", shown,
                why->message);
    g_free(shown);
}

/* Sets a key's value, or takes the key out, its group too once empty. */
static void set_or_remove(GKeyFile *keys, const char *group, const char *key, const char *value)
{
    gsize left = 0;
    char **names;

    if (value != NULL) {
        g_key_file_set_string(keys, group, key, value);
        return;
    }
    g_key_file_remove_key(keys, group, key, NULL);
    names = g_key_file_get_keys(keys, group, &left, NULL);
    g_strfreev(names);
    if (left == 0)
        g_key_file_remove_group(keys, group, NULL);
}

/*
 * Sets a key's value, or takes the key out when value is NULL, and writes the
 * settings: the file as it is now, read again, so that what another Tailspin,
 * or the user, changed in it since stays, with this one key changed. That's
 * the settings' own once it's written; if it isn't, nothing changes. A file
 * there that can't be read is never written over.
 */
static gboolean write_key(TsSettings *settings, const char *group, const char *key, const char *value,
                          GError **error)
{
    GKeyFile *keys;
    GError *unreadable = NULL;
    char *dir;

    if (settings->path == NULL) { /* in memory alone */
        set_or_remove(settings->keys, group, key, value);
        return TRUE;
    }
    if (settings->unreadable != NULL) {
        left_as_it_is(error, settings->path, settings->unreadable);
        return FALSE;
    }
    keys = g_key_file_new();
    if (!g_key_file_load_from_file(keys, settings->path, G_KEY_FILE_KEEP_COMMENTS, &unreadable) &&
        !g_error_matches(unreadable, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        left_as_it_is(error, settings->path, unreadable);
        g_error_free(unreadable);
        g_key_file_unref(keys);
        return FALSE;
    }
    g_clear_error(&unreadable);
    set_or_remove(keys, group, key, value);
    dir = g_path_get_dirname(settings->path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int err = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(err), "%s: %s", dir, g_strerror(err));
        g_free(dir);
        g_key_file_unref(keys);
        return FALSE;
    }
    g_free(dir);
    if (!g_key_file_save_to_file(keys, settings->path, error)) {
        g_key_file_unref(keys);
        return FALSE;
    }
    g_key_file_unref(settings->keys);
    settings->keys = keys;
    return TRUE;
}

gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error)
{
    char *value = NULL;
    gboolean ok;

    if (folder != NULL && !g_path_is_absolute(folder)) {
        char *shown = g_filename_display_name(folder);
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "%s isn't an absolute path", shown);
        g_free(shown);
        return FALSE;
    }
    /* A key file holds UTF-8 alone: another name goes as a file: URI. */
    if (folder != NULL)
        value = g_utf8_validate(folder, -1, NULL) ? g_strdup(folder) : g_filename_to_uri(folder, NULL, NULL);
    ok = write_key(settings, TAILDROP, RECEIVE_FOLDER, value, error);
    g_free(value);
    if (ok) {
        g_free(settings->receive_folder);
        settings->receive_folder = g_strdup(folder);
    }
    return ok;
}

gboolean ts_settings_get_tray_icon(TsSettings *settings)
{
    return settings->tray_icon;
}

gboolean ts_settings_set_tray_icon(TsSettings *settings, gboolean shown, GError **error)
{
    if (!write_key(settings, GENERAL, TRAY_ICON, shown ? "true" : "false", error))
        return FALSE;
    settings->tray_icon = shown;
    return TRUE;
}

guint ts_settings_get_refresh_seconds(TsSettings *settings)
{
    return settings->refresh_seconds;
}

gboolean ts_settings_set_refresh_seconds(TsSettings *settings, guint seconds, GError **error)
{
    char value[16];

    seconds = clamp_refresh(seconds);
    g_snprintf(value, sizeof value, "%u", seconds);
    if (!write_key(settings, GENERAL, REFRESH_SECONDS, value, error))
        return FALSE;
    settings->refresh_seconds = seconds;
    return TRUE;
}

gboolean ts_settings_get_show_offline(TsSettings *settings)
{
    return settings->show_offline;
}

gboolean ts_settings_set_show_offline(TsSettings *settings, gboolean shown, GError **error)
{
    if (!write_key(settings, GENERAL, SHOW_OFFLINE, shown ? "true" : "false", error))
        return FALSE;
    settings->show_offline = shown;
    return TRUE;
}
