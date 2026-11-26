/*
 * The core and the GLib client against a real tailscaled over its Unix socket:
 * run as `daemon unix:PATH`. Run it only against a throwaway tailscaled that
 * has never logged in, as CI starts one. It only reads, but for a ping, which
 * has no device to go to, and of what tailscaled answers it prints at most an
 * HTTP status. It watches tailscaled's event stream only for its first message.
 */
#include <gio/gio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "check.h"
#include "core/derpmap.h"
#include "core/drive.h"
#include "core/ipnbus.h"
#include "core/localapi.h"
#include "core/ping.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "core/serve.h"
#include "core/services.h"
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
            if (r.error == TS_LOCALAPI_OK)
                snprintf(reason, sizeof reason, "tailscaled answered with status %d.", r.status);
            else
                ts_localapi_describe_failure(tailscaled, &r, reason, sizeof reason);
            ts_localapi_response_free(&r);
        }
        g_usleep(G_USEC_PER_SEC / 10);
    } while (g_get_monotonic_time() < deadline);
    fprintf(stderr, "daemon: %s\n", reason);
    return false;
}

/* Whether tailscaled has never logged in: it has no tailnet, no addresses and no peers. */
static bool never_logged_in(const ts_status *status)
{
    return status->backend_state == TS_BACKEND_NEEDS_LOGIN && status->tailnet[0] == '\0' &&
           (!status->have_self || status->self.n_ips == 0) && status->n_peers == 0;
}

static void test_logged_out(const ts_status *status)
{
    CHECK(never_logged_in(status));
    CHECK(status->version[0] != '\0');
    CHECK(status->auth_url[0] == '\0'); /* nobody asked it for a login link */
}

/* Whether path names this machine's own tailscaled's socket, however it's spelled. */
static bool is_default_socket(const char *path)
{
    static const char *const defaults[] = {TS_LOCALAPI_DEFAULT_SOCKET,
                                           "/run/tailscale/tailscaled.sock"};
    struct stat given, own;

    for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; i++) {
        if (strcmp(path, defaults[i]) == 0)
            return true;
        if (stat(path, &given) == 0 && stat(defaults[i], &own) == 0 &&
            given.st_dev == own.st_dev && given.st_ino == own.st_ino)
            return true;
    }
    return false;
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
    /* Never logged in, it holds no login, and uses Tailscale's control server. */
    CHECK(prefs.node_id[0] == '\0');
    CHECK(ts_prefs_admin_console_url(&prefs) != NULL);
    ts_prefs_clear(&prefs);
}

/*
 * The accounts, which tailscaled shows only to root and its operator; CI's
 * tailscaled runs as the test's own user, which it lets write too. Never
 * logged in, it has saved none, and its current profile is the new one,
 * without an ID.
 */
static void test_profiles(void)
{
    ts_localapi_response r;
    ts_profile current;
    ts_profile *profiles;
    size_t n;
    bool ok;

    ok = get("/localapi/v0/profiles/current", &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r) &&
         ts_profile_parse(r.body, r.body_len, &current);
    ts_localapi_response_free(&r);
    CHECK(ok);
    if (ok) {
        CHECK_STR(current.id, "");
        ts_profile_clear(&current);
    }
    ok = get("/localapi/v0/profiles/", &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r) &&
         ts_profiles_parse(r.body, r.body_len, &profiles, &n);
    ts_localapi_response_free(&r);
    CHECK(ok && n == 0);
    if (ok)
        ts_profiles_free(profiles, n);
}

/* Before a network map, tailscaled lists no services: from 1.98 on it answers 503, as the fake does,
 * and before, it hasn't the request. */
static void test_services(const ts_status *status)
{
    ts_localapi_response r;
    int major = 0, minor = 0;

    CHECK(sscanf(status->version, "%d.%d", &major, &minor) == 2);
    CHECK(get(TS_SERVICES_PATH, &r) == TS_LOCALAPI_OK);
    CHECK(r.status == (major > 1 || (major == 1 && minor >= 98) ? 503 : 404));
    ts_localapi_response_free(&r);
}

/* What a tailscaled that never logged in shares: nothing, as null, with an ETag, from 1.50 on, the
 * SHA-256 of that answer, as the fake answers, and the core reads it. */
