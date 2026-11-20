#include "ui/policy-file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The tests' build reads its own. */
#ifndef TS_POLICY_FILE
#define TS_POLICY_FILE "/etc/tailspin/policy.ini"
#endif

/* More than any policy needs: a larger file isn't read. */
#define MAX_BYTES (64 * 1024)
/* The most of a key or a value a message quotes. */
#define MAX_QUOTED 40

const char *ts_policy_file_path(void)
{
    return TS_POLICY_FILE;
}

/* Locks every item, saying why: the file couldn't be read, or isn't a valid policy. */
static void fail(TsPolicy *p, const char *path, gboolean unreadable, const char *format, ...)
    G_GNUC_PRINTF(4, 5);

static void fail(TsPolicy *p, const char *path, gboolean unreadable, const char *format, ...)
{
    char *shown = g_filename_display_name(path);
    char *reason;
    va_list args;

    va_start(args, format);
    reason = g_strdup_vprintf(format, args);
    va_end(args);
    p->policy.state = TS_POLICY_FAILED;
    p->error = g_strdup_printf(unreadable ? "%s couldn't be read: %s" : "%s isn't a valid policy: %s",
                               shown, reason);
    g_free(reason);
    g_free(shown);
}

/*
 * The file's contents, NUL-terminated, in *len bytes besides; NULL when there's
 * none, or when it fails p. It's opened without waiting, so that a named pipe
 * can't hold Tailspin up, and must be a regular file of MAX_BYTES at most.
 */
static char *read_contents(TsPolicy *p, const char *path, gsize *len)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    struct stat st;
    char *data;
    gsize n = 0;
    int err;

    if (fd < 0) {
        gboolean there;

        err = errno;
        there = lstat(path, &st) == 0;
        if (!there && (errno == ENOENT || errno == ENOTDIR) && (err == ENOENT || err == ENOTDIR))
            return NULL; /* nothing there: no policy */
        if (there && err == ENOENT && S_ISLNK(st.st_mode))
            fail(p, path, TRUE, "it's a link to a file that isn't there");
        else
            fail(p, path, TRUE, "%s", g_strerror(err));
        return NULL;
    }
    if (fstat(fd, &st) != 0)
        fail(p, path, TRUE, "%s", g_strerror(errno));
    else if (!S_ISREG(st.st_mode))
        fail(p, path, TRUE, "it isn't a regular file");
    else if (st.st_size > MAX_BYTES)
        fail(p, path, TRUE, "it's larger than %d KiB", MAX_BYTES / 1024);
    if (p->error != NULL) {
        close(fd);
        return NULL;
    }
    data = g_malloc(MAX_BYTES + 2);
    while (n <= MAX_BYTES) { /* a byte more than the most it takes, should the file grow */
        ssize_t got = read(fd, data + n, MAX_BYTES + 1 - n);

        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0) {
            fail(p, path, TRUE, "%s", g_strerror(errno));
            break;
        }
        if (got == 0)
            break;
        n += (gsize)got;
    }
    close(fd);
    if (p->error == NULL && n > MAX_BYTES)
        fail(p, path, TRUE, "it's larger than %d KiB", MAX_BYTES / 1024);
    if (p->error != NULL) {
        g_free(data);
        return NULL;
    }
    data[n] = '\0';
    *len = n;
    return data;
}

/* A key, a value or a group as a message quotes it: valid UTF-8, cut short if it's long. */
static char *quoted(const char *text)
{
    char *valid = g_utf8_make_valid(text, -1);
    char *shown;

    if (g_utf8_strlen(valid, -1) <= MAX_QUOTED)
        return valid;
    shown = g_utf8_substring(valid, 0, MAX_QUOTED);
    g_free(valid);
    valid = g_strconcat(shown, "…", NULL);
    g_free(shown);
    return valid;
}

