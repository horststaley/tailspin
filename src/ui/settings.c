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
    GError *error = NULL;
    gint64 seconds = g_key_file_get_int64(settings->keys, GENERAL, REFRESH_SECONDS, &error);

    if (error == NULL)
        settings->refresh_seconds = clamp_refresh(seconds);
    g_clear_error(&error);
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

static gboolean save(TsSettings *settings, GError **error)
{
    char *dir;
    gboolean ok;

    if (settings->path == NULL)
        return TRUE;
    if (settings->unreadable != NULL) {
        char *shown = g_filename_display_name(settings->path);
        g_set_error(error, settings->unreadable->domain, settings->unreadable->code,
                    "%s couldn't be read, so it's left as it is: %s", shown,
                    settings->unreadable->message);
        g_free(shown);
        return FALSE;
    }
    dir = g_path_get_dirname(settings->path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int err = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(err), "%s: %s", dir,
                    g_strerror(err));
        g_free(dir);
        return FALSE;
    }
    g_free(dir);
    ok = g_key_file_save_to_file(settings->keys, settings->path, error);
    return ok;
}

/* Sets the folder, absolute or NULL, in memory and in the keys. */
static void set_receive_folder(TsSettings *settings, char *folder)
{
    g_free(settings->receive_folder);
    settings->receive_folder = folder;
    if (folder != NULL) {
        /* A key file holds UTF-8 alone: another name goes as a file: URI. */
        char *value = g_utf8_validate(folder, -1, NULL) ? g_strdup(folder)
                                                         : g_filename_to_uri(folder, NULL, NULL);
        g_key_file_set_string(settings->keys, TAILDROP, RECEIVE_FOLDER, value);
        g_free(value);
    } else {
        g_key_file_remove_key(settings->keys, TAILDROP, RECEIVE_FOLDER, NULL);
    }
}

gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error)
{
    char *before;

    if (folder != NULL && !g_path_is_absolute(folder)) {
        char *shown = g_filename_display_name(folder);
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "%s isn't an absolute path", shown);
        g_free(shown);
        return FALSE;
    }
    before = g_strdup(settings->receive_folder);

    set_receive_folder(settings, g_strdup(folder));
    if (save(settings, error)) {
        g_free(before);
        return TRUE;
    }
    set_receive_folder(settings, before); /* not kept: as it was */
    return FALSE;
}

/* Sets a key's value and writes the settings; if that fails, the key and its group are as they
 * were. */
static gboolean set_key(TsSettings *settings, const char *group, const char *key, const char *value,
                        GError **error)
{
    gboolean had_group = g_key_file_has_group(settings->keys, group);
    char *before = g_key_file_get_value(settings->keys, group, key, NULL);
    gboolean ok;

    g_key_file_set_value(settings->keys, group, key, value);
    ok = save(settings, error);
    if (!ok && before != NULL)
        g_key_file_set_value(settings->keys, group, key, before);
    else if (!ok && had_group)
        g_key_file_remove_key(settings->keys, group, key, NULL);
    else if (!ok)
        g_key_file_remove_group(settings->keys, group, NULL);
    g_free(before);
    return ok;
}

gboolean ts_settings_get_tray_icon(TsSettings *settings)
{
    return settings->tray_icon;
}

gboolean ts_settings_set_tray_icon(TsSettings *settings, gboolean shown, GError **error)
{
    if (!set_key(settings, GENERAL, TRAY_ICON, shown ? "true" : "false", error))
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
    if (!set_key(settings, GENERAL, REFRESH_SECONDS, value, error))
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
    if (!set_key(settings, GENERAL, SHOW_OFFLINE, shown ? "true" : "false", error))
        return FALSE;
    settings->show_offline = shown;
    return TRUE;
}
