/*
 * Reading the administrator's policy, src/ui/policy-file.c: missing,
 * unreadable and malformed policies among valid ones, in a folder of the
 * test's own, and what Tailspin says of them. Run as `policy`.
 */
#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "ui/policy-file.h"

static char *dir; /* the test's folder */

static char *path_of(const char *name)
{
    return g_build_filename(dir, name, NULL);
}

static void write_file(const char *path, const char *data, gssize len)
{
    GError *error = NULL;

    if (!g_file_set_contents(path, data, len, &error)) {
        fprintf(stderr, "policy: can't write %s: %s\n", path, error->message);
        exit(2);
    }
}

/* Reads a policy holding data, written as name. */
static TsPolicy *read_data(const char *name, const char *data, gssize len)
{
    char *path = path_of(name);
    TsPolicy *policy;

    write_file(path, data, len);
    policy = ts_policy_read(path);
    g_free(path);
    return policy;
}

/* Checks that the policy locks every item, and says why: "PATH" then what follows the name. */
static void check_failed(TsPolicy *policy, const char *name, const char *after_name)
{
    char *path = path_of(name);
    char *want = g_strconcat(path, after_name, NULL);

    CHECK(policy->policy.state == TS_POLICY_FAILED);
    CHECK_STR(policy->error, want);
    CHECK(policy->error == NULL || g_utf8_validate(policy->error, -1, NULL));
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        CHECK(ts_policy_get(&policy->policy, (ts_policy_item)i) == TS_POLICY_LOCK);
    g_free(want);
    g_free(path);
}

/* Checks a malformed policy, written as name with data, says it isn't valid: why. */
static void check_invalid(const char *name, const char *data, gssize len, const char *why)
{
    TsPolicy *policy = read_data(name, data, len);
    char *after = g_strconcat(" isn't a valid policy: ", why, NULL);

    check_failed(policy, name, after);
    g_free(after);
    ts_policy_free(policy);
}

static void check_values(const TsPolicy *policy, const ts_policy_value *values)
{
    CHECK(policy->policy.state == TS_POLICY_READ && policy->error == NULL);
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        CHECK(ts_policy_get(&policy->policy, (ts_policy_item)i) == values[i]);
}

/* Checks that nothing is at path: no policy, nothing locked or hidden, nothing to say. */
static void check_none(const char *path)
{
    TsPolicy *policy = ts_policy_read(path);

    CHECK(policy->policy.state == TS_POLICY_NONE && policy->error == NULL);
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        CHECK(ts_policy_allows(&policy->policy, (ts_policy_item)i));
    ts_policy_free(policy);
}

static void test_missing(void)
{
    char *path = path_of("nowhere.ini");
    char *absent = path_of("absent/deeper/policy.ini");
    char *folder = path_of("empty-folder");
    char *folder_link = path_of("folder-link");
    char *in_link = g_build_filename(folder_link, "policy.ini", NULL);
    char *file = path_of("plain");
    char *under_file = g_build_filename(file, "policy.ini", NULL);
    char *gone = path_of("gone");
    char *under_gone = g_build_filename(gone, "policy.ini", NULL);
    char *after;
    TsPolicy *policy;

    /* Nothing there, nor the folders on the way, nor in a folder through a link. */
    check_none(path);
    check_none(absent);
    CHECK(g_mkdir(folder, 0700) == 0);
    CHECK(symlink("empty-folder", folder_link) == 0);
    check_none(in_link);
    ts_policy_free(NULL);
    /* What's in the way is a mistake that would lift the locks: a file where the folder should
     * be, as when the policy was written to /etc/tailspin, and a link to a folder that isn't
     * there, as before a disk is mounted. */
    write_file(file, "[Policy]\nLogOut=lock\n", -1);
    policy = ts_policy_read(under_file);
    after = g_strdup_printf(" couldn't be read: %s isn't a folder", file);
    check_failed(policy, "plain/policy.ini", after);
    g_free(after);
    ts_policy_free(policy);
    CHECK(symlink("unmounted", gone) == 0);
    policy = ts_policy_read(under_gone);
    after = g_strdup_printf(" couldn't be read: %s is a link to a folder that isn't there", gone);
    check_failed(policy, "gone/policy.ini", after);
    g_free(after);
    ts_policy_free(policy);
    g_free(under_gone);
    g_free(gone);
    g_free(under_file);
    g_free(file);
    g_free(in_link);
    g_free(folder_link);
    g_free(folder);
    g_free(absent);
    g_free(path);
}

