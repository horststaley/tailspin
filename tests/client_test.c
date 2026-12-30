/* The GLib client against the fake LocalAPI: run as `client PYTHON FAKE_SCRIPT`. */
#include <arpa/inet.h>
#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>

#include "check.h"
#include "core/fields.h"
#include "core/json.h"
#include "core/suggest.h"
#include "core/tar.h"
#include "fake.h"
#include "ui/bus.h"
#include "ui/client.h"
#include "ui/settings.h"

typedef struct {
    GMainLoop *loop;
    gboolean done;
    TsSnapshot *snapshot;
    ts_localapi_response *resp;
    TsNetcheck *check;
} Waiter;

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    (void)source;
    w->snapshot = ts_client_fetch_finish(result);
    w->done = TRUE;
    g_main_loop_quit(w->loop);
}

static void on_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    (void)source;
    w->resp = ts_client_send_finish(result);
    w->done = TRUE;
    g_main_loop_quit(w->loop);
}

static gboolean on_timeout(gpointer data)
{
    Waiter *w = data;

    g_main_loop_quit(w->loop);
    return G_SOURCE_REMOVE;
}

static void wait_for(Waiter *w)
{
    guint timeout = g_timeout_add_seconds(20, on_timeout, w);

    g_main_loop_run(w->loop);
    CHECK(w->done);
    if (w->done)
        g_source_remove(timeout);
}

static TsSnapshot *fetch(const ts_localapi_addr *addr, GCancellable *cancellable, gboolean cancel)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};

    ts_client_fetch_async(addr, NULL, cancellable, on_fetched, &w);
    if (cancel)
        g_cancellable_cancel(cancellable);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.snapshot;
}

/* A fetch of the status and the parts reads names alone. */
static TsSnapshot *fetch_some(const ts_localapi_addr *addr, unsigned reads)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};

    ts_client_fetch_some_async(addr, reads, NULL, NULL, on_fetched, &w);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.snapshot;
}

static ts_localapi_response *send_request(const ts_localapi_addr *addr, const char *method,
                                          const char *path, const char *body, int timeout_ms)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};

    ts_client_send_async(addr, method, path, body, timeout_ms, NULL, NULL, on_sent, &w);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.resp;
}

static void test_fetch(const fake_daemon *fake)
{
    TsSnapshot *s;
    gint64 before, after;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok && s->error == NULL);
    if (s == NULL)
        return;
    CHECK(s->status.backend_state == TS_BACKEND_RUNNING && s->status.n_peers == 6);
    CHECK(s->prefs.want_running);
    CHECK_STR(s->prefs.exit_node_id, "nExit3CNTRL");
    CHECK(s->have_profiles && !s->profiles_refused && s->n_profiles == 2);
    CHECK_STR(s->profile.id, "a1b2");
    if (s->n_profiles == 2)
        CHECK_STR(s->profiles[1].name, "alex_w@work.example");
    CHECK(s->have_services && s->services.n_services == 4);
    if (s->services.n_services == 4) {
        CHECK_STR(s->services.services[0].name, "svc:intranet");
        CHECK_STR(s->services.services[3].label, "Team <Wiki> & Docs");
    }
    CHECK_STR(s->suggestion.id, "nMullvad13CNTRL");
    CHECK_STR(s->suggestion.name, "de-fra-wg-002.mullvad.ts.net.");
    ts_snapshot_free(s);

    /* tailscaled shows the accounts to root and its operator alone; the rest
     * of what it shows still makes a snapshot. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"deny_writes\":true}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok);
    if (s == NULL)
        return;
    CHECK(s->status.backend_state == TS_BACKEND_RUNNING);
    CHECK(!s->have_profiles && s->n_profiles == 0 && s->profiles == NULL && s->profile.id == NULL);
    CHECK(s->profiles_refused);
    ts_snapshot_free(s);

    /* The traffic's time is when the status came, not when the fetch's eight other reads, the
     * prefs, the profiles, the files, the services, the policy, the recommendation and Taildrive's
     * shares, are done: from a tailscaled that takes a tenth of a second over each, 0.8 seconds
     * before. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"read_delay\": 0.1}") == 200);
    before = ts_client_boot_time();
    s = fetch(&fake->addr, NULL, FALSE);
    after = ts_client_boot_time();
    CHECK(s != NULL && s->ok);
    if (s == NULL)
        return;
    CHECK(s->read_at >= before + 100000 && after - s->read_at >= 650000);
    ts_snapshot_free(s);
}

/* tailscaled lists services from 1.98 on, once it has a network map; otherwise, or when its answer
 * can't be read, the snapshot has none, and is still made. Only a list it read says that there are
 * none, which drops the pinned services. */
static void test_fetch_services(const fake_daemon *fake)
{
    static const struct {
        const char *scenario;
        gboolean listed;
    } cases[] = {
        {"{\"pre_services\":true}", FALSE},
        {"{\"broken_services\":true}", FALSE},
        {"{\"services\":{}}", TRUE},
        {"{\"state\":\"needs-login\"}", FALSE},
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TsSnapshot *s;

        CHECK(fake_control(fake, "POST", "/fake/scenario", cases[i].scenario) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(s->services.n_services == 0 && s->services.services == NULL);
        CHECK(s->have_services == cases[i].listed);
        ts_snapshot_free(s);
    }
}

/* tailscaled's system policy comes with what the window reads, as tailscaled enforces it: the
 * prefs show what it sets, "auto:any" for the exit node too. Without one, or without the request,
 * or before 1.64, nothing is set. */
static void test_fetch_daemon_policy(const fake_daemon *fake)
{
    static const struct {
        const char *scenario, *exit_node, *automatic;
        bool uses_auto; /* what ts_prefs_uses_auto_exit_node makes of it */
    } autos[] = {
        {"{\"syspolicy\":{\"ExitNodeID\":\"auto:any\"}}", "nMullvad13CNTRL", "any", true},
        {"{\"suggestable\":[],\"syspolicy\":{\"ExitNodeID\":\"auto:any\"}}", "nExit3CNTRL", "any",
         true},
        {"{\"version\":\"1.84.1\",\"syspolicy\":{\"ExitNodeID\":\"auto:any\"}}", "nMullvad13CNTRL", "",
         false},
        {"{\"version\":\"1.84.1\",\"suggestable\":[],\"syspolicy\":{\"ExitNodeID\":\"auto:any\"}}",
         "auto:any", "", true},
        {"{\"version\":\"1.68.2\",\"syspolicy\":{\"ExitNodeID\":\"auto:any\"}}", "auto:any", "", true},
    };
    static const char *const unset[] = {
        "{}",
        "{\"pre_policy\":true,\"syspolicy\":{\"AlwaysOn.Enabled\":true}}",
        "{\"old\":true}",
    };
    TsSnapshot *s;

    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"syspolicy\":{\"ExitNodeID\":\"nBackup4CNTRL\",\"AlwaysOn.Enabled\":true,"
                       "\"UseTailscaleDNSSettings\":\"never\",\"UseTailscaleSubnets\":\"always\","
                       "\"ExitNodeAllowLANAccess\":{\"Error\":\"not a string\"},"
                       "\"AdminConsole\":\"hide\"}}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok);
    if (s != NULL) {
        CHECK(s->daemon_policy.exit_node_id && !s->daemon_policy.exit_node_ip &&
              !s->daemon_policy.exit_node_override && s->daemon_policy.always_on);
        CHECK(s->daemon_policy.tailscale_dns == TS_DAEMON_NEVER &&
              s->daemon_policy.subnet_routes == TS_DAEMON_ALWAYS &&
              s->daemon_policy.lan_access == TS_DAEMON_USER_DECIDES &&
              s->daemon_policy.run_exit_node == TS_DAEMON_USER_DECIDES);
        CHECK_STR(s->prefs.exit_node_id, "nBackup4CNTRL");
        CHECK(!s->prefs.corp_dns && s->prefs.route_all && s->prefs.want_running);
        ts_snapshot_free(s);
    }
    /* "auto:any" has tailscaled 1.86 and newer choose the exit node itself, as Automatic does: the
     * one it recommends, else the one it has. From 1.70, it has tailscaled use the one it
     * recommended last, with no AutoExitNode, so that it reads as chosen by hand, and the ID
     * itself while it recommends none; before then, it's an ID like another. */
    for (size_t i = 0; i < sizeof autos / sizeof autos[0]; i++) {
        CHECK(fake_control(fake, "POST", "/fake/scenario", autos[i].scenario) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(s->daemon_policy.exit_node_id);
        CHECK(ts_prefs_uses_auto_exit_node(&s->prefs) == autos[i].uses_auto);
        CHECK_STR(s->prefs.auto_exit_node, autos[i].automatic);
        CHECK_STR(s->prefs.exit_node_id, autos[i].exit_node);
        ts_snapshot_free(s);
    }
    for (size_t i = 0; i < sizeof unset / sizeof unset[0]; i++) {
        CHECK(fake_control(fake, "POST", "/fake/scenario", unset[i]) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(!s->daemon_policy.exit_node_id && !s->daemon_policy.always_on &&
              s->daemon_policy.tailscale_dns == TS_DAEMON_USER_DECIDES);
        ts_snapshot_free(s);
    }
}

/* tailscaled recommends an exit node from 1.66 on, while it has one to recommend; otherwise, or when
 * its answer can't be read, the snapshot has none, and is still made. It's asked in every state but
 * those that need a login or an admin's approval, where the actions don't change the exit node. */
static void test_fetch_suggestion(const fake_daemon *fake)
{
    static const struct {
        const char *scenario;
        int asked; /* how many times it's asked for one */
    } cases[] = {
        {"{\"version\":\"1.64.2\"}", 1},
        {"{\"old\":true}", 1},
        {"{\"broken_suggest\":true}", 1},
        {"{\"suggest_error\":\"no preferred DERP, try again later\"}", 1},
        {"{\"suggestable\":[]}", 1},
        {"{\"state\":\"stopped\",\"suggestable\":[]}", 1},
        {"{\"state\":\"no-state\"}", 1}, /* as tailscaled starts, without a network map */
        {"{\"state\":\"needs-login\"}", 0},
        {"{\"state\":\"needs-machine-auth\"}", 0},
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TsSnapshot *s;
        char *requests = NULL;
        int asked = 0;

        CHECK(fake_control(fake, "POST", "/fake/scenario", cases[i].scenario) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(s->suggestion.id == NULL || s->suggestion.id[0] == '\0');
        CHECK(ts_suggestion_find(&s->suggestion, &s->status) == NULL);
        ts_snapshot_free(s);
        CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &requests) == 200);
        for (const char *p = requests; p != NULL && (p = strstr(p, TS_SUGGEST_PATH)) != NULL; p++)
            asked++;
        if (asked != cases[i].asked)
            fprintf(stderr, "client: %s: asked %d times\n", cases[i].scenario, asked);
        CHECK(asked == cases[i].asked);
        free(requests);
    }
    /* A read that doesn't read it asks nothing, and keeps the one read before in the states a read
     * asks in; a plain one asks. */
    {
        static const struct {
            const char *scenario;
            gboolean kept; /* the one read before is the snapshot's: else none */
        } kept[] = {
            {"{}", TRUE},
            {"{\"state\":\"stopped\"}", TRUE},
            {"{\"state\":\"needs-login\"}", FALSE},
        };

        for (size_t i = 0; i < sizeof kept / sizeof kept[0]; i++) {
            TsSnapshot *before, *s;
            char *requests = NULL;

            CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
            before = fetch(&fake->addr, NULL, FALSE);
            CHECK(before != NULL && before->ok && before->asked_suggestion);
            CHECK_STR(before != NULL ? before->suggestion.id : NULL, "nMullvad13CNTRL");
            CHECK(fake_control(fake, "POST", "/fake/scenario", kept[i].scenario) == 200);
            s = fetch_some(&fake->addr, TS_READ_ALL & ~(unsigned)TS_READ_SUGGESTION);
            CHECK(s != NULL && s->ok);
            if (s != NULL && before != NULL) {
                CHECK(!s->asked_suggestion);
                ts_snapshot_keep_unread(s, before);
                ts_snapshot_free(before);
                before = NULL;
                if (kept[i].kept) {
                    CHECK_STR(s->suggestion.id, "nMullvad13CNTRL");
                    CHECK(s->suggestion.name != NULL && s->suggestion.name[0] != '\0');
                } else {
                    CHECK(s->suggestion.id == NULL || s->suggestion.id[0] == '\0');
                }
            }
            if (before != NULL)
                ts_snapshot_free(before);
            if (s != NULL)
                ts_snapshot_free(s);
            CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &requests) == 200);
            CHECK(requests != NULL && strstr(requests, TS_SUGGEST_PATH) == NULL);
            free(requests);
        }
        CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
        {
            TsSnapshot *s = fetch(&fake->addr, NULL, FALSE);

            CHECK(s != NULL && s->asked_suggestion);
            CHECK_STR(s != NULL ? s->suggestion.id : NULL, "nMullvad13CNTRL");
            if (s != NULL)
                ts_snapshot_free(s);
        }
    }
    /* Disconnected, or connecting again, the one it recommends is the snapshot's, as Use Exit Node
     * and Automatic need it then too. */
    for (int i = 0; i < 2; i++) {
        TsSnapshot *s;

        CHECK(fake_control(fake, "POST", "/fake/scenario",
                           i == 0 ? "{\"state\":\"stopped\"}" : "{\"state\":\"starting\"}") == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s != NULL) {
            CHECK(s->status.backend_state == (i == 0 ? TS_BACKEND_STOPPED : TS_BACKEND_STARTING));
            CHECK_STR(s->suggestion.id, "nMullvad13CNTRL");
            CHECK(ts_suggestion_find(&s->suggestion, &s->status) != NULL);
            ts_snapshot_free(s);
        }
    }
}

/* After a switch to an account whose settings don't name the user its operator,
 * tailscaled refuses the accounts, which the window says after a switch. */
static void test_switch_to_other_operator(const fake_daemon *fake)
{
    ts_localapi_response *r;
    TsSnapshot *s;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"work_operator\":false}") == 200);
    r = send_request(&fake->addr, "POST", "/localapi/v0/profiles/c3d4", NULL,
                     TS_LOCALAPI_TIMEOUT_MS);
    CHECK(r != NULL && r->error == TS_LOCALAPI_OK && r->status == 204);
    if (r != NULL)
        ts_client_response_free(r);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok);
    if (s == NULL)
        return;
    CHECK(s->status.backend_state == TS_BACKEND_STOPPED);
    CHECK(!s->have_profiles && s->profiles_refused);
    CHECK_STR(s->prefs.operator_user, "");
    ts_snapshot_free(s);
}

static void test_send(const fake_daemon *fake)
{
    ts_localapi_response *r;
    TsSnapshot *s;
    char *body = ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, false);

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    r = send_request(&fake->addr, "PATCH", "/localapi/v0/prefs", body, TS_LOCALAPI_TIMEOUT_MS);
    free(body);
    CHECK(r != NULL && ts_localapi_succeeded(r));
    if (r != NULL)
        ts_client_response_free(r);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok && s->status.backend_state == TS_BACKEND_STOPPED);
    CHECK(s != NULL && !s->prefs.want_running);
    if (s != NULL)
        ts_snapshot_free(s);

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"deny_writes\":true}") == 200);
    r = send_request(&fake->addr, "POST", "/localapi/v0/login-interactive", NULL,
                     TS_LOCALAPI_TIMEOUT_MS);
    CHECK(r != NULL && r->error == TS_LOCALAPI_OK && r->status == 403);
    if (r != NULL)
        ts_client_response_free(r);

    /* Each request waits as long as it's told to. */
    r = send_request(&fake->addr, "GET", "/fake/slow?ms=2000", NULL, 300);
    CHECK(r != NULL && r->error == TS_LOCALAPI_ERR_TIMEOUT);
    if (r != NULL)
        ts_client_response_free(r);
    r = send_request(&fake->addr, "GET", "/fake/slow?ms=300", NULL, 5000);
    CHECK(r != NULL && r->error == TS_LOCALAPI_OK && r->status == 200);
    if (r != NULL)
        ts_client_response_free(r);
}

static ts_localapi_response *stop_exit_node(const ts_localapi_addr *addr)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};

    ts_client_stop_exit_node_async(addr, TS_LOCALAPI_TIMEOUT_MS, NULL, NULL, on_sent, &w);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.resp;
}

/* Stopping the exit node: tailscaled remembers it for Use Exit Node, unless
 * it's from before 1.64 and answers 404, which then gets the edit instead. */
static void test_stop_exit_node(const fake_daemon *fake)
{
    static const struct {
        const char *scenario;
        const char *remembered;
    } cases[] = {
        {"{}", "nExit3CNTRL"},
        {"{\"old\":true}", ""},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        ts_localapi_response *r;
        TsSnapshot *s;

        CHECK(fake_control(fake, "POST", "/fake/scenario", cases[i].scenario) == 200);
        r = stop_exit_node(&fake->addr);
        CHECK(r != NULL && ts_localapi_succeeded(r));
        if (r != NULL)
            ts_client_response_free(r);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK_STR(s->prefs.exit_node_id, "");
        CHECK_STR(s->prefs.exit_node_prior, cases[i].remembered);
        ts_snapshot_free(s);
    }
}

static void test_unreadable_status(const fake_daemon *fake)
{
    TsSnapshot *s;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_status\":true}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && !s->ok);
    if (s == NULL)
        return;
    CHECK_STR(s->error, "tailscaled's answer couldn't be read, or memory ran out.");
    CHECK(s->status.version == NULL && s->prefs.exit_node_id == NULL);
    ts_snapshot_free(s);
}

static void test_prefs_failure(const fake_daemon *fake)
{
    TsSnapshot *s;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_prefs\":true}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && !s->ok);
    if (s == NULL)
        return;
    CHECK_STR(s->error, "tailscaled answered with status 500: prefs unavailable");
    CHECK(s->status.version == NULL && s->status.peers == NULL && s->prefs.exit_node_id == NULL);
    ts_snapshot_free(s);
}

