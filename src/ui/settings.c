#include "ui/settings.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>

#define TAILDROP "Taildrop"
#define RECEIVE_FOLDER "ReceiveFolder"
#define GENERAL "General"
#define TRAY_ICON "TrayIcon"
#define REFRESH_SECONDS "RefreshSeconds"
#define SHOW_OFFLINE "ShowOfflineDevices"
#define NOTIFICATIONS "Notifications"
#define MINI_WINDOW "MiniWindow"

/* A list kept for each account, in a group of its own: the group's name is prefix, then the
 * account; key holds the list. */
typedef struct {
    const char *prefix;
    const char *key;
} AccountList;

static const AccountList pins_list = {"Pins ", "Pinned"};
static const AccountList watched_list = {"Watch ", "Watched"};

struct _TsSettings {
    char *path; /* NULL: in memory alone */
    char *receive_folder;
    gboolean tray_icon;
    guint refresh_seconds;
    gboolean show_offline;
    gboolean notifications;
    GHashTable *lists; /* group name to its account's pins, or devices watched, NULL-terminated */
    gboolean mini_window;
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
static void read_general(TsSettings *settings, GKeyFile *keys)
{
    char *value = g_key_file_get_value(keys, GENERAL, REFRESH_SECONDS, NULL);
    GError *error = NULL;
    gint64 seconds;

    /* Spaces around the number, as around a boolean, are let be; a number past 64 bits is out of the
     * range too. */
    if (value != NULL &&
        g_ascii_string_to_signed(g_strstrip(value), 10, G_MININT64, G_MAXINT64, &seconds, &error))
        settings->refresh_seconds = clamp_refresh(seconds);
    else if (g_error_matches(error, G_NUMBER_PARSER_ERROR, G_NUMBER_PARSER_ERROR_OUT_OF_BOUNDS))
        settings->refresh_seconds = value[0] == '-' ? TS_SETTINGS_REFRESH_MIN : TS_SETTINGS_REFRESH_MAX;
    g_clear_error(&error);
    g_free(value);
    settings->tray_icon = read_boolean(keys, GENERAL, TRAY_ICON, TRUE);
    settings->show_offline = read_boolean(keys, GENERAL, SHOW_OFFLINE, TRUE);
    settings->mini_window = read_boolean(keys, GENERAL, MINI_WINDOW, FALSE);
    settings->notifications = read_boolean(keys, GENERAL, NOTIFICATIONS, TRUE);
}

/* The group an account's list is kept in: the account's, escaped as %XX where it has a character
 * a group's name can't hold, or one past ASCII, or %. */
static char *list_group(const AccountList *list, const char *account)
{
    GString *group = g_string_new(list->prefix);

    for (const guchar *p = (const guchar *)account; *p != '\0'; p++) {
        if (*p < 0x20 || *p >= 0x7f || *p == '[' || *p == ']' || *p == '%')
            g_string_append_printf(group, "%%%02X", *p);
        else
            g_string_append_c(group, (char)*p);
    }
    return g_string_free(group, FALSE);
}

static gboolean has_pin(GPtrArray *pins, const char *id)
{
    for (guint i = 0; i < pins->len; i++) {
        if (strcmp(g_ptr_array_index(pins, i), id) == 0)
            return TRUE;
    }
    return FALSE;
}

/* A group's list as the file holds it, in its order: each item without the spaces around it, the
 * empty ones and those listed before left out; none if the list isn't UTF-8. */
static char **read_pins(GKeyFile *keys, const char *group, const char *key)
{
    char **items = g_key_file_get_string_list(keys, group, key, NULL, NULL);
    GPtrArray *pins = g_ptr_array_new();

    for (char **item = items; item != NULL && *item != NULL; item++) {
        char *pin = g_strstrip(*item);

        if (pin[0] != '\0' && !has_pin(pins, pin))
            g_ptr_array_add(pins, g_strdup(pin));
    }
    g_ptr_array_add(pins, NULL);
    g_strfreev(items);
    return (char **)g_ptr_array_free(pins, FALSE);
}

/* Every account's pins, and devices watched, as the file holds them. */
static void read_all_pins(TsSettings *settings, GKeyFile *keys)
{
    char **groups = g_key_file_get_groups(keys, NULL);

    for (char **group = groups; *group != NULL; group++) {
        const AccountList *list = g_str_has_prefix(*group, pins_list.prefix)      ? &pins_list
                                  : g_str_has_prefix(*group, watched_list.prefix) ? &watched_list
                                                                                  : NULL;

        if (list != NULL)
            g_hash_table_replace(settings->lists, g_strdup(*group),
                                 read_pins(keys, *group, list->key));
    }
    g_strfreev(groups);
}

TsSettings *ts_settings_new(const char *path)
{
    TsSettings *settings = g_new0(TsSettings, 1);

    settings->path = g_strdup(path);
    settings->lists =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_strfreev);
    settings->tray_icon = TRUE;
    settings->refresh_seconds = TS_SETTINGS_REFRESH_DEFAULT;
    settings->show_offline = TRUE;
    settings->notifications = TRUE;
    /* Missing: the defaults. There but unreadable, as with a line that isn't a
     * key's: the defaults too, and the file isn't written over while it can't be
     * read (see write_edit), so what it holds isn't lost. */
    if (path != NULL) {
        GKeyFile *keys = g_key_file_new();

        if (g_key_file_load_from_file(keys, path, G_KEY_FILE_NONE, NULL)) {
            char *value = g_key_file_get_string(keys, TAILDROP, RECEIVE_FOLDER, NULL);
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
            read_general(settings, keys);
            read_all_pins(settings, keys);
        }
        g_key_file_unref(keys);
    }
    return settings;
}

