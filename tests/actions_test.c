/*
 * Tailspin's actions against the fake LocalAPI: run directly; holding an
 * application while they run; on D-Bus, on a bus of the test's own, as
 * GApplication offers them and as the command line hands them over, with the
 * test standing in for the Tailspin running; from Tailspin's command line,
 * alone or handed over; and from the desktop file; and that Tailspin's
 * screenshot mode runs against the fake alone.
 * Run as `actions PYTHON FAKE_SCRIPT DBUS_CONFIG TAILSPIN DESKTOP_FILE`.
 */
#include <arpa/inet.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bus.h"
#include "check.h"
#include "core/fields.h"
#include "core/json.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "fake.h"
#include "portal.h"
#include "ui/accounts.h"
#include "ui/actions.h"
#include "ui/client.h"
#include "ui/command-line.h"
#include "ui/policy-file.h"

#define APP_ID "io.github.horststaley.Tailspin"
/* Longer than an action can take, each of its requests waiting out its timeout, so that what
 * a wait was for has always come once it's over. */
#define WAIT_SECONDS 90

static gboolean timed_out;

static gboolean on_wait_timeout(gpointer data)
{
    (void)data;
    timed_out = TRUE;
    return G_SOURCE_REMOVE;
}

/* Runs the main loop until *flag is set, or for WAIT_SECONDS; returns *flag. */
static gboolean wait_for(const gboolean *flag)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add_seconds(WAIT_SECONDS, on_wait_timeout, NULL);
    while (!*flag && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
    return *flag;
}

static void scenario(const fake_daemon *fake, const char *json)
{
    CHECK(fake_control(fake, "POST", "/fake/scenario", json) == 200);
}

/* Sends the fake a LocalAPI request, as another client of tailscaled would. */
static void send_fake(const fake_daemon *fake, const char *method, const char *path,
                      const char *body)
{
    int status = fake_control(fake, method, path, body);

    CHECK(status == 200 || status == 204);
}

static ts_prefs read_prefs(const fake_daemon *fake)
{
    ts_prefs prefs = {0};
    char *body = NULL;

    CHECK(fake_control_body(fake, "GET", "/localapi/v0/prefs", NULL, &body) == 200 && body != NULL &&
          ts_prefs_parse(body, strlen(body), &prefs));
    free(body);
    return prefs;
}

static gboolean wants_running(const fake_daemon *fake)
{
    ts_prefs prefs = read_prefs(fake);
    gboolean running = prefs.want_running;

    ts_prefs_clear(&prefs);
    return running;
}

/* Checks the exit node in use, and the one tailscaled remembers to turn back on. */
#define CHECK_EXIT_NODE(fake, id, prior)                                                        \
    do {                                                                                       \
        ts_prefs check_prefs_ = read_prefs(fake);                                              \
        CHECK_STR(check_prefs_.exit_node_id, id);                                              \
        CHECK_STR(check_prefs_.exit_node_prior, prior);                                        \
        ts_prefs_clear(&check_prefs_);                                                         \
    } while (0)

/* Checks how tailscaled chooses the exit node itself: "any", or "" while it doesn't. */
#define CHECK_AUTO(fake, how)                                                                   \
    do {                                                                                       \
        ts_prefs check_prefs_ = read_prefs(fake);                                              \
        CHECK_STR(check_prefs_.auto_exit_node, how);                                           \
        ts_prefs_clear(&check_prefs_);                                                         \
    } while (0)

static char *current_account(const fake_daemon *fake)
{
    ts_profile profile = {0};
    char *body = NULL, *id = NULL;

    if (fake_control_body(fake, "GET", "/localapi/v0/profiles/current", NULL, &body) == 200 &&
        body != NULL && ts_profile_parse(body, strlen(body), &profile)) {
        id = g_strdup(profile.id);
        ts_profile_clear(&profile);
    }
    free(body);
    return id;
}

#define CHECK_ACCOUNT(fake, expected)                                                           \
    do {                                                                                       \
        char *check_account_ = current_account(fake);                                          \
        CHECK_STR(check_account_, expected);                                                   \
        g_free(check_account_);                                                                \
    } while (0)

/* How many requests with this method the fake had since its scenario was set,
 * with this path, or any but GET with path NULL. */
static int count_requests(const fake_daemon *fake, const char *method, const char *path)
{
    char *body = NULL;
    ts_json_doc doc;
    int n = 0;

    CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200 && body != NULL &&
          ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK);
    if (body == NULL)
        return -1;
    for (size_t k = 0, i = ts_json_first(&doc, 0); k < ts_json_count(&doc, 0);
         k++, i = ts_json_skip(&doc, i)) {
        char *m = NULL, *p = NULL;

        if (ts_field_string(&doc, i, "method", &m) && ts_field_string(&doc, i, "path", &p) &&
            (method != NULL ? strcmp(m, method) == 0 : strcmp(m, "GET") != 0) &&
            (path == NULL || strcmp(p, path) == 0))
            n++;
        free(m);
        free(p);
    }
    ts_json_free(&doc);
    free(body);
    return n;
}

/* The last request the fake had that changes something, as "METHOD PATH BODY", or "". */
static char *last_change(const fake_daemon *fake)
{
    char *body = NULL, *last = g_strdup("");
    ts_json_doc doc;

    if (fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        for (size_t k = 0, i = ts_json_first(&doc, 0); k < ts_json_count(&doc, 0);
             k++, i = ts_json_skip(&doc, i)) {
            char *m = NULL, *p = NULL, *b = NULL;

            if (ts_field_string(&doc, i, "method", &m) && ts_field_string(&doc, i, "path", &p) &&
                ts_field_string(&doc, i, "body", &b) && strcmp(m, "GET") != 0) {
                g_free(last);
                last = g_strdup_printf("%s %s %s", m, p, b);
            }
            free(m);
            free(p);
            free(b);
        }
        ts_json_free(&doc);
    }
    free(body);
    return last;
}

#define CHECK_LAST_CHANGE(fake, expected)                                                       \
    do {                                                                                       \
        char *check_change_ = last_change(fake);                                               \
        CHECK_STR(check_change_, expected);                                                    \
        g_free(check_change_);                                                                 \
    } while (0)

/* The order the fake had the requests in that change something, as "METHOD PATH;". */
static char *changes_made(const fake_daemon *fake)
{
    GString *text = g_string_new(NULL);
    char *body = NULL;
    ts_json_doc doc;

    if (fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        for (size_t k = 0, i = ts_json_first(&doc, 0); k < ts_json_count(&doc, 0);
             k++, i = ts_json_skip(&doc, i)) {
            char *m = NULL, *p = NULL;

            if (ts_field_string(&doc, i, "method", &m) && ts_field_string(&doc, i, "path", &p) &&
                strcmp(m, "GET") != 0)
                g_string_append_printf(text, "%s %s;", m, p);
            free(m);
            free(p);
        }
        ts_json_free(&doc);
    }
    free(body);
    return g_string_free(text, FALSE);
}

/* ---- The administrator's policy, at the tests' path ---- */

/* Writes the policy every Tailspin of the test reads, the test's own actions too. */
static void set_policy(const char *contents)
{
    char *dir = g_path_get_dirname(ts_policy_file_path());
    GError *error = NULL;

    g_mkdir_with_parents(dir, 0755);
    if (!g_file_set_contents(ts_policy_file_path(), contents, -1, &error)) {
        fprintf(stderr, "actions: can't write the policy: %s\n", error->message);
        g_error_free(error);
        CHECK(FALSE);
    }
    g_free(dir);
}

/* Takes the policy away: as there's none. */
static void clear_policy(void)
{
    if (g_remove(ts_policy_file_path()) != 0)
        g_rmdir(ts_policy_file_path());
}

/* What an action refused by a policy that can't be read says after what failed. */
static char *refused_by_invalid(const char *why)
{
    return g_strdup_printf("Tailspin locks what its policy can, as %s isn't a valid policy: %s.",
                           ts_policy_file_path(), why);
}

#define REFUSED "this computer's administrator doesn't allow it."

/* ---- The actions, run directly ---- */

/* What the actions' signals said, in order, and what the last "done" passed on of the one asking. */
typedef struct {
    GString *said;
    guint done;
    gboolean has_platform_data, reports; /* the last asked by one who says why it failed itself */
} Watch;

static void on_started(TsActions *actions, int action, GVariant *platform_data, gpointer data)
{
    (void)actions;
    (void)platform_data;
    g_string_append_printf(((Watch *)data)->said, "started %s;", ts_action_get_name(action));
}

static void on_sent(TsActions *actions, int action, gpointer data)
{
    (void)actions;
    g_string_append_printf(((Watch *)data)->said, "sent %s;", ts_action_get_name(action));
}

static void on_done(TsActions *actions, int action, gboolean sent, const GError *error,
                    GVariant *platform_data, gpointer data)
{
    Watch *w = data;

    (void)actions;
    g_string_append_printf(w->said, "done %s%s%s;", ts_action_get_name(action), sent ? " sent" : "",
                           error != NULL ? " failed" : "");
    w->done++;
    w->has_platform_data = platform_data != NULL;
    w->reports = FALSE;
    if (platform_data != NULL)
        CHECK(g_variant_lookup(platform_data, "reports-failures", "b", &w->reports));
}

static void watch(Watch *w, TsActions *actions)
{
    memset(w, 0, sizeof *w);
    w->said = g_string_new(NULL);
    g_signal_connect(actions, "started", G_CALLBACK(on_started), w);
    g_signal_connect(actions, "sent", G_CALLBACK(on_sent), w);
    g_signal_connect(actions, "done", G_CALLBACK(on_done), w);
}

static void unwatch(Watch *w, TsActions *actions)
{
    g_signal_handlers_disconnect_by_data(actions, w);
    g_string_free(w->said, TRUE);
}

/* Checks what the signals said since this was last called. */
#define CHECK_SAID(w, expected)                                                                 \
    do {                                                                                       \
        CHECK_STR((w)->said->str, expected);                                                   \
        g_string_truncate((w)->said, 0);                                                       \
    } while (0)

typedef struct {
    gboolean done;
    GError *error;
} Ran;

static void on_ran(GObject *source, GAsyncResult *result, gpointer data)
{
    Ran *r = data;

    ts_actions_run_finish(TS_ACTIONS(source), result, &r->error);
    r->done = TRUE;
}

/* Runs the action and waits for it: NULL if it went through, else why not. */
static GError *run(TsActions *actions, ts_action action, const char *target)
{
    Ran r = {FALSE, NULL};

    ts_actions_run(actions, action, target, on_ran, &r);
    CHECK(wait_for(&r.done));
    return r.error;
}

/* Runs the action; checks it went through. */
static void run_ok(TsActions *actions, ts_action action, const char *target)
{
    GError *error = run(actions, action, target);

    if (error != NULL)
        fprintf(stderr, "actions: %s %s failed: %s\n", ts_action_get_name(action),
                target != NULL ? target : "", error->message);
    CHECK(error == NULL);
    g_clear_error(&error);
}

/* Runs the action; checks it failed with code and, unless it's NULL, this message. */
static void run_fails(TsActions *actions, ts_action action, const char *target, int code,
                      const char *message)
{
    GError *error = run(actions, action, target);

    CHECK(g_error_matches(error, TS_ACTIONS_ERROR, code));
    if (message != NULL)
        CHECK_STR(error != NULL ? error->message : NULL, message);
    g_clear_error(&error);
}

