#include "ui/settings.h"

#include <errno.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>

#include "core/ssh.h"
#include "core/suggest.h"

#define TAILDROP "Taildrop"
#define RECEIVE_FOLDER "ReceiveFolder"
#define GENERAL "General"
#define TRAY_ICON "TrayIcon"
#define REFRESH_SECONDS "RefreshSeconds"
#define SHOW_OFFLINE "ShowOfflineDevices"
#define NOTIFICATIONS "Notifications"
#define MINI_WINDOW "MiniWindow"
/* Exit node by network. */
#define NETWORKS "Networks"
#define TRUSTED "Trusted"
#define UNTRUSTED "Untrusted"
#define UNTRUSTED_EXIT_NODE "UntrustedExitNode"

/* A list kept for each account, in a group of its own: the group's name is prefix, then the
 * account; key holds the list. */
typedef struct {
    const char *prefix;
    const char *key;
} AccountList;

static const AccountList pins_list = {"Pins ", "Pinned"};
static const AccountList watched_list = {"Watch ", "Watched"};
static const AccountList collapsed_list = {"Groups ", "Collapsed"};
/* Each account's SSH users are a group of their own too, a key for each device (see ssh_key). */
static const AccountList ssh_users_list = {"SSH ", NULL};

struct _TsSettings {
    char *path; /* NULL: in memory alone */
    char *receive_folder;
    gboolean tray_icon;
    guint refresh_seconds;
    gboolean show_offline;
    gboolean notifications;
    /* group name to its account's pins, devices watched or groups collapsed, NULL-terminated */
    GHashTable *lists;
    GHashTable *ssh_users; /* an SSH group's name, '\n' and a device's key (ssh_key), to its user */
    gboolean mini_window;
    char **trusted;   /* the networks marked trusted, by key: see ts_settings_get_networks */
    char **untrusted; /* and those marked untrusted */
    char *untrusted_exit_node; /* a node's stable ID, or NULL for TS_AUTO_EXIT_NODE */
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

/* Every account's pins, devices watched and groups collapsed, as the file holds them. */
static void read_all_pins(TsSettings *settings, GKeyFile *keys)
{
    char **groups = g_key_file_get_groups(keys, NULL);

    for (char **group = groups; *group != NULL; group++) {
        const AccountList *list = g_str_has_prefix(*group, pins_list.prefix)        ? &pins_list
                                  : g_str_has_prefix(*group, watched_list.prefix)   ? &watched_list
                                  : g_str_has_prefix(*group, collapsed_list.prefix) ? &collapsed_list
                                                                                    : NULL;

        if (list != NULL)
            g_hash_table_replace(settings->lists, g_strdup(*group),
                                 read_pins(keys, *group, list->key));
    }
    g_strfreev(groups);
}

/* A device's key in its account's SSH group: its stable ID, with %XX for each byte a key can't
 * hold, or couldn't start with, as a space, '#' or '[', and for those past ASCII and %. */
static char *ssh_key(const char *id)
{
    GString *key = g_string_new(NULL);

    for (const guchar *p = (const guchar *)id; *p != '\0'; p++) {
        if (*p <= 0x20 || *p >= 0x7f || strchr("[]%=#", *p) != NULL)
            g_string_append_printf(key, "%%%02X", *p);
        else
            g_string_append_c(key, (char)*p);
    }
    return g_string_free(key, FALSE);
}

/* The SSH users' table's key for a group's key. */
static char *ssh_entry(const char *group, const char *key)
{
    return g_strconcat(group, "\n", key, NULL);
}

/* A device's stable ID from its key in an SSH group: ssh_key's %XX undone. */
static char *ssh_key_id(const char *key)
{
    GString *id = g_string_new(NULL);

    for (const char *p = key; *p != '\0'; p++) {
        int high = *p == '%' ? g_ascii_xdigit_value(p[1]) : -1;
        int low = high >= 0 ? g_ascii_xdigit_value(p[2]) : -1;

        if (low >= 0) {
            g_string_append_c(id, (char)(high * 16 + low));
            p += 2;
        } else {
            g_string_append_c(id, *p);
        }
    }
    return g_string_free(id, FALSE);
}

/* Every account's SSH users, as the file holds them: each without the spaces around it, and those
 * ssh wouldn't take, or that aren't UTF-8, left out. */
static void read_ssh_users(TsSettings *settings, GKeyFile *keys)
{
    char **groups = g_key_file_get_groups(keys, NULL);

    for (char **group = groups; *group != NULL; group++) {
        char **names;

        if (!g_str_has_prefix(*group, ssh_users_list.prefix))
            continue;
        names = g_key_file_get_keys(keys, *group, NULL, NULL);
        for (char **name = names; name != NULL && *name != NULL; name++) {
            char *user = g_key_file_get_string(keys, *group, *name, NULL);

            if (user != NULL && ts_ssh_user_problem(g_strstrip(user)) == NULL)
                g_hash_table_replace(settings->ssh_users, ssh_entry(*group, *name), user);
            else
                g_free(user);
        }
        g_strfreev(names);
    }
    g_strfreev(groups);
}

/* A network's key as ts_network_key writes it, from one as the file holds it, spaces before it
 * left out; NULL if it can't be read. */
static char *network_key(const char *text)
{
    unsigned char id[TS_CONNECTION_ID_MAX];
    char key[TS_NETWORK_KEY_SIZE];
    ts_network_kind kind;
    size_t len;

    while (g_ascii_isspace(*text))
        text++;
    if (!ts_network_key_parse(text, &kind, id, &len) || !ts_network_key(kind, id, len, key))
        return NULL;
    return g_strdup(key);
}

/* A list of networks as the file holds it, by their keys as ts_network_key writes them, in their
 * order: those that can't be read, those listed before, and those in except, which may be NULL,
 * left out. */
static char **read_networks(GKeyFile *keys, const char *list, char *const *except)
{
    char **items = g_key_file_get_string_list(keys, NETWORKS, list, NULL, NULL);
    GPtrArray *networks = g_ptr_array_new();

    for (char **item = items; item != NULL && *item != NULL; item++) {
        char *key = network_key(*item);

        if (key != NULL && !has_pin(networks, key) &&
            (except == NULL || !g_strv_contains((const char *const *)except, key)))
            g_ptr_array_add(networks, key);
        else
            g_free(key);
    }
    g_ptr_array_add(networks, NULL);
    g_strfreev(items);
    return (char **)g_ptr_array_free(networks, FALSE);
}

/* Both lists of networks, one in both counting as untrusted alone. */
static void read_both_networks(GKeyFile *keys, char ***trusted, char ***untrusted)
{
    *untrusted = read_networks(keys, UNTRUSTED, NULL);
    *trusted = read_networks(keys, TRUSTED, *untrusted);
}

/* The exit node for untrusted networks, as the file holds it: NULL for Automatic. */
static char *read_untrusted_exit_node(GKeyFile *keys)
{
    char *value = g_key_file_get_string(keys, NETWORKS, UNTRUSTED_EXIT_NODE, NULL);

    if (value != NULL && (g_strstrip(value)[0] == '\0' || ts_is_auto_exit_node(value)))
        g_clear_pointer(&value, g_free);
    return value;
}

TsSettings *ts_settings_new(const char *path)
{
    TsSettings *settings = g_new0(TsSettings, 1);

    settings->path = g_strdup(path);
    settings->lists =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_strfreev);
    settings->ssh_users = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    settings->tray_icon = TRUE;
    settings->refresh_seconds = TS_SETTINGS_REFRESH_DEFAULT;
    settings->show_offline = TRUE;
    settings->notifications = TRUE;
    settings->trusted = g_new0(char *, 1);
    settings->untrusted = g_new0(char *, 1);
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
            read_ssh_users(settings, keys);
            g_strfreev(settings->trusted);
            g_strfreev(settings->untrusted);
            read_both_networks(keys, &settings->trusted, &settings->untrusted);
            settings->untrusted_exit_node = read_untrusted_exit_node(keys);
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
    g_hash_table_unref(settings->ssh_users);
    g_strfreev(settings->trusted);
    g_strfreev(settings->untrusted);
    g_free(settings->untrusted_exit_node);
    g_free(settings);
}

