/* The GLib client against the fake LocalAPI: run as `client PYTHON FAKE_SCRIPT`. */
#include <arpa/inet.h>
#include <gio/gio.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "fake.h"
#include "ui/client.h"

typedef struct {
    GMainLoop *loop;
    gboolean done;
    TsSnapshot *snapshot;
    ts_localapi_response *resp;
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
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL};

    ts_client_fetch_async(addr, NULL, cancellable, on_fetched, &w);
    if (cancel)
        g_cancellable_cancel(cancellable);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.snapshot;
}

static ts_localapi_response *send_request(const ts_localapi_addr *addr, const char *method,
                                          const char *path, const char *body, int timeout_ms)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL};

    ts_client_send_async(addr, method, path, body, timeout_ms, NULL, NULL, on_sent, &w);
    wait_for(&w);
    g_main_loop_unref(w.loop);
    return w.resp;
}

static void test_fetch(const fake_daemon *fake)
{
    TsSnapshot *s;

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
    Waiter w = {g_main_loop_new(NULL, FALSE), FALSE, NULL, NULL};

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
    CHECK_STR(s->error, "tailscaled's answer couldn't be read.");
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

static void test_unreachable(void)
{
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    char spec[64], want[128];
    ts_localapi_addr addr;
    TsSnapshot *s;

    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    close(fd);
    snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    CHECK(ts_localapi_addr_parse(spec, &addr));
    s = fetch(&addr, NULL, FALSE);
    CHECK(s != NULL && !s->ok);
    if (s == NULL)
        return;
    snprintf(want, sizeof want, "Nothing is listening at %s. Is tailscaled running?", spec + 4);
    CHECK_STR(s->error, want);
    ts_snapshot_free(s);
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
    test_switch_to_other_operator(&fake);
    test_send(&fake);
    test_stop_exit_node(&fake);
    test_unreadable_status(&fake);
    test_prefs_failure(&fake);
    test_cancelled(&fake);
    fake_stop(&fake);
    test_unreachable();
    test_app_id();
    return check_report("client");
}