/* An address nothing listens at: a port the kernel just gave, and took back. */
static ts_localapi_addr closed_address(void)
{
    struct sockaddr_in sin = {0};
    socklen_t len = sizeof sin;
    ts_localapi_addr addr;
    char spec[64];
    int s = socket(AF_INET, SOCK_STREAM, 0);

    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(s >= 0 && bind(s, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(s, (struct sockaddr *)&sin, &len) == 0);
    close(s);
    g_snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", ntohs(sin.sin_port));
    CHECK(ts_localapi_addr_parse(spec, &addr));
    return addr;
}

static void test_names(void)
{
    static const char *const names[TS_N_ACTIONS] = {
        "connect", "disconnect", "use-exit-node", "exit-node", "stop-using-exit-node",
        "switch-account",
    };
    ts_action action;

    for (int i = 0; i < TS_N_ACTIONS; i++) {
        CHECK_STR(ts_action_get_name((ts_action)i), names[i]);
        CHECK(ts_action_from_name(names[i], &action) && action == (ts_action)i);
        CHECK(!ts_action_takes_target((ts_action)i) ==
              (i != TS_ACTION_EXIT_NODE && i != TS_ACTION_SWITCH_ACCOUNT));
    }
    CHECK(!ts_action_from_name("quit", &action) && !ts_action_from_name("", &action));
    /* Why an action failed, after what failed, as its errors put them. */
    CHECK_STR(ts_action_failure_reason(TS_ACTION_EXIT_NODE,
                                       "Couldn't change the exit node: no device was named."),
              "no device was named.");
    CHECK_STR(ts_action_failure_reason(TS_ACTION_CONNECT, "Couldn't connect: "), "");
    /* Another action's, or none, stays whole. */
    CHECK_STR(ts_action_failure_reason(TS_ACTION_CONNECT, "Couldn't disconnect: Cancelled."),
              "Couldn't disconnect: Cancelled.");
    CHECK_STR(ts_action_failure_reason(TS_ACTION_CONNECT, "Couldn't connect"), "Couldn't connect");
    CHECK_STR(ts_action_failure_reason(TS_ACTION_CONNECT, "Cancelled: a: b"), "Cancelled: a: b");
}

static void test_connect(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    ts_localapi_addr nowhere = closed_address();
    TsActions *unreachable = ts_actions_new(&nowhere);
    GError *error;
    char *prefix;

    scenario(fake, "{\"state\": \"stopped\"}");
    run_ok(actions, TS_ACTION_CONNECT, NULL);
    CHECK(wants_running(fake));
    CHECK_SAID(w, "started connect;sent connect;done connect sent;");
    CHECK(count_requests(fake, "PATCH", "/localapi/v0/prefs") == 1);
    run_ok(actions, TS_ACTION_DISCONNECT, NULL);
    CHECK(!wants_running(fake));
    CHECK_SAID(w, "started disconnect;sent disconnect;done disconnect sent;");

    /* Neither root nor the operator: tailscaled says no, and the change is answered. */
    scenario(fake, "{\"state\": \"stopped\", \"deny_writes\": true}");
    run_fails(actions, TS_ACTION_CONNECT, NULL, TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't connect: only root and Tailscale's operator can change its settings.");
    CHECK(!wants_running(fake));
    CHECK_SAID(w, "started connect;sent connect;done connect sent failed;");
    run_fails(actions, TS_ACTION_DISCONNECT, NULL, TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't disconnect: only root and Tailscale's operator can change its settings.");
    g_string_truncate(w->said, 0);

    /* Not logged in, or not approved yet: it can't connect, and asks nothing of tailscaled, which
     * would take the change and stay as it is. Disconnecting is still a change it takes. */
    scenario(fake, "{\"state\": \"needs-login\"}");
    run_fails(actions, TS_ACTION_CONNECT, NULL, TS_ACTIONS_ERROR_NOT_LOGGED_IN,
              "Couldn't connect: this device isn't logged in to a tailnet.");
    CHECK_SAID(w, "started connect;done connect failed;");
    CHECK(count_requests(fake, NULL, NULL) == 0);
    run_ok(actions, TS_ACTION_DISCONNECT, NULL);
    scenario(fake, "{\"state\": \"needs-machine-auth\"}");
    run_fails(actions, TS_ACTION_CONNECT, NULL, TS_ACTIONS_ERROR_NOT_APPROVED,
              "Couldn't connect: an admin of your tailnet has to approve this device first.");
    CHECK(count_requests(fake, NULL, NULL) == 0);
    g_string_truncate(w->said, 0);

    /* No tailscaled there. */
    error = run(unreachable, TS_ACTION_CONNECT, NULL);
    prefix = g_strdup_printf("Couldn't connect: Nothing is listening at 127.0.0.1:%s.",
                             nowhere.port);
    CHECK(g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_FAILED));
    CHECK(error != NULL && g_str_has_prefix(error->message, prefix));
    g_clear_error(&error);
    g_free(prefix);
    run_fails(unreachable, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_FAILED, NULL);
    run_fails(unreachable, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example",
              TS_ACTIONS_ERROR_FAILED, NULL);
    g_object_unref(unreachable);
}

static void test_use_exit_node(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    /* One in use: Use Exit Node has nothing to do, and sends nothing. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK_SAID(w, "started use-exit-node;done use-exit-node;");
    CHECK(count_requests(fake, NULL, NULL) == 0);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");

    /* Stopping leaves it remembered, for Use Exit Node to turn back on. */
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    CHECK_SAID(w, "started stop-using-exit-node;sent stop-using-exit-node;"
                  "done stop-using-exit-node sent;");
    CHECK_EXIT_NODE(fake, "", "nExit3CNTRL");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL); /* off already: tailscaled's no-op */
    CHECK_EXIT_NODE(fake, "", "nExit3CNTRL");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK_SAID(w, "started stop-using-exit-node;sent stop-using-exit-node;"
                  "done stop-using-exit-node sent;"
                  "started use-exit-node;sent use-exit-node;done use-exit-node sent;");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "nExit3CNTRL");

    /* Cleared otherwise, as by `tailscale set --exit-node=`, it's forgotten: Use Exit Node then
     * uses the one tailscaled recommends, Frankfurt's Mullvad server. */
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK_SAID(w, "started use-exit-node;sent use-exit-node;done use-exit-node sent;");
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", "");
    CHECK_LAST_CHANGE(fake, "PATCH /localapi/v0/prefs {\"ExitNodeID\":\"nMullvad13CNTRL\","
                            "\"ExitNodeIDSet\":true,\"ExitNodeIP\":\"\",\"ExitNodeIPSet\":true}");

    /* With none recommended either, there's none to turn on, and nothing is sent. */
    scenario(fake, "{\"suggestable\": []}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't turn on the exit node: tailscaled doesn't remember an exit node to turn "
              "back on, nor recommend one that's online.");
    CHECK_SAID(w, "started use-exit-node;done use-exit-node failed;");
    CHECK(count_requests(fake, NULL, NULL) == 1);
    /* Nor with one offline recommended, as tailscaled before 1.86 may: it counts as none. */
    scenario(fake, "{\"version\": \"1.84.2-t1a2b3c4d5-g6e7f8a9b0\", \"suggestable\": [\"nBackup4CNTRL\"]}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't turn on the exit node: tailscaled doesn't remember an exit node to turn "
              "back on, nor recommend one that's online.");
    CHECK(count_requests(fake, "GET", TS_SUGGEST_PATH) == 1 && count_requests(fake, NULL, NULL) == 1);
    CHECK_EXIT_NODE(fake, "", "");
    /* Nor while it can't recommend one yet, or answers garbage. */
    scenario(fake, "{\"suggest_error\": \"no preferred DERP, try again later\"}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE, NULL);
    scenario(fake, "{\"broken_suggest\": true}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE, NULL);
    CHECK(count_requests(fake, NULL, NULL) == 1);
    CHECK_EXIT_NODE(fake, "", "");
    /* One remembered goes first, though another is recommended. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "nBackup4CNTRL");
    /* Disconnected, or connecting again, tailscaled still recommends one, from the network map it
     * keeps then: it's asked which, and Use Exit Node turns it on. */
    scenario(fake, "{\"state\": \"stopped\"}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK(count_requests(fake, "GET", TS_SUGGEST_PATH) == 1);
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", "");
    scenario(fake, "{\"state\": \"starting\"}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK(count_requests(fake, "GET", TS_SUGGEST_PATH) == 1);
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", "");
    g_string_truncate(w->said, 0);

    /* tailscaled turns it back on only while this device doesn't offer to be one. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    send_fake(fake, "PATCH", "/localapi/v0/prefs",
              "{\"AdvertiseRoutes\": [\"0.0.0.0/0\", \"::/0\"], \"AdvertiseRoutesSet\": true}");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_REFUSED,
              "Couldn't turn on the exit node: tailscaled answered with status 500: Cannot "
              "advertise an exit node and use an exit node at the same time.");

    /* Neither root nor the operator. */
    scenario(fake, "{\"deny_writes\": true}");
    run_fails(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't stop using the exit node: only root and Tailscale's operator can change "
              "its settings.");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");

    /* tailscaled before 1.64 stops using it with a prefs edit, which forgets it. */
    scenario(fake, "{\"old\": true}");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    CHECK_EXIT_NODE(fake, "", "");
    CHECK(count_requests(fake, "PATCH", "/localapi/v0/prefs") == 1);
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE, NULL);
    g_string_truncate(w->said, 0);
}

/* Uses the exit node target names, from none in use; checks it's the one with this ID. */
static void check_named(const fake_daemon *fake, TsActions *actions, const char *target,
                        const char *id)
{
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    run_ok(actions, TS_ACTION_EXIT_NODE, target);
    CHECK_EXIT_NODE(fake, id, "nExit3CNTRL");
}

static void test_exit_node(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    /* By its name, its MagicDNS name, with or without the dot, any case, an address, its ID. */
    check_named(fake, actions, "backup-exit", "nBackup4CNTRL");
    check_named(fake, actions, "backup-exit.example-tailnet.ts.net", "nBackup4CNTRL");
    check_named(fake, actions, "backup-exit.example-tailnet.ts.net.", "nBackup4CNTRL");
    check_named(fake, actions, "EXIT-Amsterdam", "nExit3CNTRL");
    check_named(fake, actions, "100.100.4.4", "nBackup4CNTRL");
    check_named(fake, actions, "FD7A:115C:A1E0:0:0:0:0:3", "nExit3CNTRL");
    check_named(fake, actions, "nBackup4CNTRL", "nBackup4CNTRL");
    /* Mullvad's, which the sidebar leaves out unless one is in use. */
    check_named(fake, actions, "se-sto-wg-001", "nMullvad9CNTRL");
    check_named(fake, actions, "de-fra-wg-001.mullvad.ts.net", "nMullvad12CNTRL");
    check_named(fake, actions, "100.100.9.16", "nMullvad16CNTRL");
    g_string_truncate(w->said, 0);
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit");
    CHECK_SAID(w, "started exit-node;sent exit-node;done exit-node sent;");

    /* None goes by it, or it isn't one: nothing is sent. */
    scenario(fake, "{}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "nosuch", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: there's no device called \"nosuch\" in the "
              "tailnet.");
    CHECK_SAID(w, "started exit-node;done exit-node failed;");
    run_fails(actions, TS_ACTION_EXIT_NODE, "100.64.0.1", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: no device in the tailnet has the address "
              "100.64.0.1.");
    run_fails(actions, TS_ACTION_EXIT_NODE, "Laptop", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: \"laptop\" doesn't offer an exit node.");
    run_fails(actions, TS_ACTION_EXIT_NODE, "100.100.5.5", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: \"home-router\" doesn't offer an exit node.");
    run_fails(actions, TS_ACTION_EXIT_NODE, "workstation", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: this device can't be its own exit node.");
    run_fails(actions, TS_ACTION_EXIT_NODE, "", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: no device was named.");
    run_fails(actions, TS_ACTION_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE, NULL);
    CHECK(count_requests(fake, NULL, NULL) == 0);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");

    /* Two exit nodes with one host name: that names neither, but each one's name still does. */
    scenario(fake, "{\"host_names\": {\"nExit3CNTRL\": \"gateway\", \"nBackup4CNTRL\": "
                   "\"gateway\", \"nLaptop2CNTRL\": \"backup-exit\"}}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "gateway", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: more than one exit node is called \"gateway\"; "
              "give its MagicDNS name or Tailscale address instead.");
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit"); /* the Laptop's host name too */
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");

    /* A second device listed with an exit node's stable ID names nothing, as the exit node set by
     * that ID is the first: its own name names no device, and the first's isn't two exit nodes'. */
    scenario(fake, "{\"twin_peers\": {\"nBackup4CNTRL\": \"backup-twin\"}}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-twin", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: there's no device called \"backup-twin\" in the "
              "tailnet.");
    scenario(fake, "{\"twin_peers\": {\"nBackup4CNTRL\": \"backup-exit\"}}");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "nExit3CNTRL");

    /* The surest way any device goes by it counts, not only exit nodes: an exit node whose host
     * name is another device's name, or this one's, isn't the one named. */
    scenario(fake, "{\"host_names\": {\"nBackup4CNTRL\": \"laptop\", \"nExit3CNTRL\": "
                   "\"workstation\"}}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "laptop", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: \"laptop\" doesn't offer an exit node.");
    run_fails(actions, TS_ACTION_EXIT_NODE, "workstation", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: this device can't be its own exit node.");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    /* Named alike the same way, an exit node and a device that isn't one: the exit node. */
    scenario(fake, "{\"host_names\": {\"nBackup4CNTRL\": \"gateway\", \"nRouter5CNTRL\": "
                   "\"gateway\"}}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "gateway");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    /* Two that aren't exit nodes. */
    scenario(fake, "{\"host_names\": {\"nLaptop2CNTRL\": \"box\", \"nRouter5CNTRL\": "
                   "\"box\"}}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "box", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: no device called \"box\" offers an exit node.");

    /* tailscaled refuses it while this device offers to be an exit node. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    send_fake(fake, "PATCH", "/localapi/v0/prefs",
              "{\"AdvertiseRoutes\": [\"0.0.0.0/0\", \"::/0\"], \"AdvertiseRoutesSet\": true}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_REFUSED,
              "Couldn't change the exit node: tailscaled answered with status 400: Cannot "
              "advertise an exit node and use an exit node at the same time.");

    /* Not logged in, the tailnet's devices are out of reach: that's why, not their names. */
    scenario(fake, "{\"state\": \"needs-login\"}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_NOT_LOGGED_IN,
              "Couldn't change the exit node: this device isn't logged in to a tailnet.");
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NOT_LOGGED_IN,
              "Couldn't turn on the exit node: this device isn't logged in to a tailnet.");
    CHECK(count_requests(fake, NULL, NULL) == 0);

    /* Neither root nor the operator: anyone may read the status, but not change the prefs. */
    scenario(fake, "{\"deny_writes\": true}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't change the exit node: only root and Tailscale's operator can change its "
              "settings.");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    g_string_truncate(w->said, 0);
}

/* auto:any has tailscaled choose the exit node itself, from 1.86 on. */
static void test_auto_exit_node(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    scenario(fake, "{}");
    g_string_truncate(w->said, 0);
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    CHECK_SAID(w, "started exit-node;sent exit-node;done exit-node sent;");
    CHECK_LAST_CHANGE(fake, "PATCH /localapi/v0/prefs {\"AutoExitNode\":\"any\",\"AutoExitNodeSet\":true}");
    CHECK_AUTO(fake, "any");
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", ""); /* the one it recommends */
    /* On already: nothing to do. */
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    CHECK_SAID(w, "started exit-node;done exit-node;");
    CHECK(count_requests(fake, NULL, NULL) == 1);

    /* With nothing recommended, tailscaled would choose none, and block internet traffic till it
     * could: it isn't asked, wherever the request comes from. */
    scenario(fake, "{\"suggestable\": []}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: tailscaled recommends no exit node now, so it can't "
              "choose one automatically.");
    CHECK_SAID(w, "started exit-node;done exit-node failed;");
    CHECK(count_requests(fake, NULL, NULL) == 0);
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    scenario(fake, "{\"suggest_error\": \"no preferred DERP, try again later\"}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_NO_EXIT_NODE, NULL);
    CHECK(count_requests(fake, NULL, NULL) == 0);
    /* Disconnected, or connecting again, the same: tailscaled is asked, as it still recommends one
     * then, and Automatic is refused only for want of one. */
    scenario(fake, "{\"state\": \"stopped\"}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    CHECK_AUTO(fake, "any");
    scenario(fake, "{\"state\": \"starting\"}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    CHECK_AUTO(fake, "any");
    scenario(fake, "{\"state\": \"stopped\", \"suggestable\": []}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: tailscaled recommends no exit node now, so it can't "
              "choose one automatically.");
    CHECK(count_requests(fake, "GET", TS_SUGGEST_PATH) == 1 && count_requests(fake, NULL, NULL) == 0);
    CHECK_AUTO(fake, "");

    /* Stopped, tailscaled remembers it chose it itself, and Use Exit Node has it choose again. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    g_string_truncate(w->said, 0);
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "", "auto:any");
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    CHECK_LAST_CHANGE(fake, "POST /localapi/v0/set-use-exit-node-enabled?enabled=true ");
    CHECK_AUTO(fake, "any");
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", "auto:any");

    /* Remembered, but with nothing recommended now, tailscaled would choose none, and block
     * internet traffic till it could: Use Exit Node says so, and asks it nothing. */
    scenario(fake, "{\"suggestable\": []}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"AutoExitNode\": \"any\", \"AutoExitNodeSet\": true}");
    send_fake(fake, "POST", "/localapi/v0/set-use-exit-node-enabled?enabled=false", NULL);
    CHECK_EXIT_NODE(fake, "", "auto:any");
    g_string_truncate(w->said, 0);
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't turn on the exit node: Automatic was in use, and tailscaled recommends no "
              "exit node now.");
    CHECK_SAID(w, "started use-exit-node;done use-exit-node failed;");
    CHECK(count_requests(fake, NULL, NULL) == 2);
    CHECK_EXIT_NODE(fake, "", "auto:any");

    /* Choosing a device ends it; any case names it, but nothing else that starts the same. */
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    run_ok(actions, TS_ACTION_USE_EXIT_NODE, NULL);
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit");
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "auto:any");
    run_ok(actions, TS_ACTION_EXIT_NODE, "AUTO:Any");
    CHECK_AUTO(fake, "any");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:mullvad", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: there's no device called \"auto:mullvad\" in the "
              "tailnet.");

    /* Not while this device offers to be an exit node: tailscaled would take it, then refuse every
     * change while it uses one too. */
    scenario(fake, "{}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs",
              "{\"AdvertiseRoutes\": [\"0.0.0.0/0\", \"::/0\"], \"AdvertiseRoutesSet\": true}");
    g_string_truncate(w->said, 0);
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_REFUSED,
              "Couldn't change the exit node: this device offers to be an exit node, so it can't use "
              "one.");
    CHECK_SAID(w, "started exit-node;done exit-node failed;");
    CHECK(count_requests(fake, NULL, NULL) == 2);
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "", "");

    /* tailscaled before 1.86 can't, and isn't asked. */
    scenario(fake, "{\"version\": \"1.84.2-t1a2b3c4d5-g6e7f8a9b0\"}");
    g_string_truncate(w->said, 0);
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_NO_EXIT_NODE,
              "Couldn't change the exit node: choosing the exit node automatically needs "
              "tailscaled 1.86 or newer.");
    CHECK_SAID(w, "started exit-node;done exit-node failed;");
    CHECK(count_requests(fake, NULL, NULL) == 0);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");

    /* While tailscaled's own policy picks the exit node, Tailspin leaves refusing Automatic to
     * tailscaled, as it leaves it the rest, and says why it did. */
    scenario(fake, "{\"syspolicy\": {\"ExitNodeID\": \"nExit3CNTRL\"}}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_REFUSED,
              "Couldn't change the exit node: tailscaled answered with status 400: exit node "
              "cannot be changed: managed by policy");
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");

    /* Neither root nor the operator. */
    scenario(fake, "{\"deny_writes\": true}");
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't change the exit node: only root and Tailscale's operator can change its "
              "settings.");
    CHECK_AUTO(fake, "");
    g_string_truncate(w->said, 0);
}

static void test_switch_account(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    scenario(fake, "{}");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example");
    CHECK_ACCOUNT(fake, "c3d4");
    CHECK_SAID(w, "started switch-account;sent switch-account;done switch-account sent;");
    /* As the menu lists it, any case; the one in use already: nothing to do. */
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "alex@example.com (example-tailnet.ts.net)");
    CHECK_ACCOUNT(fake, "a1b2");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "ALEX_W@WORK.EXAMPLE");
    CHECK_ACCOUNT(fake, "c3d4");
    g_string_truncate(w->said, 0);
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example (Work)");
    CHECK_SAID(w, "started switch-account;done switch-account;");
    CHECK(count_requests(fake, "POST", "/localapi/v0/profiles/c3d4") == 2);

    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "nobody@example.com", TS_ACTIONS_ERROR_NO_ACCOUNT,
              "Couldn't switch accounts: there's no account called \"nobody@example.com\" on "
              "this device.");
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "", TS_ACTIONS_ERROR_NO_ACCOUNT,
              "Couldn't switch accounts: no account was named.");
    CHECK_ACCOUNT(fake, "c3d4");

    /* Two accounts with one name: give its tailnet too. */
    scenario(fake, "{\"extra_profiles\": [{\"id\": \"e5f6\", \"name\": \"alex@example.com\", "
                   "\"tailnet\": \"Home\"}]}");
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex@example.com", TS_ACTIONS_ERROR_NO_ACCOUNT,
              "Couldn't switch accounts: more than one account is called \"alex@example.com\"; "
              "give its tailnet too, as in \"alex@example.com (example-tailnet.ts.net)\".");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "alex@example.com (home)");
    CHECK_ACCOUNT(fake, "e5f6");

    /* By its ID, as the window's menu switches, which wins over another account's name. */
    scenario(fake, "{\"extra_profiles\": [{\"id\": \"e5f6\", \"name\": \"c3d4\", "
                   "\"tailnet\": \"Home\"}]}");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "c3d4");
    CHECK_ACCOUNT(fake, "c3d4");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "a1b2");
    CHECK_ACCOUNT(fake, "a1b2");

    /* Two alike in name and tailnet: only their IDs tell them apart. */
    scenario(fake, "{\"extra_profiles\": [{\"id\": \"e5f6\", \"name\": \"alex@example.com\", "
                   "\"tailnet\": \"example-tailnet.ts.net\"}]}");
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex@example.com", TS_ACTIONS_ERROR_NO_ACCOUNT,
              "Couldn't switch accounts: more than one account is called \"alex@example.com\"; "
              "give its ID instead: a1b2, e5f6.");
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "ALEX@example.com (Example-Tailnet.ts.net)",
              TS_ACTIONS_ERROR_NO_ACCOUNT,
              "Couldn't switch accounts: more than one account is called \"ALEX@example.com "
              "(Example-Tailnet.ts.net)\"; give its ID instead: a1b2, e5f6.");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "e5f6");
    CHECK_ACCOUNT(fake, "e5f6");

    /* tailscaled shows the accounts to root and the operator alone. */
    scenario(fake, "{\"deny_writes\": true}");
    g_string_truncate(w->said, 0);
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example",
              TS_ACTIONS_ERROR_NOT_OPERATOR,
              "Couldn't switch accounts: only root and Tailscale's operator can switch accounts.");
    CHECK_SAID(w, "started switch-account;done switch-account failed;");
    CHECK(count_requests(fake, NULL, NULL) == 0);
}