const char *ts_settings_get_receive_folder(TsSettings *settings)
{
    return settings->receive_folder;
}

/* How the settings file is read, to be written back. */
#define LOAD_FLAGS (G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS)

/* The lines of the group that set key. A file may set a key twice: GLib reads the last, but keeps
 * every one, and writes every one back. */
static gsize key_lines(GKeyFile *keys, const char *group, const char *key)
{
    gsize n = 0, count = 0;
    char **all = g_key_file_get_keys(keys, group, &n, NULL);

    for (gsize i = 0; all != NULL && i < n; i++)
        count += strcmp(all[i], key) == 0;
    g_strfreev(all);
    return count;
}

/* keys as they'd be read from what they write: FALSE, with error set and keys as they were, if
 * that can't be read. */
static gboolean reread(GKeyFile *keys, GError **error)
{
    GKeyFile *check = g_key_file_new();
    gsize length;
    char *data = g_key_file_to_data(keys, &length, NULL);
    gboolean ok = g_key_file_load_from_data(check, data, length, LOAD_FLAGS, error) &&
                  g_key_file_load_from_data(keys, data, length, LOAD_FLAGS, error);

    g_key_file_unref(check);
    g_free(data);
    return ok;
}

/* Takes out every line of the group that sets key, so that none comes back when the file is read
 * again. g_key_file_remove_key takes out only the last, the one GLib reads, and then can't find an
 * earlier one until the keys are read again. FALSE, with error set, if they can't be. */