static void test_valid(void)
{
    const ts_policy_value none[TS_POLICY_N_ITEMS] = {TS_POLICY_SHOW};
    const ts_policy_value all[TS_POLICY_N_ITEMS] = {
        [TS_POLICY_EXIT_NODES] = TS_POLICY_LOCK, [TS_POLICY_ACCOUNTS] = TS_POLICY_HIDE,
        [TS_POLICY_LOG_OUT] = TS_POLICY_LOCK,    [TS_POLICY_ADMIN_CONSOLE] = TS_POLICY_HIDE,
        [TS_POLICY_TAILDROP] = TS_POLICY_LOCK,   [TS_POLICY_RUN_EXIT_NODE] = TS_POLICY_HIDE,
        [TS_POLICY_OFFER_ROUTES] = TS_POLICY_LOCK,
        [TS_POLICY_LAN_ACCESS] = TS_POLICY_SHOW, [TS_POLICY_SUBNET_ROUTES] = TS_POLICY_LOCK,
        [TS_POLICY_TAILSCALE_DNS] = TS_POLICY_HIDE, [TS_POLICY_TRUSTED_NETWORKS] = TS_POLICY_LOCK,
        [TS_POLICY_SERVE] = TS_POLICY_LOCK, [TS_POLICY_FUNNEL] = TS_POLICY_HIDE,
        [TS_POLICY_SSH] = TS_POLICY_LOCK,
        [TS_POLICY_TAILDRIVE] = TS_POLICY_LOCK,
    };
    const ts_policy_value some[TS_POLICY_N_ITEMS] = {[TS_POLICY_TAILDROP] = TS_POLICY_HIDE};
    char *target = path_of("target.ini");
    char *link = path_of("link.ini");
    GString *big = g_string_new("[Policy]\nTaildrop=hide\n");
    TsPolicy *policy;

    /* An empty group: read, and nothing locked or hidden. */
    policy = read_data("group.ini", "[Policy]\n", -1);
    check_values(policy, none);
    ts_policy_free(policy);

    /* Every key, with comments, spaces around values, and lines that end in CR LF. */
    policy = read_data("all.ini",
                       "# Set by the administrator.\r\n"
                       "[Policy]\r\n"
                       "ExitNodesPicker=lock\r\n"
                       "Accounts = hide\n"
                       "LogOut=\tlock\t\n"
                       "AdminConsole=hide\n"
                       "\n"
                       "# Taildrop's sends and saves.\n"
                       "Taildrop=lock  \n"
                       "RunExitNode=hide\n"
                       "OfferRoutes=lock\n"
                       "LocalNetworkAccess=show\n"
                       "SubnetRoutes=lock\n"
                       "TailscaleDNS=hide\n"
                       "TrustedNetworks=lock\n"
                       "Serve=lock\n"
                       "Funnel=hide\n"
                       "SSH=lock\n"
                       "Taildrive=lock\n",
                       -1);
    check_values(policy, all);
    ts_policy_free(policy);

    /* Through a link, and the group given twice, as GLib merges them. */
    write_file(target, "[Policy]\nTaildrop=hide\n[Policy]\n", -1);
    CHECK(symlink(target, link) == 0);
    policy = ts_policy_read(link);
    check_values(policy, some);
    ts_policy_free(policy);

    /* 64 KiB is read. */
    while (big->len < 64 * 1024)
        g_string_append_c(big, '#');
    g_string_truncate(big, 64 * 1024 - 1);
    g_string_append_c(big, '\n');
    policy = read_data("big.ini", big->str, (gssize)big->len);
    check_values(policy, some);
    ts_policy_free(policy);
    g_string_free(big, TRUE);
    g_free(link);
    g_free(target);
}