/* An address nothing listens at, a port just let go of: spec, "tcp:127.0.0.1:PORT". */
static void unused_addr(ts_localapi_addr *addr, char *spec, size_t size)
{
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    close(fd);
    snprintf(spec, size, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    CHECK(ts_localapi_addr_parse(spec, addr));
}

static void test_unreachable(void)
{
    char spec[64], want[128];
    ts_localapi_addr addr;
    TsSnapshot *s;

    unused_addr(&addr, spec, sizeof spec);
    s = fetch(&addr, NULL, FALSE);
    CHECK(s != NULL && !s->ok);
    if (s == NULL)
        return;
    snprintf(want, sizeof want, "Nothing is listening at %s. Is tailscaled running?", spec + 4);
    CHECK_STR(s->error, want);
    ts_snapshot_free(s);
}

/* ---- Sources ---- */

/* A request's source: whether its callback got it, and when and where it was finalized. */
typedef struct {
    GMainLoop *loop;
    GObject *source; /* the one passed, or NULL; not a reference */
    gboolean called, got_source;
    GAsyncResult *result; /* the callback's, a reference to it kept */
    gboolean gone;
    GThread *gone_on;
} SourceWatch;

static gboolean on_timeout_quit(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static void on_source_gone(gpointer data, GObject *was)
{
    SourceWatch *w = data;

    (void)was;
    w->gone = TRUE;
    w->gone_on = g_thread_self();
}

static void on_watched_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    SourceWatch *w = data;

    w->called = TRUE;
    CHECK(!w->gone); /* still held while the callback runs */
    w->got_source = source == w->source;
    w->result = g_object_ref(result);
    g_main_loop_quit(w->loop);
}

/* Starts a watch, its source a new GObject, else NULL. */
static void watch_source(SourceWatch *w, gboolean with_source)
{
    memset(w, 0, sizeof *w);
    w->loop = g_main_loop_new(NULL, FALSE);
    if (with_source) {
        w->source = g_object_new(G_TYPE_OBJECT, NULL);
        g_object_weak_ref(w->source, on_source_gone, w);
    }
}

/* Called once the request started: lets go of the test's reference to the source, waits for the
 * callback, then checks the source was let go of on this thread as it returned, while the
 * GTask, kept, is still there. finish takes the result and frees what it gives. */
static void end_watch(SourceWatch *w, void (*finish)(GAsyncResult *result))
{
    GThread *self = g_thread_self();
    guint timeout = g_timeout_add_seconds(20, on_timeout_quit, w->loop);
    gboolean with_source = w->source != NULL;

    if (with_source)
        g_object_unref(w->source);
    CHECK(!w->gone); /* held while the request is out */
    g_main_loop_run(w->loop);
    CHECK(w->called && w->got_source);
    if (w->called)
        g_source_remove(timeout);
    if (with_source) {
        CHECK(w->gone && w->gone_on == self);
        if (!w->gone)
            g_object_weak_unref(w->source, on_source_gone, w);
    }
    if (w->result != NULL) {
        finish(w->result);
        g_object_unref(w->result);
    }
    g_main_loop_unref(w->loop);
}

static void finish_fetch(GAsyncResult *result)
{
    TsSnapshot *s = ts_client_fetch_finish(result);

    if (s != NULL)
        ts_snapshot_free(s);
}

static void finish_send(GAsyncResult *result)
{
    ts_localapi_response *resp = ts_client_send_finish(result);

    if (resp != NULL)
        ts_client_response_free(resp);
}

static void finish_drive_share(GAsyncResult *result)
{
    TsDriveShared *shared = ts_client_drive_share_finish(result);

    if (shared != NULL)
        ts_drive_shared_free(shared);
}

static void finish_share(GAsyncResult *result)
{
    TsShareChange *change = ts_client_share_finish(result);

    if (change != NULL)
        ts_share_change_free(change);
}

static void finish_transfer(GAsyncResult *result)
{
    ts_transfer_free(ts_client_transfer_finish(result));
}

static void finish_netcheck(GAsyncResult *result)
{
    ts_netcheck_free(ts_client_netcheck_finish(result));
}

static void finish_ping(GAsyncResult *result)
{
    ts_pinged_free(ts_client_ping_finish(result));
}

/* Each kind of request holds its source till its callback returns, then lets it go on the main
 * thread, not on the worker, which may drop the GTask's last reference; and takes NULL. Nothing
 * listens at the address, so each fails, as quickly as it can. */
static void test_sources(void)
{
    const char *dir = g_get_tmp_dir();
    char spec[64];
    ts_localapi_addr addr;
    SourceWatch w;
    GFile *file = g_file_new_for_path("/dev/null"), *folder = g_file_new_for_path(dir);

    unused_addr(&addr, spec, sizeof spec);
    for (int with_source = 1; with_source >= 0; with_source--) {
        watch_source(&w, with_source);
        ts_client_fetch_some_async(&addr, TS_READ_PREFS, w.source, NULL, on_watched_reply, &w);
        end_watch(&w, finish_fetch);
        watch_source(&w, with_source);
        ts_client_send_async(&addr, "POST", "/localapi/v0/start", "{}", TS_LOCALAPI_TIMEOUT_MS,
                             w.source, NULL, on_watched_reply, &w);
        end_watch(&w, finish_send);
        watch_source(&w, with_source);
        ts_client_drive_share_async(&addr, dir, "folder", w.source, NULL, on_watched_reply, &w);
        end_watch(&w, finish_drive_share);
        watch_source(&w, with_source);
        ts_client_share_port_async(&addr, "self.example.ts.net", 443, 8080, FALSE, w.source,
                                   NULL, on_watched_reply, &w);
        end_watch(&w, finish_share);
        watch_source(&w, with_source);
        ts_client_send_file_async(&addr, "nPeer1CNTRL", "nSelf1CNTRL", FALSE, "a1b2", file,
                                  w.source, NULL, NULL, NULL, on_watched_reply, &w);
        end_watch(&w, finish_transfer);
        watch_source(&w, with_source);
        ts_client_save_file_async(&addr, "a.txt", "a1b2", folder, w.source, NULL, NULL, NULL,
                                  on_watched_reply, &w);
        end_watch(&w, finish_transfer);
        watch_source(&w, with_source);
        ts_client_delete_file_async(&addr, "a.txt", "a1b2", w.source, NULL, on_watched_reply,
                                    &w);
        end_watch(&w, finish_transfer);
        watch_source(&w, with_source);
        ts_client_netcheck_async(&addr, NULL, w.source, NULL, on_watched_reply, &w);
        end_watch(&w, finish_netcheck);
        watch_source(&w, with_source);
        ts_client_ping_async(&addr, "100.64.0.2", 1000, w.source, NULL, on_watched_reply, &w);
        end_watch(&w, finish_ping);
    }
    g_object_unref(file);
    g_object_unref(folder);
}

static void test_cancelled(const fake_daemon *fake)
{
    GCancellable *cancellable = g_cancellable_new();

    CHECK(fetch(&fake->addr, cancellable, TRUE) == NULL);
    g_object_unref(cancellable);
}

/* Each tailscaled has a Tailspin of its own, the default socket's the plain ID. */
static void test_app_id(void)
{
    static const char *const specs[] = {
        NULL, TS_LOCALAPI_DEFAULT_SOCKET, "unix:" TS_LOCALAPI_DEFAULT_SOCKET,
        "/run/tailspin-test.sock", "unix:/run/tailspin-test.sock",
        "tcp:127.0.0.1:41112", "tcp:127.0.0.1:41113", "tcp:[::1]:41112",
    };
    static const size_t distinct[] = {0, 3, 5, 6, 7}; /* one for each tailscaled */
    char *ids[G_N_ELEMENTS(specs)];

    for (size_t i = 0; i < G_N_ELEMENTS(specs); i++) {
        ts_localapi_addr addr;

        CHECK(ts_localapi_addr_parse(specs[i], &addr));
        ids[i] = ts_client_app_id("org.example.App", &addr);
        CHECK(g_application_id_is_valid(ids[i]));
    }
    for (size_t i = 0; i < 3; i++)
        CHECK_STR(ids[i], "org.example.App");
    CHECK(g_str_has_prefix(ids[3], "org.example.App.Socket_"));
    CHECK_STR(ids[4], ids[3]); /* the same socket, however it's written */
    for (size_t i = 0; i < G_N_ELEMENTS(distinct); i++)
        for (size_t j = i + 1; j < G_N_ELEMENTS(distinct); j++)
            CHECK(strcmp(ids[distinct[i]], ids[distinct[j]]) != 0);
    for (size_t i = 0; i < G_N_ELEMENTS(specs); i++)
        g_free(ids[i]);
}

/* ---- Taildrop ---- */

typedef struct {
    GMainLoop *loop;
    gboolean done;
    TsTransfer *transfer;
    guint64 last_done, total;
    int reports;
    gboolean late_report;          /* a report came after the transfer's callback */
    GCancellable *cancel_on_report; /* cancelled at the first report */
    gboolean cancel_at_end;         /* only at the report that all of it went */
    const char *unlink_on_report;   /* a file removed at the first report */
    const fake_daemon *switch_fake; /* switched to another account at the first report */
} TransferWaiter;

static void on_transfer_progress(guint64 done, guint64 total, gpointer data)
{
    TransferWaiter *w = data;

    if (w->done)
        w->late_report = TRUE;
    w->reports++;
    w->last_done = done;
    w->total = total;
    if (w->cancel_on_report != NULL && (!w->cancel_at_end || done >= total))
        g_cancellable_cancel(w->cancel_on_report);
    if (w->switch_fake != NULL) {
        CHECK(fake_control(w->switch_fake, "POST", "/localapi/v0/profiles/c3d4", NULL) == 204);
        w->switch_fake = NULL;
    }
    if (w->unlink_on_report != NULL) {
        CHECK(g_unlink(w->unlink_on_report) == 0);
        w->unlink_on_report = NULL;
    }
}

static void on_transferred(GObject *source, GAsyncResult *result, gpointer data)
{
    TransferWaiter *w = data;

    (void)source;
    w->transfer = ts_client_transfer_finish(result);
    w->done = TRUE;
    g_main_loop_quit(w->loop);
}

static gboolean on_transfer_timeout(gpointer data)
{
    g_main_loop_quit(((TransferWaiter *)data)->loop);
    return G_SOURCE_REMOVE;
}

/* Waits for the transfer, then a little more, for any report that comes too late. */
static void wait_transfer(TransferWaiter *w)
{
    guint timeout = g_timeout_add_seconds(30, on_transfer_timeout, w);

    g_main_loop_run(w->loop);
    CHECK(w->done);
    if (w->done)
        g_source_remove(timeout);
    for (int i = 0; i < 20; i++) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(5000);
    }
    CHECK(!w->late_report);
    g_main_loop_unref(w->loop);
}

/* The account the fake is on now; malloc'd. */
static char *current_account(const fake_daemon *fake)
{
    char *body = NULL, *id = NULL;
    ts_profile p = {0};

    if (fake_control_body(fake, "GET", "/localapi/v0/profiles/current", NULL, &body) == 200 &&
        body != NULL && ts_profile_parse(body, strlen(body), &p))
        id = g_strdup(p.id);
    ts_profile_clear(&p);
    free(body);
    CHECK(id != NULL);
    return id != NULL ? id : g_strdup("");
}

/* Sends from the fake's own device, nSelf1CNTRL, on the account profile, to a peer that runs
 * Windows or not. */
static TsTransfer *send_file_on(const fake_daemon *fake, const char *peer, gboolean windows,
                                const char *profile, const char *path, TransferWaiter *w,
                                GCancellable *cancellable)
{
    GFile *file = g_file_new_for_path(path);

    w->loop = g_main_loop_new(NULL, FALSE);
    ts_client_send_file_async(&fake->addr, peer, "nSelf1CNTRL", windows, profile, file, NULL,
                              cancellable, on_transfer_progress, w, on_transferred, w);
    g_object_unref(file);
    wait_transfer(w);
    return w->transfer;
}

/* Sends on the account the fake is on. */
static TsTransfer *send_file_to(const fake_daemon *fake, const char *peer, gboolean windows,
                                const char *path, TransferWaiter *w, GCancellable *cancellable)
{
    char *profile = current_account(fake);
    TsTransfer *t = send_file_on(fake, peer, windows, profile, path, w, cancellable);

    g_free(profile);
    return t;
}

static TsTransfer *send_file(const fake_daemon *fake, const char *peer, const char *path,
                             TransferWaiter *w, GCancellable *cancellable)
{
    return send_file_to(fake, peer, FALSE, path, w, cancellable);
}

/* Cancels a transfer once the fake is asked to delete a waiting file. */
typedef struct {
    const fake_daemon *fake;
    GCancellable *cancellable;
    gboolean cancelled;
} DeleteWatch;

static gboolean cancel_once_deleting(gpointer data)
{
    DeleteWatch *watch = data;
    char *body = NULL;
    gboolean deleting =
        fake_control_body(watch->fake, "GET", "/fake/requests", NULL, &body) == 200 &&
        body != NULL && strstr(body, "\"DELETE\"") != NULL;

    free(body);
    if (!deleting)
        return G_SOURCE_CONTINUE;
    g_cancellable_cancel(watch->cancellable);
    watch->cancelled = TRUE;
    return G_SOURCE_REMOVE;
}

/* Saves from the account profile: none when NULL, which isn't fetched. */
static TsTransfer *save_file_from(const fake_daemon *fake, const char *name, const char *profile,
                                  const char *dir, TransferWaiter *w, GCancellable *cancellable)
{
    GFile *folder = g_file_new_for_path(dir);

    w->loop = g_main_loop_new(NULL, FALSE);
    ts_client_save_file_async(&fake->addr, name, profile, folder, NULL, cancellable,
                              on_transfer_progress, w, on_transferred, w);
    g_object_unref(folder);
    wait_transfer(w);
    return w->transfer;
}

/* Saves from the account the fake is on. */
static TsTransfer *save_file(const fake_daemon *fake, const char *name, const char *dir,
                             TransferWaiter *w, GCancellable *cancellable)
{
    char *profile = current_account(fake);
    TsTransfer *t = save_file_from(fake, name, profile, dir, w, cancellable);

    g_free(profile);
    return t;
}

/* Deletes on the account profile: none when NULL, which isn't made. */
static TsTransfer *delete_file(const fake_daemon *fake, const char *name, const char *profile,
                               TransferWaiter *w)
{
    w->loop = g_main_loop_new(NULL, FALSE);
    ts_client_delete_file_async(&fake->addr, name, profile, NULL, NULL, on_transferred, w);
    wait_transfer(w);
    return w->transfer;
}

/* The last file the fake was sent: its peer, name and size; how many it was sent. */
static size_t last_sent(const fake_daemon *fake, char **peer, char **name, gint64 *size)
{
    char *body = NULL;
    ts_json_doc doc;
    size_t count = 0;

    *peer = *name = NULL;
    *size = -1;
    if (fake_control_body(fake, "GET", "/fake/sent", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        count = ts_json_count(&doc, 0);
        if (count > 0) {
            size_t item = ts_json_first(&doc, 0);
            for (size_t k = 1; k < count; k++)
                item = ts_json_skip(&doc, item);
            *peer = ts_json_get_string(&doc, ts_json_object_get(&doc, item, "peer"));
            *name = ts_json_get_string(&doc, ts_json_object_get(&doc, item, "name"));
            CHECK(ts_json_get_int64(&doc, ts_json_object_get(&doc, item, "size"), size));
        }
        ts_json_free(&doc);
    }
    free(body);
    return count;
}

/* How many files the fake was sent. */
static size_t last_sent_count(const fake_daemon *fake)
{
    char *peer, *name;
    gint64 size;
    size_t count = last_sent(fake, &peer, &name, &size);

    free(peer);
    free(name);
    return count;
}

static void check_last_sent(const fake_daemon *fake, size_t count, const char *peer,
                            const char *name, gint64 size)
{
    char *got_peer, *got_name;
    gint64 got_size;

    CHECK(last_sent(fake, &got_peer, &got_name, &got_size) == count);
    CHECK_STR(got_peer, peer);
    CHECK_STR(got_name, name);
    CHECK(got_size == size);
    free(got_peer);
    free(got_name);
}

static void write_text(const char *path, const char *text)
{
    CHECK(g_file_set_contents(path, text, -1, NULL));
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);

    if (dir != NULL) {
        const char *name;
        while ((name = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, name, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR) && !g_file_test(child, G_FILE_TEST_IS_SYMLINK))
                remove_tree(child);
            else
                CHECK(g_unlink(child) == 0);
            g_free(child);
        }
        g_dir_close(dir);
    }
    CHECK(g_rmdir(path) == 0);
}

static void test_waiting_files(const fake_daemon *fake)
{
    TsSnapshot *s;

    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"data\":\"hello\"}]}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->have_files && !s->files_refused && s->n_files == 1);
    if (s != NULL && s->n_files == 1) {
        CHECK_STR(s->files[0].name, "a.txt");
        CHECK(s->files[0].size == 5);
    }
    if (s != NULL)
        ts_snapshot_free(s);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"deny_writes\":true}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->ok && !s->have_files && s->files_refused && s->n_files == 0);
    if (s != NULL)
        ts_snapshot_free(s);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->have_files && s->n_files == 0 && s->files == NULL);
    if (s != NULL)
        ts_snapshot_free(s);
}

static gboolean cancel_soon(gpointer cancellable)
{
    g_cancellable_cancel(cancellable);
    return G_SOURCE_REMOVE;
}

/* A send or a save cancelled while tailscaled is slow to say which account it's on ends at once,
 * cancelled, rather than once the read times out. */
static void test_account_read_cancelled(const fake_daemon *fake, const char *dir)
{
    char *notes = g_build_filename(dir, "slow-account.txt", NULL);
    char *account = current_account(fake);
    GCancellable *cancellable;
    TransferWaiter w;
    TsTransfer *t;
    gint64 started;

    write_text(notes, "n");
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"read_delay\":2.0,\"waiting\":[{\"name\":\"slow.txt\",\"data\":\"s\"}]}") == 200);
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    g_timeout_add(100, cancel_soon, cancellable);
    started = g_get_monotonic_time();
    t = send_file_on(fake, "nLaptop2CNTRL", FALSE, account, notes, &w, cancellable);
    CHECK(t == NULL && g_get_monotonic_time() - started < G_USEC_PER_SEC);
    ts_transfer_free(t);
    g_object_unref(cancellable);
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    g_timeout_add(100, cancel_soon, cancellable);
    started = g_get_monotonic_time();
    t = save_file_from(fake, "slow.txt", account, dir, &w, cancellable);
    CHECK(t == NULL && g_get_monotonic_time() - started < G_USEC_PER_SEC);
    ts_transfer_free(t);
    g_object_unref(cancellable);
    CHECK(last_sent_count(fake) == 0);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    g_unlink(notes);
    g_free(notes);
    g_free(account);
}