void ts_settings_free(TsSettings *settings)
{
    if (settings == NULL)
        return;
    g_free(settings->path);
    g_free(settings->receive_folder);
    g_hash_table_unref(settings->lists);
    g_free(settings);
}

const char *ts_settings_get_receive_folder(TsSettings *settings)
{
    return settings->receive_folder;
}

/* Sets a key's value, or takes the key out. An emptied group stays, as GLib keeps a comment the user
 * wrote above the next group in it. */
static void set_or_remove(GKeyFile *keys, const char *group, const char *key, const char *value)
{
    if (value != NULL)
        g_key_file_set_string(keys, group, key, value);
    else
        g_key_file_remove_key(keys, group, key, NULL);
}

/* Links followed at most, as the system follows them. */
#define MAX_LINKS 40

/* The file writing path writes: the last target of a chain of symbolic links, there yet or not,
 * each relative one from its link's folder, else path itself. Links that go round are left for the
 * system to refuse, as write_edit reads the file first. */
static char *write_target(const char *path)
{
    char *target = g_strdup(path);

    for (int links = 0; links < MAX_LINKS; links++) {
        char *link = g_file_read_link(target, NULL); /* NULL unless it's a symbolic link */
        char *dir;

        if (link == NULL)
            break;
        if (g_path_is_absolute(link)) {
            g_free(target);
            target = link;
            continue;
        }
        dir = g_path_get_dirname(target);
        g_free(target);
        target = g_build_filename(dir, link, NULL);
        g_free(dir);
        g_free(link);
    }
    return target;
}

/*
 * Writes keys to the file at path, as a whole new file put in its place: a
 * symbolic link's target's, the link kept, as with dotfiles kept elsewhere,
 * and with the mode the file had, whatever the umask.
 */
static gboolean save(GKeyFile *keys, const char *path, GError **error)
{
    char *target = write_target(path);
    gsize length;
    char *data;
    GStatBuf st;
    gboolean had_mode, ok;

    data = g_key_file_to_data(keys, &length, NULL);
    had_mode = g_stat(target, &st) == 0;
    ok = g_file_set_contents_full(
        target, data, (gssize)length, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_ONLY_EXISTING,
        had_mode ? (int)(st.st_mode & 07777) : 0666, error);

    /* The new file is made through the umask, which may take bits the old one had. */
    if (ok && had_mode)
        g_chmod(target, (int)(st.st_mode & 07777));
    g_free(data);
    g_free(target);
    return ok;
}