/* Actions asked for at once run one at a time, in order: the connect goes to the account switched to. */
static void test_order(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    Ran first = {FALSE, NULL}, second = {FALSE, NULL};
    char *changes;

    scenario(fake, "{}");
    g_string_truncate(w->said, 0);
    ts_actions_run(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example", on_ran, &first);
    ts_actions_run(actions, TS_ACTION_CONNECT, NULL, on_ran, &second);
    CHECK_SAID(w, "started switch-account;"); /* the second waits */
    CHECK(wait_for(&second.done) && first.done && first.error == NULL && second.error == NULL);
    CHECK_SAID(w, "sent switch-account;done switch-account sent;started connect;sent connect;"
                  "done connect sent;");
    changes = changes_made(fake);
    CHECK_STR(changes, "POST /localapi/v0/profiles/c3d4;PATCH /localapi/v0/prefs;");
    g_free(changes);
    CHECK_ACCOUNT(fake, "c3d4");
    CHECK(wants_running(fake)); /* the work account, which was stopped */
}

/*
 * The administrator's policy: an action it locks or hides, read as the action
 * starts, is refused then, asking nothing of tailscaled, and so is each when
 * it can't be read; one it covers not, or shows, runs.
 */
static void test_policy(const fake_daemon *fake, TsActions *actions, Watch *w)
{
    char *why, *message;

    scenario(fake, "{}");
    set_policy("# The exit node and the accounts are the administrator's.\n"
               "[Policy]\nExitNodesPicker=lock\nAccounts=hide\nTaildrop=hide\n");
    g_string_truncate(w->said, 0);
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_LOCKED,
              "Couldn't change the exit node: " REFUSED);
    CHECK_SAID(w, "started exit-node;done exit-node failed;");
    run_fails(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, TS_ACTIONS_ERROR_LOCKED,
              "Couldn't stop using the exit node: " REFUSED);
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_LOCKED,
              "Couldn't turn on the exit node: " REFUSED);
    /* Automatic too, though tailscaled recommends a node it would choose. */
    run_fails(actions, TS_ACTION_EXIT_NODE, "auto:any", TS_ACTIONS_ERROR_LOCKED,
              "Couldn't change the exit node: " REFUSED);
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example", TS_ACTIONS_ERROR_LOCKED,
              "Couldn't switch accounts: " REFUSED);
    /* Even when there'd be nothing to do, or nothing goes by the name. */
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex@example.com", TS_ACTIONS_ERROR_LOCKED,
              "Couldn't switch accounts: " REFUSED);
    run_fails(actions, TS_ACTION_EXIT_NODE, "nosuch", TS_ACTIONS_ERROR_LOCKED, NULL);
    CHECK_SAID(w, "started stop-using-exit-node;done stop-using-exit-node failed;"
                  "started use-exit-node;done use-exit-node failed;"
                  "started exit-node;done exit-node failed;"
                  "started switch-account;done switch-account failed;"
                  "started switch-account;done switch-account failed;"
                  "started exit-node;done exit-node failed;");
    CHECK(count_requests(fake, "GET", NULL) == 0 && count_requests(fake, NULL, NULL) == 0);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    CHECK_AUTO(fake, "");
    CHECK_ACCOUNT(fake, "a1b2");
    /* Connecting and disconnecting are no policy's. */
    run_ok(actions, TS_ACTION_DISCONNECT, NULL);
    CHECK(!wants_running(fake));
    run_ok(actions, TS_ACTION_CONNECT, NULL);
    CHECK(wants_running(fake));

    /* Shown, as without a policy; another item locked doesn't matter. */
    set_policy("[Policy]\nExitNodesPicker = show\nAccounts=show\nLogOut=lock\n");
    run_ok(actions, TS_ACTION_EXIT_NODE, "auto:any");
    CHECK_AUTO(fake, "any");
    run_ok(actions, TS_ACTION_EXIT_NODE, "backup-exit");
    CHECK_AUTO(fake, "");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    run_ok(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example");
    CHECK_ACCOUNT(fake, "c3d4");

    /* Malformed, as by a typo: every action it covers is refused, naming the file and why. */
    scenario(fake, "{}");
    set_policy("[Policy]\nExitNodesPicker=lokc\n");
    why = refused_by_invalid("“ExitNodesPicker” is “lokc”, not show, lock or hide");
    message = g_strconcat("Couldn't switch accounts: ", why, NULL);
    run_fails(actions, TS_ACTION_SWITCH_ACCOUNT, "alex_w@work.example", TS_ACTIONS_ERROR_LOCKED,
              message);
    g_free(message);
    message = g_strconcat("Couldn't stop using the exit node: ", why, NULL);
    run_fails(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, TS_ACTIONS_ERROR_LOCKED, message);
    g_free(message);
    g_free(why);
    set_policy("[Policy]\nTaildrop=hide\nTaildrop=show\n");
    why = refused_by_invalid("“Taildrop” is set twice");
    message = g_strconcat("Couldn't change the exit node: ", why, NULL);
    run_fails(actions, TS_ACTION_EXIT_NODE, "backup-exit", TS_ACTIONS_ERROR_LOCKED, message);
    g_free(message);
    g_free(why);
    /* Unreadable: something there that isn't a file. */
    clear_policy();
    CHECK(g_mkdir(ts_policy_file_path(), 0700) == 0);
    message = g_strdup_printf("Couldn't turn on the exit node: Tailspin locks what its policy can, "
                              "as %s couldn't be read: it isn't a regular file.",
                              ts_policy_file_path());
    run_fails(actions, TS_ACTION_USE_EXIT_NODE, NULL, TS_ACTIONS_ERROR_LOCKED, message);
    g_free(message);
    CHECK(count_requests(fake, "GET", NULL) == 0 && count_requests(fake, NULL, NULL) == 0);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    CHECK_ACCOUNT(fake, "a1b2");

    /* Missing: nothing is refused. */
    clear_policy();
    run_ok(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
    CHECK_EXIT_NODE(fake, "", "nExit3CNTRL");
    g_string_truncate(w->said, 0);
}

static void test_actions(const fake_daemon *fake)
{
    TsActions *actions = ts_actions_new(&fake->addr);
    Watch w;

    watch(&w, actions);
    test_names();
    test_connect(fake, actions, &w);
    test_use_exit_node(fake, actions, &w);
    test_exit_node(fake, actions, &w);
    test_auto_exit_node(fake, actions, &w);
    test_switch_account(fake, actions, &w);
    test_order(fake, actions, &w);
    test_policy(fake, actions, &w);
    unwatch(&w, actions);
    g_object_unref(actions);
}

/* ---- A long queue of actions that end as they start ---- */

#define QUEUED 100000

typedef struct {
    guint done, failed, in_order; /* the queued actions ended, refused as asked, in order */
    guintptr lowest, highest;     /* how deep each "done" came, by its frame's address */
    gboolean ended;               /* the last has called back */
} Queued;

static void on_queued_done(TsActions *actions, int action, gboolean sent, const GError *error,
                           GVariant *platform_data, gpointer data)
{
    Queued *q = data;
    /* The frame's own address: ASan may keep locals off the stack. */
    guintptr here = (guintptr)__builtin_frame_address(0);

    (void)actions;
    (void)sent;
    (void)platform_data;
    if (action != TS_ACTION_EXIT_NODE)
        return;
    q->lowest = q->lowest == 0 || here < q->lowest ? here : q->lowest;
    q->highest = here > q->highest ? here : q->highest;
    q->done++;
    if (g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE))
        q->failed++;
}