/* Takes the [Policy] group's values from keys, or fails p. */
static void take_values(TsPolicy *p, const char *path, GKeyFile *keys)
{
    gboolean seen[TS_POLICY_N_ITEMS] = {FALSE};
    char **groups = g_key_file_get_groups(keys, NULL);
    char **names;

    for (char **g = groups; *g != NULL; g++) {
        if (strcmp(*g, TS_POLICY_GROUP) != 0) {
            char *group = quoted(*g);

            fail(p, path, FALSE, "it has a group [%s]; a policy has [" TS_POLICY_GROUP "] alone",
                 group);
            g_free(group);
            g_strfreev(groups);
            return;
        }
    }
    g_strfreev(groups);
    /* Keys in other languages, as Key[de], are listed too, as GLib keeps them: none is known. */
    names = g_key_file_get_keys(keys, TS_POLICY_GROUP, NULL, NULL);
    for (char **k = names; k != NULL && *k != NULL && p->error == NULL; k++) {
        char *key = quoted(*k), *text = NULL, *value_shown;
        ts_policy_item item;
        ts_policy_value value;

        if (!ts_policy_item_from_key(*k, &item)) {
            fail(p, path, FALSE, "“%s” isn't one of its keys", key);
        } else if (seen[item]) { /* GLib keeps each line, but would give the last one's value alone */
            fail(p, path, FALSE, "“%s” is set twice", key);
        } else {
            seen[item] = TRUE;
            text = g_key_file_get_value(keys, TS_POLICY_GROUP, *k, NULL);
            if (text != NULL && ts_policy_value_parse(g_strstrip(text), &value)) {
                p->policy.values[item] = value;
            } else {
                value_shown = quoted(text != NULL ? text : "");
                fail(p, path, FALSE, "“%s” is “%s”, not show, lock or hide", key, value_shown);
                g_free(value_shown);
            }
        }
        g_free(text);
        g_free(key);
    }
    g_strfreev(names);
}

TsPolicy *ts_policy_read(const char *path)
{
    TsPolicy *p = g_new0(TsPolicy, 1);
    GKeyFile *keys;
    GError *error = NULL;
    gsize len = 0;
    char *data;

    p->policy.state = TS_POLICY_NONE;
    data = read_contents(p, path, &len);
    if (data == NULL)
        return p;
    /* GLib would read a line only up to a NUL, as if the rest weren't there. */
    if (memchr(data, '\0', len) != NULL) {
        fail(p, path, FALSE, "it holds a NUL byte");
        g_free(data);
        return p;
    }
    keys = g_key_file_new();
    if (!g_key_file_load_from_data(keys, data, len, G_KEY_FILE_KEEP_TRANSLATIONS, &error)) {
        fail(p, path, FALSE, "%s", error->message);
        g_error_free(error);
    } else {
        take_values(p, path, keys);
    }
    if (p->error == NULL)
        p->policy.state = TS_POLICY_READ;
    g_key_file_unref(keys);
    g_free(data);
    return p;
}

void ts_policy_free(TsPolicy *policy)
{
    if (policy == NULL)
        return;
    g_free(policy->error);
    g_free(policy);
}

char *ts_policy_refusal(const TsPolicy *policy)
{
    if (policy->policy.state == TS_POLICY_FAILED)
        return g_strdup_printf("Tailspin locks what its policy can, as %s.", policy->error);
    return g_strdup("this computer's administrator doesn't allow it.");
}

const char *ts_policy_lock_reason(const TsPolicy *policy)
{
    if (policy->policy.state == TS_POLICY_FAILED)
        return "Locked, as Tailspin's policy file has a problem";
    return "Locked by this computer's administrator";
}

char *ts_policy_enforced_reason(const char *key)
{
    return g_strdup_printf("Set by tailscaled's system policy (%s)", key);
}

/* Whether tailscaled's policy sets the item, which Tailspin's doesn't hide. */
static gboolean daemon_shows(const TsPolicy *policy, const ts_daemon_policy *daemon,
                             ts_policy_item item, const ts_prefs *prefs)
{
    return daemon != NULL &&
           ts_policy_item_state(&policy->policy, daemon, item, prefs) == TS_ITEM_ENFORCED;
}

char *ts_policy_banner(const TsPolicy *policy, const ts_daemon_policy *daemon,
                       const ts_prefs *prefs)
{
    GString *text = g_string_new(NULL);
    gboolean locks = FALSE;

    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        locks = locks || policy->policy.values[i] == TS_POLICY_LOCK;
    if (policy->policy.state == TS_POLICY_FAILED)
        g_string_append_printf(text, "Tailspin locks what its policy can, as %s.", policy->error);
    else if (policy->policy.state == TS_POLICY_READ && locks)
        g_string_append(text, "This computer's administrator has locked some of Tailspin's controls.");
    if (daemon_shows(policy, daemon, TS_POLICY_LOG_OUT, prefs))
        g_string_append_printf(text, "%stailscaled's system policy keeps this device connected (%s), "
                                     "so it can't log out.",
                               text->len > 0 ? " " : "",
                               ts_daemon_policy_sets(daemon, TS_POLICY_LOG_OUT, prefs));
    if (daemon_shows(policy, daemon, TS_POLICY_EXIT_NODES, prefs))
        g_string_append_printf(text, "%stailscaled's system policy chooses the exit node (%s).",
                               text->len > 0 ? " " : "",
                               ts_daemon_policy_sets(daemon, TS_POLICY_EXIT_NODES, prefs));
    if (text->len == 0) {
        g_string_free(text, TRUE);
        return NULL;
    }
    return g_string_free(text, FALSE);
}