static void test_send_files(const fake_daemon *fake, const char *dir)
{
    char *notes = g_build_filename(dir, "notes: draft.txt", NULL);
    char *album = g_build_filename(dir, "Album", NULL);
    char *sub = g_build_filename(album, "sub", NULL);
    char *photo = g_build_filename(album, "a.jpg", NULL);
    char *other = g_build_filename(sub, "b.jpg", NULL);
    char *big = g_build_filename(dir, "big.bin", NULL);
    char *missing = g_build_filename(dir, "missing.txt", NULL);
    char *device = g_build_filename(dir, "aux.c", NULL);
    char *pipe_path = g_build_filename(dir, "pipe", NULL);
    char *empty = g_build_filename(dir, "empty.txt", NULL);
    char *data = g_malloc0(2u << 20);
    GCancellable *cancellable;
    TransferWaiter w;
    TsTransfer *t;
    ts_tar *tar;
    char *where = NULL;
    int err = 0;
    uint64_t tar_size = 0;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    write_text(notes, "draft");
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nLaptop2CNTRL", notes, &w, NULL);
    CHECK(t != NULL && t->local_error == NULL && ts_localapi_succeeded(&t->response));
    CHECK(t != NULL && g_strcmp0(t->name, "notes_ draft.txt") == 0);
    check_last_sent(fake, 1, "nLaptop2CNTRL", "notes_ draft.txt", 5);
    ts_transfer_free(t);

    /* A folder goes as an archive. */
    CHECK(g_mkdir(album, 0755) == 0 && g_mkdir(sub, 0755) == 0);
    write_text(photo, "jpg");
    write_text(other, "jpeg");
    tar = ts_tar_open(album, "Album", -1, &err, &where);
    CHECK(tar != NULL && where == NULL);
    if (tar != NULL) {
        tar_size = ts_tar_size(tar);
        ts_tar_free(tar);
    }
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nExit3CNTRL", album, &w, NULL);
    CHECK(t != NULL && t->local_error == NULL && ts_localapi_succeeded(&t->response));
    CHECK(t != NULL && g_strcmp0(t->name, "Album.tar") == 0);
    check_last_sent(fake, 2, "nExit3CNTRL", "Album.tar", (gint64)tar_size);
    ts_transfer_free(t);

    /* A file in it that can't be read stops it before anything is sent, and is named. */
    if (geteuid() != 0) {
        char *secret = g_build_filename(sub, "secret", NULL);
        char *want = g_strdup_printf("%s couldn't be read: %s.", secret, g_strerror(EACCES));

        write_text(secret, "no");
        CHECK(g_chmod(secret, 0) == 0);
        memset(&w, 0, sizeof w);
        t = send_file(fake, "nExit3CNTRL", album, &w, NULL);
        CHECK(t != NULL && g_strcmp0(t->local_error, want) == 0 && w.reports == 0);
        CHECK(last_sent_count(fake) == 2);
        ts_transfer_free(t);
        CHECK(g_chmod(secret, 0600) == 0 && g_unlink(secret) == 0);
        g_free(want);
        g_free(secret);
    }

    /* What can't be sent. Not to a device whose ID isn't one path segment, nor without an account,
     * nor on another than tailscaled's, before any request. */
    memset(&w, 0, sizeof w);
    t = send_file(fake, "..", notes, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "tailscaled gave the device the ID \"..\".") == 0 &&
          !t->other_account && t->response.status == 0 && t->response.error == TS_LOCALAPI_OK);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "", notes, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "tailscaled gave the device the ID \"\".") == 0 &&
          t->response.status == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file_on(fake, "nLaptop2CNTRL", FALSE, NULL, notes, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0 &&
          !t->other_account && t->response.status == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w); /* the new profile's ID, which is no account */
    t = send_file_on(fake, "nLaptop2CNTRL", FALSE, "", notes, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0 &&
          t->response.status == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file_on(fake, "nLaptop2CNTRL", FALSE, "c3d4", notes, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale is on another account now.") == 0 &&
          t->response.status == 0);
    ts_transfer_free(t);
    CHECK(last_sent_count(fake) == 2);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nLaptop2CNTRL", missing, &w, NULL);
    CHECK(t != NULL && t->local_error != NULL && g_str_has_prefix(t->local_error, "The file couldn't be read"));
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nRouter5CNTRL", notes, &w, NULL); /* someone else's */
    CHECK(t != NULL && t->local_error == NULL && t->response.error == TS_LOCALAPI_OK &&
          t->response.status == 404);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nBackup4CNTRL", notes, &w, NULL); /* offline */
    CHECK(t != NULL && t->local_error == NULL && t->response.error == TS_LOCALAPI_OK &&
          t->response.status == 502);
    ts_transfer_free(t);
    /* A named pipe isn't waited on: nothing would ever write to it. */
    CHECK(mkfifo(pipe_path, 0600) == 0);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nLaptop2CNTRL", pipe_path, &w, NULL);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Only files and folders can be sent.") == 0);
    ts_transfer_free(t);
    /* Nor is a Unix socket, which can't be opened; skipped where sockets can't be made. */
    {
        char *sock = g_build_filename(dir, "sock", NULL);
        struct sockaddr_un sa = {.sun_family = AF_UNIX};
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

        g_strlcpy(sa.sun_path, sock, sizeof sa.sun_path);
        if (fd >= 0 && bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0) {
            memset(&w, 0, sizeof w);
            t = send_file(fake, "nLaptop2CNTRL", sock, &w, NULL);
            CHECK(t != NULL && g_strcmp0(t->local_error, "Only files and folders can be sent.") == 0);
            ts_transfer_free(t);
            CHECK(g_unlink(sock) == 0);
        } else {
            printf("skipped sending a Unix socket: Unix sockets aren't available here\n");
        }
        if (fd >= 0)
            close(fd);
        g_free(sock);
    }

    /* A device's name on Windows goes with a '_' there only. */
    write_text(device, "int main;");
    memset(&w, 0, sizeof w);
    t = send_file_to(fake, "nLaptop2CNTRL", TRUE, device, &w, NULL);
    CHECK(t != NULL && ts_localapi_succeeded(&t->response) && g_strcmp0(t->name, "aux_.c") == 0);
    check_last_sent(fake, 3, "nLaptop2CNTRL", "aux_.c", 9);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nLaptop2CNTRL", device, &w, NULL);
    CHECK(t != NULL && ts_localapi_succeeded(&t->response) && g_strcmp0(t->name, "aux.c") == 0);
    ts_transfer_free(t);

    /* Reports come as it goes, and stop with it. */
    CHECK(g_file_set_contents(big, data, 1u << 20, NULL));
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"put_delay\":0.02}") == 200);
    memset(&w, 0, sizeof w);
    t = send_file(fake, "nLaptop2CNTRL", big, &w, NULL);
    CHECK(t != NULL && ts_localapi_succeeded(&t->response));
    CHECK(w.reports >= 1 && w.total == (1u << 20) && w.last_done <= w.total);
    ts_transfer_free(t);

    /* Cancelled at the first report, while the body goes: 32 MiB, more than the
     * sockets between hold, so the cancel comes before all of it went. */
    {
        FILE *f = fopen(big, "wb");

        CHECK(f != NULL);
        for (int i = 0; f != NULL && i < 16; i++)
            CHECK(fwrite(data, 1, 2u << 20, f) == 2u << 20);
        if (f != NULL)
            CHECK(fclose(f) == 0);
    }
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"put_delay\":0.05}") == 200);
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    w.cancel_on_report = cancellable;
    t = send_file(fake, "nLaptop2CNTRL", big, &w, cancellable);
    CHECK(t == NULL && w.reports >= 1);
    ts_transfer_free(t);
    g_object_unref(cancellable);

    /* Cancelled once all of it went, while the device's answer is awaited: told
     * so, as the device may still take it. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"answer_delay\":1.0}") == 200);
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    w.cancel_on_report = cancellable;
    w.cancel_at_end = TRUE;
    t = send_file(fake, "nLaptop2CNTRL", notes, &w, cancellable);
    CHECK(t != NULL && t->unanswered && t->response.error == TS_LOCALAPI_ERR_CANCELLED);
    ts_transfer_free(t);
    g_object_unref(cancellable);
    for (int i = 0; i < 300 && last_sent_count(fake) == 0; i++)
        g_usleep(10000);
    CHECK(last_sent_count(fake) == 1); /* the device took it all the same */

    /* So with an empty file, all of which goes with its head. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"answer_delay\":1.0}") == 200);
    write_text(empty, "");
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    w.cancel_on_report = cancellable;
    w.cancel_at_end = TRUE;
    t = send_file(fake, "nLaptop2CNTRL", empty, &w, cancellable);
    CHECK(t != NULL && t->unanswered && w.reports >= 1 && w.total == 0);
    ts_transfer_free(t);
    g_object_unref(cancellable);
    for (int i = 0; i < 300 && last_sent_count(fake) == 0; i++)
        g_usleep(10000);
    CHECK(last_sent_count(fake) == 1);

    /* A file in the folder gone once it was listed fails it as the archive comes to
     * it, and is named: the archive's first file, of 8 MiB, sent slowly, the
     * other removed at the first report. */
    {
        char *first = g_build_filename(album, "0.bin", NULL);
        char *want = g_strdup_printf("%s couldn't be read: %s.", photo, g_strerror(ENOENT));
        FILE *f = fopen(first, "wb");

        CHECK(f != NULL);
        for (int i = 0; f != NULL && i < 4; i++)
            CHECK(fwrite(data, 1, 2u << 20, f) == 2u << 20);
        if (f != NULL)
            CHECK(fclose(f) == 0);
        CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"put_delay\":0.01}") == 200);
        memset(&w, 0, sizeof w);
        w.unlink_on_report = photo;
        t = send_file(fake, "nExit3CNTRL", album, &w, NULL);
        CHECK(t != NULL && g_strcmp0(t->local_error, want) == 0);
        CHECK(last_sent_count(fake) == 0);
        ts_transfer_free(t);
        CHECK(g_unlink(first) == 0);
        write_text(photo, "jpg");
        CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
        g_free(want);
        g_free(first);
    }

    g_free(data);
    g_free(notes);
    g_free(album);
    g_free(sub);
    g_free(photo);
    g_free(other);
    g_free(big);
    g_free(missing);
    g_free(device);
    g_free(pipe_path);
    g_free(empty);
}

static char *contents(const char *path)
{
    char *text = NULL;

    return g_file_get_contents(path, &text, NULL, NULL) ? text : NULL;
}

static void test_save_files(const fake_daemon *fake, const char *dir)
{
    char *out = g_build_filename(dir, "out", NULL), *text, *body = NULL, *late, *account;
    GCancellable *cancellable;
    DeleteWatch watch;
    gboolean listed;
    guint poll;
    TransferWaiter w;
    TsTransfer *t;
    GDir *listing;
    const char *entry;
    int entries = 0;

    CHECK(g_mkdir(out, 0755) == 0);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"data\":\"hello\"},"
                       "{\"name\":\"big.bin\",\"size\":2000000}]}") == 200);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "a.txt", out, &w, NULL);
    CHECK(t != NULL && t->local_error == NULL && ts_localapi_succeeded(&t->response));
    CHECK(t != NULL && t->path != NULL && g_str_has_suffix(t->path, "/out/a.txt"));
    text = t != NULL && t->path != NULL ? contents(t->path) : NULL;
    CHECK_STR(text, "hello");
    g_free(text);
    ts_transfer_free(t);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "a.txt") == NULL && strstr(body, "big.bin") != NULL);
    free(body);

    /* Its progress counts toward the file's length. */
    memset(&w, 0, sizeof w);
    t = save_file(fake, "big.bin", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && ts_localapi_succeeded(&t->response));
    CHECK(w.reports >= 1 && w.total == 2000000 && w.last_done <= w.total);
    if (t != NULL && t->path != NULL)
        CHECK(g_unlink(t->path) == 0);
    ts_transfer_free(t);

    /* A name taken here gets a number. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"data\":\"again\"}]}") == 200);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "a.txt", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && g_str_has_suffix(t->path, "/out/a (2).txt"));
    text = t != NULL && t->path != NULL ? contents(t->path) : NULL;
    CHECK_STR(text, "again");
    g_free(text);
    ts_transfer_free(t);

    /* The same file again, as when tailscaled kept its copy of one saved before:
     * not saved twice, but taken as the one there, under a number too. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"data\":\"hello\"}]}") == 200);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "a.txt", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && g_str_has_suffix(t->path, "/out/a.txt") &&
          t->local_error == NULL && ts_localapi_succeeded(&t->response));
    ts_transfer_free(t);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"data\":\"again\"}]}") == 200);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "a.txt", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && g_str_has_suffix(t->path, "/out/a (2).txt") &&
          ts_localapi_succeeded(&t->response));
    ts_transfer_free(t);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "a.txt") == NULL);
    free(body);

    /* Saved, but tailscaled couldn't delete its copy: the file stays, and so does its copy. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"fail_deletes\":true,\"waiting\":[{\"name\":\"kept.txt\",\"data\":\"k\"}]}") ==
          200);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "kept.txt", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && t->local_error == NULL && t->response.error == TS_LOCALAPI_OK &&
          t->response.status == 500);
    text = t != NULL && t->path != NULL ? contents(t->path) : NULL;
    CHECK_STR(text, "k");
    g_free(text);
    if (t != NULL && t->path != NULL)
        CHECK(g_unlink(t->path) == 0);
    ts_transfer_free(t);

    /* Cancelled once all of it came, while tailscaled takes its time to delete
     * its copy: saved, told so, and tailscaled's copy gone; or not saved, nothing
     * left here, and tailscaled's copy kept. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"delete_delay\":0.3,"
                       "\"waiting\":[{\"name\":\"late.bin\",\"size\":100000}]}") == 200);
    cancellable = g_cancellable_new();
    memset(&w, 0, sizeof w);
    w.cancel_on_report = cancellable;
    w.cancel_at_end = TRUE;
    t = save_file(fake, "late.bin", out, &w, cancellable);
    late = g_build_filename(out, "late.bin", NULL);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    listed = body != NULL && strstr(body, "late.bin") != NULL;
    free(body);
    CHECK(g_cancellable_is_cancelled(cancellable));
    CHECK(t != NULL ? t->path != NULL && strcmp(t->path, late) == 0 &&
                          g_file_test(late, G_FILE_TEST_EXISTS) && !listed
                    : !g_file_test(late, G_FILE_TEST_EXISTS) && listed);
    g_unlink(late); /* if it's there */
    ts_transfer_free(t);
    g_object_unref(cancellable);

    /* Cancelled once tailscaled was asked to delete its copy, the file placed:
     * saved, and told so. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"delete_delay\":0.3,"
                       "\"waiting\":[{\"name\":\"late.bin\",\"size\":100000}]}") == 200);
    cancellable = g_cancellable_new();
    watch = (DeleteWatch){fake, cancellable, FALSE};
    poll = g_timeout_add(5, cancel_once_deleting, &watch);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "late.bin", out, &w, cancellable);
    if (!watch.cancelled)
        g_source_remove(poll);
    CHECK(watch.cancelled);
    CHECK(t != NULL && t->path != NULL && strcmp(t->path, late) == 0 && t->local_error == NULL &&
          ts_localapi_succeeded(&t->response));
    CHECK(g_file_test(late, G_FILE_TEST_EXISTS));
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "late.bin") == NULL);
    free(body);
    g_unlink(late);
    ts_transfer_free(t);
    g_object_unref(cancellable);
    g_free(late);

    /* Fetched only from, and deleted only on, the account its file was listed on,
     * as tailscaled keeps each account's files apart, under the same names
     * (the fake's are the same on both): listed on another, it isn't fetched;
     * tailscaled switching while it's saved, its copy is kept; and a delete on
     * another account isn't made. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"get_delay\":0.02,\"waiting\":[{\"name\":\"acct.bin\",\"size\":1000000}]}") ==
          200);
    memset(&w, 0, sizeof w);
    t = save_file_from(fake, "acct.bin", "c3d4", out, &w, NULL);
    CHECK(t != NULL && t->path == NULL &&
          g_strcmp0(t->local_error, "Tailscale is on another account now.") == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    w.switch_fake = fake;
    t = save_file_from(fake, "acct.bin", "a1b2", out, &w, NULL);
    CHECK(t != NULL && t->path != NULL && g_str_has_suffix(t->path, "/out/acct.bin") &&
          g_strcmp0(t->local_error, "Tailscale is on another account now.") == 0);
    if (t != NULL && t->path != NULL)
        CHECK(g_unlink(t->path) == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = delete_file(fake, "acct.bin", "a1b2", &w);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale is on another account now.") == 0);
    ts_transfer_free(t);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "acct.bin") != NULL);
    free(body);
    memset(&w, 0, sizeof w);
    t = delete_file(fake, "acct.bin", "c3d4", &w);
    CHECK(t != NULL && t->local_error == NULL && ts_localapi_succeeded(&t->response));
    ts_transfer_free(t);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "acct.bin") == NULL);
    free(body);

    /* Without an account, or with the new profile's ID, "", neither a save nor a delete is made,
     * and the save is no other account's, to come again. */
    memset(&w, 0, sizeof w);
    t = save_file_from(fake, "acct.bin", NULL, out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && !t->other_account &&
          g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = save_file_from(fake, "acct.bin", "", out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && !t->other_account && t->response.status == 0 &&
          g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0);
    ts_transfer_free(t);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"acct.bin\",\"data\":\"x\"}]}") == 200);
    memset(&w, 0, sizeof w);
    t = delete_file(fake, "acct.bin", NULL, &w);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = delete_file(fake, "acct.bin", "", &w);
    CHECK(t != NULL && g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0 &&
          t->response.status == 0);
    ts_transfer_free(t);
    /* Nor a delete of a name that isn't one path segment. */
    memset(&w, 0, sizeof w);
    t = delete_file(fake, "..", "c3d4", &w);
    CHECK(t != NULL && g_strcmp0(t->local_error, "tailscaled named a file \"..\".") == 0 &&
          t->response.status == 0);
    ts_transfer_free(t);
    CHECK(fake_control_body(fake, "GET", "/fake/waiting", NULL, &body) == 200);
    CHECK(body != NULL && strstr(body, "acct.bin") != NULL);
    free(body);

    /* Failures leave nothing behind. */
    memset(&w, 0, sizeof w);
    t = save_file(fake, "missing", out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && t->response.error == TS_LOCALAPI_OK &&
          t->response.status == 500);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = save_file(fake, "../escape", out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && t->local_error != NULL);
    ts_transfer_free(t);
    account = current_account(fake);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"deny_writes\":true,\"waiting\":[{\"name\":\"a.txt\",\"data\":\"x\"}]}") ==
          200);
    /* tailscaled's refusal to say which account it's on is told, with its answer. The save
     * counts as another account's, to come again with its account, as before. Without an
     * account, nothing is asked: the save doesn't count as another account's, and is held. */
    memset(&w, 0, sizeof w);
    t = save_file_from(fake, "a.txt", account, out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && t->response.status == 403 && t->other_account &&
          g_strcmp0(t->local_error, "Only root and Tailscale's operator can send and receive files.") == 0);
    ts_transfer_free(t);
    memset(&w, 0, sizeof w);
    t = save_file_from(fake, "a.txt", NULL, out, &w, NULL);
    CHECK(t != NULL && t->path == NULL && t->response.status == 0 && !t->other_account &&
          g_strcmp0(t->local_error, "Tailscale's account couldn't be read.") == 0);
    ts_transfer_free(t);
    g_free(account);
    listing = g_dir_open(out, 0, NULL);
    while (listing != NULL && (entry = g_dir_read_name(listing)) != NULL) {
        CHECK(!g_str_has_prefix(entry, ".tailspin-"));
        entries++;
    }
    if (listing != NULL)
        g_dir_close(listing);
    CHECK(entries == 2);
    g_free(out);
}