static void on_queued_ran(GObject *source, GAsyncResult *result, gpointer data)
{
    Queued *q = g_object_get_data(source, "queued");

    ts_actions_run_finish(TS_ACTIONS(source), result, NULL);
    if (GPOINTER_TO_UINT(data) == q->in_order)
        q->in_order++;
    if (GPOINTER_TO_UINT(data) == QUEUED - 1)
        q->ended = TRUE;
}

/*
 * Any program on the session bus can queue actions that end as they start, an exit node with no
 * name, behind one that waits for tailscaled. Each starts from the main loop once the one before
 * it ended, not from the end of that one, so they end one after another, not in one chain of
 * calls as deep as the queue is long, which would run out of stack.
 */
static void test_long_queue(const fake_daemon *fake)
{
    TsActions *actions = ts_actions_new(&fake->addr);
    Queued q = {0, 0, 0, 0, 0, FALSE};
    Ran connect = {FALSE, NULL};

    scenario(fake, "{}");
    g_object_set_data(G_OBJECT(actions), "queued", &q);
    g_signal_connect(actions, "done", G_CALLBACK(on_queued_done), &q);
    ts_actions_run(actions, TS_ACTION_CONNECT, NULL, on_ran, &connect);
    for (guint i = 0; i < QUEUED; i++)
        ts_actions_run(actions, TS_ACTION_EXIT_NODE, "", on_queued_ran, GUINT_TO_POINTER(i));
    CHECK(wait_for(&connect.done) && connect.error == NULL);
    CHECK(wait_for(&q.ended));
    CHECK(q.done == QUEUED && q.failed == QUEUED && q.in_order == QUEUED);
    if (q.highest - q.lowest >= 64 * 1024)
        fprintf(stderr, "actions: the queue's ends came %zu bytes apart\n",
                (size_t)(q.highest - q.lowest));
    CHECK(q.highest - q.lowest < 64 * 1024); /* as deep, near enough, each time */
    g_signal_handlers_disconnect_by_data(actions, &q);
    g_object_unref(actions);
}

/* ---- The application, held while an action runs ---- */

/* An application that stands in for Tailspin, and its actions. */
typedef struct {
    const fake_daemon *fake;
    GApplication *app;
    TsActions *actions;
    guint started, done;
    char *changes; /* the changes tailscaled had once the last action ended */
} Held;

/* Its window opens, which holds it, as a GtkApplication's windows do, and it's asked for two
 * actions. */
static void on_held_activate(GApplication *app, gpointer data)
{
    Held *h = data;

    g_application_hold(app);
    ts_actions_run(h->actions, TS_ACTION_CONNECT, NULL, NULL, NULL);
    ts_actions_run(h->actions, TS_ACTION_EXIT_NODE, "backup-exit", NULL, NULL);
}

/* The last window closes as the first action starts, before it asks tailscaled anything. */
static void on_held_started(TsActions *actions, int action, GVariant *platform_data,
                            gpointer data)
{
    Held *h = data;

    (void)actions;
    (void)action;
    (void)platform_data;
    if (h->started++ == 0)
        g_application_release(h->app);
}

static void on_held_done(TsActions *actions, int action, gboolean sent, const GError *error,
                         GVariant *platform_data, gpointer data)
{
    Held *h = data;

    (void)actions;
    (void)action;
    (void)platform_data;
    CHECK(sent && error == NULL);
    if (++h->done == 2)
        h->changes = changes_made(h->fake);
}

/* Each action holds the application from its start to its end, so it runs on, though its last
 * window has closed, till tailscaled has answered the action under way and the one asked for
 * after it, and then ends. */
static void test_held(const fake_daemon *fake)
{
    Held h = {fake, g_application_new(NULL, G_APPLICATION_NON_UNIQUE), ts_actions_new(&fake->addr),
              0, 0, NULL};

    CHECK(g_application_get_default() == h.app);
    scenario(fake, "{\"state\": \"stopped\"}");
    g_signal_connect(h.app, "activate", G_CALLBACK(on_held_activate), &h);
    g_signal_connect(h.actions, "started", G_CALLBACK(on_held_started), &h);
    g_signal_connect(h.actions, "done", G_CALLBACK(on_held_done), &h);
    CHECK(g_application_run(h.app, 0, NULL) == 0);
    CHECK(h.started == 2 && h.done == 2);
    CHECK_STR(h.changes, "PATCH /localapi/v0/prefs;PATCH /localapi/v0/prefs;");
    CHECK(wants_running(fake));
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    g_free(h.changes);
    g_signal_handlers_disconnect_by_data(h.actions, &h); /* for actions a failure left running */
    g_object_unref(h.actions);
    g_object_unref(h.app);
    CHECK(g_application_get_default() == NULL);
}

/* ---- Tailspin's own command line ---- */

typedef struct {
    const char *tailspin;
    char *socket;     /* the fake's address, as --socket takes it */
    char *bus;        /* DBUS_SESSION_BUS_ADDRESS for Tailspin */
    gboolean flatpak; /* Tailspin takes itself to run in a Flatpak's sandbox */
} Command;

typedef struct {
    gboolean done;
    int status; /* -1 if it didn't exit */
    char *out, *err;
} Child;

static void on_child_done(GObject *source, GAsyncResult *result, gpointer data)
{
    GSubprocess *process = G_SUBPROCESS(source);
    Child *c = data;
    GError *error = NULL;

    if (g_subprocess_communicate_utf8_finish(process, result, &c->out, &c->err, &error)) {
        c->status = g_subprocess_get_if_exited(process) ? g_subprocess_get_exit_status(process) : -1;
    } else {
        fprintf(stderr, "actions: Tailspin didn't finish: %s\n", error->message);
        g_error_free(error);
    }
    c->done = TRUE;
}

/*
 * Runs `TAILSPIN --socket FAKE ARGS...` in cwd, without a display, on its bus,
 * and waits for it, the main loop running meanwhile, as the test may stand in
 * for the Tailspin it hands an action to. Returns its exit status, and what it
 * wrote to stdout and stderr in *out and *err; with either NULL, checks it
 * wrote nothing there.
 */
static int run_tailspin(const Command *cmd, const char *const *args, const char *cwd, char **out,
                        char **err)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDERR_PIPE);
    GPtrArray *argv = g_ptr_array_new();
    Child c = {FALSE, -1, NULL, NULL};
    GSubprocess *process;
    GError *error = NULL;

    g_subprocess_launcher_setenv(launcher, "DBUS_SESSION_BUS_ADDRESS", cmd->bus, TRUE);
    g_subprocess_launcher_setenv(launcher, "GIO_USE_VFS", "local", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "DISPLAY");
    g_subprocess_launcher_unsetenv(launcher, "WAYLAND_DISPLAY");
    g_subprocess_launcher_unsetenv(launcher, "TAILSPIN_SOCKET");
    g_subprocess_launcher_setenv(launcher, "TAILSPIN_TEST_FLATPAK", cmd->flatpak ? "1" : "0", TRUE);
    if (cwd != NULL)
        g_subprocess_launcher_set_cwd(launcher, cwd);
    g_ptr_array_add(argv, (gpointer)cmd->tailspin);
    g_ptr_array_add(argv, "--socket");
    g_ptr_array_add(argv, cmd->socket);
    for (const char *const *a = args; *a != NULL; a++)
        g_ptr_array_add(argv, (gpointer)*a);
    g_ptr_array_add(argv, NULL);
    process = g_subprocess_launcher_spawnv(launcher, (const char *const *)argv->pdata, &error);
    if (process == NULL) {
        fprintf(stderr, "actions: can't run %s: %s\n", cmd->tailspin, error->message);
        g_error_free(error);
    } else {
        g_subprocess_communicate_utf8_async(process, NULL, NULL, on_child_done, &c);
        CHECK(wait_for(&c.done));
        if (!c.done) { /* its output ends once it's killed */
            g_subprocess_force_exit(process);
            CHECK(wait_for(&c.done));
        }
        g_object_unref(process);
    }
    if (out != NULL)
        *out = g_strdup(c.out != NULL ? c.out : "");
    else
        CHECK(c.out == NULL || c.out[0] == '\0');
    if (err != NULL) {
        *err = g_strdup(c.err != NULL ? c.err : "");
    } else if (c.err != NULL && c.err[0] != '\0') {
        fprintf(stderr, "actions: Tailspin said: %s", c.err);
        CHECK(c.err[0] == '\0');
    }
    g_free(c.out);
    g_free(c.err);
    g_ptr_array_unref(argv);
    g_object_unref(launcher);
    return c.status;
}

#define TAILSPIN(cmd, ...)                                                                      \
    run_tailspin(cmd, (const char *const[]){__VA_ARGS__, NULL}, NULL, NULL, NULL)

/* Runs Tailspin; checks it failed, saying just this. */
static void check_tailspin_fails(const Command *cmd, const char *const *args, const char *said)
{
    char *err = NULL;

    CHECK(run_tailspin(cmd, args, NULL, NULL, &err) == 1);
    CHECK_STR(err, said);
    g_free(err);
}

#define CHECK_TAILSPIN_FAILS(cmd, said, ...)                                                    \
    check_tailspin_fails(cmd, (const char *const[]){__VA_ARGS__, NULL}, said)

/* What the command line says when tailscaled lets only root and the operator. */
static char *not_operator(const char *what)
{
    char *command = ts_operator_command(g_get_user_name());
    char *said = g_strdup_printf("tailspin: %s: only root and Tailscale's operator can change its "
                                 "settings.\nTo make your user the operator of the account in "
                                 "use, run: %s\n",
                                 what, command);

    g_free(command);
    return said;
}

/* The body of the notification after that: a user name with none of &<> needs no escapes. */
static char *not_operator_body(void)
{
    char *command = ts_operator_command(g_get_user_name());
    char *body = g_strdup_printf("Only root and Tailscale's operator can change its settings.\n"
                                 "To make your user the operator of the account in use, run: %s",
                                 command);

    g_free(command);
    return body;
}

