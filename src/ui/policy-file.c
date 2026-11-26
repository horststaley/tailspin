#include "ui/policy-file.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gi18n.h>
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
/* The most of GLib's own message on a file it can't read as a key file, which may quote a line. */
#define MAX_PARSE_ERROR 200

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
    p->error = g_strdup_printf(unreadable ? _("%s couldn't be read: %s") : _("%s isn't a valid policy: %s"),
                               shown, reason);
    g_free(reason);
    g_free(shown);
}

/*
 * After opening path failed with err: whether nothing is there, the file nor a
 * folder on the way to it, which is no policy. Anything else in the way fails
 * p, as a mistake in setting the policy up would otherwise lift its locks: a
 * link to a file that isn't there, a file where a folder should be, or a link
 * to a folder that isn't there.
 */
static gboolean nothing_there(TsPolicy *p, const char *path, int err)
{
    char *at = g_strdup(path), *shown;
    gboolean none = FALSE;
    struct stat st, target;

    if (err != ENOENT && err != ENOTDIR) {
        fail(p, path, TRUE, "%s", g_strerror(err));
        g_free(at);
        return FALSE;
    }
    /* Up from the file to the first thing that's there. */
    while (lstat(at, &st) != 0) {
        char *up;

        if (errno != ENOENT && errno != ENOTDIR) {
            fail(p, path, TRUE, "%s", g_strerror(errno));
            g_free(at);
            return FALSE;
        }
        up = g_path_get_dirname(at);
        if (strcmp(up, at) == 0) { /* not even the root: nothing */
            g_free(up);
            g_free(at);
            return TRUE;
        }
        g_free(at);
        at = up;
    }
    shown = g_filename_display_name(at);
    if (strcmp(at, path) == 0 && S_ISLNK(st.st_mode))
        fail(p, path, TRUE, "%s", _("it's a link to a file that isn't there"));
    else if (strcmp(at, path) == 0) /* there now: it came after the open */
        fail(p, path, TRUE, "%s", g_strerror(err));
    else if (S_ISDIR(st.st_mode) ||
             (S_ISLNK(st.st_mode) && stat(at, &target) == 0 && S_ISDIR(target.st_mode)))
        none = TRUE; /* the folder's there, and what's below it isn't */
    else if (S_ISLNK(st.st_mode) && stat(at, &target) != 0)
        fail(p, path, TRUE, _("%s is a link to a folder that isn't there"), shown);
    else
        fail(p, path, TRUE, _("%s isn't a folder"), shown);
    g_free(shown);
    g_free(at);
    return none;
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

    if (fd < 0) {
        nothing_there(p, path, errno); /* no policy, or it fails p */
        return NULL;
    }
    if (fstat(fd, &st) != 0)
        fail(p, path, TRUE, "%s", g_strerror(errno));
    else if (!S_ISREG(st.st_mode))
        fail(p, path, TRUE, "%s", _("it isn't a regular file"));
    else if (st.st_size > MAX_BYTES)
        fail(p, path, TRUE, _("it's larger than %d KiB"), MAX_BYTES / 1024);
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
        fail(p, path, TRUE, _("it's larger than %d KiB"), MAX_BYTES / 1024);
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

/* GLib's message on a file it can't read as a key file, as a message shows it: valid UTF-8, as
 * GLib quotes the file's bytes as they are, and cut short in its middle, so that its end, which
 * says what's wrong with a line it quotes whole, stays. */
static char *parse_error(const char *message)
{
    char *valid = g_utf8_make_valid(message, -1);
    glong n = g_utf8_strlen(valid, -1);
    char *head, *tail, *shown;

    if (n <= MAX_PARSE_ERROR)
        return valid;
    head = g_utf8_substring(valid, 0, MAX_PARSE_ERROR / 2);
    tail = g_utf8_substring(valid, n - MAX_PARSE_ERROR / 2, n);
    shown = g_strconcat(head, "…", tail, NULL);
    g_free(head);
    g_free(tail);
    g_free(valid);
    return shown;
}

/* Takes the [Policy] group's values from keys, or fails p. */
static void take_values(TsPolicy *p, const char *path, GKeyFile *keys)
{
    gboolean seen[TS_POLICY_N_ITEMS] = {FALSE};
    char **groups = g_key_file_get_groups(keys, NULL);
    char **names;

    /* Empty, or comments alone, as a write cut short may leave it: not a policy that locks nothing. */
    if (groups[0] == NULL)
        /* Translators: %s is the policy file's group, Policy, which stays as it is. */
        fail(p, path, FALSE, _("it has no [%s] group"), TS_POLICY_GROUP);
    for (char **g = groups; *g != NULL; g++) {
        if (strcmp(*g, TS_POLICY_GROUP) != 0) {
            char *group = quoted(*g);

            /* Translators: a group's name, then the policy file's own, Policy. */
            fail(p, path, FALSE, _("it has a group [%s]; a policy has [%s] alone"), group,
                 TS_POLICY_GROUP);
            g_free(group);
            g_strfreev(groups);
            return;
        }
    }
    g_strfreev(groups);
    if (p->error != NULL)
        return;
    /* Keys in other languages, as Key[de], are listed too, as GLib keeps them: none is known. */
    names = g_key_file_get_keys(keys, TS_POLICY_GROUP, NULL, NULL);
    for (char **k = names; k != NULL && *k != NULL && p->error == NULL; k++) {
        char *key = quoted(*k), *text = NULL, *value_shown;
        ts_policy_item item;
        ts_policy_value value;

        if (!ts_policy_item_from_key(*k, &item)) {
            fail(p, path, FALSE, _("“%s” isn't one of its keys"), key);
        } else if (seen[item]) { /* GLib keeps each line, but would give the last one's value alone */
            fail(p, path, FALSE, _("“%s” is set twice"), key);
        } else {
            seen[item] = TRUE;
            text = g_key_file_get_value(keys, TS_POLICY_GROUP, *k, NULL);
            if (text != NULL && ts_policy_value_parse(g_strstrip(text), &value)) {
                p->policy.values[item] = value;
            } else {
                value_shown = quoted(text != NULL ? text : "");
                /* Translators: show, lock and hide are the values a policy takes, as they are. */
                fail(p, path, FALSE, _("“%s” is “%s”, not show, lock or hide"), key, value_shown);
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
        fail(p, path, FALSE, "%s", _("it holds a NUL byte"));
        g_free(data);
        return p;
    }
    keys = g_key_file_new();
    if (!g_key_file_load_from_data(keys, data, len, G_KEY_FILE_KEEP_TRANSLATIONS, &error)) {
        char *why = parse_error(error->message);

        fail(p, path, FALSE, "%s", why);
        g_free(why);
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
    char *failed = ts_policy_banner(policy);

    return failed != NULL ? failed : g_strdup(_("this computer's administrator doesn't allow it."));
}

const char *ts_policy_lock_reason(const TsPolicy *policy)
{
    if (policy->policy.state == TS_POLICY_FAILED)
        return _("Locked, as Tailspin's policy file has a problem");
    return _("Locked by this computer's administrator");
}

char *ts_policy_enforced_reason(ts_policy_item item, const char *key)
{
    switch (item) {
    case TS_POLICY_EXIT_NODES:
        return g_strdup_printf(_("Chosen by tailscaled's system policy (%s)"), key);
    case TS_POLICY_LOG_OUT:
        return g_strdup_printf(_("tailscaled's system policy keeps this device connected (%s)"), key);
    default:
        return g_strdup_printf(_("Set by tailscaled's system policy (%s)"), key);
    }
}

char *ts_policy_banner(const TsPolicy *policy)
{
    if (policy->policy.state != TS_POLICY_FAILED)
        return NULL;
    return g_strdup_printf(_("Tailspin locks what its policy can, as %s."), policy->error);
}