static void test_serve_config(void)
{
    ts_localapi_response r;
    ts_shares shares;
    char *tag;

    CHECK(get(TS_SERVE_CONFIG_PATH, &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r));
    if (!ts_localapi_succeeded(&r)) {
        if (r.error == TS_LOCALAPI_OK)
            fprintf(stderr, "daemon: tailscaled answered the serve configuration with status %d\n",
                    r.status);
        ts_localapi_response_free(&r);
        return;
    }
    CHECK_STR(r.body, "null");
    tag = g_compute_checksum_for_string(G_CHECKSUM_SHA256, r.body, (gssize)r.body_len);
    CHECK_STR(r.etag, tag);
    g_free(tag);
    CHECK(ts_shares_parse(r.body, r.body_len, &shares) && shares.n_shares == 0 &&
          shares.n_taken == 0);
    ts_shares_clear(&shares);
    ts_localapi_response_free(&r);
}

/* What a tailscaled that never logged in says of Taildrive's shares: it lets this device share
 * none, as it has no network map to give it the drive:share attribute, and says so, as the fake
 * does. */
static void test_drive_shares(void)
{
    ts_localapi_response r;

    CHECK(get(TS_DRIVE_SHARES_PATH, &r) == TS_LOCALAPI_OK && r.status == 403);
    CHECK_STR(r.body, "taildrive sharing not enabled, please add the attribute \"drive:share\" to "
                      "this node in your ACLs' \"nodeAttrs\" section\n");
    ts_localapi_response_free(&r);
}

static bool on_first_message(const char *json, size_t len, void *data)
{
    if (!ts_notify_parse(json, len, data))
        ((ts_notify *)data)->tells = TS_NOTIFY_UNREAD;
    return false; /* the first is enough */
}

/* tailscaled's event stream, watched as Tailspin watches it: it takes the bits Tailspin asks for,
 * and its first message says its state, as its status does, and its prefs, and from 1.102 on its
 * policy, as the fake's does; the watch ends as Tailspin stops it. */
static void test_bus(const ts_status *status)
{
    ts_notify first;
    ts_localapi_response r;
    int major = 0, minor = 0;

    memset(&first, 0, sizeof first);
    CHECK(ts_localapi_watch(tailscaled, TS_IPNBUS_PATH, TS_LOCALAPI_TIMEOUT_MS, -1,
                            on_first_message, &first, &r) == TS_LOCALAPI_OK);
    if (r.error == TS_LOCALAPI_OK && r.status != 200)
        fprintf(stderr, "daemon: tailscaled answered the watch with status %d\n", r.status);
    CHECK(r.status == 200);
    CHECK((first.tells & (TS_NOTIFY_STATE | TS_NOTIFY_PREFS)) ==
          (TS_NOTIFY_STATE | TS_NOTIFY_PREFS));
    CHECK((first.tells & (TS_NOTIFY_ERROR | TS_NOTIFY_UNREAD)) == 0);
    CHECK(first.state == status->backend_state);
    if (sscanf(status->version, "%d.%d", &major, &minor) == 2 &&
        (major > 1 || (major == 1 && minor >= 102)))
        CHECK((first.tells & TS_NOTIFY_POLICY) != 0);
    ts_notify_clear(&first);
    ts_localapi_response_free(&r);
}

/* An error tailscaled answers with, as the core reads it. */
static void test_not_found(void)
{
    ts_localapi_response r;

    CHECK(get("/localapi/v0/no-such-endpoint", &r) == TS_LOCALAPI_OK);
    CHECK(r.status == 404 && !ts_localapi_succeeded(&r));
    ts_localapi_response_free(&r);
}

/* A ping, as Tailspin sends it: never logged in, tailscaled has no device to send it to, and
 * says so as tailscale ping hears it, which the fake mimics. */
static void test_ping(void)
{
    char *path = ts_ping_path("100.64.0.1");
    ts_localapi_response r;
    ts_ping_result result;
    bool parsed;

    CHECK(path != NULL);
    if (path == NULL)
        return;
    ts_localapi_request(tailscaled, "POST", path, NULL, 0, TS_LOCALAPI_TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    free(path);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 200);
    if (r.error == TS_LOCALAPI_OK && r.status != 200)
        fprintf(stderr, "daemon: tailscaled answered the ping with status %d\n", r.status);
    parsed = ts_localapi_succeeded(&r) && ts_ping_parse(r.body, r.body_len, &result);
    ts_localapi_response_free(&r);
    CHECK(parsed);
    if (parsed) {
        CHECK_STR(result.err, "no matching peer");
        CHECK(!result.local_ip && result.via == TS_PING_VIA_UNKNOWN);
        ts_ping_result_clear(&result);
    }
    /* What servePing checks first, as the fake does. */
    CHECK(get("/localapi/v0/ping?ip=100.64.0.1&size=0&type=disco", &r) == TS_LOCALAPI_OK &&
          r.status == 400);
    ts_localapi_response_free(&r);
}

