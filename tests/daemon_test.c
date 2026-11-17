/*
 * The core and the GLib client against a real tailscaled over its Unix socket:
 * run as `daemon unix:PATH`. Run it only against a throwaway tailscaled that
 * has never logged in, as CI starts one. It only reads, and prints nothing
 * tailscaled reports.
 */
#include <gio/gio.h>
#include <stdlib.h>

#include "check.h"
#include "core/localapi.h"
#include "core/prefs.h"
#include "core/status.h"
#include "ui/client.h"

/* How long tailscaled may take to listen and leave NoState. */
#define START_SECONDS 30

static const ts_localapi_addr *tailscaled;

static ts_localapi_error get(const char *path, ts_localapi_response *resp)
{
    return ts_localapi_request(tailscaled, "GET", path, NULL, 0, TS_LOCALAPI_TIMEOUT_MS,
                               TS_LOCALAPI_MAX_RESPONSE, resp);
}

/* Waits until tailscaled has started; false, saying why, if it doesn't in time. */
static bool wait_for_start(ts_status *status)
{
    gint64 deadline = g_get_monotonic_time() + START_SECONDS * G_USEC_PER_SEC;
    char reason[512];

    do {
        ts_localapi_response r;

        if (get("/localapi/v0/status", &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r)) {
            bool parsed = ts_status_parse(r.body, r.body_len, status);
            ts_localapi_response_free(&r);
            if (!parsed) {
                fprintf(stderr, "daemon: tailscaled's status couldn't be read\n");
                return false;
            }
            if (status->backend_state != TS_BACKEND_NO_STATE)
                return true;
            ts_status_clear(status);
            snprintf(reason, sizeof reason, "tailscaled stayed in NoState.");
        } else {
            ts_localapi_describe_failure(tailscaled, &r, reason, sizeof reason);
            ts_localapi_response_free(&r);
        }
        g_usleep(G_USEC_PER_SEC / 10);
    } while (g_get_monotonic_time() < deadline);
    fprintf(stderr, "daemon: %s\n", reason);
    return false;
}

/* tailscaled's state before anyone logs in: no tailnet, no addresses, no login link. */
static void test_logged_out(const ts_status *status)
{
    CHECK(status->version[0] != '\0');
    CHECK(status->auth_url[0] == '\0');
    CHECK(status->tailnet[0] == '\0');
    CHECK(status->n_peers == 0);
    CHECK(!status->have_self || status->self.n_ips == 0);
}

static void test_prefs(void)
{
    ts_localapi_response r;
    ts_prefs prefs;
    bool ok;

    ok = get("/localapi/v0/prefs", &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r) &&
         ts_prefs_parse(r.body, r.body_len, &prefs);
    ts_localapi_response_free(&r);
    CHECK(ok);
    if (!ok)
        return;
    CHECK(!prefs.want_running);
    CHECK(prefs.exit_node_id[0] == '\0');
    ts_prefs_clear(&prefs);
}

/* An error tailscaled answers with, as the core reads it. */
static void test_not_found(void)
{
    ts_localapi_response r;

    CHECK(get("/localapi/v0/no-such-endpoint", &r) == TS_LOCALAPI_OK);
    CHECK(r.status == 404 && !ts_localapi_succeeded(&r));
    ts_localapi_response_free(&r);
}

typedef struct {
    GMainLoop *loop;
    TsSnapshot *snapshot;
} Waiter;

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    (void)source;
    w->snapshot = ts_client_fetch_finish(result);
    g_main_loop_quit(w->loop);
}

/* What the window reads, as it reads it. */
static void test_client_fetch(void)
{
    Waiter w = {g_main_loop_new(NULL, FALSE), NULL};

    ts_client_fetch_async(tailscaled, NULL, NULL, on_fetched, &w);
    g_main_loop_run(w.loop);
    g_main_loop_unref(w.loop);
    CHECK(w.snapshot != NULL && w.snapshot->ok);
    if (w.snapshot == NULL)
        return;
    if (w.snapshot->ok) {
        CHECK(w.snapshot->status.backend_state == TS_BACKEND_NEEDS_LOGIN);
        test_logged_out(&w.snapshot->status);
        CHECK(!w.snapshot->prefs.want_running);
    }
    ts_snapshot_free(w.snapshot);
}

int main(int argc, char **argv)
{
    ts_localapi_addr addr;
    ts_status status;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 2 || !ts_localapi_addr_parse(argv[1], &addr) || addr.kind != TS_ADDR_UNIX) {
        fprintf(stderr, "usage: %s unix:PATH, PATH being a throwaway tailscaled's socket\n",
                argv[0]);
        return 2;
    }
    if (strcmp(addr.path, TS_LOCALAPI_DEFAULT_SOCKET) == 0 ||
        strcmp(addr.path, "/run/tailscale/tailscaled.sock") == 0) {
        fprintf(stderr, "daemon: that is this machine's own tailscaled; start a throwaway one\n");
        return 2;
    }
    tailscaled = &addr;
    if (!wait_for_start(&status))
        return 1;
    /* Any other state means it has logged in to a tailnet: not a throwaway. */
    if (status.backend_state != TS_BACKEND_NEEDS_LOGIN) {
        ts_status_clear(&status);
        fprintf(stderr, "daemon: this tailscaled isn't logged out; use a throwaway one\n");
        return 1;
    }
    test_logged_out(&status);
    ts_status_clear(&status);
    test_prefs();
    test_not_found();
    test_client_fetch();
    return check_report("daemon");
}
