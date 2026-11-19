#include "ui/settings.h"

#include <errno.h>
#include <glib/gstdio.h>

#define TAILDROP "Taildrop"
#define RECEIVE_FOLDER "ReceiveFolder"

struct _TsSettings {
    char *path; /* NULL: in memory alone */
    GKeyFile *keys;
    char *receive_folder;
    GError *unreadable; /* why the file, there, couldn't be read: it's left as it is */
};

char *ts_settings_default_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "tailspin", "settings.ini", NULL);
}

TsSettings *ts_settings_new(const char *path)
{
    TsSettings *settings = g_new0(TsSettings, 1);

    settings->path = g_strdup(path);
    settings->keys = g_key_file_new();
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