typedef struct {
    GMainLoop *loop;
    TsSnapshot *snapshot;
    TsNetcheck *check;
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
    Waiter w = {g_main_loop_new(NULL, FALSE), NULL, NULL};

    ts_client_fetch_async(tailscaled, NULL, NULL, on_fetched, &w);
    g_main_loop_run(w.loop);
    g_main_loop_unref(w.loop);
    CHECK(w.snapshot != NULL && w.snapshot->ok);
    if (w.snapshot == NULL)
        return;
    if (w.snapshot->ok) {
        test_logged_out(&w.snapshot->status);
        CHECK(!w.snapshot->prefs.want_running);
        /* so the window has nothing to log out of */
        CHECK(!ts_logged_in(w.snapshot->status.backend_state, &w.snapshot->prefs));
        CHECK(!ts_can_log_out(w.snapshot->status.backend_state, &w.snapshot->prefs));
        /* and no other account to switch to */
        CHECK(w.snapshot->have_profiles && w.snapshot->n_profiles == 0);
        CHECK_STR(w.snapshot->profile.id, "");
        /* nor services, and it shares nothing */
        CHECK(w.snapshot->services.n_services == 0);
        CHECK(w.snapshot->have_shares && !w.snapshot->serve_missing &&
              w.snapshot->shares.n_shares == 0);
        /* nor may it share folders through Taildrive */
        CHECK(!w.snapshot->have_drive && w.snapshot->drive_refused && !w.snapshot->drive_missing);
    }
    ts_snapshot_free(w.snapshot);
}

static void on_network_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    (void)source;
    w->check = ts_client_netcheck_finish(result);
    g_main_loop_quit(w->loop);
}

/* Before a netmap, tailscaled has no DERP map, and the network check nothing to check: no
 * probe goes anywhere. */
static void test_derp_map(void)
{
    ts_localapi_response r;
    ts_derp_map map;
    Waiter w = {g_main_loop_new(NULL, FALSE), NULL, NULL};

    memset(&map, 0, sizeof map);
    CHECK(get(TS_DERP_MAP_PATH, &r) == TS_LOCALAPI_OK && ts_localapi_succeeded(&r));
    CHECK(ts_derp_map_parse(r.body, r.body_len, &map) && map.n_regions == 0);
    ts_localapi_response_free(&r);
    if (map.n_regions > 0) { /* else the check would probe the regions: never from a test */
        ts_derp_map_clear(&map);
        g_main_loop_unref(w.loop);
        return;
    }
    ts_derp_map_clear(&map);
    ts_client_netcheck_async(tailscaled, NULL, NULL, NULL, on_network_checked, &w);
    g_main_loop_run(w.loop);
    g_main_loop_unref(w.loop);
    CHECK(w.check != NULL && w.check->error != NULL && w.check->report.n_latencies == 0);
    if (w.check != NULL && w.check->error != NULL)
        CHECK_STR(w.check->error, "Tailscale has no DERP servers to check yet.");
    ts_netcheck_free(w.check);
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
    if (is_default_socket(addr.path)) {
        fprintf(stderr, "daemon: that is this machine's own tailscaled; start a throwaway one\n");
        return 2;
    }
    tailscaled = &addr;
    if (!wait_for_start(&status))
        return 1;
    /* Otherwise it isn't a throwaway, and holds a tailnet's data: read no more. */
    if (!never_logged_in(&status)) {
        ts_status_clear(&status);
        fprintf(stderr, "daemon: this tailscaled has logged in to a tailnet; use a throwaway one\n");
        return 1;
    }
    test_logged_out(&status);
    test_services(&status);
    test_bus(&status);
    ts_status_clear(&status);
    test_prefs();
    test_profiles();
    test_serve_config();
    test_drive_shares();
    test_not_found();
    test_ping();
    test_client_fetch();
    test_derp_map();
    return check_report("daemon");
}
