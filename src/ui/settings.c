#include "ui/settings.h"

#include <errno.h>
#include <glib/gstdio.h>

#define TAILDROP "Taildrop"
#define RECEIVE_FOLDER "ReceiveFolder"

struct _TsSettings {
    char *path; /* NULL: in memory alone */
    GKeyFile *keys;
    char *receive_folder;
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
    /* Missing or unreadable: the defaults. Comments the user wrote stay. */
    if (path != NULL &&
        g_key_file_load_from_file(settings->keys, path, G_KEY_FILE_KEEP_COMMENTS, NULL)) {
        char *folder = g_key_file_get_string(settings->keys, TAILDROP, RECEIVE_FOLDER, NULL);
        if (folder != NULL && g_path_is_absolute(folder))
            settings->receive_folder = folder;
        else
            g_free(folder);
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

static void set_receive_folder(TsSettings *settings, char *folder)
{
    g_free(settings->receive_folder);
    settings->receive_folder = folder;
    if (folder != NULL)
        g_key_file_set_string(settings->keys, TAILDROP, RECEIVE_FOLDER, folder);
    else
        g_key_file_remove_key(settings->keys, TAILDROP, RECEIVE_FOLDER, NULL);
}

gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error)
{
    char *before = g_strdup(settings->receive_folder);

    set_receive_folder(settings, g_strdup(folder));
    if (save(settings, error)) {
        g_free(before);
        return TRUE;
    }
    set_receive_folder(settings, before); /* not kept: as it was */
    return FALSE;
}