static void test_taildrop(const fake_daemon *fake)
{
    char *dir = g_dir_make_tmp("tailspin-client-XXXXXX", NULL);

    CHECK(dir != NULL);
    if (dir == NULL)
        return;
    test_waiting_files(fake);
    test_account_read_cancelled(fake, dir);
    test_send_files(fake, dir);
    test_save_files(fake, dir);
    remove_tree(dir);
    g_free(dir);
}

/* Tailspin's own settings: the folder received files are saved into as they come. */
static void test_settings(void)
{
    char *dir = g_dir_make_tmp("tailspin-settings-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    char *blocked = dir != NULL ? g_build_filename(dir, "file", "settings.ini", NULL) : NULL;
    char *file = dir != NULL ? g_build_filename(dir, "file", NULL) : NULL;
    char *text = NULL;
    GError *error = NULL;
    TsSettings *s;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;
    s = ts_settings_new(path);
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    CHECK(ts_settings_set_receive_folder(s, "/home/alex/Downloads", NULL));
    CHECK_STR(ts_settings_get_receive_folder(s), "/home/alex/Downloads");
    ts_settings_free(s);
    s = ts_settings_new(path);
    CHECK_STR(ts_settings_get_receive_folder(s), "/home/alex/Downloads");
    /* The folder the getter gave, set again: kept, as the setter copies it before the old one goes. */
    CHECK(ts_settings_set_receive_folder(s, ts_settings_get_receive_folder(s), NULL));
    CHECK_STR(ts_settings_get_receive_folder(s), "/home/alex/Downloads");
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "[Taildrop]") != NULL &&
          strstr(text, "ReceiveFolder=/home/alex/Downloads") != NULL);
    g_free(text);
    CHECK(ts_settings_set_receive_folder(s, NULL, NULL));
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    ts_settings_free(s);
    s = ts_settings_new(path);
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    ts_settings_free(s);

    /* A folder whose name isn't UTF-8 is kept as a file: URI, as a key file
     * holds UTF-8 alone, and read back; a relative one isn't taken. */
    s = ts_settings_new(path);
    CHECK(ts_settings_set_receive_folder(s, "/home/alex/caf\xE9", NULL));
    CHECK(!ts_settings_set_receive_folder(s, "Downloads", &error) && error != NULL);
    g_clear_error(&error);
    CHECK_STR(ts_settings_get_receive_folder(s), "/home/alex/caf\xE9");
    ts_settings_free(s);
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && g_utf8_validate(text, -1, NULL) &&
          strstr(text, "ReceiveFolder=file:///home/alex/caf%E9") != NULL);
    g_free(text);
    s = ts_settings_new(path);
    CHECK_STR(ts_settings_get_receive_folder(s), "/home/alex/caf\xE9");
    ts_settings_free(s);

    /* A relative folder isn't taken; a comment the user wrote stays. */
    CHECK(g_file_set_contents(path, "# mine\n[Taildrop]\nReceiveFolder=Downloads\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    CHECK(ts_settings_set_receive_folder(s, "/tmp/x", NULL));
    ts_settings_free(s);
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "# mine") != NULL);
    g_free(text);

    /* In memory alone, as --screenshot keeps them; and where they can't be written. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_receive_folder(s, "/srv/files", NULL));
    CHECK_STR(ts_settings_get_receive_folder(s), "/srv/files");
    ts_settings_free(s);
    CHECK(g_file_set_contents(file, "not a folder", -1, NULL));
    s = ts_settings_new(blocked);
    CHECK(!ts_settings_set_receive_folder(s, "/srv/files", &error) && error != NULL);
    g_clear_error(&error);
    CHECK(ts_settings_get_receive_folder(s) == NULL); /* not kept: as it was */
    ts_settings_free(s);

    /* A file that isn't a key file is read as none, and left as it is. */
    CHECK(g_file_set_contents(path, "[Taildrop]\nReceiveFolder=/home/alex/Inbox\n[Later]\nnot a pair\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    CHECK(!ts_settings_set_receive_folder(s, "/srv/files", &error) && error != NULL &&
          strstr(error->message, "couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(ts_settings_get_receive_folder(s) == NULL);
    ts_settings_free(s);
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "not a pair") != NULL);
    g_free(text);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_unlink(file) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
    g_free(blocked);
    g_free(file);
}

/* A symbolic link readlink can't read, as on a failing disk: GLib's g_file_read_link calls this
 * readlink, the test's own, which fails with EIO for this path, and else is the system's. */
static const char *readlink_fails;

ssize_t readlink(const char *restrict link, char *restrict buf, size_t size)
{
    if (readlink_fails != NULL && strcmp(link, readlink_fails) == 0) {
        errno = EIO;
        return -1;
    }
    return readlinkat(AT_FDCWD, link, buf, size);
}

/* Whether the settings file at path has text in it. */
static gboolean file_has(const char *path, const char *text)
{
    char *contents = NULL;
    gboolean found = g_file_get_contents(path, &contents, NULL, NULL) && strstr(contents, text) != NULL;

    g_free(contents);
    return found;
}

/* The tray icon, the refresh interval, whether the sidebar shows the devices offline, and the mini
 * window: their defaults, the file's values, and settings that couldn't be written leaving the file
 * as it was. */