static gboolean remove_lines(GKeyFile *keys, const char *group, const char *key, GError **error)
{
    for (gsize n = key_lines(keys, group, key); n > 0; n--) {
        if (!g_key_file_has_key(keys, group, key, NULL) && !reread(keys, error))
            return FALSE;
        g_key_file_remove_key(keys, group, key, NULL);
    }
    return TRUE;
}

/* Leaves at most one line of the group setting key, which a set then changes in its place; with
 * more, it takes them all out, and the set adds one at the group's end. */
static gboolean one_line(GKeyFile *keys, const char *group, const char *key, GError **error)
{
    return key_lines(keys, group, key) < 2 || remove_lines(keys, group, key, error);
}

/* Sets a key's value, or takes the key out, leaving one line of it, or none. An emptied group
 * stays, as GLib keeps a comment the user wrote above the next group in it. */
static gboolean set_or_remove(GKeyFile *keys, const char *group, const char *key, const char *value,
                              GError **error)
{
    if (value == NULL)
        return remove_lines(keys, group, key, error);
    if (!one_line(keys, group, key, error))
        return FALSE;
    g_key_file_set_string(keys, group, key, value);
    return TRUE;
}

/* Links followed at most, as the system follows them. */
#define MAX_LINKS 40

/* The file writing path writes: the last target of a chain of symbolic links, there yet or not,
 * each relative one from its link's folder, else path itself. Links that go round are left for the
 * system to refuse, as write_edit reads the file first. NULL, with error set, if a link can't be
 * read, so that it's never written over as if it were the file. */