/* The actions on the command line with no session bus at all: it does them itself. */
static void check_command_line_alone(const fake_daemon *fake, const Command *cmd)
{
    char *said;

    scenario(fake, "{\"state\": \"stopped\"}");
    CHECK(TAILSPIN(cmd, "--connect") == 0);
    CHECK(wants_running(fake));
    CHECK(TAILSPIN(cmd, "--exit-node=backup-exit") == 0);
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    CHECK(TAILSPIN(cmd, "--stop-using-exit-node") == 0);
    CHECK_EXIT_NODE(fake, "", "nBackup4CNTRL");
    CHECK(TAILSPIN(cmd, "--use-exit-node") == 0);
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "nBackup4CNTRL");
    CHECK(TAILSPIN(cmd, "--exit-node=auto:any") == 0);
    CHECK_AUTO(fake, "any");
    CHECK_EXIT_NODE(fake, "nMullvad13CNTRL", "nBackup4CNTRL");
    CHECK(TAILSPIN(cmd, "--switch-account", "alex_w@work.example") == 0);
    CHECK_ACCOUNT(fake, "c3d4");
    CHECK(TAILSPIN(cmd, "--disconnect") == 0);
    CHECK(!wants_running(fake));
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't change the exit node: there's no device called "
                         "\"nosuch\" in the tailnet.\n",
                         "--exit-node", "nosuch");
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't switch accounts: there's no account called "
                         "\"nobody\" on this device.\n",
                         "--switch-account=nobody");
    scenario(fake, "{\"deny_writes\": true}");
    said = not_operator("Couldn't disconnect");
    CHECK_TAILSPIN_FAILS(cmd, said, "--disconnect");
    g_free(said);
    CHECK(wants_running(fake));
    scenario(fake, "{\"state\": \"needs-login\"}");
    /* The command line says what to do about it; the window, which asks too, has the login. */
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't connect: this device isn't logged in to a tailnet.\n"
                         "Log in from Tailspin's window.\n",
                         "--connect");
    scenario(fake, "{\"state\": \"needs-machine-auth\"}");
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't connect: an admin of your tailnet has to approve this "
                         "device first.\n",
                         "--connect");

    /* What the administrator's policy locks or hides, the command line refuses, asking
     * tailscaled nothing; and everything it covers while the policy is malformed. */
    scenario(fake, "{}");
    set_policy("[Policy]\nExitNodesPicker=hide\nAccounts=lock\n");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't change the exit node: " REFUSED "\n",
                         "--exit-node=backup-exit");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't stop using the exit node: " REFUSED "\n",
                         "--stop-using-exit-node");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't turn on the exit node: " REFUSED "\n",
                         "--use-exit-node");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't change the exit node: " REFUSED "\n",
                         "--exit-node=auto:any");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't switch accounts: " REFUSED "\n",
                         "--switch-account=alex_w@work.example");
    CHECK(count_requests(fake, "GET", NULL) == 0 && count_requests(fake, NULL, NULL) == 0);
    CHECK(TAILSPIN(cmd, "--disconnect") == 0);
    CHECK(!wants_running(fake));
    set_policy("[Policy]\nLogOut=lock\nlogout=lock\n");
    said = refused_by_invalid("“logout” isn't one of its keys");
    {
        char *line = g_strdup_printf("tailspin: Couldn't switch accounts: %s\n", said);

        CHECK_TAILSPIN_FAILS(cmd, line, "--switch-account=alex_w@work.example");
        g_free(line);
    }
    g_free(said);
    CHECK_ACCOUNT(fake, "a1b2");
    clear_policy();
    CHECK(TAILSPIN(cmd, "--switch-account=alex_w@work.example") == 0);
    CHECK_ACCOUNT(fake, "c3d4");
}

/* Where the fake answers with its marker, which the screenshot mode of the tests' build asks for
 * first, as no tailscaled answers so: see src/ui/main.c. */
#define FAKE_MARKER_PATH "/fake/marker"
#define FAKE_MARKER "Tailspin's fake tailscaled\n"
/* What tailscaled answers there, as at any path outside its LocalAPI but "/": from 1.34 on, 404, as
 * Go's http.NotFound says it; before, 200 and its own page. */
#define TAILSCALED_NOT_FOUND "404 page not found\n"
#define TAILSCALED_PAGE                                                                          \
    "<html><title>Tailscale</title><body><h1>Tailscale</h1>This is the local Tailscale daemon."

/* A stand-in for tailscaled on 127.0.0.1, which answers each request with status and answer. */
typedef struct {
    GSocketService *service;
    char *socket; /* its address, as --socket takes it */
    int status;
    const char *answer;
    guint markers; /* the requests for the fake's marker it had */
    guint others;  /* and the others */
} StandIn;

static gboolean on_stand_in_incoming(GSocketService *service, GSocketConnection *connection,
                                     GObject *source, gpointer data)
{
    StandIn *s = data;
    GDataInputStream *in =
        g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(connection)));
    char *line, *reply;

    (void)service;
    (void)source;
    g_socket_set_timeout(g_socket_connection_get_socket(connection), 10);
    g_data_input_stream_set_newline_type(in, G_DATA_STREAM_NEWLINE_TYPE_CR_LF);
    line = g_data_input_stream_read_line(in, NULL, NULL, NULL);
    if (g_strcmp0(line, "GET " FAKE_MARKER_PATH " HTTP/1.1") == 0)
        s->markers++;
    else
        s->others++;
    while (line != NULL && line[0] != '\0') { /* the rest of the request's head */
        g_free(line);
        line = g_data_input_stream_read_line(in, NULL, NULL, NULL);
    }
    g_free(line);
    reply = g_strdup_printf("HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                            s->status, s->status == 200 ? "OK" : "Not Found", strlen(s->answer),
                            s->answer);
    g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(connection)), reply,
                              strlen(reply), NULL, NULL, NULL);
    g_io_stream_close(G_IO_STREAM(connection), NULL, NULL);
    g_free(reply);
    g_object_unref(in);
    return TRUE;
}

static void stand_in_start(StandIn *s)
{
    GInetAddress *loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *address = g_inet_socket_address_new(loopback, 0);
    GSocketAddress *bound = NULL;

    s->service = g_socket_service_new();
    s->status = 404;
    s->answer = TAILSCALED_NOT_FOUND;
    s->markers = s->others = 0;
    CHECK(g_socket_listener_add_address(G_SOCKET_LISTENER(s->service), address,
                                        G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL, &bound,
                                        NULL));
    s->socket = g_strdup_printf(
        "tcp:127.0.0.1:%u",
        bound != NULL ? g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound)) : 0);
    g_signal_connect(s->service, "incoming", G_CALLBACK(on_stand_in_incoming), s);
    g_clear_object(&bound);
    g_object_unref(address);
    g_object_unref(loopback);
}

static void stand_in_stop(StandIn *s)
{
    g_socket_service_stop(s->service);
    g_socket_listener_close(G_SOCKET_LISTENER(s->service));
    g_object_unref(s->service);
    g_free(s->socket);
}

/* Runs a screenshot run, as cmd has it, that gets past the check of the fake: it fails, as its
 * folder can't be made, before it needs a display. */
static void check_screenshot_reaches_folder(const Command *cmd)
{
    char *err = NULL;

    CHECK(run_tailspin(cmd, (const char *const[]){"--screenshot", "/dev/null/shots", NULL}, NULL,
                       NULL, &err) == 1);
    CHECK(g_str_has_prefix(err, "tailspin: can't make the folder \"/dev/null/shots\": "));
    g_free(err);
}

/*
 * The screenshot mode, which the tests' build alone has, runs against the fake alone, which it
 * knows by its marker: it refuses a stand-in that answers as tailscaled does, as tailscaled did
 * before 1.34, and with the marker but 404, and an address nothing listens at, with each of its
 * options that change tailscaled's state, or try changes the window must refuse, making no folder
 * and asking for nothing but the marker; and it takes the fake, and the same stand-in once it
 * answers as the fake does.
 */
static void check_screenshots_fake_alone(const fake_daemon *fake, const Command *cmd)
{
    static const char *const options[][2] = {
        {NULL, NULL},
        {"--screenshot-switch", NULL},
        {"--screenshot-control-server=changed", NULL},
        {"--screenshot-file-sharing=shares", "--screenshot-file-sharing-change"},
        {"--screenshot-policy=policy", NULL},
        {"--screenshot-sharing=sharing", NULL},
    };
    static const struct {
        int status;
        const char *answer;
    } answers[] = {{404, TAILSCALED_NOT_FOUND}, {200, TAILSCALED_PAGE}, {404, FAKE_MARKER}};
    char *dir = g_dir_make_tmp("tailspin-actions-XXXXXX", NULL);
    char *folder = g_build_filename(dir != NULL ? dir : ".", "shots", NULL);
    Command at = *cmd;
    ts_localapi_addr closed;
    StandIn tailscaled;
    char *nowhere;

    CHECK(dir != NULL);
    scenario(fake, "{}");
    /* Listening first, so that it can't be given the port closed_address gives back. */
    stand_in_start(&tailscaled);
    closed = closed_address();
    nowhere = g_strdup_printf("tcp:%s:%s", closed.host, closed.port);
    for (size_t i = 0; i <= G_N_ELEMENTS(answers); i++) {
        char *said;

        if (i < G_N_ELEMENTS(answers)) {
            tailscaled.status = answers[i].status;
            tailscaled.answer = answers[i].answer;
            at.socket = tailscaled.socket;
        } else {
            at.socket = nowhere;
        }
        said = g_strdup_printf("tailspin: --screenshot runs against the tests' fake tailscaled "
                               "alone, which isn't at %s\n",
                               at.socket);
        for (size_t j = 0; j < G_N_ELEMENTS(options); j++) {
            const char *const args[] = {"--screenshot", folder, options[j][0], options[j][1], NULL};

            check_tailspin_fails(&at, args, said);
            CHECK(!g_file_test(folder, G_FILE_TEST_EXISTS));
        }
        g_free(said);
    }
    CHECK(tailscaled.markers == G_N_ELEMENTS(answers) * G_N_ELEMENTS(options) &&
          tailscaled.others == 0);
    tailscaled.status = 200;
    tailscaled.answer = FAKE_MARKER;
    at.socket = tailscaled.socket;
    check_screenshot_reaches_folder(&at);
    check_screenshot_reaches_folder(cmd);
    /* The marker is one of the fake's controls, not a LocalAPI request. */
    CHECK(count_requests(fake, "GET", NULL) == 0 && count_requests(fake, NULL, NULL) == 0);
    stand_in_stop(&tailscaled);
    if (dir != NULL) {
        g_rmdir(folder); /* made only if a check above failed */
        g_rmdir(dir);
    }
    g_free(dir);
    g_free(folder);
    g_free(nowhere);
}

static void test_command_line(const fake_daemon *fake, const char *tailspin)
{
    ts_localapi_addr nowhere = closed_address();
    Command cmd = {tailspin, NULL, NULL, FALSE};
    char *out = NULL;

    cmd.socket = g_strdup_printf("tcp:%s:%s", fake->addr.host, fake->addr.port);
    /* No session bus at all: the command line does the action itself. */
    cmd.bus = g_strdup_printf("tcp:host=127.0.0.1,port=%s", nowhere.port);
    check_command_line_alone(fake, &cmd);

    /* Options it refuses, asking nothing of tailscaled. */
    scenario(fake, "{}");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --connect and --disconnect can't go together\n",
                         "--disconnect", "--connect");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --exit-node and --switch-account can't go together\n",
                         "--switch-account=work", "--exit-node=backup-exit");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --exit-node needs a device's name or address\n",
                         "--exit-node=");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --switch-account needs an account's name\n",
                         "--switch-account", "");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --connect doesn't go with --hidden\n", "--hidden",
                         "--connect");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --use-exit-node doesn't go with --screenshot\n",
                         "--use-exit-node", "--screenshot", "shots");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --connect doesn't go with files to send\n", "--connect",
                         "notes.txt");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --connect doesn't go with --mini-window\n", "--connect",
                         "--mini-window");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --mini-window doesn't go with --hidden\n",
                         "--mini-window", "--hidden");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --mini-window doesn't go with --screenshot\n",
                         "--mini-window", "--screenshot", "shots");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --mini-window doesn't go with files to send\n",
                         "--mini-window", "notes.txt");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: --notify goes with an action, such as --connect\n",
                         "--notify");
    CHECK(count_requests(fake, NULL, NULL) == 0);

    /* --help lists the actions, and the mini window. */
    CHECK(run_tailspin(&cmd, (const char *const[]){"--help", NULL}, NULL, &out, NULL) == 0);
    CHECK(out != NULL && strstr(out, "--connect") != NULL && strstr(out, "--disconnect") != NULL &&
          strstr(out, "--use-exit-node") != NULL && strstr(out, "--exit-node=DEVICE") != NULL &&
          strstr(out, "--stop-using-exit-node") != NULL &&
          strstr(out, "--switch-account=ACCOUNT") != NULL && strstr(out, "--notify") != NULL &&
          strstr(out, "--mini-window") != NULL);
    g_free(out);
    check_screenshots_fake_alone(fake, &cmd);
    g_free(cmd.socket);
    g_free(cmd.bus);
}

/* ---- On a bus of the test's own ---- */

typedef struct {
    gboolean done;
    GVariant *reply;
    GError *error;
} Reply;

static void on_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    Reply *r = data;

    r->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &r->error);
    r->done = TRUE;
}

/* Calls a method, the main loop running meanwhile, as the test may be the one to answer. */
static GVariant *call(GDBusConnection *connection, const char *name, const char *path,
                      const char *interface, const char *method, GVariant *parameters,
                      const GVariantType *reply_type, GError **error)
{
    Reply r = {FALSE, NULL, NULL};

    g_dbus_connection_call(connection, name, path, interface, method, parameters, reply_type,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, 10000, NULL, on_reply, &r);
    CHECK(wait_for(&r.done));
    if (error != NULL)
        *error = r.error;
    else if (r.error != NULL)
        fprintf(stderr, "actions: %s.%s failed: %s\n", interface, method, r.error->message);
    if (error == NULL)
        g_clear_error(&r.error);
    return r.reply;
}