static void test_general_settings(void)
{
    char *dir = g_dir_make_tmp("tailspin-general-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    char *text = NULL, *edited;
    GError *error = NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;
    s = ts_settings_new(path);
    CHECK(ts_settings_get_tray_icon(s) && ts_settings_get_show_offline(s));
    CHECK(ts_settings_get_notifications(s));
    CHECK(ts_settings_get_refresh_seconds(s) == TS_SETTINGS_REFRESH_DEFAULT);
    CHECK(!ts_settings_get_mini_window(s)); /* the full window, unless the mini one was open */
    CHECK(ts_settings_set_tray_icon(s, FALSE, NULL) && !ts_settings_get_tray_icon(s));
    CHECK(ts_settings_set_notifications(s, FALSE, NULL) && !ts_settings_get_notifications(s));
    CHECK(ts_settings_set_show_offline(s, FALSE, NULL) && !ts_settings_get_show_offline(s));
    CHECK(ts_settings_set_refresh_seconds(s, 30, NULL) && ts_settings_get_refresh_seconds(s) == 30);
    CHECK(ts_settings_set_mini_window(s, TRUE, NULL) && ts_settings_get_mini_window(s));
    ts_settings_free(s);
    CHECK(file_has(path, "[General]") && file_has(path, "TrayIcon=false") &&
          file_has(path, "ShowOfflineDevices=false") && file_has(path, "RefreshSeconds=30") &&
          file_has(path, "MiniWindow=true") && file_has(path, "Notifications=false"));
    s = ts_settings_new(path);
    CHECK(!ts_settings_get_tray_icon(s) && !ts_settings_get_show_offline(s));
    CHECK(!ts_settings_get_notifications(s));
    CHECK(ts_settings_get_refresh_seconds(s) == 30);
    CHECK(ts_settings_get_mini_window(s));
    CHECK(ts_settings_set_mini_window(s, FALSE, NULL) && !ts_settings_get_mini_window(s) &&
          file_has(path, "MiniWindow=false"));
    /* Brought into the range as they're set. */
    CHECK(ts_settings_set_refresh_seconds(s, 0, NULL) && ts_settings_get_refresh_seconds(s) == 1);
    CHECK(file_has(path, "RefreshSeconds=1\n"));
    CHECK(ts_settings_set_refresh_seconds(s, 61, NULL) && ts_settings_get_refresh_seconds(s) == 60);
    CHECK(ts_settings_set_tray_icon(s, TRUE, NULL) && file_has(path, "TrayIcon=true"));
    CHECK(ts_settings_set_notifications(s, TRUE, NULL) && file_has(path, "Notifications=true"));
    ts_settings_free(s);

    /* Values of another kind are as if unset; seconds out of the range are brought into it. */
    CHECK(g_file_set_contents(path,
                              "[General]\nTrayIcon=maybe\nShowOfflineDevices=7\nRefreshSeconds=fast\n"
                              "MiniWindow=yes\nNotifications=no\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_tray_icon(s) && ts_settings_get_show_offline(s));
    CHECK(ts_settings_get_notifications(s));
    CHECK(ts_settings_get_refresh_seconds(s) == TS_SETTINGS_REFRESH_DEFAULT);
    CHECK(!ts_settings_get_mini_window(s));
    ts_settings_free(s);
    CHECK(g_file_set_contents(path, "[General]\nRefreshSeconds=-3\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_refresh_seconds(s) == 1);
    ts_settings_free(s);
    CHECK(g_file_set_contents(path, "[General]\nRefreshSeconds=99999999999\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_refresh_seconds(s) == 60);
    ts_settings_free(s);

    /* Not written, as the folder can't be written to (root could write it anyway): the setting as it
     * was, and the file without it, as the next setting written shows; a key the file holds keeps
     * its value, and its group's other keys stay. */
    CHECK(g_file_set_contents(path, "[Taildrop]\nReceiveFolder=/srv/files\n", -1, NULL));
    s = ts_settings_new(path);
    if (geteuid() != 0) {
        CHECK(g_chmod(sub, 0500) == 0);
        CHECK(!ts_settings_set_tray_icon(s, FALSE, &error) && error != NULL);
        g_clear_error(&error);
        CHECK(!ts_settings_set_refresh_seconds(s, 20, &error) && error != NULL);
        g_clear_error(&error);
        CHECK(!ts_settings_set_mini_window(s, TRUE, &error) && error != NULL);
        g_clear_error(&error);
        CHECK(ts_settings_get_tray_icon(s) &&
              ts_settings_get_refresh_seconds(s) == TS_SETTINGS_REFRESH_DEFAULT &&
              !ts_settings_get_mini_window(s));
        CHECK(g_chmod(sub, 0700) == 0);
        CHECK(ts_settings_set_receive_folder(s, "/srv/other", NULL));
        CHECK(file_has(path, "ReceiveFolder=/srv/other") && !file_has(path, "[General]"));
        CHECK(ts_settings_set_show_offline(s, FALSE, NULL));
        CHECK(file_has(path, "ShowOfflineDevices=false") && !file_has(path, "TrayIcon") &&
              !file_has(path, "RefreshSeconds"));
        CHECK(g_chmod(sub, 0500) == 0);
        CHECK(!ts_settings_set_show_offline(s, TRUE, NULL) && !ts_settings_get_show_offline(s));
        CHECK(!ts_settings_set_refresh_seconds(s, 20, NULL));
        CHECK(g_chmod(sub, 0700) == 0);
        CHECK(ts_settings_set_receive_folder(s, "/srv/third", NULL));
        CHECK(file_has(path, "ShowOfflineDevices=false") && !file_has(path, "RefreshSeconds") &&
              file_has(path, "ReceiveFolder=/srv/third"));
    }
    ts_settings_free(s);

    /* Two Tailspins on one file, or the user editing it meanwhile: each write changes its own
     * setting alone, keeping the others'. */
    CHECK(g_file_set_contents(path, "[Taildrop]\nReceiveFolder=/srv/old\n", -1, NULL));
    s = ts_settings_new(path);
    other = ts_settings_new(path);
    CHECK(ts_settings_set_show_offline(s, FALSE, NULL));
    CHECK(ts_settings_set_receive_folder(s, "/srv/new", NULL));
    CHECK(ts_settings_set_tray_icon(other, FALSE, NULL));
    CHECK(file_has(path, "ShowOfflineDevices=false") && file_has(path, "ReceiveFolder=/srv/new") &&
          file_has(path, "TrayIcon=false"));
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    edited = g_strconcat(text, "\n[Mine]\nKept=yes\nKept[de]=ja\n", NULL);
    CHECK(g_file_set_contents(path, edited, -1, NULL));
    CHECK(ts_settings_set_refresh_seconds(s, 12, NULL));
    CHECK(file_has(path, "Kept=yes") && file_has(path, "Kept[de]=ja") && file_has(path, "TrayIcon=false") &&
          file_has(path, "RefreshSeconds=12"));
    g_free(text);
    g_free(edited);
    /* A file that can't be read by the time of a write is left as it is. */
    CHECK(g_file_set_contents(path, "not a key file\n", -1, NULL));
    CHECK(!ts_settings_set_tray_icon(other, TRUE, &error) && error != NULL &&
          strstr(error->message, "couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(!ts_settings_get_tray_icon(other) && file_has(path, "not a key file"));
    ts_settings_free(other);
    ts_settings_free(s);

    /* An emptied group stays, with the comments the user wrote, the one above the next group too, which
     * GLib keeps in it. */
    CHECK(g_file_set_contents(path,
                              "[Taildrop]\n# where my files go\nReceiveFolder=/srv/files\n\n"
                              "# the window's settings\n[General]\nRefreshSeconds=10\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_set_receive_folder(s, NULL, NULL) && !file_has(path, "ReceiveFolder"));
    CHECK(file_has(path, "# where my files go") && file_has(path, "# the window's settings") &&
          file_has(path, "RefreshSeconds=10"));
    ts_settings_free(s);

    /* A file that couldn't be read as Tailspin started, mended since, is written. */
    CHECK(g_file_set_contents(path, "not a key file\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(!ts_settings_set_tray_icon(s, FALSE, NULL) && file_has(path, "not a key file"));
    CHECK(g_file_set_contents(path, "[General]\n", -1, NULL));
    CHECK(ts_settings_set_tray_icon(s, FALSE, NULL) && file_has(path, "TrayIcon=false"));
    ts_settings_free(s);

    /* A number past 64 bits is out of the range too. */
    CHECK(g_file_set_contents(path, "[General]\nRefreshSeconds=99999999999999999999\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_refresh_seconds(s) == TS_SETTINGS_REFRESH_MAX);
    ts_settings_free(s);
    CHECK(g_file_set_contents(path, "[General]\nRefreshSeconds=-99999999999999999999\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_refresh_seconds(s) == TS_SETTINGS_REFRESH_MIN);
    ts_settings_free(s);

    /* Spaces around the number, as around a boolean, are let be; each key is its own setting's. */
    CHECK(g_file_set_contents(path,
                              "[General]\nRefreshSeconds=30 \nTrayIcon=false \nShowOfflineDevices=true\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_refresh_seconds(s) == 30 && !ts_settings_get_tray_icon(s) &&
          ts_settings_get_show_offline(s));
    ts_settings_free(s);

    /* Through a symbolic link, as dotfiles kept elsewhere are: the link stays, its target gets the
     * setting, and the target's mode stays, a group's write too, which the usual umask would take. */
    {
        char *real = g_build_filename(dir, "dotfiles.ini", NULL);
        char *hop = g_build_filename(sub, "hop.ini", NULL);
        GStatBuf st;
        mode_t mask;

        CHECK(g_unlink(path) == 0);
        CHECK(g_file_set_contents(real, "[General]\n", -1, NULL) && g_chmod(real, 0664) == 0);
        CHECK(symlink(real, path) == 0);
        s = ts_settings_new(path);
        mask = umask(022);
        CHECK(ts_settings_set_tray_icon(s, FALSE, NULL));
        umask(mask);
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && file_has(real, "TrayIcon=false"));
        CHECK(g_stat(real, &st) == 0 && (st.st_mode & 0777) == 0664);
        CHECK(g_unlink(path) == 0 && g_unlink(real) == 0);
        /* A link whose target isn't there yet, by a relative name: the target is made, the link
         * kept; and one into a folder that isn't there fails, the link kept. */
        CHECK(symlink("../dotfiles.ini", path) == 0);
        s = ts_settings_new(path);
        CHECK(ts_settings_set_tray_icon(s, FALSE, NULL));
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && file_has(real, "TrayIcon=false"));
        CHECK(g_unlink(path) == 0 && g_unlink(real) == 0);
        CHECK(symlink("../missing/settings.ini", path) == 0);
        s = ts_settings_new(path);
        CHECK(!ts_settings_set_tray_icon(s, FALSE, &error) && error != NULL);
        g_clear_error(&error);
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK));
        CHECK(g_unlink(path) == 0);
        /* A chain of links, the last one's target not there yet, by relative names and by an
         * absolute one: made, every link kept; and links that go round: not written, the links
         * kept. */
        CHECK(symlink("hop.ini", path) == 0 && symlink("../dotfiles.ini", hop) == 0);
        s = ts_settings_new(path);
        CHECK(ts_settings_set_tray_icon(s, FALSE, NULL));
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(hop, G_FILE_TEST_IS_SYMLINK) &&
              file_has(real, "TrayIcon=false"));
        CHECK(g_unlink(path) == 0 && g_unlink(real) == 0 && symlink(hop, path) == 0);
        s = ts_settings_new(path);
        CHECK(ts_settings_set_tray_icon(s, FALSE, NULL));
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(hop, G_FILE_TEST_IS_SYMLINK) &&
              file_has(real, "TrayIcon=false"));
        CHECK(g_unlink(path) == 0 && symlink("hop.ini", path) == 0);
        CHECK(g_unlink(hop) == 0 && g_unlink(real) == 0 && symlink("settings.ini", hop) == 0);
        s = ts_settings_new(path);
        CHECK(!ts_settings_set_tray_icon(s, FALSE, &error) &&
              g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_LOOP));
        g_clear_error(&error);
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(hop, G_FILE_TEST_IS_SYMLINK));
        CHECK(g_unlink(path) == 0 && g_unlink(hop) == 0);
        CHECK(g_file_set_contents(path, "", -1, NULL));
        g_free(hop);
        g_free(real);
    }

    /* A link that can't be read, as on a failing disk, is never written over as if it were the
     * file: the change fails, saying why, and the link and its target stay as they were. */
    {
        char *real = g_build_filename(dir, "dotfiles.ini", NULL);

        CHECK(g_unlink(path) == 0 && g_file_set_contents(real, "[General]\n", -1, NULL));
        CHECK(symlink(real, path) == 0);
        s = ts_settings_new(path);
        readlink_fails = path;
        CHECK(!ts_settings_set_tray_icon(s, FALSE, &error) &&
              g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_IO));
        readlink_fails = NULL;
        g_clear_error(&error);
        CHECK(ts_settings_get_tray_icon(s));
        ts_settings_free(s);
        CHECK(g_file_test(path, G_FILE_TEST_IS_SYMLINK) && !file_has(real, "TrayIcon"));
        CHECK(g_unlink(path) == 0 && g_unlink(real) == 0 && g_file_set_contents(path, "", -1, NULL));
        g_free(real);
    }

    /* A key the file sets twice, which GLib reads as the last: a change leaves one line of it, and
     * taking it out leaves none, so that the earlier one doesn't come back. */
    CHECK(g_file_set_contents(path,
                              "[Taildrop]\nReceiveFolder=/srv/a\n# mine\nReceiveFolder=/srv/b\n"
                              "[General]\nTrayIcon=false\nTrayIcon=true\n"
                              "[Pins 1 a.example]\nPinned=nA;\nPinned=nB;\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(g_strcmp0(ts_settings_get_receive_folder(s), "/srv/b") == 0 && ts_settings_get_tray_icon(s));
    CHECK(ts_settings_set_receive_folder(s, NULL, NULL) && !file_has(path, "ReceiveFolder") &&
          file_has(path, "# mine"));
    CHECK(ts_settings_set_tray_icon(s, FALSE, NULL) && file_has(path, "TrayIcon=false\n") &&
          !file_has(path, "TrayIcon=true") && !file_has(path, "TrayIcon=false\nTrayIcon"));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nB", FALSE, NULL) && !file_has(path, "Pinned"));
    ts_settings_free(s);
    s = ts_settings_new(path);
    CHECK(ts_settings_get_receive_folder(s) == NULL && !ts_settings_get_tray_icon(s) &&
          ts_settings_get_pins(s, "1 a.example")[0] == NULL);
    ts_settings_free(s);
    CHECK(g_file_set_contents(path, "", -1, NULL));

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_tray_icon(s, FALSE, NULL) && !ts_settings_get_tray_icon(s));
    CHECK(ts_settings_set_refresh_seconds(s, 9, NULL) && ts_settings_get_refresh_seconds(s) == 9);
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
}

/* Whether the pins are these, in this order. */
static gboolean pins_are(const char *const *pins, const char *const *want)
{
    for (; *pins != NULL && *want != NULL; pins++, want++) {
        if (strcmp(*pins, *want) != 0)
            return FALSE;
    }
    return *pins == NULL && *want == NULL;
}

/* Those whose names start with "gone" have left the tailnet. */
static gboolean listed_unless_gone(const char *id, gconstpointer data)
{
    (void)data;
    return !g_str_has_prefix(id, "gone");
}

#define PINS(...) ((const char *const[]){__VA_ARGS__, NULL})

/* Pins, in the settings file: devices and services in one order, the order pinned, each account's
 * apart from the others', kept across restarts; from a missing file, one that isn't a key file,
 * and lists written by hand; and those that left the tailnet dropped. */
static void test_pins_settings(void)
{
    static const char *const none[] = {NULL};
    static const char *const odd = "3 https://[fd7a::1]:8080/a%b caf\xc3\xa9";
    char *dir = g_dir_make_tmp("tailspin-pins-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    GError *error = NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    /* None in a missing file; pinning makes it. */
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", TRUE, NULL));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "svc:web", TRUE, NULL));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nB", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "svc:web", "nB")));
    CHECK(file_has(path, "[Pins 1 a.example]\nPinned=nA;svc:web;nB;\n"));
    /* Pinned again, one keeps its place; unpinned and pinned, it goes last; unpinning one that isn't
     * pinned changes nothing. */
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "svc:web", "nB")));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("svc:web", "nB")) &&
          file_has(path, "Pinned=svc:web;nB;\n"));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", TRUE, NULL));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nZ", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("svc:web", "nB", "nA")));

    /* Each account's apart: another's aren't these, as another user's on the same tailnet, or the
     * same user ID and tailnet on another control server, and pinning on it leaves these. */
    CHECK(pins_are(ts_settings_get_pins(s, "2 a.example"), none));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example https://hs.example.com"), none));
    CHECK(ts_settings_set_pinned(s, "2 a.example", "nA", TRUE, NULL));
    CHECK(ts_settings_set_pinned(s, "1 a.example https://hs.example.com", "nC", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "2 a.example"), PINS("nA")));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example https://hs.example.com"), PINS("nC")));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("svc:web", "nB", "nA")));
    /* An account with what a group's name can't hold, or with a character past ASCII, written as
     * %XX, % too, so no other account's group is its. */
    CHECK(ts_settings_set_pinned(s, odd, "nD", TRUE, NULL));
    CHECK(file_has(path, "[Pins 3 https://%5Bfd7a::1%5D:8080/a%25b caf%C3%A9]\n"));
    /* A key ts_pins_account marks with a % is kept apart from the key it marks, as any other. */
    CHECK(ts_settings_set_pinned(s, "1 a%20b https://h", "nE", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "%1 a%20b https://h"), none));
    CHECK(ts_settings_set_pinned(s, "%1 a%20b https://h", "nF", TRUE, NULL));
    CHECK(file_has(path, "[Pins %251 a%2520b https://h]\nPinned=nF;\n"));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a%20b https://h"), PINS("nE")));
    CHECK(pins_are(ts_settings_get_pins(s, "%1 a%20b https://h"), PINS("nF")));
    ts_settings_free(s);

    /* Kept across restarts. */
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("svc:web", "nB", "nA")));
    CHECK(pins_are(ts_settings_get_pins(s, "2 a.example"), PINS("nA")));
    CHECK(pins_are(ts_settings_get_pins(s, odd), PINS("nD")));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example https://hs.example.com"), PINS("nC")));
    CHECK(pins_are(ts_settings_get_pins(s, "3 https://%5Bfd7a::1%5D:8080/a%25b caf%C3%A9"), none));

    /* Two Tailspins on one file: each change is to the file's pins as they are, so neither undoes
     * the other's. */
    other = ts_settings_new(path);
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nE", TRUE, NULL));
    CHECK(ts_settings_set_pinned(other, "1 a.example", "nF", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(other, "1 a.example"), PINS("svc:web", "nB", "nA", "nE", "nF")));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nB", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("svc:web", "nA", "nE", "nF")));
    ts_settings_free(other);
    /* Unpinning the last one takes the key out; the group and the other settings stay. */
    CHECK(ts_settings_set_show_offline(s, FALSE, NULL));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "svc:web", FALSE, NULL) &&
          ts_settings_set_pinned(s, "1 a.example", "nA", FALSE, NULL) &&
          ts_settings_set_pinned(s, "1 a.example", "nE", FALSE, NULL) &&
          ts_settings_set_pinned(s, "1 a.example", "nF", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none) && file_has(path, "[Pins 1 a.example]\n"));
    CHECK(!file_has(path, "[Pins 1 a.example]\nPinned"));
    CHECK(file_has(path, "ShowOfflineDevices=false") && file_has(path, "[Pins 2 a.example]\nPinned=nA;\n"));
    ts_settings_free(s);

    /* Lists written by hand: each pin without the spaces around it, the empty ones and those listed
     * before left out; a list that isn't UTF-8 is as if unset, and left as it is: pinning fails;
     * groups and keys that aren't an account's pins are left alone. */
    CHECK(g_file_set_contents(path,
                              "[Pins 1 a.example]\nPinned= nA ;;svc:b;nA; \nOther=x\n"
                              "[Pins 2 a.example]\nPinned=nC;\xff;\n"
                              "[Pins]\nPinned=nX;\n[Other 1 a.example]\nPinned=nY;\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "svc:b")));
    CHECK(pins_are(ts_settings_get_pins(s, "2 a.example"), none));
    CHECK(!ts_settings_set_pinned(s, "2 a.example", "nD", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "2 a.example"), none) &&
          file_has(path, "[Pins 2 a.example]\nPinned=nC;\xff;\n"));
    CHECK(file_has(path, "Other=x\n") && file_has(path, "[Pins]\nPinned=nX;\n") &&
          file_has(path, "[Other 1 a.example]\nPinned=nY;\n"));
    ts_settings_free(s);

    /* A file that isn't a key file: no pins, and pinning, which would write over it, fails, the pins
     * as they were and the file as it is. */
    CHECK(g_file_set_contents(path, "[Pins 1 a.example]\nPinned=nA;\nnot a pair\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    CHECK(!ts_settings_set_pinned(s, "1 a.example", "nB", TRUE, &error) && error != NULL &&
          strstr(error->message, "couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none) && file_has(path, "not a pair"));
    ts_settings_free(s);

    /* Those that left the tailnet are dropped, in the file too; with none to drop, nothing's
     * written. */
    CHECK(g_file_set_contents(path, "[Pins 1 a.example]\nPinned=nA;goneB;svc:a;nC;gone:svc;\n", -1,
                              NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_drop_pins(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "svc:a", "nC")) &&
          file_has(path, "Pinned=nA;svc:a;nC;\n"));
    CHECK(g_file_set_contents(path, "", -1, NULL));
    CHECK(!ts_settings_drop_pins(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(!ts_settings_drop_pins(s, "2 a.example", listed_unless_gone, NULL));
    CHECK(!file_has(path, "Pins"));
    ts_settings_free(s);
    /* Where they can't be written (root could write them anyway): dropped here alone, the file as
     * it was, and a pin that can't be written isn't made; once it can be, the file's, read again,
     * bring back those dropped here, which the next drop drops. */
    if (geteuid() != 0) {
        CHECK(g_file_set_contents(path, "[Pins 1 a.example]\nPinned=nA;goneB;\n", -1, NULL));
        s = ts_settings_new(path);
        CHECK(g_chmod(sub, 0500) == 0);
        CHECK(ts_settings_drop_pins(s, "1 a.example", listed_unless_gone, NULL));
        CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA")) &&
              file_has(path, "Pinned=nA;goneB;\n"));
        CHECK(!ts_settings_set_pinned(s, "1 a.example", "nH", TRUE, &error) && error != NULL);
        g_clear_error(&error);
        CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA")));
        CHECK(g_chmod(sub, 0700) == 0);
        CHECK(ts_settings_set_pinned(s, "1 a.example", "nH", TRUE, NULL));
        CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "goneB", "nH")));
        CHECK(ts_settings_drop_pins(s, "1 a.example", listed_unless_gone, NULL));
        CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "nH")) &&
              file_has(path, "Pinned=nA;nH;\n"));
        ts_settings_free(s);
    }

    /* A list GLib can't read, as one with a byte that isn't UTF-8, written by hand or damaged, is
     * left as it is: a change to it fails, saying so, and a drop is made here alone, so that none of
     * its items is lost. */
    CHECK(g_file_set_contents(path,
                              "[Pins 1 a.example]\nPinned=nA;nB;n\xFE;nC;\n"
                              "[Groups 1 a.example]\nCollapsed=g\xFF;\n"
                              "[Watch 1 a.example]\nWatched=nW;goneW;\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none) &&
          pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nW", "goneW")));
    CHECK(!ts_settings_set_pinned(s, "1 a.example", "nD", TRUE, &error) && error != NULL &&
          strstr(error->message, "Pinned list couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    CHECK(!ts_settings_set_collapsed(s, "1 a.example", "gD", TRUE, &error) && error != NULL);
    g_clear_error(&error);
    CHECK(file_has(path, "Pinned=nA;nB;n\xFE;nC;\n") && file_has(path, "Collapsed=g\xFF;\n"));
    /* the watched list made unreadable since it was read: dropped from here alone */
    CHECK(g_file_set_contents(path,
                              "[Pins 1 a.example]\nPinned=nA;nB;n\xFE;nC;\n"
                              "[Watch 1 a.example]\nWatched=nW;goneW;n\xFE;\n",
                              -1, NULL));
    CHECK(ts_settings_drop_watched(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nW")) &&
          file_has(path, "Watched=nW;goneW;n\xFE;\n") && file_has(path, "Pinned=nA;nB;n\xFE;nC;\n"));
    ts_settings_free(s);

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", TRUE, NULL) &&
          ts_settings_set_pinned(s, "1 a.example", "goneB", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA", "goneB")) &&
          pins_are(ts_settings_get_pins(s, "2 a.example"), none));
    CHECK(ts_settings_drop_pins(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nA")));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
}

/* Devices watched, in the settings file: by account, as pins are, apart from them, in the order
 * watched, kept across restarts; those that left the tailnet dropped; and pins and devices watched
 * read from one file, each from their own groups. */
static void test_watched_settings(void)
{
    static const char *const none[] = {NULL};
    char *dir = g_dir_make_tmp("tailspin-watched-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    /* None in a missing file; watching makes it, and stopping takes the device out; watched again,
     * one keeps its place. */
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), none));
    CHECK(ts_settings_set_watched(s, "1 a.example", "nA", TRUE, NULL) &&
          ts_settings_set_watched(s, "1 a.example", "nB", TRUE, NULL) &&
          ts_settings_set_watched(s, "1 a.example", "nA", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nA", "nB")));
    CHECK(file_has(path, "[Watch 1 a.example]\nWatched=nA;nB;\n"));
    CHECK(ts_settings_set_watched(s, "1 a.example", "nA", FALSE, NULL) &&
          ts_settings_set_watched(s, "1 a.example", "nZ", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nB")) &&
          file_has(path, "Watched=nB;\n"));
    /* Apart from the pins, and from another account's, which the same escaping names. */
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nC", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nB")));
    CHECK(ts_settings_set_watched(s, "2 a.example [x]", "nD", TRUE, NULL));
    CHECK(file_has(path, "[Watch 2 a.example %5Bx%5D]\nWatched=nD;\n"));
    CHECK(pins_are(ts_settings_get_watched(s, "2 a.example [x]"), PINS("nD")) &&
          pins_are(ts_settings_get_pins(s, "2 a.example [x]"), none));
    ts_settings_free(s);

    /* Kept across restarts, beside the pins; two Tailspins on one file keep each other's. */
    s = ts_settings_new(path);
    other = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nB")) &&
          pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nC")) &&
          pins_are(ts_settings_get_watched(s, "2 a.example [x]"), PINS("nD")));
    CHECK(ts_settings_set_watched(s, "1 a.example", "nE", TRUE, NULL));
    CHECK(ts_settings_set_watched(other, "1 a.example", "nF", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_watched(other, "1 a.example"), PINS("nB", "nE", "nF")));
    CHECK(file_has(path, "[Pins 1 a.example]\nPinned=nC;\n"));
    ts_settings_free(other);

    /* Those that left the tailnet are dropped, in the file too, and the pins stay as they are. */
    CHECK(ts_settings_set_watched(s, "1 a.example", "goneG", TRUE, NULL) &&
          ts_settings_set_pinned(s, "1 a.example", "goneH", TRUE, NULL));
    CHECK(ts_settings_drop_watched(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nB", "nE", "nF")) &&
          file_has(path, "Watched=nB;nE;nF;\n"));
    CHECK(pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nC", "goneH")));
    CHECK(!ts_settings_drop_watched(s, "1 a.example", listed_unless_gone, NULL));
    ts_settings_free(s);

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_watched(s, "1 a.example", "nA", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nA")) &&
          pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
}

/* The sidebar's groups collapsed, in the settings file: by account, as pins are, apart from them
 * and from the devices watched, in the order collapsed, kept across restarts and beside another
 * Tailspin's, a group expanded taken out; and in memory alone. */
static void test_collapsed_settings(void)
{
    static const char *const none[] = {NULL};
    char *dir = g_dir_make_tmp("tailspin-collapsed-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), none));
    CHECK(ts_settings_set_collapsed(s, "1 a.example", "1006", TRUE, NULL) &&
          ts_settings_set_collapsed(s, "1 a.example", "tagged", TRUE, NULL) &&
          ts_settings_set_collapsed(s, "1 a.example", "1006", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), PINS("1006", "tagged")));
    CHECK(file_has(path, "[Groups 1 a.example]\nCollapsed=1006;tagged;\n"));
    CHECK(ts_settings_set_collapsed(s, "1 a.example", "1006", FALSE, NULL) &&
          ts_settings_set_collapsed(s, "1 a.example", "unknown", FALSE, NULL));
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), PINS("tagged")) &&
          file_has(path, "Collapsed=tagged;\n"));
    /* Apart from the pins and the devices watched, and from another account's. */
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nC", TRUE, NULL) &&
          ts_settings_set_watched(s, "1 a.example", "nD", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), PINS("tagged")) &&
          pins_are(ts_settings_get_pins(s, "1 a.example"), PINS("nC")) &&
          pins_are(ts_settings_get_watched(s, "1 a.example"), PINS("nD")));
    CHECK(ts_settings_set_collapsed(s, "2 a.example [x]", "unknown", TRUE, NULL));
    CHECK(file_has(path, "[Groups 2 a.example %5Bx%5D]\nCollapsed=unknown;\n"));
    ts_settings_free(s);

    /* Kept across restarts; two Tailspins on one file keep each other's. */
    s = ts_settings_new(path);
    other = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), PINS("tagged")) &&
          pins_are(ts_settings_get_collapsed(s, "2 a.example [x]"), PINS("unknown")));
    CHECK(ts_settings_set_collapsed(s, "1 a.example", "1007", TRUE, NULL));
    CHECK(ts_settings_set_collapsed(other, "1 a.example", "1008", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_collapsed(other, "1 a.example"), PINS("tagged", "1007", "1008")));
    ts_settings_free(other);
    ts_settings_free(s);

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_collapsed(s, "1 a.example", "tagged", TRUE, NULL));
    CHECK(pins_are(ts_settings_get_collapsed(s, "1 a.example"), PINS("tagged")) &&
          pins_are(ts_settings_get_pins(s, "1 a.example"), none));
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
}

/* The users ssh logs in to devices as, in the settings file: by account, as pins are, a key for
 * each device, its ID escaped where a key can't hold it; forgotten; kept across restarts, and
 * beside another Tailspin's; those of devices that left the tailnet dropped; those written by
 * hand, spaces around them left out, and those ssh wouldn't take as if unset; and none written over
 * a file that isn't a key file. */