static char *write_target(const char *path, GError **error)
{
    char *target = g_strdup(path);

    for (int links = 0; links < MAX_LINKS; links++) {
        GError *unread = NULL;
        char *link = g_file_read_link(target, &unread);
        char *dir;

        /* not a link, or nothing there: the file to write */
        if (link == NULL && (g_error_matches(unread, G_FILE_ERROR, G_FILE_ERROR_INVAL) ||
                             g_error_matches(unread, G_FILE_ERROR, G_FILE_ERROR_NOENT))) {
            g_error_free(unread);
            break;
        }
        if (link == NULL) {
            g_propagate_error(error, unread);
            g_free(target);
            return NULL;
        }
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
    char *target = write_target(path, error);
    gsize length;
    char *data;
    GStatBuf st;
    gboolean had_mode, ok;

    if (target == NULL)
        return FALSE;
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

/* Changes one key of the settings, as the file holds them now: FALSE, with error set, if it
 * mustn't, leaving the file as it is. */
typedef gboolean (*Edit)(GKeyFile *keys, gpointer data, GError **error);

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

    if (!g_key_file_load_from_file(keys, settings->path, LOAD_FLAGS, &unreadable) &&
        !g_error_matches(unreadable, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        char *shown = g_filename_display_name(settings->path);

        /* Translators: a file, then why it couldn't be read. */
        g_propagate_prefixed_error(error, unreadable, _("%s couldn't be read, so it's left as it is: "),
                                   shown);
        g_free(shown);
        g_key_file_unref(keys);
        return FALSE;
    }
    g_clear_error(&unreadable);
    if (!edit(keys, data, error)) {
        g_key_file_unref(keys);
        return FALSE;
    }
    dir = g_path_get_dirname(settings->path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int err = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(err), _("%s: %s"), dir, g_strerror(err));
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

static gboolean edit_key(GKeyFile *keys, gpointer data, GError **error)
{
    const KeyEdit *e = data;

    return set_or_remove(keys, e->group, e->key, e->value, error);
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
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, _("%s isn't an absolute path"), shown);
        g_free(shown);
        return FALSE;
    }
    /* A key file holds UTF-8 alone: another name goes as a file: URI. */
    if (folder != NULL)
        value = g_utf8_validate(folder, -1, NULL) ? g_strdup(folder) : g_filename_to_uri(folder, NULL, NULL);
    ok = write_key(settings, TAILDROP, RECEIVE_FOLDER, value, error);
    g_free(value);
    if (ok) { /* copied before the old one goes, as folder may be it, from the getter */
        char *kept = g_strdup(folder);

        g_free(settings->receive_folder);
        settings->receive_folder = kept;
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

const char *const *ts_settings_get_collapsed(TsSettings *settings, const char *account)
{
    return account_list(settings, &collapsed_list, account);
}

/* A change to an account's pins, devices watched or groups collapsed: one pinned or unpinned,
 * watched or not, collapsed or not, or those no longer listed dropped. */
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

/* Whether the group's list at key can be read, as GLib reads a list, or isn't there; else says why.
 * One that can't be read, as with a byte that isn't UTF-8 or an escape GLib doesn't know, is never
 * written over, as every item it holds would be lost. */
static gboolean list_readable(GKeyFile *keys, const char *group, const char *key, GError **error)
{
    GError *unreadable = NULL;
    char **items = g_key_file_get_string_list(keys, group, key, NULL, &unreadable);

    g_strfreev(items);
    if (unreadable == NULL ||
        g_error_matches(unreadable, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_KEY_NOT_FOUND) ||
        g_error_matches(unreadable, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_GROUP_NOT_FOUND)) {
        g_clear_error(&unreadable);
        return TRUE;
    }
    g_propagate_prefixed_error(error, unreadable,
                               /* Translators: %s is a key of the settings file, as it is. */
                               _("the settings' %s list couldn't be read, so it's left as it is: "),
                               key);
    return FALSE;
}

static gboolean edit_pins(GKeyFile *keys, gpointer data, GError **error)
{
    PinEdit *e = data;
    char **before;
    gboolean ok;

    if (!list_readable(keys, e->group, e->key, error))
        return FALSE;
    before = read_pins(keys, e->group, e->key);
    e->after = change_pins(before, e);
    g_strfreev(before);
    if (e->after[0] == NULL)
        ok = remove_lines(keys, e->group, e->key, error);
    else if ((ok = one_line(keys, e->group, e->key, error)))
        g_key_file_set_string_list(keys, e->group, e->key, (const char *const *)e->after,
                                   g_strv_length(e->after));
    if (!ok)
        g_clear_pointer(&e->after, g_strfreev);
    return ok;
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

gboolean ts_settings_set_collapsed(TsSettings *settings, const char *account, const char *group,
                                   gboolean collapsed, GError **error)
{
    PinEdit edit = {.id = group, .pinned = collapsed};

    g_return_val_if_fail(group != NULL && group[0] != '\0', FALSE);
    return change_account_pins(settings, &collapsed_list, account, &edit, error);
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

const char *ts_settings_get_ssh_user(TsSettings *settings, const char *account, const char *id)
{
    char *group = list_group(&ssh_users_list, account), *key = ssh_key(id);
    char *entry = ssh_entry(group, key);
    const char *user = g_hash_table_lookup(settings->ssh_users, entry);

    g_free(entry);
    g_free(key);
    g_free(group);
    return user;
}

gboolean ts_settings_set_ssh_user(TsSettings *settings, const char *account, const char *id,
                                  const char *user, GError **error)
{
    char *group, *key;
    gboolean ok;

    g_return_val_if_fail(id != NULL && id[0] != '\0', FALSE);
    g_return_val_if_fail(user == NULL || ts_ssh_user_problem(user) == NULL, FALSE);
    group = list_group(&ssh_users_list, account);
    key = ssh_key(id);
    ok = write_key(settings, group, key, user, error);
    if (ok && user != NULL) {
        g_hash_table_replace(settings->ssh_users, ssh_entry(group, key), g_strdup(user));
    } else if (ok) {
        char *entry = ssh_entry(group, key);

        g_hash_table_remove(settings->ssh_users, entry);
        g_free(entry);
    }
    g_free(key);
    g_free(group);
    return ok;
}

/* Keys taken out of a group. */
typedef struct {
    const char *group;
    GPtrArray *keys;
} KeysEdit;

static gboolean edit_remove_keys(GKeyFile *keys, gpointer data, GError **error)
{
    const KeysEdit *e = data;

    for (guint i = 0; i < e->keys->len; i++) {
        if (!remove_lines(keys, e->group, g_ptr_array_index(e->keys, i), error))
            return FALSE;
    }
    return TRUE;
}

gboolean ts_settings_drop_ssh_users(TsSettings *settings, const char *account, TsPinListed listed,
                                    gconstpointer data)
{
    char *group = list_group(&ssh_users_list, account);
    char *prefix = ssh_entry(group, "");
    GPtrArray *gone = g_ptr_array_new_with_free_func(g_free);
    GHashTableIter iter;
    gpointer entry;
    gboolean dropped;

    g_hash_table_iter_init(&iter, settings->ssh_users);
    while (g_hash_table_iter_next(&iter, &entry, NULL)) {
        char *id;

        if (!g_str_has_prefix(entry, prefix))
            continue;
        id = ssh_key_id((const char *)entry + strlen(prefix));
        if (!listed(id, data))
            g_ptr_array_add(gone, g_strdup((const char *)entry + strlen(prefix)));
        g_free(id);
    }
    dropped = gone->len > 0;
    if (dropped) {
        KeysEdit edit = {group, gone};

        /* Where they can't be written, forgotten here alone, as pins are dropped. */
        if (settings->path != NULL)
            write_edit(settings, edit_remove_keys, &edit, NULL);
        for (guint i = 0; i < gone->len; i++) {
            char *e = ssh_entry(group, g_ptr_array_index(gone, i));

            g_hash_table_remove(settings->ssh_users, e);
            g_free(e);
        }
    }
    g_ptr_array_unref(gone);
    g_free(prefix);
    g_free(group);
    return dropped;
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

const char *const *ts_settings_get_networks(TsSettings *settings, ts_trust trust)
{
    static const char *const none[] = {NULL};

    if (trust == TS_TRUST_TRUSTED)
        return (const char *const *)settings->trusted;
    if (trust == TS_TRUST_UNTRUSTED)
        return (const char *const *)settings->untrusted;
    return none;
}

ts_trust ts_settings_get_trust(TsSettings *settings, const char *key)
{
    if (g_strv_contains((const char *const *)settings->untrusted, key))
        return TS_TRUST_UNTRUSTED;
    if (g_strv_contains((const char *const *)settings->trusted, key))
        return TS_TRUST_TRUSTED;
    return TS_TRUST_NONE;
}

/* A change to the networks' lists: the network with key marked trust, or neither. */
typedef struct {
    const char *key;
    ts_trust trust;
    char **trusted, **untrusted; /* the lists it made, as ts_settings_get_networks gives them */
} TrustEdit;

/* A list as the file holds it, with key in it as listed says: the items as they are, those that
 * stand for the key gone, but the first, put in its place as ts_network_key writes it, if it's to
 * stay; else at the end. Items that can't be read stay, as they were written. */
static gboolean edit_network_list(GKeyFile *keys, const char *list, const char *key, gboolean listed,
                                  GError **error)
{
    char **items = g_key_file_get_string_list(keys, NETWORKS, list, NULL, NULL);
    GPtrArray *after = g_ptr_array_new();
    gboolean placed = FALSE, ok;

    for (char **item = items; item != NULL && *item != NULL; item++) {
        char *as_key = network_key(*item);

        if (as_key == NULL || strcmp(as_key, key) != 0)
            g_ptr_array_add(after, *item);
        else if (listed && !placed)
            g_ptr_array_add(after, (gpointer)key);
        placed = placed || (as_key != NULL && strcmp(as_key, key) == 0 && listed);
        g_free(as_key);
    }
    if (listed && !placed)
        g_ptr_array_add(after, (gpointer)key);
    if (after->len == 0)
        ok = remove_lines(keys, NETWORKS, list, error);
    else if ((ok = one_line(keys, NETWORKS, list, error)))
        g_key_file_set_string_list(keys, NETWORKS, list, (const char *const *)after->pdata, after->len);
    g_ptr_array_unref(after);
    g_strfreev(items);
    return ok;
}

static gboolean edit_trust(GKeyFile *keys, gpointer data, GError **error)
{
    TrustEdit *e = data;

    if (!list_readable(keys, NETWORKS, UNTRUSTED, error) ||
        !list_readable(keys, NETWORKS, TRUSTED, error))
        return FALSE;
    if (!edit_network_list(keys, UNTRUSTED, e->key, e->trust == TS_TRUST_UNTRUSTED, error) ||
        !edit_network_list(keys, TRUSTED, e->key, e->trust == TS_TRUST_TRUSTED, error))
        return FALSE;
    read_both_networks(keys, &e->trusted, &e->untrusted);
    return TRUE;
}

gboolean ts_settings_set_trust(TsSettings *settings, const char *key, ts_trust trust,
                               GError **error)
{
    TrustEdit edit = {key, trust, NULL, NULL};
    gboolean ok = TRUE;

    g_return_val_if_fail(key != NULL && key[0] != '\0', FALSE);
    if (settings->path != NULL) {
        ok = write_edit(settings, edit_trust, &edit, error);
    } else { /* in memory alone: the edit, made to the lists as they are */
        GKeyFile *keys = g_key_file_new();

        if (settings->untrusted[0] != NULL)
            g_key_file_set_string_list(keys, NETWORKS, UNTRUSTED,
                                       (const char *const *)settings->untrusted,
                                       g_strv_length(settings->untrusted));
        if (settings->trusted[0] != NULL)
            g_key_file_set_string_list(keys, NETWORKS, TRUSTED,
                                       (const char *const *)settings->trusted,
                                       g_strv_length(settings->trusted));
        ok = edit_trust(keys, &edit, error);
        g_key_file_unref(keys);
    }
    if (!ok) {
        g_strfreev(edit.trusted);
        g_strfreev(edit.untrusted);
        return FALSE;
    }
    g_strfreev(settings->trusted);
    g_strfreev(settings->untrusted);
    settings->trusted = edit.trusted;
    settings->untrusted = edit.untrusted;
    return TRUE;
}

const char *ts_settings_get_untrusted_exit_node(TsSettings *settings)
{
    return settings->untrusted_exit_node != NULL ? settings->untrusted_exit_node : TS_AUTO_EXIT_NODE;
}

gboolean ts_settings_set_untrusted_exit_node(TsSettings *settings, const char *id, GError **error)
{
    gboolean automatic = id == NULL || id[0] == '\0' || ts_is_auto_exit_node(id);
    char *kept;

    if (!write_key(settings, NETWORKS, UNTRUSTED_EXIT_NODE, automatic ? TS_AUTO_EXIT_NODE : id,
                   error))
        return FALSE;
    kept = automatic ? NULL : g_strdup(id); /* before the old one goes, as id may be it */
    g_free(settings->untrusted_exit_node);
    settings->untrusted_exit_node = kept;
    return TRUE;
}