/* Changes one key of the settings, as the file holds them now. */
typedef void (*Edit)(GKeyFile *keys, gpointer data);

/*
 * Makes an edit to the settings file: to the file as it is now, read again,
 * so that what another Tailspin, or the user, changed in it since stays, with
 * this one key changed. A file there that can't be read is never written over.
 */
static gboolean write_edit(TsSettings *settings, Edit edit, gpointer data, GError **error)
{
    GKeyFile *keys = g_key_file_new();
    GError *unreadable = NULL;
    char *dir;
    gboolean ok;

    if (!g_key_file_load_from_file(keys, settings->path,
                                   G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS, &unreadable) &&
        !g_error_matches(unreadable, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        char *shown = g_filename_display_name(settings->path);

        g_propagate_prefixed_error(error, unreadable, "%s couldn't be read, so it's left as it is: ",
                                   shown);
        g_free(shown);
        g_key_file_unref(keys);
        return FALSE;
    }
    g_clear_error(&unreadable);
    edit(keys, data);
    dir = g_path_get_dirname(settings->path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int err = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(err), "%s: %s", dir, g_strerror(err));
        g_free(dir);
        g_key_file_unref(keys);
        return FALSE;
    }
    g_free(dir);
    ok = save(keys, settings->path, error);
    g_key_file_unref(keys);
    return ok;
}

typedef struct {
    const char *group;
    const char *key;
    const char *value;
} KeyEdit;

static void edit_key(GKeyFile *keys, gpointer data)
{
    const KeyEdit *e = data;

    set_or_remove(keys, e->group, e->key, e->value);
}

/* Sets a key's value in the settings file, or takes the key out when value is NULL: see
 * write_edit. */