static void test_ssh_settings(void)
{
    char *dir = g_dir_make_tmp("tailspin-ssh-XXXXXX", NULL);
    char *sub = dir != NULL ? g_build_filename(dir, "tailspin", NULL) : NULL;
    char *path = dir != NULL ? g_build_filename(sub, "settings.ini", NULL) : NULL;
    GError *error = NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    /* None in a missing file; keeping one makes it. */
    s = ts_settings_new(path);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nA") == NULL);
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nA", "alex", NULL) &&
          ts_settings_set_ssh_user(s, "1 a.example", "nB", "Alex Example", NULL));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "alex");
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nB"), "Alex Example");
    CHECK(file_has(path, "[SSH 1 a.example]\nnA=alex\nnB=Alex Example\n"));
    /* Kept again, it's the new one; each account's apart, as pins are, and from the pins. */
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nA", "root", NULL));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "root");
    CHECK(ts_settings_get_ssh_user(s, "2 a.example", "nA") == NULL);
    CHECK(ts_settings_set_ssh_user(s, "2 a.example [x]", "nA", "pi", NULL));
    CHECK(file_has(path, "[SSH 2 a.example %5Bx%5D]\nnA=pi\n"));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "root");
    CHECK(ts_settings_set_pinned(s, "1 a.example", "nA", TRUE, NULL));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "root");
    /* A device's ID with what a key can't hold, or couldn't start with, as %XX, % too. */
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "#n [1]=%", "admin", NULL));
    CHECK(file_has(path, "%23n%20%5B1%5D%3D%25=admin\n"));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "#n [1]=%"), "admin");
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "%23n%20%5B1%5D%3D%25") == NULL);
    /* Forgotten, its key goes; the group and the others stay. */
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nB", NULL, NULL));
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nB") == NULL && !file_has(path, "nB="));
    CHECK(file_has(path, "[SSH 1 a.example]\nnA=root\n"));
    ts_settings_free(s);

    /* Kept across restarts; two Tailspins on one file keep each other's. */
    s = ts_settings_new(path);
    other = ts_settings_new(path);
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "root");
    CHECK_STR(ts_settings_get_ssh_user(s, "2 a.example [x]", "nA"), "pi");
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "#n [1]=%"), "admin");
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nC", "carol", NULL));
    CHECK(ts_settings_set_ssh_user(other, "1 a.example", "nD", "dave", NULL));
    ts_settings_free(other);
    other = ts_settings_new(path);
    CHECK_STR(ts_settings_get_ssh_user(other, "1 a.example", "nC"), "carol");
    CHECK_STR(ts_settings_get_ssh_user(other, "1 a.example", "nD"), "dave");
    CHECK(file_has(path, "[Pins 1 a.example]\nPinned=nA;\n"));
    ts_settings_free(other);
    /* Those of devices that left the tailnet are forgotten, in the file too, their IDs as their
     * keys escape them; the others stay, another account's and the pins too. */
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "goneE", "eve", NULL) &&
          ts_settings_set_ssh_user(s, "1 a.example", "gone #F", "fay", NULL) &&
          ts_settings_set_ssh_user(s, "2 a.example [x]", "goneG", "gus", NULL));
    CHECK(file_has(path, "gone%20%23F=fay\n"));
    CHECK(ts_settings_drop_ssh_users(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "goneE") == NULL &&
          ts_settings_get_ssh_user(s, "1 a.example", "gone #F") == NULL);
    CHECK(!file_has(path, "goneE=") && !file_has(path, "gone%20%23F="));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "root");
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "#n [1]=%"), "admin");
    CHECK_STR(ts_settings_get_ssh_user(s, "2 a.example [x]", "goneG"), "gus");
    CHECK(file_has(path, "[SSH 1 a.example]\nnA=root\n") && file_has(path, "goneG=gus\n") &&
          file_has(path, "[Pins 1 a.example]\nPinned=nA;\n"));
    CHECK(!ts_settings_drop_ssh_users(s, "1 a.example", listed_unless_gone, NULL));
    ts_settings_free(s);

    /* Written by hand: spaces around a user left out; one ssh wouldn't take, or that isn't UTF-8,
     * as if unset, and keeping one writes over it; other groups left alone. */
    CHECK(g_file_set_contents(path,
                              "[SSH 1 a.example]\nnA=  alex  \nnB=-oProxyCommand=reboot\n"
                              "nC=a;b\nnD=\nnE=\xff\n[SSH]\nnA=x\n[Other 1 a.example]\nnA=y\n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "alex");
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nB") == NULL);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nC") == NULL);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nD") == NULL);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nE") == NULL);
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nB", "bob", NULL));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nB"), "bob");
    CHECK(file_has(path, "nB=bob\n") && file_has(path, "[SSH]\nnA=x\n") &&
          file_has(path, "[Other 1 a.example]\nnA=y\n"));
    ts_settings_free(s);

    /* A file that isn't a key file: none, and keeping one, which would write over it, fails, the
     * file as it is. */
    CHECK(g_file_set_contents(path, "[SSH 1 a.example]\nnA=alex\nnot a pair\n", -1, NULL));
    s = ts_settings_new(path);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nA") == NULL);
    CHECK(!ts_settings_set_ssh_user(s, "1 a.example", "nA", "bob", &error) && error != NULL &&
          strstr(error->message, "couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nA") == NULL && file_has(path, "not a pair"));
    ts_settings_free(s);

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nA", "alex", NULL) &&
          ts_settings_set_ssh_user(s, "1 a.example", "goneB", "bob", NULL));
    CHECK_STR(ts_settings_get_ssh_user(s, "1 a.example", "nA"), "alex");
    CHECK(ts_settings_drop_ssh_users(s, "1 a.example", listed_unless_gone, NULL));
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "goneB") == NULL);
    CHECK(ts_settings_set_ssh_user(s, "1 a.example", "nA", NULL, NULL));
    CHECK(ts_settings_get_ssh_user(s, "1 a.example", "nA") == NULL);
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(sub) == 0 && g_rmdir(dir) == 0);
    g_free(dir);
    g_free(sub);
    g_free(path);
}

/*
 * A resolver of the test's own, so that no test asks DNS: here.fake.invalid
 * is loopback, slow.fake.invalid is never answered, until the lookup is
 * cancelled, and every other name isn't found.
 */
G_DECLARE_FINAL_TYPE(FakeResolver, fake_resolver, FAKE, RESOLVER, GResolver)

struct _FakeResolver {
    GResolver parent;
};

G_DEFINE_TYPE(FakeResolver, fake_resolver, G_TYPE_RESOLVER)

static gint fake_lookups; /* names asked, atomically */

static gboolean on_slow_lookup_cancelled(GCancellable *cancellable, gpointer task)
{
    (void)cancellable;
    g_task_return_error_if_cancelled(task);
    return G_SOURCE_REMOVE;
}

static void fake_lookup_async(GResolver *resolver, const gchar *name, GResolverNameLookupFlags flags,
                              GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    GTask *task = g_task_new(resolver, cancellable, callback, data);

    g_atomic_int_inc(&fake_lookups);
    if (strcmp(name, "here.fake.invalid") == 0) {
        GSocketFamily family = (flags & G_RESOLVER_NAME_LOOKUP_FLAGS_IPV6_ONLY) != 0 ? G_SOCKET_FAMILY_IPV6
                                                                                     : G_SOCKET_FAMILY_IPV4;
        g_task_return_pointer(task, g_list_append(NULL, g_inet_address_new_loopback(family)),
                              (GDestroyNotify)g_resolver_free_addresses);
    } else if (strcmp(name, "slow.fake.invalid") == 0 && cancellable != NULL) {
        GSource *cancelled = g_cancellable_source_new(cancellable);
        g_task_attach_source(task, cancelled, G_SOURCE_FUNC(on_slow_lookup_cancelled));
        g_source_unref(cancelled);
    } else {
        g_task_return_new_error(task, G_RESOLVER_ERROR, G_RESOLVER_ERROR_NOT_FOUND, "%s isn't known", name);
    }
    g_object_unref(task);
}

static GList *fake_lookup_finish(GResolver *resolver, GAsyncResult *result, GError **error)
{
    (void)resolver;
    return g_task_propagate_pointer(G_TASK(result), error);
}

static void fake_resolver_class_init(FakeResolverClass *klass)
{
    GResolverClass *resolver_class = G_RESOLVER_CLASS(klass);

    resolver_class->lookup_by_name_with_flags_async = fake_lookup_async;
    resolver_class->lookup_by_name_with_flags_finish = fake_lookup_finish;
}

static void fake_resolver_init(FakeResolver *resolver)
{
    (void)resolver;
}

static void on_network_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    (void)source;
    w->check = ts_client_netcheck_finish(result);
    w->done = TRUE;
    g_main_loop_quit(w->loop);
}

/* A check whose regions don't answer runs three seconds; cancelled, it ends at once, with nothing. */
static void test_netcheck_cancel(const fake_daemon *fake)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};
    GCancellable *cancellable = g_cancellable_new();
    ts_netcheck_options o;
    gint64 start;

    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"x\",\"name\":\"X\","
                       "\"answer\":\"none\",\"answer6\":\"none\"}]}}") == 200);
    CHECK(fake_netcheck_options(fake, &o));
    start = g_get_monotonic_time();
    ts_client_netcheck_async(&fake->addr, &o, NULL, cancellable, on_network_checked, &w);
    g_timeout_add(300, cancel_soon, cancellable);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    CHECK(w.check == NULL);
    CHECK(g_get_monotonic_time() - start < (gint64)1500 * 1000);
    ts_netcheck_free(w.check);
    g_object_unref(cancellable);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
}

/* tailscaled refusing the DERP map: the check says why, from the main thread. */
static void test_netcheck_failure(const fake_daemon *fake)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};
    ts_netcheck_options o;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"netcheck\":{\"derp_map_status\":500}}") == 200);
    CHECK(fake_netcheck_options(fake, &o)); /* were the map read, still nothing goes to this machine's router */
    ts_client_netcheck_async(&fake->addr, &o, NULL, NULL, on_network_checked, &w);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    CHECK(w.check != NULL && w.check->error != NULL &&
          g_str_has_prefix(w.check->error, "Tailscale's DERP servers couldn't be read: ") &&
          w.check->map.n_regions == 0 && w.check->report.n_latencies == 0);
    ts_netcheck_free(w.check);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
}

/*
 * Servers the map names without an address are looked up, all at once, for
 * two seconds at most; one not found is "none", as is one whose lookup hasn't
 * ended by then, and the check goes on; a region not to be measured isn't
 * looked up. The names go to the test's resolver, never DNS.
 */
static void test_netcheck_lookups(const fake_daemon *fake)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL, NULL};
    GResolver *resolver = g_object_new(fake_resolver_get_type(), NULL), *system = g_resolver_get_default();
    ts_netcheck_options o;
    gint64 start, took;

    g_resolver_set_default(resolver);
    g_atomic_int_set(&fake_lookups, 0);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"netcheck\":{\"regions\":["
                       "{\"id\":1,\"code\":\"lo\",\"name\":\"Loopback\",\"hostname\":\"here.fake.invalid\","
                       "\"addresses\":false},"
                       "{\"id\":2,\"code\":\"no\",\"name\":\"Nowhere\",\"hostname\":\"nowhere.fake.invalid\","
                       "\"addresses\":false},"
                       "{\"id\":3,\"code\":\"sl\",\"name\":\"Slow\",\"hostname\":\"slow.fake.invalid\","
                       "\"addresses\":false},"
                       "{\"id\":4,\"code\":\"un\",\"name\":\"Unmeasured\",\"hostname\":\"here.fake.invalid\","
                       "\"addresses\":false,\"no_measure\":true}]}}") == 200);
    CHECK(fake_netcheck_options(fake, &o));
    start = g_get_monotonic_time();
    ts_client_netcheck_async(&fake->addr, &o, NULL, NULL, on_network_checked, &w);
    wait_for(&w);
    took = g_get_monotonic_time() - start;
    g_main_loop_unref(w.loop);
    /* the slow name's two lookups waited for together, two seconds, then the check's five at most */
    CHECK(took >= (gint64)1900 * 1000 && took < (gint64)7500 * 1000);
    CHECK(g_atomic_int_get(&fake_lookups) == 6);
    CHECK(w.check != NULL && w.check->error == NULL && w.check->map.n_regions == 4);
    if (w.check != NULL && w.check->map.n_regions == 4 && w.check->map.regions[0].n_nodes == 1 &&
        w.check->map.regions[1].n_nodes == 1 && w.check->map.regions[2].n_nodes == 1 &&
        w.check->map.regions[3].n_nodes == 1) {
        CHECK_STR(w.check->map.regions[0].nodes[0].ipv4, "127.0.0.1");
        CHECK_STR(w.check->map.regions[0].nodes[0].ipv6, "::1");
        CHECK_STR(w.check->map.regions[1].nodes[0].ipv4, "none");
        CHECK_STR(w.check->map.regions[1].nodes[0].ipv6, "none");
        CHECK_STR(w.check->map.regions[2].nodes[0].ipv4, "none");
        CHECK_STR(w.check->map.regions[2].nodes[0].ipv6, "none");
        CHECK_STR(w.check->map.regions[3].nodes[0].ipv4, "");
        CHECK(w.check->report.udp && w.check->report.n_latencies == 3 &&
              w.check->report.latencies[0].region_id == 1 && w.check->report.latencies[0].v4_us >= 0 &&
              w.check->report.latencies[1].latency_us == -1 && w.check->report.latencies[2].latency_us == -1);
    }
    ts_netcheck_free(w.check);
    g_resolver_set_default(system);
    g_object_unref(system);
    g_object_unref(resolver);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
}

/* Exit node by network, in the settings file: the networks marked trusted or untrusted, each in
 * one list, the order marked, and the exit node for untrusted networks; written by hand too. */
static void test_network_settings(void)
{
    static const char *const none[] = {NULL};
    char *dir = g_dir_make_tmp("tailspin-networks-XXXXXX", NULL);
    char *path = dir != NULL ? g_build_filename(dir, "settings.ini", NULL) : NULL;
    GError *error = NULL;
    TsSettings *s, *other;

    CHECK(dir != NULL);
    if (dir == NULL)
        return;

    /* None marked in a missing file, and Automatic for untrusted networks. */
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), none));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED), none));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_NONE), none));
    CHECK(ts_settings_get_trust(s, "wifi:Home") == TS_TRUST_NONE);
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), TS_AUTO_EXIT_NODE);

    /* Marked, each in the order marked; marked again, in the other list alone. */
    CHECK(ts_settings_set_trust(s, "wifi:Home", TS_TRUST_TRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wifi:Cafe; Bar", TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wired:5f1b", TS_TRUST_TRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wifi:Airport", TS_TRUST_UNTRUSTED, NULL));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), PINS("wifi:Home", "wired:5f1b")));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wifi:Cafe; Bar", "wifi:Airport")));
    CHECK(file_has(path, "[Networks]\n"));
    CHECK(file_has(path, "Trusted=wifi:Home;wired:5f1b;\n"));
    /* GLib escapes the list's separator in an item, and a space at an item's start. */
    CHECK(file_has(path, "Untrusted=wifi:Cafe\\;\\sBar;wifi:Airport;\n"));
    CHECK(ts_settings_set_trust(s, "wifi:Home", TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_settings_get_trust(s, "wifi:Home") == TS_TRUST_UNTRUSTED);
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), PINS("wired:5f1b")));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wifi:Cafe; Bar", "wifi:Airport", "wifi:Home")));
    /* Marked as it is already: it keeps its place. Neither: in neither list. */
    CHECK(ts_settings_set_trust(s, "wifi:Cafe; Bar", TS_TRUST_UNTRUSTED, NULL));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wifi:Cafe; Bar", "wifi:Airport", "wifi:Home")));
    CHECK(ts_settings_set_trust(s, "wifi:Airport", TS_TRUST_NONE, NULL));
    CHECK(ts_settings_set_trust(s, "wired:5f1b", TS_TRUST_NONE, NULL));
    CHECK(ts_settings_get_trust(s, "wifi:Airport") == TS_TRUST_NONE);
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), none));
    CHECK(!file_has(path, "\nTrusted="));
    CHECK(file_has(path, "Untrusted=wifi:Cafe\\;\\sBar;wifi:Home;\n"));

    /* A node for untrusted networks, by its stable ID; Automatic, in any case, as Automatic. */
    CHECK(ts_settings_set_untrusted_exit_node(s, "nExit3CNTRL", NULL));
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), "nExit3CNTRL");
    CHECK(file_has(path, "UntrustedExitNode=nExit3CNTRL\n"));
    ts_settings_free(s);
    s = ts_settings_new(path);
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), "nExit3CNTRL");
    CHECK(ts_settings_set_untrusted_exit_node(s, ts_settings_get_untrusted_exit_node(s), NULL));
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), "nExit3CNTRL");
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wifi:Cafe; Bar", "wifi:Home")));
    CHECK(ts_settings_set_untrusted_exit_node(s, "AUTO:ANY", NULL));
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), TS_AUTO_EXIT_NODE);
    CHECK(file_has(path, "UntrustedExitNode=auto:any\n"));
    ts_settings_free(s);

    /* Written by hand: keys as ts_network_key writes them, spaces before them let be; one in
     * both lists counts as untrusted; one listed twice, once; what can't be read is left out, but
     * stays in the file as a change is written; an empty exit node is Automatic. */
    CHECK(g_file_set_contents(path,
                              "[Networks]\n"
                              "Trusted=wifi:Home; wifi:caf%c3%a9;wired:x;Home;wifi:100%;wifi:Home;\n"
                              "Untrusted= wired:x;wifi:caf\xc3\xa9\n"
                              "UntrustedExitNode=  \n",
                              -1, NULL));
    s = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), PINS("wifi:Home")));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wired:x", "wifi:caf%C3%A9")));
    CHECK(ts_settings_get_trust(s, "wifi:caf%C3%A9") == TS_TRUST_UNTRUSTED);
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), TS_AUTO_EXIT_NODE);
    CHECK(ts_settings_set_trust(s, "wifi:caf%C3%A9", TS_TRUST_TRUSTED, NULL));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), PINS("wifi:Home", "wifi:caf%C3%A9")));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED), PINS("wired:x")));
    CHECK(file_has(path, "Trusted=wifi:Home;wifi:caf%C3%A9;wired:x;Home;wifi:100%;wifi:Home;\n"));
    CHECK(file_has(path, "Untrusted=wired:x;\n"));

    /* A list GLib can't read as a list, as with an escape it doesn't know, counts as none, and is
     * never written over: a mark fails, saying so, through either list. */
    CHECK(g_file_set_contents(path, "[Networks]\nTrusted=wifi:Home;wifi:My\\Net;\nUntrusted=wifi:Cafe;\n",
                              -1, NULL));
    other = ts_settings_new(path);
    CHECK(ts_settings_get_trust(other, "wifi:Home") == TS_TRUST_NONE);
    CHECK(ts_settings_get_trust(other, "wifi:Cafe") == TS_TRUST_UNTRUSTED);
    CHECK(!ts_settings_set_trust(other, "wifi:Airport", TS_TRUST_TRUSTED, &error) && error != NULL &&
          strstr(error->message, "Trusted list couldn't be read, so it's left as it is") != NULL);
    g_clear_error(&error);
    CHECK(!ts_settings_set_trust(other, "wifi:Cafe", TS_TRUST_NONE, &error) && error != NULL);
    g_clear_error(&error);
    CHECK(ts_settings_get_trust(other, "wifi:Airport") == TS_TRUST_NONE);
    CHECK(ts_settings_get_trust(other, "wifi:Cafe") == TS_TRUST_UNTRUSTED);
    CHECK(file_has(path, "[Networks]\nTrusted=wifi:Home;wifi:My\\Net;\nUntrusted=wifi:Cafe;\n"));
    ts_settings_free(other);
    CHECK(g_file_set_contents(path,
                              "[Networks]\n"
                              "Trusted=wifi:Home;wifi:caf%C3%A9;wired:x;Home;wifi:100%;wifi:Home;\n"
                              "Untrusted=wired:x;\n",
                              -1, NULL));

    /* Two Tailspins: a mark keeps the other's, as the file holds it now. */
    other = ts_settings_new(path);
    CHECK(ts_settings_set_trust(other, "wifi:Library", TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wifi:Office", TS_TRUST_UNTRUSTED, NULL));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED),
                   PINS("wired:x", "wifi:Library", "wifi:Office")));
    ts_settings_free(other);

    /* A file that can't be read is left as it is, and the marks as they were. */
    CHECK(g_file_set_contents(path, "[Networks]\nTrusted=wifi:Home;\nnot a pair\n", -1, NULL));
    other = ts_settings_new(path);
    CHECK(pins_are(ts_settings_get_networks(other, TS_TRUST_TRUSTED), none));
    CHECK(!ts_settings_set_trust(other, "wifi:Home", TS_TRUST_UNTRUSTED, &error) && error != NULL);
    g_clear_error(&error);
    CHECK(ts_settings_get_trust(other, "wifi:Home") == TS_TRUST_NONE);
    CHECK(!ts_settings_set_untrusted_exit_node(other, "nExit3CNTRL", &error) && error != NULL);
    g_clear_error(&error);
    CHECK_STR(ts_settings_get_untrusted_exit_node(other), TS_AUTO_EXIT_NODE);
    CHECK(file_has(path, "not a pair"));
    ts_settings_free(other);
    ts_settings_free(s);

    /* In memory alone, as --screenshot keeps them. */
    s = ts_settings_new(NULL);
    CHECK(ts_settings_set_trust(s, "wifi:Home", TS_TRUST_TRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wifi:Cafe", TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_settings_set_trust(s, "wifi:Home", TS_TRUST_UNTRUSTED, NULL));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_TRUSTED), none));
    CHECK(pins_are(ts_settings_get_networks(s, TS_TRUST_UNTRUSTED), PINS("wifi:Cafe", "wifi:Home")));
    CHECK(ts_settings_set_untrusted_exit_node(s, "nExit3CNTRL", NULL));
    CHECK_STR(ts_settings_get_untrusted_exit_node(s), "nExit3CNTRL");
    ts_settings_free(s);

    CHECK(g_unlink(path) == 0 && g_rmdir(dir) == 0);
    g_free(path);
    g_free(dir);
}

/* ---- What this device shares ---- */

#define SHARE_HOST "workstation.example-tailnet.ts.net"

typedef struct {
    GMainLoop *loop;
    gboolean done;
    TsShareChange *change;
} ShareWaiter;

static void on_share_changed(GObject *source, GAsyncResult *result, gpointer data)
{
    ShareWaiter *w = data;

    (void)source;
    w->change = ts_client_share_finish(result);
    w->done = TRUE;
    g_main_loop_quit(w->loop);
}

static gboolean on_share_timeout(gpointer data)
{
    ShareWaiter *w = data;

    g_main_loop_quit(w->loop);
    return G_SOURCE_REMOVE;
}

static TsShareChange *wait_share(ShareWaiter *w)
{
    guint timeout = g_timeout_add_seconds(20, on_share_timeout, w);

    g_main_loop_run(w->loop);
    CHECK(w->done);
    if (w->done)
        g_source_remove(timeout);
    g_main_loop_unref(w->loop);
    return w->change;
}

static TsShareChange *share_port(const ts_localapi_addr *addr, guint16 port, guint16 local,
                                 gboolean funnel)
{
    ShareWaiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL};

    ts_client_share_port_async(addr, SHARE_HOST, port, local, funnel, NULL, NULL, on_share_changed,
                               &w);
    return wait_share(&w);
}