/* Stands in for the desktop's notification server, which reads markup in bodies or not: what it
 * was asked to show last. */
typedef struct {
    GDBusConnection *connection;
    guint registration;
    gboolean markup;
    guint shown;
    char *app_name, *summary, *body, *desktop_entry;
} Notifications;

static void on_notify(GDBusConnection *connection, const char *sender, const char *path,
                      const char *interface, const char *method, GVariant *parameters,
                      GDBusMethodInvocation *invocation, gpointer data)
{
    Notifications *n = data;
    const char *app_name, *icon, *summary, *body;
    GVariant *buttons, *hints;
    guint32 replaces;
    gint32 timeout;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    if (strcmp(method, "GetCapabilities") == 0) {
        const char *const capabilities[] = {"body", n->markup ? "body-markup" : NULL, NULL};

        g_dbus_method_invocation_return_value(
            invocation, g_variant_new("(^as)", (const char *const *)capabilities));
        return;
    }
    g_variant_get(parameters, "(&su&s&s&s@as@a{sv}i)", &app_name, &replaces, &icon, &summary,
                  &body, &buttons, &hints, &timeout);
    n->shown++;
    g_free(n->app_name);
    g_free(n->summary);
    g_free(n->body);
    g_clear_pointer(&n->desktop_entry, g_free);
    n->app_name = g_strdup(app_name);
    n->summary = g_strdup(summary);
    n->body = g_strdup(body);
    g_variant_lookup(hints, "desktop-entry", "s", &n->desktop_entry);
    g_variant_unref(buttons);
    g_variant_unref(hints);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", n->shown));
}

static gboolean notifications_start(Notifications *n, const char *address)
{
    static const char xml[] =
        "<node><interface name='org.freedesktop.Notifications'>"
        "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
        "<method name='Notify'>"
        "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
        "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
        "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
        "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
        "<arg type='u' direction='out'/></method></interface></node>";
    static const GDBusInterfaceVTable vtable = {on_notify, NULL, NULL, {0}};
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
    GVariant *reply;
    guint32 owned = 0;

    memset(n, 0, sizeof *n);
    n->markup = TRUE;
    n->connection = test_bus_connect("actions", address);
    if (n->connection != NULL)
        n->registration = g_dbus_connection_register_object(
            n->connection, "/org/freedesktop/Notifications", info->interfaces[0], &vtable, n, NULL,
            NULL);
    g_dbus_node_info_unref(info);
    if (n->registration == 0)
        return FALSE;
    reply = call(n->connection, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                 "org.freedesktop.DBus", "RequestName",
                 g_variant_new("(su)", "org.freedesktop.Notifications", 4 /* do not queue */),
                 G_VARIANT_TYPE("(u)"), NULL);
    if (reply != NULL) {
        g_variant_get(reply, "(u)", &owned);
        g_variant_unref(reply);
    }
    return owned == 1; /* the primary owner */
}

/* Takes the server off the bus, as on a desktop that shows no notifications. */
static void notifications_close(Notifications *n)
{
    if (n->registration != 0)
        g_dbus_connection_unregister_object(n->connection, n->registration);
    n->registration = 0;
    if (n->connection != NULL)
        g_dbus_connection_close_sync(n->connection, NULL, NULL);
    g_clear_object(&n->connection);
}

static void notifications_stop(Notifications *n)
{
    notifications_close(n);
    g_free(n->app_name);
    g_free(n->summary);
    g_free(n->body);
    g_free(n->desktop_entry);
}

/* Stands in for a Tailspin that quits while it runs an action: it takes the call to Run, and goes
 * without answering. */
typedef struct {
    GDBusConnection *connection;
    guint registration;
    GDBusMethodInvocation *invocation; /* the call it never answers */
} Quitter;

static void on_run_and_quit(GDBusConnection *connection, const char *sender, const char *path,
                            const char *interface, const char *method, GVariant *parameters,
                            GDBusMethodInvocation *invocation, gpointer data)
{
    Quitter *q = data;

    (void)sender;
    (void)path;
    (void)interface;
    (void)method;
    (void)parameters;
    q->invocation = invocation;
    g_dbus_connection_close(connection, NULL, NULL, NULL);
}

/* Owns the app's ID on the test's bus, answering Run as the quitter does. */
static gboolean quitter_start(Quitter *q, const char *address, const char *app_id)
{
    static const char xml[] =
        "<node><interface name='io.github.horststaley.Tailspin.Actions'><method name='Run'>"
        "<arg type='s' direction='in'/><arg type='av' direction='in'/>"
        "<arg type='a{sv}' direction='in'/></method></interface></node>";
    static const GDBusInterfaceVTable vtable = {on_run_and_quit, NULL, NULL, {0}};
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
    char *path = g_strdelimit(g_strconcat("/", app_id, NULL), ".", '/');
    GVariant *reply;
    guint32 owned = 0;

    memset(q, 0, sizeof *q);
    q->connection = test_bus_connect("actions", address);
    if (q->connection != NULL)
        q->registration = g_dbus_connection_register_object(q->connection, path, info->interfaces[0],
                                                            &vtable, q, NULL, NULL);
    g_dbus_node_info_unref(info);
    g_free(path);
    if (q->registration == 0)
        return FALSE;
    reply = call(q->connection, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                 "org.freedesktop.DBus", "RequestName", g_variant_new("(su)", app_id, 4),
                 G_VARIANT_TYPE("(u)"), NULL);
    if (reply != NULL) {
        g_variant_get(reply, "(u)", &owned);
        g_variant_unref(reply);
    }
    return owned == 1;
}

static void quitter_stop(Quitter *q)
{
    if (q->registration != 0)
        g_dbus_connection_unregister_object(q->connection, q->registration);
    g_clear_object(&q->invocation);
    g_clear_object(&q->connection);
}

/* Stands in for the Tailspin running: the application, as it starts, offers the
 * actions on D-Bus and answers the command line with them. */
typedef struct {
    GApplication *app;
    TsActions *actions;
    TsCommandLineService *service;
    Watch watch;
    guint activations;
    GPtrArray *opened; /* the files it was asked to send, as paths */
    guint mini_windows; /* the times it was asked to show the mini window */
} Primary;

static void on_activate(GApplication *app, gpointer data)
{
    (void)app;
    ((Primary *)data)->activations++;
}

static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
    Primary *p = data;

    (void)app;
    (void)hint;
    for (int i = 0; i < n; i++)
        g_ptr_array_add(p->opened, g_file_get_path(files[i]));
}

static void on_mini_window(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    ((Primary *)data)->mini_windows++;
}

static gboolean primary_start(Primary *p, const char *app_id, const fake_daemon *fake)
{
    const GActionEntry entries[] = {{"mini-window", on_mini_window, NULL, NULL, NULL, {0}}};
    GError *error = NULL;

    memset(p, 0, sizeof *p);
    p->app = g_application_new(app_id, G_APPLICATION_HANDLES_OPEN);
    p->opened = g_ptr_array_new_with_free_func(g_free);
    g_signal_connect(p->app, "activate", G_CALLBACK(on_activate), p);
    g_signal_connect(p->app, "open", G_CALLBACK(on_open), p);
    p->actions = ts_actions_new(&fake->addr);
    watch(&p->watch, p->actions);
    ts_actions_add_to(p->actions, G_ACTION_MAP(p->app));
    g_action_map_add_action_entries(G_ACTION_MAP(p->app), entries, G_N_ELEMENTS(entries), p);
    if (!g_application_register(p->app, NULL, &error)) {
        fprintf(stderr, "actions: can't register on the test's bus: %s\n", error->message);
        g_error_free(error);
        return FALSE;
    }
    CHECK(!g_application_get_is_remote(p->app));
    return TRUE;
}

/* Answers the command line, as Tailspin does once it has started. */
static gboolean primary_answer(Primary *p)
{
    p->service = ts_command_line_service_new(p->app, p->actions);
    CHECK(p->service != NULL);
    return p->service != NULL;
}

static void primary_stop(Primary *p)
{
    ts_command_line_service_free(p->service);
    unwatch(&p->watch, p->actions);
    g_object_unref(p->actions);
    g_object_unref(p->app);
    g_ptr_array_unref(p->opened);
}

/* Waits for *count to reach want, as what another process asks of the test comes on the main
 * loop, maybe after that process has gone. */
static gboolean wait_count(const guint *count, guint want)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add_seconds(WAIT_SECONDS, on_wait_timeout, NULL);
    while (*count < want && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
    return *count >= want;
}

/* Platform data as the command line gives it. */
static GVariant *platform(gboolean reports)
{
    GVariantBuilder b;

    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "reports-failures", g_variant_new_boolean(reports));
    return g_variant_builder_end(&b);
}

static GVariant *parameter(const char *target)
{
    GVariantBuilder b;

    g_variant_builder_init(&b, G_VARIANT_TYPE("av"));
    if (target != NULL)
        g_variant_builder_add(&b, "v", g_variant_new_string(target));
    return g_variant_builder_end(&b);
}

/* Asks the application for the action as `gapplication action` does, and
 * waits for it: D-Bus answers once it has started. */
static void activate(Primary *p, GDBusConnection *client, const char *action, const char *target)
{
    const char *id = g_application_get_application_id(p->app);
    guint done = p->watch.done;
    GVariant *reply;

    reply = call(client, id, g_application_get_dbus_object_path(p->app),
                 "org.freedesktop.Application", "ActivateAction",
                 g_variant_new("(s@av@a{sv})", action, parameter(target),
                               g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0)),
                 G_VARIANT_TYPE_UNIT, NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(wait_count(&p->watch.done, done + 1));
}

/* Waits for the bus to have no owner for the name, as after its owner leaves. */
static gboolean wait_name_gone(GDBusConnection *client, const char *name)
{
    for (int i = 0; i < 100; i++) {
        GVariant *reply = call(client, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                               "org.freedesktop.DBus", "NameHasOwner", g_variant_new("(s)", name),
                               G_VARIANT_TYPE("(b)"), NULL);
        gboolean owned = TRUE;

        if (reply != NULL) {
            g_variant_get(reply, "(b)", &owned);
            g_variant_unref(reply);
        }
        if (!owned)
            return TRUE;
        g_usleep(20 * 1000);
    }
    return FALSE;
}

/* Calls Run, as the command line hands over an action: NULL if it went through, else why not. */
static GError *run_over_bus(Primary *p, GDBusConnection *client, GVariant *args)
{
    GError *error = NULL;
    GVariant *reply = call(client, g_application_get_application_id(p->app),
                           g_application_get_dbus_object_path(p->app),
                           "io.github.horststaley.Tailspin.Actions", "Run", args,
                           G_VARIANT_TYPE_UNIT, &error);

    if (reply != NULL)
        g_variant_unref(reply);
    return error;
}