static gboolean write_key(TsSettings *settings, const char *group, const char *key, const char *value,
                          GError **error)
{
    KeyEdit edit = {group, key, value};

    if (settings->path == NULL) /* in memory alone */
        return TRUE;
    return write_edit(settings, edit_key, &edit, error);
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

gboolean ts_settings_get_notifications(TsSettings *settings)
{
    return settings->notifications;
}

gboolean ts_settings_set_notifications(TsSettings *settings, gboolean shown, GError **error)
{
    if (!write_key(settings, GENERAL, NOTIFICATIONS, shown ? "true" : "false", error))
        return FALSE;
    settings->notifications = shown;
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

/* The list the settings have for a group, or NULL for none. */
static char **group_pins(TsSettings *settings, const char *group)
{
    return g_hash_table_lookup(settings->lists, group);
}

/* An account's list, empty for none. */
static const char *const *account_list(TsSettings *settings, const AccountList *list,
                                       const char *account)
{
    static const char *const none[] = {NULL};
    char *group = list_group(list, account);
    char **items = group_pins(settings, group);

    g_free(group);
    return items != NULL ? (const char *const *)items : none;
}

const char *const *ts_settings_get_pins(TsSettings *settings, const char *account)
{
    return account_list(settings, &pins_list, account);
}

const char *const *ts_settings_get_watched(TsSettings *settings, const char *account)
{
    return account_list(settings, &watched_list, account);
}

/* A change to an account's pins, or devices watched: one pinned or unpinned, watched or not, or
 * those no longer listed dropped. */
typedef struct {
    const char *group;
    const char *key; /* of the list in the group */
    const char *id;  /* the one pinned or unpinned; NULL to drop those listed says are gone */
    gboolean pinned;
    TsPinListed listed;
    gconstpointer data;
    char **after; /* the pins it made */
} PinEdit;

/* The pins after the change, from those before, which may be NULL for none. */
static char **change_pins(char *const *before, const PinEdit *e)
{
    GPtrArray *after = g_ptr_array_new();

    for (char *const *p = before; p != NULL && *p != NULL; p++) {
        if (e->id != NULL ? e->pinned || strcmp(*p, e->id) != 0 : e->listed(*p, e->data))
            g_ptr_array_add(after, g_strdup(*p));
    }
    if (e->id != NULL && e->pinned &&
        (before == NULL || !g_strv_contains((const char *const *)before, e->id)))
        g_ptr_array_add(after, g_strdup(e->id));
    g_ptr_array_add(after, NULL);
    return (char **)g_ptr_array_free(after, FALSE);
}

static void edit_pins(GKeyFile *keys, gpointer data)
{
    PinEdit *e = data;
    char **before = read_pins(keys, e->group, e->key);

    e->after = change_pins(before, e);
    if (e->after[0] != NULL)
        g_key_file_set_string_list(keys, e->group, e->key, (const char *const *)e->after,
                                   g_strv_length(e->after));
    else
        g_key_file_remove_key(keys, e->group, e->key, NULL);
    g_strfreev(before);
}

/* Makes the change to an account's list, and writes it: FALSE, with error set, if it couldn't be
 * written, the list then as it was. */
static gboolean change_account_pins(TsSettings *settings, const AccountList *list,
                                    const char *account, PinEdit *e, GError **error)
{
    char *group = list_group(list, account);
    gboolean ok = TRUE;

    e->group = group;
    e->key = list->key;
    if (settings->path != NULL) /* else in memory alone */
        ok = write_edit(settings, edit_pins, e, error);
    else
        e->after = change_pins(group_pins(settings, group), e);
    if (ok) {
        g_hash_table_replace(settings->lists, group, e->after); /* takes both */
    } else {
        g_strfreev(e->after);
        g_free(group);
    }
    e->after = NULL;
    return ok;
}

gboolean ts_settings_set_pinned(TsSettings *settings, const char *account, const char *id,
                                gboolean pinned, GError **error)
{
    PinEdit edit = {.id = id, .pinned = pinned};

    g_return_val_if_fail(id != NULL && id[0] != '\0', FALSE);
    return change_account_pins(settings, &pins_list, account, &edit, error);
}

gboolean ts_settings_set_watched(TsSettings *settings, const char *account, const char *id,
                                 gboolean watched, GError **error)
{
    PinEdit edit = {.id = id, .pinned = watched};

    g_return_val_if_fail(id != NULL && id[0] != '\0', FALSE);
    return change_account_pins(settings, &watched_list, account, &edit, error);
}

/* Drops quietly from an account's list those listed says are gone: see ts_settings_drop_pins. */
static gboolean drop_gone(TsSettings *settings, const AccountList *list, const char *account,
                          TsPinListed listed, gconstpointer data)
{
    const char *const *items = account_list(settings, list, account);
    PinEdit edit = {.listed = listed, .data = data};
    gboolean gone = FALSE;

    for (const char *const *p = items; *p != NULL && !gone; p++)
        gone = !listed(*p, data);
    if (gone && !change_account_pins(settings, list, account, &edit, NULL)) {
        char *group = list_group(list, account);

        g_hash_table_replace(settings->lists, group, change_pins(group_pins(settings, group), &edit));
    }
    return gone;
}

gboolean ts_settings_drop_pins(TsSettings *settings, const char *account, TsPinListed listed,
                               gconstpointer data)
{
    return drop_gone(settings, &pins_list, account, listed, data);
}

gboolean ts_settings_drop_watched(TsSettings *settings, const char *account, TsPinListed listed,
                                  gconstpointer data)
{
    return drop_gone(settings, &watched_list, account, listed, data);
}

gboolean ts_settings_get_mini_window(TsSettings *settings)
{
    return settings->mini_window;
}

gboolean ts_settings_set_mini_window(TsSettings *settings, gboolean mini, GError **error)
{
    if (!write_key(settings, GENERAL, MINI_WINDOW, mini ? "true" : "false", error))
        return FALSE;
    settings->mini_window = mini;
    return TRUE;
}