static void test_unreadable(void)
{
    char *path = path_of("unreadable.ini");
    char *folder = path_of("folder.ini");
    char *fifo = path_of("fifo.ini");
    char *dangling = path_of("dangling.ini");
    char *loop = path_of("loop.ini");
    char *large = g_malloc(64 * 1024 + 2);
    TsPolicy *policy;

    /* No permission: as root may read it all the same, only when not root. */
    write_file(path, "[Policy]\n", -1);
    CHECK(g_chmod(path, 0) == 0);
    if (geteuid() != 0) {
        char *after = g_strconcat(" couldn't be read: ", g_strerror(EACCES), NULL);

        policy = ts_policy_read(path);
        check_failed(policy, "unreadable.ini", after);
        ts_policy_free(policy);
        g_free(after);
    }
    /* Not a regular file: a folder, a named pipe nobody writes to, which mustn't hold
     * Tailspin up. */
    CHECK(g_mkdir(folder, 0700) == 0);
    policy = ts_policy_read(folder);
    check_failed(policy, "folder.ini", " couldn't be read: it isn't a regular file");
    ts_policy_free(policy);
    CHECK(mkfifo(fifo, 0600) == 0);
    policy = ts_policy_read(fifo);
    check_failed(policy, "fifo.ini", " couldn't be read: it isn't a regular file");
    ts_policy_free(policy);
    /* A link to nothing, as a typo in its target leaves it, is there, so it locks. */
    CHECK(symlink("nothing.ini", dangling) == 0);
    policy = ts_policy_read(dangling);
    check_failed(policy, "dangling.ini", " couldn't be read: it's a link to a file that isn't there");
    ts_policy_free(policy);
    CHECK(symlink("loop.ini", loop) == 0);
    policy = ts_policy_read(loop);
    {
        char *after = g_strconcat(" couldn't be read: ", g_strerror(ELOOP), NULL);
        check_failed(policy, "loop.ini", after);
        g_free(after);
    }
    ts_policy_free(policy);
    /* Over 64 KiB. */
    memset(large, '#', 64 * 1024 + 1);
    large[64 * 1024] = '\n';
    policy = read_data("large.ini", large, 64 * 1024 + 1);
    check_failed(policy, "large.ini", " couldn't be read: it's larger than 64 KiB");
    ts_policy_free(policy);
    g_free(large);
    g_free(loop);
    g_free(dangling);
    g_free(fifo);
    g_free(folder);
    g_free(path);
}

/* Checks a policy GLib can't read says so in a message that's valid UTF-8, begins with start and
 * ends with end, and is cut short in its middle to 200 characters after the file's name. */
static void check_parse_error(const char *name, const char *data, const char *start,
                              const char *end)
{
    TsPolicy *policy = read_data(name, data, -1);
    char *path = path_of(name);
    char *prefix = g_strconcat(path, " isn't a valid policy: ", NULL);
    const char *why = policy->error != NULL && g_str_has_prefix(policy->error, prefix)
                          ? policy->error + strlen(prefix)
                          : NULL;

    CHECK(policy->policy.state == TS_POLICY_FAILED && why != NULL);
    CHECK(policy->error == NULL || g_utf8_validate(policy->error, -1, NULL));
    CHECK(why != NULL && g_str_has_prefix(why, start) && g_str_has_suffix(why, end));
    CHECK(why != NULL && g_utf8_strlen(why, -1) <= 201);
    if (why == NULL || !g_str_has_prefix(why, start) || !g_str_has_suffix(why, end))
        fprintf(stderr, "policy: %s says \"%s\"\n", name, policy->error);
    g_free(prefix);
    g_free(path);
    ts_policy_free(policy);
}