static TsShareChange *stop_share(const ts_localapi_addr *addr, const ts_share *share)
{
    ShareWaiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL};

    ts_client_stop_share_async(addr, share, NULL, NULL, on_share_changed, &w);
    return wait_share(&w);
}

/* Whether a change came to edit, with tailscaled answering status. */
static gboolean change_is(TsShareChange *c, ts_serve_edit edit, int status)
{
    gboolean ok = c != NULL && c->edit == edit && c->response.error == TS_LOCALAPI_OK &&
                  c->response.status == status;

    if (!ok && c != NULL)
        fprintf(stderr, "share change: edit %d, error %d, status %d\n", (int)c->edit,
                (int)c->response.error, c->response.status);
    if (c != NULL)
        ts_share_change_free(c);
    return ok;
}

/* The serve configuration's changes the fake had since its scenario was set: how many, and whether
 * each was sent If-Match an ETag, as tailscaled gives one, or with none. */
static void check_serve_posts(const fake_daemon *fake, size_t want, gboolean tagged)
{
    char *body = NULL;
    ts_json_doc doc;
    size_t posts = 0, count, item;

    CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200 && body != NULL);
    if (body == NULL || ts_json_parse(&doc, body, strlen(body)) != TS_JSON_OK) {
        CHECK(!"the fake's requests read");
        free(body);
        return;
    }
    count = ts_json_count(&doc, 0);
    item = ts_json_first(&doc, 0);
    for (size_t i = 0; i < count && item != TS_JSON_NONE; i++, item = ts_json_skip(&doc, item)) {
        char *method = NULL, *path = NULL, *tag = NULL;

        if (ts_field_string(&doc, item, "method", &method) &&
            ts_field_string(&doc, item, "path", &path) &&
            ts_field_string(&doc, item, "if_match", &tag) && strcmp(method, "POST") == 0 &&
            strcmp(path, TS_SERVE_CONFIG_PATH) == 0) {
            posts++;
            CHECK(tagged ? strlen(tag) == 64 && strspn(tag, "0123456789abcdef") == 64 : tag[0] == '\0');
        }
        free(method);
        free(path);
        free(tag);
    }
    CHECK(posts == want);
    ts_json_free(&doc);
    free(body);
}

/* What this device shares comes with each read, which tailscaled shows to any user from 1.36 on,
 * and to root and its operator alone before; one before 1.34 has none to show, and says so with
 * 404. */
static void test_fetch_shares(const fake_daemon *fake)
{
    static const struct {
        const char *scenario;
        gboolean read, missing, refused;
        size_t shares;
    } cases[] = {
        {"{}", TRUE, FALSE, FALSE, 0},
        {"{\"deny_writes\":true,\"serve\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" SHARE_HOST
         ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}}",
         TRUE, FALSE, FALSE, 1},
        {"{\"version\":\"1.48.1\",\"serve\":{\"TCP\":{\"22\":{\"TCPForward\":\"127.0.0.1:22\"}}}}", TRUE,
         FALSE, FALSE, 1},
        {"{\"state\":\"needs-login\"}", TRUE, FALSE, FALSE, 0},
        {"{\"version\":\"1.32.0\"}", FALSE, TRUE, FALSE, 0},
        /* Before 1.36, it shows it to root and its operator alone. */
        {"{\"version\":\"1.34.0\",\"deny_writes\":true}", FALSE, FALSE, TRUE, 0},
        {"{\"version\":\"1.36.0\",\"deny_writes\":true}", TRUE, FALSE, FALSE, 0},
        /* An answer that can't be read, to the operator or not. */
        {"{\"broken_serve\":true}", FALSE, FALSE, FALSE, 0},
        {"{\"broken_serve\":true,\"deny_writes\":true}", FALSE, FALSE, FALSE, 0},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        TsSnapshot *s;

        CHECK(fake_control(fake, "POST", "/fake/scenario", cases[i].scenario) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(s->have_shares == cases[i].read && s->serve_missing == cases[i].missing &&
              s->serve_refused == cases[i].refused);
        CHECK(s->shares.n_shares == cases[i].shares);
        ts_snapshot_free(s);
    }
}

static char *requested_paths(const fake_daemon *fake);

/* Taildrive's shares: tailscaled lists them to any user from 1.64 on, while the tailnet's policy
 * lets this device share, as it does once it has a network map; else it refuses with 403, or,
 * older, has none, 404. An answer that can't be read leaves the snapshot without any. */
static void test_fetch_drive(const fake_daemon *fake)
{
    static const struct {
        const char *scenario;
        gboolean read, missing, refused;
        size_t shares;
    } cases[] = {
        {"{}", TRUE, FALSE, FALSE, 0},
        {"{\"drive\":[{\"name\":\"docs\",\"path\":\"/srv/docs\",\"who\":\"root\"},"
         "{\"name\":\"a\",\"path\":\"/a\"}]}",
         TRUE, FALSE, FALSE, 2},
        {"{\"deny_writes\":true,\"drive\":[{\"name\":\"docs\",\"path\":\"/srv/docs\"}]}", TRUE,
         FALSE, FALSE, 1},
        {"{\"state\":\"stopped\",\"drive\":[{\"name\":\"docs\",\"path\":\"/srv/docs\"}]}", TRUE,
         FALSE, FALSE, 1},
        {"{\"drive_share\":false,\"drive\":[{\"name\":\"docs\",\"path\":\"/srv/docs\"}]}", FALSE,
         FALSE, TRUE, 0},
        {"{\"state\":\"needs-login\"}", FALSE, FALSE, TRUE, 0},
        /* Disconnected, after a restart, without a network map: refused as by the policy. */
        {"{\"state\":\"stopped\",\"no_netmap\":true,\"drive\":[{\"name\":\"docs\","
         "\"path\":\"/srv/docs\"}]}",
         FALSE, FALSE, TRUE, 0},
        {"{\"version\":\"1.64.0\"}", TRUE, FALSE, FALSE, 0},
        {"{\"version\":\"1.62.1\"}", FALSE, TRUE, FALSE, 0},
        {"{\"broken_drive\":true}", FALSE, FALSE, FALSE, 0},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        TsSnapshot *s;

        CHECK(fake_control(fake, "POST", "/fake/scenario", cases[i].scenario) == 200);
        s = fetch(&fake->addr, NULL, FALSE);
        CHECK(s != NULL && s->ok);
        if (s == NULL)
            continue;
        CHECK(s->have_drive == cases[i].read && s->drive_missing == cases[i].missing &&
              s->drive_refused == cases[i].refused);
        CHECK(s->drive.n_shares == cases[i].shares);
        if (i == 1 && s->drive.n_shares == 2) {
            /* By name, each as the user tailscaled shares it as: the client's but for root's. */
            CHECK_STR(s->drive.shares[0].name, "a");
            CHECK_STR(s->drive.shares[0].as, g_get_user_name());
            CHECK_STR(s->drive.shares[1].path, "/srv/docs");
            CHECK_STR(s->drive.shares[1].as, "root");
        }
        /* The attributes are in the status, but without a network map, as tailscaled's is. */
        CHECK(ts_status_self_has_cap(&s->status, TS_DRIVE_ACCESS_ATTR) ==
              (strstr(cases[i].scenario, "no_netmap") == NULL));
        ts_snapshot_free(s);
    }
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
}

typedef struct {
    GMainLoop *loop;
    TsDriveShared *shared;
} DriveWaiter;

static void on_drive_shared(GObject *source, GAsyncResult *result, gpointer data)
{
    DriveWaiter *w = data;

    (void)source;
    w->shared = ts_client_drive_share_finish(result);
    g_main_loop_quit(w->loop);
}

static gboolean on_drive_timeout(gpointer data)
{
    g_main_loop_quit(((DriveWaiter *)data)->loop);
    return G_SOURCE_REMOVE;
}

/* Shares the folder at path as one named folder; NULL if it didn't finish in 20 seconds. */
static TsDriveShared *share_folder(const fake_daemon *fake, const char *path, const char *folder)
{
    DriveWaiter w = {g_main_loop_new(NULL, FALSE), NULL};
    guint timeout = g_timeout_add_seconds(20, on_drive_timeout, &w);

    ts_client_drive_share_async(&fake->addr, path, folder, NULL, NULL, on_drive_shared, &w);
    g_main_loop_run(w.loop);
    CHECK(w.shared != NULL);
    if (w.shared != NULL)
        g_source_remove(timeout);
    g_main_loop_unref(w.loop);
    return w.shared;
}

/* The fake's shares, as a list's JSON, or NULL. */
static char *drive_listed(const fake_daemon *fake)
{
    char *body = NULL;

    if (fake_control_body(fake, "GET", "/localapi/v0/drive/shares", NULL, &body) != 200) {
        free(body);
        return NULL;
    }
    return body;
}

/* A folder is shared under a name none of the shares tailscaled has then has, those another app
 * made since the window read them among them; renamed and stopped as tailscaled takes it, and
 * refused as it refuses. */
static void test_drive_share(const fake_daemon *fake)
{
    char *dir = g_dir_make_tmp("tailspin-drive-XXXXXX", NULL);
    char *docs = g_build_filename(dir, "Documents", NULL);
    char *file = g_build_filename(dir, "notes.txt", NULL);
    char *json, *paths, *body;
    TsDriveShared *shared;
    ts_localapi_response *resp;

    CHECK(dir != NULL && g_mkdir(docs, 0700) == 0);
    write_text(file, "x");
    /* "documents (2)" too, as another app may have shared since the window read the shares. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"drive\":[{\"name\":\"documents\",\"path\":\"/srv/docs\"},"
                       "{\"name\":\"documents (2)\",\"path\":\"/srv/other\"}]}") == 200);
    shared = share_folder(fake, docs, "Documents");
    CHECK(shared != NULL && ts_localapi_succeeded(&shared->response) &&
          shared->response.status == 201 && !shared->malformed && !shared->nomem);
    if (shared != NULL)
        CHECK_STR(shared->name, "documents (3)");
    paths = requested_paths(fake);
    CHECK_STR(paths, "/localapi/v0/drive/shares /localapi/v0/drive/shares ");
    g_free(paths);
    if (shared != NULL)
        ts_drive_shared_free(shared);
    json = drive_listed(fake);
    body = g_strdup_printf("{\"name\":\"documents (3)\",\"path\":\"%s\",\"who\":\"%s\"}", docs,
                           g_get_user_name());
    CHECK(json != NULL && strstr(json, body) != NULL && strstr(json, "/srv/other") != NULL);
    g_free(body);
    free(json);

    /* Renamed, then stopped, as the window sends them. */
    body = ts_drive_rename_body("documents (3)", "my docs");
    resp = send_request(&fake->addr, "POST", TS_DRIVE_SHARES_PATH, body, TS_LOCALAPI_TIMEOUT_MS);
    CHECK(resp != NULL && resp->status == 204);
    ts_client_response_free(resp);
    free(body);
    resp = send_request(&fake->addr, "DELETE", TS_DRIVE_SHARES_PATH, "my docs",
                        TS_LOCALAPI_TIMEOUT_MS);
    CHECK(resp != NULL && resp->status == 204);
    ts_client_response_free(resp);
    /* Stopped again, as by another app: gone. */
    resp = send_request(&fake->addr, "DELETE", TS_DRIVE_SHARES_PATH, "my docs",
                        TS_LOCALAPI_TIMEOUT_MS);
    CHECK(resp != NULL && resp->status == 404);
    ts_client_response_free(resp);
    json = drive_listed(fake);
    CHECK(json != NULL && strstr(json, "my docs") == NULL && strstr(json, docs) == NULL);
    free(json);

    /* What tailscaled refuses: a file, not a folder; any share while the tailnet's policy doesn't
     * let this device share, which the list's read already refuses, so nothing is shared. */
    shared = share_folder(fake, file, "notes.txt");
    CHECK(shared != NULL && shared->response.error == TS_LOCALAPI_OK &&
          shared->response.status == 400 && shared->response.body != NULL &&
          strcmp(shared->response.body, "not a directory\n") == 0);
    if (shared != NULL)
        ts_drive_shared_free(shared);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"drive_share\":false}") == 200);
    shared = share_folder(fake, docs, "Documents");
    CHECK(shared != NULL && shared->response.status == 403 && shared->name == NULL &&
          !shared->malformed);
    if (shared != NULL)
        ts_drive_shared_free(shared);
    paths = requested_paths(fake);
    CHECK_STR(paths, "/localapi/v0/drive/shares ");
    g_free(paths);
    /* A list that can't be read: nothing is shared, as its names aren't known. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_drive\":true}") == 200);
    shared = share_folder(fake, docs, "Documents");
    CHECK(shared != NULL && shared->malformed && shared->name == NULL &&
          shared->response.status == 200);
    if (shared != NULL)
        ts_drive_shared_free(shared);
    paths = requested_paths(fake);
    CHECK_STR(paths, "/localapi/v0/drive/shares ");
    g_free(paths);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);

    CHECK(g_remove(file) == 0 && g_rmdir(docs) == 0 && g_rmdir(dir) == 0);
    g_free(file);
    g_free(docs);
    g_free(dir);
}

static void test_share(const fake_daemon *fake)
{
    TsSnapshot *s;

    /* Shared with the tailnet, then the internet; then the port's taken. Each change is sent
     * If-Match the ETag of the configuration read. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 200));
    CHECK(change_is(share_port(&fake->addr, 8443, 8080, TRUE), TS_SERVE_EDITED, 200));
    CHECK(change_is(share_port(&fake->addr, 443, 4000, FALSE), TS_SERVE_TAKEN, 0));
    check_serve_posts(fake, 2, TRUE);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->have_shares && s->shares.n_shares == 2);
    if (s != NULL && s->shares.n_shares == 2) {
        CHECK(s->shares.shares[0].port == 443 && !s->shares.shares[0].funnel);
        CHECK_STR(s->shares.shares[0].target, "http://127.0.0.1:3000");
        CHECK(s->shares.shares[1].port == 8443 && s->shares.shares[1].funnel);
        /* Stopped; again, it's gone. */
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_EDITED, 200));
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_GONE, 0));
    }
    if (s != NULL)
        ts_snapshot_free(s);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->have_shares && s->shares.n_shares == 1 &&
          s->shares.shares[0].port == 8443);
    if (s != NULL)
        ts_snapshot_free(s);

    /* Another client shares a port between the read and the change: tailscaled refuses the change,
     * which goes again on what it read next, keeping the other's share. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve_meanwhile\":[{\"TCP\":{\"22\":{\"TCPForward\":\"127.0.0.1:22\"}}}]}") ==
          200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 200));
    check_serve_posts(fake, 2, TRUE);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 2 && s->shares.shares[0].port == 22 &&
          s->shares.shares[1].port == 443);
    if (s != NULL)
        ts_snapshot_free(s);
    /* Meanwhile, another took the port: then it's taken. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve_meanwhile\":[{\"TCP\":{\"443\":{\"HTTPS\":true}}}]}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_TAKEN, 0));
    /* It gives up after three reads, each changed before the change came. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve_meanwhile\":[{\"TCP\":{\"1\":{}}},{\"TCP\":{\"2\":{}}},"
                       "{\"TCP\":{\"3\":{}}},{\"TCP\":{\"4\":{}}}]}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 412));
    check_serve_posts(fake, 3, TRUE);

    /* Another app changed a share after the page read it, here sharing another local port in its
     * place with the internet too: it stays as that app left it, nothing sent. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" SHARE_HOST
                       ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"}}}}},"
                       "\"serve_meanwhile\":[{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" SHARE_HOST
                       ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:4000\"}}}},"
                       "\"AllowFunnel\":{\"" SHARE_HOST ":443\":true}}]}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 1 && !s->shares.shares[0].funnel);
    if (s != NULL && s->shares.n_shares == 1)
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_CHANGED, 0));
    if (s != NULL)
        ts_snapshot_free(s);
    check_serve_posts(fake, 0, TRUE);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 1 && s->shares.shares[0].funnel);
    if (s != NULL && s->shares.n_shares == 1)
        CHECK_STR(s->shares.shares[0].target, "http://127.0.0.1:4000");
    if (s != NULL)
        ts_snapshot_free(s);

    /* A terminal's share is its command's. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve\":{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" SHARE_HOST
                       ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"x\"}}}}}}}}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 1 && s->shares.shares[0].foreground);
    if (s != NULL && s->shares.n_shares == 1)
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_HELD, 0));
    if (s != NULL)
        ts_snapshot_free(s);

    /* While root shares a folder, tailscaled takes a change from root alone, as one that keeps the
     * folder's share: the operator's is refused, with 401. */
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"serve\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" SHARE_HOST
                       ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"},"
                       "\"/docs\":{\"Path\":\"/srv/docs\"}}}}}}") == 200);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 2 && s->shares.shares[0].kind == TS_SHARE_PROXY);
    if (s != NULL && s->shares.n_shares == 2) {
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_EDITED, 401));
        CHECK(change_is(share_port(&fake->addr, 8443, 8080, FALSE), TS_SERVE_EDITED, 401));
        CHECK(fake_control(fake, "POST", "/fake/scenario",
                           "{\"root\":true,\"serve\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\""
                           SHARE_HOST ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"},"
                           "\"/docs\":{\"Path\":\"/srv/docs\"}}}}}}") == 200);
        CHECK(change_is(stop_share(&fake->addr, &s->shares.shares[0]), TS_SERVE_EDITED, 200));
    }
    if (s != NULL)
        ts_snapshot_free(s);
    s = fetch(&fake->addr, NULL, FALSE);
    CHECK(s != NULL && s->shares.n_shares == 1 && s->shares.shares[0].kind == TS_SHARE_FILES);
    if (s != NULL)
        ts_snapshot_free(s);

    /* tailscaled's refusals: not root nor the operator; without a network map; Funnel with shields
     * up. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"deny_writes\":true}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 403));
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"state\":\"needs-login\"}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 500));
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    {
        ts_localapi_response *r = send_request(&fake->addr, "PATCH", "/localapi/v0/prefs",
                                               "{\"ShieldsUp\":true,\"ShieldsUpSet\":true}",
                                               TS_LOCALAPI_TIMEOUT_MS);

        CHECK(r != NULL && ts_localapi_succeeded(r));
        if (r != NULL)
            ts_client_response_free(r);
    }
    CHECK(change_is(share_port(&fake->addr, 443, 3000, TRUE), TS_SERVE_EDITED, 500));
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 200));

    /* Before 1.50, tailscaled gives no ETag, and the change goes without one; before 1.34, it has
     * no serve configuration. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.48.1\"}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 200));
    check_serve_posts(fake, 1, FALSE);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.32.0\"}") == 200);
    CHECK(change_is(share_port(&fake->addr, 443, 3000, FALSE), TS_SERVE_EDITED, 404));

    /* An answer that can't be read isn't changed. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"serve\":{\"TCP\":{\"443\":{\"HTTPS\":true}},"
                                                        "\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                                                        "{\"Proxy\":\"a\\u0000b\"}}}}}}") == 200);
    CHECK(change_is(share_port(&fake->addr, 8443, 3000, FALSE), TS_SERVE_MALFORMED, 0));
    check_serve_posts(fake, 0, TRUE);
}

/* The paths of the requests the fake had since its scenario was set, each followed by a space. */
static char *requested_paths(const fake_daemon *fake)
{
    char *body = NULL;
    GString *paths = g_string_new(NULL);
    ts_json_doc doc;

    if (fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        size_t n = ts_json_count(&doc, 0), i = ts_json_first(&doc, 0);

        for (size_t m = 0; m < n && i != TS_JSON_NONE; m++, i = ts_json_skip(&doc, i)) {
            char *path = NULL;

            if (ts_field_string(&doc, i, "path", &path))
                g_string_append_printf(paths, "%s ", path);
            free(path);
        }
        ts_json_free(&doc);
    }
    free(body);
    return g_string_free(paths, FALSE);
}