/* GApplication offers the actions on D-Bus, and the command line's Run. */
static void test_on_bus(const fake_daemon *fake, Primary *p, GDBusConnection *client)
{
    GVariant *reply, *all;
    GError *error;
    char *remote;

    reply = call(client, g_application_get_application_id(p->app),
                 g_application_get_dbus_object_path(p->app), "org.gtk.Actions", "DescribeAll", NULL,
                 G_VARIANT_TYPE("(a{s(bgav)})"), NULL);
    CHECK(reply != NULL);
    if (reply == NULL)
        return;
    all = g_variant_get_child_value(reply, 0);
    for (int i = 0; i < TS_N_ACTIONS; i++) {
        gboolean enabled = FALSE;
        const char *type = NULL;
        GVariant *state = NULL;

        CHECK(g_variant_lookup(all, ts_action_get_name((ts_action)i), "(b&g@av)", &enabled, &type,
                               &state));
        CHECK(enabled && state != NULL && g_variant_n_children(state) == 0);
        CHECK_STR(type, ts_action_takes_target((ts_action)i) ? "s" : "");
        if (state != NULL)
            g_variant_unref(state);
    }
    g_variant_unref(all);
    g_variant_unref(reply);

    scenario(fake, "{\"state\": \"stopped\"}");
    activate(p, client, "connect", NULL);
    CHECK(wants_running(fake));
    CHECK_SAID(&p->watch, "started connect;sent connect;done connect sent;");
    activate(p, client, "exit-node", "backup-exit");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    activate(p, client, "stop-using-exit-node", NULL);
    CHECK_EXIT_NODE(fake, "", "nBackup4CNTRL");
    activate(p, client, "use-exit-node", NULL);
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "nBackup4CNTRL");
    activate(p, client, "disconnect", NULL);
    CHECK(!wants_running(fake));
    activate(p, client, "switch-account", "alex_w@work.example");
    CHECK_ACCOUNT(fake, "c3d4");
    g_string_truncate(p->watch.said, 0);
    activate(p, client, "exit-node", "nosuch");
    CHECK_SAID(&p->watch, "started exit-node;done exit-node failed;");

    /* Run answers once the action is done, with why it couldn't be. */
    scenario(fake, "{\"state\": \"stopped\"}");
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "connect", parameter(NULL),
                                                  platform(TRUE)));
    CHECK(error == NULL && wants_running(fake));
    CHECK(p->watch.has_platform_data && p->watch.reports);
    g_clear_error(&error);
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "exit-node", parameter("nosuch"),
                                                  platform(FALSE)));
    remote = error != NULL ? g_dbus_error_get_remote_error(error) : NULL;
    CHECK_STR(remote, "io.github.horststaley.Tailspin.Error.NoExitNode");
    CHECK(g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE));
    if (error != NULL)
        g_dbus_error_strip_remote_error(error);
    CHECK_STR(error != NULL ? error->message : NULL,
              "Couldn't change the exit node: there's no device called \"nosuch\" in the "
              "tailnet.");
    g_free(remote);
    g_clear_error(&error);
    /* An action it doesn't know, as a newer command line may ask for, or not its parameter. */
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "quit", parameter(NULL),
                                                  platform(FALSE)));
    CHECK(g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED));
    g_clear_error(&error);
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "exit-node", parameter(NULL),
                                                  platform(FALSE)));
    CHECK(g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "connect", parameter("now"),
                                                  platform(FALSE)));
    CHECK(g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);
    error = run_over_bus(p, client, g_variant_new_parsed("('exit-node', [<int32 3>], @a{sv} {})"));
    CHECK(g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);

    /* The administrator's policy, read by the Tailspin running, refuses what it locks: as
     * `gapplication action` asks, and through Run, which says why. */
    scenario(fake, "{}");
    set_policy("[Policy]\nExitNodesPicker=lock\nAccounts=hide\n");
    g_string_truncate(p->watch.said, 0);
    activate(p, client, "exit-node", "backup-exit");
    activate(p, client, "stop-using-exit-node", NULL);
    activate(p, client, "use-exit-node", NULL);
    activate(p, client, "exit-node", "auto:any");
    activate(p, client, "switch-account", "alex_w@work.example");
    CHECK_SAID(&p->watch, "started exit-node;done exit-node failed;"
                          "started stop-using-exit-node;done stop-using-exit-node failed;"
                          "started use-exit-node;done use-exit-node failed;"
                          "started exit-node;done exit-node failed;"
                          "started switch-account;done switch-account failed;");
    CHECK(count_requests(fake, "GET", NULL) == 0 && count_requests(fake, NULL, NULL) == 0);
    error = run_over_bus(p, client, g_variant_new("(s@av@a{sv})", "switch-account",
                                                  parameter("alex_w@work.example"), platform(TRUE)));
    remote = error != NULL ? g_dbus_error_get_remote_error(error) : NULL;
    CHECK_STR(remote, "io.github.horststaley.Tailspin.Error.Locked");
    CHECK(g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_LOCKED));
    if (error != NULL)
        g_dbus_error_strip_remote_error(error);
    CHECK_STR(error != NULL ? error->message : NULL, "Couldn't switch accounts: " REFUSED);
    g_free(remote);
    g_clear_error(&error);
    CHECK_EXIT_NODE(fake, "nExit3CNTRL", "");
    CHECK_AUTO(fake, "");
    CHECK_ACCOUNT(fake, "a1b2");
    /* Connecting is no policy's. */
    activate(p, client, "disconnect", NULL);
    CHECK(!wants_running(fake));
    clear_policy();
    activate(p, client, "exit-node", "backup-exit");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    g_string_truncate(p->watch.said, 0);
}

/* Runs Tailspin with these arguments; checks it went through, handed to the stand-in. */
static void check_handed_over(const Command *cmd, Primary *p, const char *const *args,
                              const char *said)
{
    guint done = p->watch.done;

    CHECK(run_tailspin(cmd, args, NULL, NULL, NULL) == 0);
    CHECK(p->watch.done == done + 1);
    CHECK_SAID(&p->watch, said);
}

#define CHECK_HANDED_OVER(cmd, p, said, ...)                                                    \
    check_handed_over(cmd, p, (const char *const[]){__VA_ARGS__, NULL}, said)

/* The command line hands the actions to the Tailspin running for that tailscaled. */
static void test_handed_over(const fake_daemon *fake, Primary *p, const Command *cmd)
{
    char *said, *dir, *path;
    guint done;

    scenario(fake, "{\"state\": \"stopped\"}");
    CHECK_HANDED_OVER(cmd, p, "started connect;sent connect;done connect sent;", "--connect");
    CHECK(wants_running(fake));
    /* What it says of itself: that it says why an action failed itself. */
    CHECK(p->watch.has_platform_data && p->watch.reports);
    CHECK_HANDED_OVER(cmd, p, "started exit-node;sent exit-node;done exit-node sent;",
                      "--exit-node", "100.100.4.4");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "");
    CHECK_HANDED_OVER(cmd, p,
                      "started stop-using-exit-node;sent stop-using-exit-node;"
                      "done stop-using-exit-node sent;",
                      "--stop-using-exit-node");
    CHECK_EXIT_NODE(fake, "", "nBackup4CNTRL");
    CHECK_HANDED_OVER(cmd, p, "started use-exit-node;sent use-exit-node;done use-exit-node sent;",
                      "--use-exit-node");
    CHECK_EXIT_NODE(fake, "nBackup4CNTRL", "nBackup4CNTRL");
    CHECK_HANDED_OVER(cmd, p, "started disconnect;sent disconnect;done disconnect sent;",
                      "--disconnect");
    CHECK(!wants_running(fake));
    CHECK_HANDED_OVER(cmd, p,
                      "started switch-account;sent switch-account;done switch-account sent;",
                      "--switch-account=alex_w@work.example (Work)");
    CHECK_ACCOUNT(fake, "c3d4");

    /* What the Tailspin running says goes to the command line's stderr, and its status. */
    done = p->watch.done;
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't change the exit node: there's no device called "
                         "\"nosuch\" in the tailnet.\n",
                         "--exit-node=nosuch");
    scenario(fake, "{\"extra_profiles\": [{\"id\": \"e5f6\", \"name\": \"alex@example.com\", "
                   "\"tailnet\": \"Home\"}]}");
    CHECK_TAILSPIN_FAILS(cmd,
                         "tailspin: Couldn't switch accounts: more than one account is called "
                         "\"alex@example.com\"; give its tailnet too, as in \"alex@example.com "
                         "(example-tailnet.ts.net)\".\n",
                         "--switch-account=alex@example.com");
    scenario(fake, "{\"deny_writes\": true}");
    said = not_operator("Couldn't connect");
    CHECK_TAILSPIN_FAILS(cmd, said, "--connect");
    g_free(said);
    CHECK(p->watch.done == done + 3);
    g_string_truncate(p->watch.said, 0);

    /* The Tailspin running refuses what the administrator's policy locks, and the command
     * line says why. */
    scenario(fake, "{}");
    set_policy("[Policy]\nAccounts=lock\n");
    CHECK_TAILSPIN_FAILS(cmd, "tailspin: Couldn't switch accounts: " REFUSED "\n",
                         "--switch-account=alex_w@work.example");
    CHECK(p->watch.done == done + 4);
    CHECK_SAID(&p->watch, "started switch-account;done switch-account failed;");
    CHECK_ACCOUNT(fake, "a1b2");
    CHECK_HANDED_OVER(cmd, p, "started exit-node;sent exit-node;done exit-node sent;",
                      "--exit-node=backup-exit");
    clear_policy();
    done = p->watch.done;

    /* Without an action, it shows the window, or sends files, as before. */
    dir = g_get_current_dir();
    CHECK(run_tailspin(cmd, (const char *const[]){NULL}, dir, NULL, NULL) == 0);
    CHECK(wait_count(&p->activations, 1));
    CHECK(run_tailspin(cmd, (const char *const[]){"notes.txt", NULL}, dir, NULL, NULL) == 0);
    CHECK(wait_count(&p->opened->len, 1));
    path = g_build_filename(dir, "notes.txt", NULL);
    CHECK(p->opened->len == 1 && strcmp(g_ptr_array_index(p->opened, 0), path) == 0);
    CHECK(p->activations == 1 && p->watch.done == done);
    /* --mini-window shows its mini window, through the application's action. */
    CHECK(run_tailspin(cmd, (const char *const[]){"--mini-window", NULL}, dir, NULL, NULL) == 0);
    CHECK(wait_count(&p->mini_windows, 1));
    CHECK(p->activations == 1 && p->opened->len == 1 && p->watch.done == done);
    g_free(path);
    g_free(dir);
}

/* The desktop file's actions: the launcher's menu runs each as its Exec says,
 * which the command line hands to the Tailspin running; each is also an
 * action of the application's without a parameter, as a launcher that asks
 * for them over D-Bus would. */
static void test_desktop_file(const fake_daemon *fake, const char *file, Primary *p,
                              const Command *cmd)
{
    static const char *const expected[] = {"connect", "disconnect", "use-exit-node"};
    GKeyFile *keys = g_key_file_new();
    GError *error = NULL;
    char **ids = NULL;
    gsize n = 0;

    if (!g_key_file_load_from_file(keys, file, G_KEY_FILE_NONE, &error)) {
        fprintf(stderr, "actions: can't read %s: %s\n", file, error->message);
        g_error_free(error);
    }
    ids = g_key_file_get_string_list(keys, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_ACTIONS,
                                     &n, NULL);
    CHECK(ids != NULL && n == G_N_ELEMENTS(expected));
    for (gsize i = 0; ids != NULL && i < n && i < G_N_ELEMENTS(expected); i++) {
        char *group = g_strdup_printf("Desktop Action %s", ids[i]);
        char *name = g_key_file_get_string(keys, group, G_KEY_FILE_DESKTOP_KEY_NAME, NULL);
        char *exec = g_key_file_get_string(keys, group, G_KEY_FILE_DESKTOP_KEY_EXEC, NULL);
        char *option = g_strdup_printf("--%s", ids[i]);
        char **argv = NULL;
        ts_action action;
        int argc = 0;

        CHECK_STR(ids[i], expected[i]);
        CHECK(name != NULL && name[0] != '\0');
        CHECK(ts_action_from_name(ids[i], &action) && !ts_action_takes_target(action));
        CHECK(exec != NULL && g_shell_parse_argv(exec, &argc, &argv, NULL) && argc == 3 &&
              strcmp(argv[0], "tailspin") == 0 && strcmp(argv[1], option) == 0 &&
              strcmp(argv[2], "--notify") == 0);
        if (p != NULL && argc == 3) {
            guint done = p->watch.done;

            if (strcmp(ids[i], "use-exit-node") == 0) {
                scenario(fake, "{}");
                send_fake(fake, "POST", "/localapi/v0/set-use-exit-node-enabled?enabled=false",
                          NULL);
            } else {
                scenario(fake, strcmp(ids[i], "connect") == 0 ? "{\"state\": \"stopped\"}" : "{}");
            }
            CHECK(run_tailspin(cmd, (const char *const[]){argv[1], argv[2], NULL}, NULL, NULL,
                               NULL) == 0);
            CHECK(p->watch.done == done + 1);
            if (strcmp(ids[i], "use-exit-node") == 0)
                CHECK_EXIT_NODE(fake, "nExit3CNTRL", "nExit3CNTRL");
            else
                CHECK(wants_running(fake) == (strcmp(ids[i], "connect") == 0));
        }
        g_strfreev(argv);
        g_free(option);
        g_free(exec);
        g_free(name);
        g_free(group);
    }
    if (p != NULL)
        g_string_truncate(p->watch.said, 0);
    g_strfreev(ids);
    g_key_file_unref(keys);
}

/* desktop-file-validate, where it's installed, takes the desktop file without a word. */
static void test_desktop_file_valid(const char *file)
{
    char *validate = g_find_program_in_path("desktop-file-validate");
    char *out = NULL, *err = NULL;
    int status = -1;

    if (validate == NULL) {
        printf("actions: skipped validating the desktop file: desktop-file-validate isn't "
               "installed\n");
        return;
    }
    CHECK(g_spawn_sync(NULL, (char *[]){validate, (char *)file, NULL}, NULL, G_SPAWN_DEFAULT, NULL,
                       NULL, &out, &err, &status, NULL));
    CHECK(g_spawn_check_wait_status(status, NULL));
    CHECK_STR(out, "");
    CHECK_STR(err, "");
    g_free(out);
    g_free(err);
    g_free(validate);
}