static void test_malformed(void)
{
    char *long_line, *xs;
    GString *long_key = g_string_new("[Policy]\n");

    check_invalid("text.ini", "LogOut=lock\n", -1, "Key file does not start with a group");
    /* Without its group, as a write cut short may leave it, it would lock nothing. */
    check_invalid("empty.ini", "", 0, "it has no [Policy] group");
    check_invalid("comments.ini", "# Nothing is locked here.\n\n", -1, "it has no [Policy] group");
    check_invalid("line.ini", "[Policy]\nExitNodesPicker\n", -1,
                  "Key file contains line “ExitNodesPicker” which is not a key-value pair, group, "
                  "or comment");
    check_invalid("group.ini", "[Policy]\nTaildrop=hide\n[Polcy]\nLogOut=lock\n", -1,
                  "it has a group [Polcy]; a policy has [Policy] alone");
    check_invalid("settings.ini", "[General]\nTrayIcon=false\n", -1,
                  "it has a group [General]; a policy has [Policy] alone");
    /* A typo in a key would lift its lock: it locks everything instead. */
    check_invalid("key.ini", "[Policy]\nAdminConsol=hide\n", -1, "“AdminConsol” isn't one of its keys");
    check_invalid("case.ini", "[Policy]\nlogout=lock\n", -1, "“logout” isn't one of its keys");
    /* tailscaled's own settings go in tailscaled's policy. */
    check_invalid("tailscaled.ini", "[Policy]\nUseTailscaleDNSSettings=always\n", -1,
                  "“UseTailscaleDNSSettings” isn't one of its keys");
    /* A key in another language, which GLib would otherwise leave out. */
    check_invalid("locale.ini", "[Policy]\nLogOut[de]=lock\n", -1, "“LogOut[de]” isn't one of its keys");
    /* Twice, as the second would quietly win. */
    check_invalid("twice.ini", "[Policy]\nLogOut=lock\nTaildrop=hide\nLogOut=show\n", -1,
                  "“LogOut” is set twice");
    check_invalid("value.ini", "[Policy]\nTaildrop=Hide\n", -1, "“Taildrop” is “Hide”, not show, lock or hide");
    check_invalid("tailscale-value.ini", "[Policy]\nRunExitNode=never\n", -1,
                  "“RunExitNode” is “never”, not show, lock or hide");
    check_invalid("empty-value.ini", "[Policy]\nAccounts=\n", -1, "“Accounts” is “”, not show, lock or hide");
    check_invalid("escaped.ini", "[Policy]\nAccounts=\\slock\n", -1,
                  "“Accounts” is “\\slock”, not show, lock or hide");
    /* GLib would read a line only up to a NUL. */
    check_invalid("nul.ini", "[Policy]\nLogOut=lo\0ck\n", 22, "it holds a NUL byte");
    /* What it quotes is valid UTF-8, and cut short. */
    check_invalid("utf8.ini", "[Policy]\nTaildrop=\xff\n", -1, "“Taildrop” is “\xef\xbf\xbd”, not show, lock or hide");
    g_string_append(long_key, "ExitNodesPickerExitNodesPickerExitNodesPickerExitNodesPicker=lock\n");
    check_invalid("long.ini", long_key->str, -1,
                  "“ExitNodesPickerExitNodesPickerExitNodesP…” isn't one of its keys");
    g_string_free(long_key, TRUE);
    /* GLib quotes the file's bytes as they are, which needn't be UTF-8, as D-Bus and the window
     * need the message to be; and a whole line, however long. */
    check_parse_error("bad-key.ini", "[Policy]\n\xff]=lock\n", "Invalid key name: \xef\xbf\xbd]", "]");
    check_parse_error("bad-locale.ini", "[Policy]\nLogOut[\xff]=lock\n",
                      "Invalid key name: LogOut[\xef\xbf\xbd]", "]");
    check_parse_error("bad-group.ini", "[\xff\x01]\nLogOut=lock\n", "Invalid group name: \xef\xbf\xbd",
                      "\x01");
    check_invalid("odd-group.ini", "[\xff]\nLogOut=lock\n", -1,
                  "it has a group [\xef\xbf\xbd]; a policy has [Policy] alone");
    xs = g_strnfill(3000, 'x');
    long_line = g_strdup_printf("[Policy]\n%s\n", xs);
    check_parse_error("long-line.ini", long_line, "Key file contains line “xxxx",
                      "xxxx” which is not a key-value pair, group, or comment");
    g_free(long_line);
    g_free(xs);
}