/* A read of some parts reads the status and those alone; the rest are lent by the snapshot read
 * before, which then frees what it didn't lend, and the one read after the rest. */
static void test_fetch_some(const fake_daemon *fake)
{
    TsSnapshot *before, *s;
    char *paths;

    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"a.txt\",\"size\":3}],\"serve\":{\"TCP\":{\"443\":"
                       "{\"HTTPS\":true}},\"Web\":{\"workstation.example-tailnet.ts.net:443\":"
                       "{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}}") == 200);
    before = fetch(&fake->addr, NULL, FALSE);
    CHECK(before != NULL && before->ok && before->have_profiles && before->have_files &&
          before->have_services && before->have_shares && before->reads == TS_READ_ALL);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"state\":\"stopped\"}") == 200);
    s = fetch_some(&fake->addr, 0);
    paths = requested_paths(fake);
    CHECK_STR(paths, "/localapi/v0/status ");
    g_free(paths);
    CHECK(s != NULL && s->ok && s->reads == 0 && !s->have_profiles && !s->have_files &&
          s->prefs.operator_user == NULL);
    if (s != NULL && before != NULL) {
        /* Lent: as read before, though tailscaled stopped since and has no files now. */
        ts_snapshot_keep_unread(s, before);
        CHECK(before->lent == TS_READ_ALL);
        CHECK(s->status.backend_state == TS_BACKEND_STOPPED && s->prefs.want_running);
        CHECK(s->have_profiles && s->n_profiles == before->n_profiles && s->n_profiles > 0);
        CHECK(s->have_files && s->n_files == 1 && s->have_services && s->services.n_services > 0);
        CHECK(s->have_shares && s->shares.n_shares == 1);
        CHECK_STR(s->suggestion.id, "nMullvad13CNTRL");
        ts_snapshot_free(before);
        ts_snapshot_free(s);
    }

    /* Some parts read again: the files and the shares, now none; the rest lent. */
    before = fetch(&fake->addr, NULL, FALSE);
    CHECK(fake_control(fake, "POST", "/fake/scenario",
                       "{\"waiting\":[{\"name\":\"b.txt\",\"size\":4}]}") == 200);
    s = fetch_some(&fake->addr, TS_READ_FILES | TS_READ_SHARES);
    paths = requested_paths(fake);
    CHECK_STR(paths, "/localapi/v0/status /localapi/v0/files/ /localapi/v0/serve-config ");
    g_free(paths);
    if (s != NULL && before != NULL) {
        ts_snapshot_keep_unread(s, before);
        CHECK(before->lent == (TS_READ_ALL & ~(unsigned)(TS_READ_FILES | TS_READ_SHARES)));
        CHECK(s->n_files == 1 && strcmp(s->files[0].name, "b.txt") == 0);
        CHECK(s->have_shares && s->shares.n_shares == 0);
        CHECK(!s->prefs.want_running && s->have_profiles); /* before's, stopped */
    }
    if (before != NULL)
        ts_snapshot_free(before);
    if (s != NULL)
        ts_snapshot_free(s);

    /* A read that failed is lent nothing: the snapshot before keeps it all. */
    before = fetch(&fake->addr, NULL, FALSE);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_status\":true}") == 200);
    s = fetch_some(&fake->addr, 0);
    CHECK(s != NULL && !s->ok);
    if (s != NULL && before != NULL) {
        ts_snapshot_keep_unread(s, before);
        CHECK(before->lent == 0 && s->n_profiles == 0);
    }
    if (s != NULL)
        ts_snapshot_free(s);
    if (before != NULL)
        ts_snapshot_free(before);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
}

/* What a bus told, in order: "up", "down: WHY", or "TELLS STATE" for a message. */
typedef struct {
    GMainLoop *loop;
    GPtrArray *events;
    guint want; /* the loop ends once there are this many */
} BusLog;

static void bus_log_add(BusLog *log, char *event)
{
    g_ptr_array_add(log->events, event);
    if (log->events->len >= log->want)
        g_main_loop_quit(log->loop);
}

static void on_bus_changed(gboolean up, const char *why, gpointer data)
{
    BusLog *log = data;

    CHECK(up == (why == NULL));
    bus_log_add(log, up ? g_strdup("up") : g_strdup_printf("down: %s", why));
}

static void on_bus_notified(const ts_notify *notify, gpointer data)
{
    bus_log_add(data, g_strdup_printf("%#x %d", notify->tells, (int)notify->state));
}

static gboolean on_bus_timeout(gpointer data)
{
    g_main_loop_quit(((BusLog *)data)->loop);
    return G_SOURCE_REMOVE;
}

/* Runs the main loop till the log has want events, or ms milliseconds go by: whether it has. */
static gboolean bus_wait(BusLog *log, guint want, guint ms)
{
    guint timeout;

    if (log->events->len >= want)
        return TRUE;
    log->want = want;
    timeout = g_timeout_add(ms, on_bus_timeout, log);
    g_main_loop_run(log->loop);
    if (log->events->len >= want)
        g_source_remove(timeout);
    return log->events->len >= want;
}

/* The events since the first i, joined by " | ". */
static char *bus_events(const BusLog *log, guint i)
{
    GString *s = g_string_new(NULL);

    for (; i < log->events->len; i++)
        g_string_append_printf(s, "%s%s", s->len > 0 ? " | " : "",
                               (const char *)g_ptr_array_index(log->events, i));
    return g_string_free(s, FALSE);
}

/* How many watches the fake had asked for since its scenario was set. */
static guint watches_asked(const fake_daemon *fake)
{
    char *paths = requested_paths(fake);
    guint n = 0;

    for (const char *p = paths; (p = strstr(p, "/localapi/v0/watch-ipn-bus")) != NULL; p++)
        n++;
    g_free(paths);
    return n;
}

/* Whether the fake has one watch, with this mask. */
static gboolean watching_with(const fake_daemon *fake, guint64 mask)
{
    char *watchers = NULL, *want = g_strdup_printf("\"mask\": %" G_GUINT64_FORMAT "\n", mask);
    guint n = 0;
    gboolean found = FALSE;

    if (fake_control_body(fake, "GET", "/fake/watchers", NULL, &watchers) == 200 &&
        watchers != NULL) {
        for (const char *p = watchers; (p = strstr(p, "\"mask\"")) != NULL; p++)
            n++;
        found = n == 1 && strstr(watchers, want) != NULL;
    }
    free(watchers);
    g_free(want);
    return found;
}

#define CHECK_EVENTS(log, from, want)                                                              \
    do {                                                                                           \
        char *got_ = bus_events(log, from);                                                        \
        CHECK_STR(got_, want);                                                                     \
        g_free(got_);                                                                              \
    } while (0)

/* The bus's thread watches the stream, and hands the main loop its coming up, each message, and
 * its going down, why, and its coming up again, a tenth of a second later in the tests' build, or
 * at once once it's asked to; and none of that once it's freed. */
static void test_bus(const fake_daemon *fake)
{
    BusLog log = {g_main_loop_new(NULL, FALSE), g_ptr_array_new_with_free_func(g_free), 0};
    TsBus *bus;
    guint n;
    char *watchers = NULL;

    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.104.7\"}") == 200);
    bus = ts_bus_new(&fake->addr, on_bus_changed, on_bus_notified, &log);
    CHECK(bus_wait(&log, 2, 5000));
    CHECK_EVENTS(&log, 0, "up | 0x103 6"); /* state, prefs and policy; running */
    /* It asked for the rate limit, which 1.104 refuses, then without it, saying nothing of that. */
    CHECK(watches_asked(fake) == 2 && watching_with(fake, TS_IPNBUS_MASK));

    /* Disconnected by another app: told at once. */
    CHECK(fake_control(fake, "PATCH", "/localapi/v0/prefs",
                       "{\"WantRunning\":false,\"WantRunningSet\":true}") == 200);
    CHECK(bus_wait(&log, 3, 5000));
    CHECK_EVENTS(&log, 2, "0x3 4");

    /* tailscaled stops the stream: down, then up again, its first message saying how it is. */
    CHECK(fake_control(fake, "POST", "/fake/drop-watchers", "{\"how\":\"close\"}") == 200);
    CHECK(bus_wait(&log, 6, 5000));
    CHECK_EVENTS(&log, 3, "down: tailscaled stopped sending changes. | up | 0x103 4");
    /* It ends a watch that fell behind, saying so: the error is why. */
    CHECK(fake_control(fake, "POST", "/fake/drop-watchers", "{\"how\":\"fell-behind\"}") == 200);
    CHECK(bus_wait(&log, 10, 5000));
    CHECK_EVENTS(&log, 6,
                 "0x400 0 | down: tailscaled stopped sending changes: IPN bus consumer fell behind; "
                 "closing watch | up | 0x103 4");
    /* Another app shares a folder through Taildrive, then stops: each told at once. */
    {
        char *dir = g_dir_make_tmp("tailspin-bus-XXXXXX", NULL);
        char *body = g_strdup_printf("{\"name\":\"docs\",\"path\":\"%s\"}", dir);

        CHECK(fake_control(fake, "PUT", "/localapi/v0/drive/shares", body) == 201);
        CHECK(fake_control(fake, "DELETE", "/localapi/v0/drive/shares", "docs") == 204);
        CHECK(bus_wait(&log, 12, 5000));
        CHECK_EVENTS(&log, 10, "0x2000 0 | 0x2000 0");
        CHECK(g_rmdir(dir) == 0);
        g_free(body);
        g_free(dir);
    }

    /* Freed: nothing more, and the watch goes. */
    ts_bus_free(bus);
    n = log.events->len;
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.104.7\"}") == 200);
    CHECK(fake_control(fake, "PATCH", "/localapi/v0/prefs",
                       "{\"WantRunning\":true,\"WantRunningSet\":true}") == 200);
    CHECK(!bus_wait(&log, n + 1, 500));
    CHECK(fake_control_body(fake, "GET", "/fake/watchers", NULL, &watchers) == 200);
    CHECK(watchers != NULL && strstr(watchers, "mask") == NULL);
    free(watchers);

    /* tailscaled 1.90 takes the rate limit; 1.102 refuses it beside devices' changes. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.90.6\"}") == 200);
    n = log.events->len;
    bus = ts_bus_new(&fake->addr, on_bus_changed, on_bus_notified, &log);
    CHECK(bus_wait(&log, n + 2, 5000));
    CHECK_EVENTS(&log, n, "up | 0x3 6");
    CHECK(watches_asked(fake) == 1 && watching_with(fake, TS_IPNBUS_MASK | TS_IPNBUS_RATE_LIMIT));
    ts_bus_free(bus);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.102.1\"}") == 200);
    n = log.events->len;
    bus = ts_bus_new(&fake->addr, on_bus_changed, on_bus_notified, &log);
    CHECK(bus_wait(&log, n + 2, 5000));
    CHECK_EVENTS(&log, n, "up | 0x103 6");
    CHECK(watches_asked(fake) == 2 && watching_with(fake, TS_IPNBUS_MASK));
    ts_bus_free(bus);

    /* tailscaled 1.70 sends this device's shares after each network map, changed or not: a device
     * that changes tells of both. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.70.0\"}") == 200);
    n = log.events->len;
    bus = ts_bus_new(&fake->addr, on_bus_changed, on_bus_notified, &log);
    CHECK(bus_wait(&log, n + 2, 5000));
    CHECK_EVENTS(&log, n, "up | 0x3 6");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\":\"nLaptop2CNTRL\",\"online\":false}") ==
          200);
    CHECK(bus_wait(&log, n + 4, 5000));
    CHECK_EVENTS(&log, n + 2, "0x10 0 | 0x2000 0");
    ts_bus_free(bus);

    /* Too old: down, saying why, and not tried again for a minute, a tenth of that here, unless
     * asked to. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"version\":\"1.32.3\"}") == 200);
    n = log.events->len;
    bus = ts_bus_new(&fake->addr, on_bus_changed, on_bus_notified, &log);
    CHECK(bus_wait(&log, n + 1, 5000));
    CHECK_EVENTS(&log, n, "down: tailscaled is older than 1.34, which can't send changes as they "
                          "happen.");
    CHECK(!bus_wait(&log, n + 2, 1000) && watches_asked(fake) == 1);
    ts_bus_retry(bus);
    CHECK(bus_wait(&log, n + 2, 1000) && watches_asked(fake) == 2);
    ts_bus_free(bus);

    g_ptr_array_unref(log.events);
    g_main_loop_unref(log.loop);
}

/* Without tailscaled: down, saying why, and tried again a little later each time, till freed. */
static void test_bus_unreachable(void)
{
    BusLog log = {g_main_loop_new(NULL, FALSE), g_ptr_array_new_with_free_func(g_free), 0};
    ts_localapi_addr addr;
    TsBus *bus;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    char spec[64], *want;
    guint n;

    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    close(fd);
    CHECK(ts_localapi_addr_parse(spec, &addr));
    bus = ts_bus_new(&addr, on_bus_changed, on_bus_notified, &log);
    /* A tenth of a second, then two, then four: three tries in a second. */
    CHECK(bus_wait(&log, 3, 2000));
    want = g_strdup_printf("down: Nothing is listening at 127.0.0.1:%u. Is tailscaled running?",
                           (unsigned)ntohs(sin.sin_port));
    for (guint i = 0; i < log.events->len; i++)
        CHECK_STR(g_ptr_array_index(log.events, i), want);
    g_free(want);
    ts_bus_free(bus);
    n = log.events->len;
    CHECK(!bus_wait(&log, n + 1, 800));
    g_ptr_array_unref(log.events);
    g_main_loop_unref(log.loop);
}

int main(int argc, char **argv)
{
    fake_daemon fake;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 3) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT\n", argv[0]);
        return 2;
    }
    if (fake_start(&fake, argv[1], argv[2], "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, "client: couldn't start the fake tailscaled\n");
        return 1;
    }
    test_fetch(&fake);
    test_fetch_services(&fake);
    test_fetch_daemon_policy(&fake);
    test_fetch_suggestion(&fake);
    test_fetch_some(&fake);
    test_fetch_shares(&fake);
    test_fetch_drive(&fake);
    test_drive_share(&fake);
    test_share(&fake);
    test_switch_to_other_operator(&fake);
    test_send(&fake);
    test_stop_exit_node(&fake);
    test_taildrop(&fake);
    test_netcheck_lookups(&fake);
    test_netcheck_cancel(&fake);
    test_netcheck_failure(&fake);
    test_settings();
    test_general_settings();
    test_pins_settings();
    test_watched_settings();
    test_collapsed_settings();
    test_ssh_settings();
    test_network_settings();
    test_unreadable_status(&fake);
    test_prefs_failure(&fake);
    test_cancelled(&fake);
    test_bus(&fake);
    fake_stop(&fake);
    test_unreachable();
    test_sources();
    test_bus_unreachable();
    test_app_id();
    /* "client", "client-fallback", the build that saves without O_TMPFILE or hard links, or
     * "client-rename", which can't refuse a rename's replacing a file either. */
    {
        char *suite = g_path_get_basename(argv[0]);
        int status = check_report(suite);

        g_free(suite);
        return status;
    }
}