/* On the test's bus at address: the stand-in for the Tailspin running uses it as its session bus. */
static void test_bus(const fake_daemon *fake, const char *address, const char *tailspin,
                     const char *desktop)
{
    Command cmd = {tailspin, NULL, (char *)address, FALSE};
    GDBusConnection *client = NULL;
    gboolean started;
    Notifications n;
    char *id, *said;
    Quitter q;
    Primary p;

    cmd.socket = g_strdup_printf("tcp:%s:%s", fake->addr.host, fake->addr.port);
    CHECK(notifications_start(&n, address));

    /* No Tailspin for that tailscaled on the bus yet: the command line does it itself, and says
     * why it failed on stderr, and, asked to with --notify as the desktop file's actions do, in a
     * notification too. */
    scenario(fake, "{\"state\": \"stopped\"}");
    CHECK(TAILSPIN(&cmd, "--connect", "--notify") == 0);
    CHECK(wants_running(fake) && n.shown == 0);
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: Couldn't change the exit node: there's no device called "
                         "\"nosuch\" in the tailnet.\n",
                         "--exit-node=nosuch");
    CHECK(n.shown == 0);
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: Couldn't change the exit node: there's no device called "
                         "\"nosuch\" in the tailnet.\n",
                         "--exit-node=nosuch", "--notify");
    CHECK(n.shown == 1);
    CHECK_STR(n.app_name, "Tailspin");
    CHECK_STR(n.summary, "Couldn't change the exit node");
    CHECK_STR(n.body, "There's no device called \"nosuch\" in the tailnet.");
    CHECK_STR(n.desktop_entry, APP_ID);
    /* A name's markup is the name's: the body escapes it for a server that reads markup, and
     * gives it as it is to one that doesn't. */
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: Couldn't change the exit node: \"Caf\xc3\xa9\xe2\x80\x99s "
                         "<b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80\" doesn't offer an "
                         "exit node.\n",
                         "--exit-node=nCafe7CNTRL", "--notify");
    CHECK(n.shown == 2);
    CHECK_STR(n.body, "\"Caf\xc3\xa9\xe2\x80\x99s &lt;b&gt;&amp;amp; \"quoted\" \xe4\xb8\xad "
                      "\xf0\x9f\x98\x80\" doesn't offer an exit node.");
    n.markup = FALSE;
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: Couldn't change the exit node: \"Caf\xc3\xa9\xe2\x80\x99s "
                         "<b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80\" doesn't offer an "
                         "exit node.\n",
                         "--exit-node=nCafe7CNTRL", "--notify");
    CHECK(n.shown == 3);
    CHECK_STR(n.body, "\"Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad "
                      "\xf0\x9f\x98\x80\" doesn't offer an exit node.");
    n.markup = TRUE;
    /* In a Flatpak, whose sandbox has no notification server, through the desktop's portal, which
     * takes the body as text, each failure's in place of the last; without the portal, on stderr
     * alone, never through the server. */
    {
        TestPortal portal;

        cmd.flatpak = TRUE;
        CHECK(test_portal_start(&portal, "actions", address));
        CHECK_TAILSPIN_FAILS(&cmd,
                             "tailspin: Couldn't change the exit node: \"Caf\xc3\xa9\xe2\x80\x99s "
                             "<b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80\" doesn't offer an "
                             "exit node.\n",
                             "--exit-node=nCafe7CNTRL", "--notify");
        CHECK(portal.added == 1 && n.shown == 3);
        CHECK_STR(portal.id, "action-failed");
        CHECK_STR(portal.title, "Couldn't change the exit node");
        CHECK_STR(portal.body, "\"Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad "
                               "\xf0\x9f\x98\x80\" doesn't offer an exit node.");
        CHECK(portal.action == NULL && portal.target == NULL);
        CHECK_TAILSPIN_FAILS(&cmd,
                             "tailspin: Couldn't change the exit node: there's no device called "
                             "\"nosuch\" in the tailnet.\n",
                             "--exit-node=nosuch", "--notify");
        CHECK(portal.added == 2 && n.shown == 3);
        CHECK_STR(portal.id, "action-failed");
        CHECK_STR(portal.body, "There's no device called \"nosuch\" in the tailnet.");
        test_portal_stop(&portal);
        CHECK_TAILSPIN_FAILS(&cmd,
                             "tailspin: Couldn't change the exit node: there's no device called "
                             "\"nosuch\" in the tailnet.\n",
                             "--exit-node=nosuch", "--notify");
        CHECK(n.shown == 3);
        cmd.flatpak = FALSE;
    }
    scenario(fake, "{\"deny_writes\": true}");
    said = not_operator("Couldn't disconnect");
    CHECK_TAILSPIN_FAILS(&cmd, said, "--disconnect", "--notify");
    g_free(said);
    CHECK(n.shown == 4);
    CHECK_STR(n.summary, "Couldn't disconnect");
    said = not_operator_body();
    CHECK_STR(n.body, said);
    g_free(said);
    /* A body that starts with tailscaled's name keeps it as it's written. */
    scenario(fake, "{\"suggestable\": []}");
    send_fake(fake, "PATCH", "/localapi/v0/prefs", "{\"ExitNodeID\": \"\", \"ExitNodeIDSet\": true}");
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: Couldn't turn on the exit node: tailscaled doesn't remember an "
                         "exit node to turn back on, nor recommend one that's online.\n",
                         "--use-exit-node", "--notify");
    CHECK(n.shown == 5);
    CHECK_STR(n.summary, "Couldn't turn on the exit node");
    CHECK_STR(n.body, "tailscaled doesn't remember an exit node to turn back on, nor recommend one "
                      "that's online.");
    /* Refused by the administrator's policy. */
    set_policy("[Policy]\nExitNodesPicker=lock\n");
    CHECK_TAILSPIN_FAILS(&cmd, "tailspin: Couldn't turn on the exit node: " REFUSED "\n",
                         "--use-exit-node", "--notify");
    clear_policy();
    CHECK(n.shown == 6);
    CHECK_STR(n.summary, "Couldn't turn on the exit node");
    CHECK_STR(n.body, "This computer's administrator doesn't allow it.");

    /* A Tailspin that quits while it runs the action: the command line says so, in a
     * notification too. */
    id = ts_client_app_id(APP_ID, &fake->addr);
    CHECK(quitter_start(&q, address, id));
    CHECK_TAILSPIN_FAILS(&cmd,
                         "tailspin: The Tailspin running for this tailscaled quit before saying "
                         "how the action went.\n",
                         "--connect", "--notify");
    CHECK(q.invocation != NULL && n.shown == 7);
    CHECK_STR(n.summary, "Couldn't connect");
    CHECK_STR(n.body,
              "The Tailspin running for this tailscaled quit before saying how the action went.");
    quitter_stop(&q);

    /* The test stands in for the Tailspin running: first one that doesn't answer the command
     * line, as one from before it did, or one still starting; the command line does it itself. */
    started = primary_start(&p, id, fake);
    if (started) {
        scenario(fake, "{}");
        CHECK(TAILSPIN(&cmd, "--disconnect") == 0);
        CHECK(!wants_running(fake) && p.watch.done == 0);
    }
    if (started && primary_answer(&p)) {
        client = test_bus_connect("actions", address);
        CHECK(client != NULL);
        if (client != NULL) {
            test_on_bus(fake, &p, client);
            test_handed_over(fake, &p, &cmd);
            /* Handed over, the command line says why one failed on stderr alone, or, with
             * --notify, in a notification too: either way, the Tailspin running leaves it to the
             * command line. */
            CHECK(n.shown == 7);
            scenario(fake, "{\"deny_writes\": true}");
            said = not_operator("Couldn't connect");
            CHECK_TAILSPIN_FAILS(&cmd, said, "--connect", "--notify");
            g_free(said);
            CHECK(n.shown == 8 && p.watch.reports);
            CHECK_STR(n.summary, "Couldn't connect");
            said = not_operator_body();
            CHECK_STR(n.body, said);
            g_free(said);
            /* On a desktop that shows no notifications, the Tailspin running says why itself. */
            notifications_close(&n);
            CHECK(wait_name_gone(client, "org.freedesktop.Notifications"));
            said = not_operator("Couldn't connect");
            CHECK_TAILSPIN_FAILS(&cmd, said, "--connect", "--notify");
            g_free(said);
            CHECK(p.watch.has_platform_data && !p.watch.reports && n.shown == 8);
            test_desktop_file(fake, desktop, &p, &cmd);
            g_object_unref(client);
        }
    }
    primary_stop(&p);
    notifications_stop(&n);
    g_free(id);
    g_free(cmd.socket);
}

/* Keeps the names Tailspin takes on the test's bus, as NameOwnerChanged tells of them. */
static void on_name_taken(GDBusConnection *connection, const char *sender, const char *path,
                          const char *interface, const char *signal, GVariant *parameters,
                          gpointer data)
{
    const char *name, *old_owner, *new_owner;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    g_variant_get(parameters, "(&s&s&s)", &name, &old_owner, &new_owner);
    if (new_owner[0] != '\0')
        g_ptr_array_add(data, g_strdup(name));
}

/*
 * Tailspin started by D-Bus for the desktop's search, as its service file starts it, with
 * --gapplication-service and no --socket, takes the default socket's name, which D-Bus started it
 * for, though TAILSPIN_SOCKET names another tailscaled's, the fake's. Without a display, it ends as
 * it starts GTK, once it has taken its name, before it could read any tailscaled.
 */
static void test_service_name(const fake_daemon *fake, const char *address, const char *tailspin)
{
    GDBusConnection *client = test_bus_connect("actions", address);
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    char *socket = g_strdup_printf("tcp:%s:%s", fake->addr.host, fake->addr.port);
    char *dir = g_dir_make_tmp("tailspin-actions-XXXXXX", NULL);
    Child c = {FALSE, -1, NULL, NULL};
    GSubprocessLauncher *launcher;
    GSubprocess *process;
    GError *error = NULL;
    GVariant *reply;
    guint subscription;

    CHECK(client != NULL && dir != NULL);
    if (client == NULL || dir == NULL)
        goto out;
    subscription = g_dbus_connection_signal_subscribe(
        client, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
        "/org/freedesktop/DBus", APP_ID, G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, on_name_taken,
        names, NULL);
    /* A call answered after the bus took the match, which it then applies. */
    reply = g_dbus_connection_call_sync(client, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                        "org.freedesktop.DBus", "GetId", NULL, NULL,
                                        G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_setenv(launcher, "DBUS_SESSION_BUS_ADDRESS", address, TRUE);
    g_subprocess_launcher_setenv(launcher, "GIO_USE_VFS", "local", TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", dir, TRUE);
    g_subprocess_launcher_setenv(launcher, "TAILSPIN_SOCKET", socket, TRUE);
    /* X11's alone, and none: a Wayland compositor's socket in XDG_RUNTIME_DIR would let GTK start,
     * WAYLAND_DISPLAY or not. */
    g_subprocess_launcher_setenv(launcher, "GDK_BACKEND", "x11", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "DISPLAY");
    g_subprocess_launcher_unsetenv(launcher, "WAYLAND_DISPLAY");
    process = g_subprocess_launcher_spawn(launcher, &error, tailspin, "--gapplication-service",
                                          NULL);
    g_object_unref(launcher);
    CHECK(process != NULL);
    if (process == NULL) {
        fprintf(stderr, "actions: can't run %s: %s\n", tailspin, error->message);
        g_error_free(error);
    } else {
        g_subprocess_communicate_utf8_async(process, NULL, NULL, on_child_done, &c);
        CHECK(wait_for(&c.done));
        if (!c.done) {
            g_subprocess_force_exit(process);
            CHECK(wait_for(&c.done));
        }
        /* It ended as GTK found no display to start on. */
        CHECK(c.status != 0);
        g_object_unref(process);
    }
    /* What the bus said before it answers this has come in. */
    reply = g_dbus_connection_call_sync(client, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                        "org.freedesktop.DBus", "GetId", NULL, NULL,
                                        G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    while (g_main_context_iteration(NULL, FALSE))
        ;
    CHECK(names->len == 1);
    if (names->len == 1)
        CHECK_STR(g_ptr_array_index(names, 0), APP_ID);
    g_dbus_connection_signal_unsubscribe(client, subscription);
    g_free(c.out);
    g_free(c.err);
out:
    if (dir != NULL)
        g_rmdir(dir);
    if (client != NULL)
        g_object_unref(client);
    g_free(dir);
    g_free(socket);
    g_ptr_array_unref(names);
}

int main(int argc, char **argv)
{
    char *address = NULL;
    gboolean missing;
    GSubprocess *bus;
    fake_daemon fake;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 6) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT DBUS_CONFIG TAILSPIN DESKTOP_FILE\n", argv[0]);
        return 2;
    }
    /* A GLib warning or critical ends the test. Files are GIO's own, not gvfs's, which would
     * look for its daemon on the session bus. The session bus is the test's own: set before
     * any thread starts, as setenv isn't thread-safe. */
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    g_setenv("GIO_USE_VFS", "local", TRUE);
    bus = test_bus_start("actions", argv[3], &address, &missing);
    if (bus != NULL)
        g_setenv("DBUS_SESSION_BUS_ADDRESS", address, TRUE);
    /* None left by a run cut short: each test sets the one it needs. */
    clear_policy();
    if (fake_start(&fake, argv[1], argv[2], "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, "actions: couldn't start the fake tailscaled\n");
        if (bus != NULL)
            g_subprocess_force_exit(bus);
        return 1;
    }
    test_actions(&fake);
    test_long_queue(&fake);
    test_command_line(&fake, argv[4]);
    if (bus != NULL) {
        /* An application connects to the session bus as it starts: the test's. */
        test_held(&fake);
        test_bus(&fake, address, argv[4], argv[5]);
        test_service_name(&fake, address, argv[4]);
    } else if (missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf("actions: skipped the tests on a bus: dbus-daemon isn't installed\n");
        test_desktop_file(&fake, argv[5], NULL, NULL);
    } else {
        CHECK(bus != NULL);
    }
    fake_stop(&fake);
    clear_policy();
    test_desktop_file_valid(argv[5]);
    if (bus != NULL)
        test_bus_stop(bus);
    g_free(address);
    return check_report("actions");
}