static void test_texts(void)
{
    TsPolicy none = {{TS_POLICY_NONE, {0}}, NULL};
    TsPolicy read = {{TS_POLICY_READ, {[TS_POLICY_TAILDROP] = TS_POLICY_HIDE}}, NULL};
    TsPolicy locks = {{TS_POLICY_READ, {[TS_POLICY_SUBNET_ROUTES] = TS_POLICY_LOCK}}, NULL};
    TsPolicy failed = {{TS_POLICY_FAILED, {0}}, (char *)"/etc/tailspin/policy.ini couldn't be read: "
                                                       "Permission denied"};
    char *text;

    text = ts_policy_refusal(&locks);
    CHECK_STR(text, "this computer's administrator doesn't allow it.");
    g_free(text);
    text = ts_policy_refusal(&failed);
    CHECK_STR(text, "Tailspin locks what its policy can, as /etc/tailspin/policy.ini couldn't be "
                    "read: Permission denied.");
    g_free(text);
    CHECK_STR(ts_policy_lock_reason(&locks), "Locked by this computer's administrator");
    CHECK_STR(ts_policy_lock_reason(&failed), "Locked, as Tailspin's policy file has a problem");
    text = ts_policy_enforced_reason(TS_POLICY_TAILSCALE_DNS, "UseTailscaleDNSSettings");
    CHECK_STR(text, "Set by tailscaled's system policy (UseTailscaleDNSSettings)");
    g_free(text);
    text = ts_policy_enforced_reason(TS_POLICY_EXIT_NODES, "ExitNodeIP");
    CHECK_STR(text, "Chosen by tailscaled's system policy (ExitNodeIP)");
    g_free(text);
    text = ts_policy_enforced_reason(TS_POLICY_LOG_OUT, "AlwaysOn.Enabled");
    CHECK_STR(text, "tailscaled's system policy keeps this device connected (AlwaysOn.Enabled)");
    g_free(text);

    /* The banner names the file and what's wrong with it; locks say why where they are. */
    CHECK(ts_policy_banner(&none) == NULL);
    CHECK(ts_policy_banner(&read) == NULL);
    CHECK(ts_policy_banner(&locks) == NULL);
    text = ts_policy_banner(&failed);
    CHECK_STR(text, "Tailspin locks what its policy can, as /etc/tailspin/policy.ini couldn't be "
                    "read: Permission denied.");
    g_free(text);
}

int main(void)
{
    GError *error = NULL;

    setvbuf(stdout, NULL, _IOLBF, 0);
    /* The tests' build never reads the real one. */
    CHECK(!g_str_has_prefix(ts_policy_file_path(), "/etc/"));
    CHECK(g_path_is_absolute(ts_policy_file_path()));
    dir = g_dir_make_tmp("tailspin-policy-XXXXXX", &error);
    if (dir == NULL) {
        fprintf(stderr, "policy: can't make a folder: %s\n", error->message);
        return 2;
    }
    test_missing();
    test_valid();
    test_unreadable();
    test_malformed();
    test_texts();
    /* Leaves nothing behind: what it made, and the folder. */
    {
        GDir *d = g_dir_open(dir, 0, NULL);
        const char *name;

        while (d != NULL && (name = g_dir_read_name(d)) != NULL) {
            char *path = path_of(name);

            if (g_remove(path) != 0)
                g_rmdir(path);
            g_free(path);
        }
        if (d != NULL)
            g_dir_close(d);
        g_rmdir(dir);
    }
    g_free(dir);
    return check_report("policy");
}
