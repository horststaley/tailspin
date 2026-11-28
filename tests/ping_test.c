/*
 * Pinging a device from its page, src/ui/ping-run.c, against the fake
 * LocalAPI, as the page's Ping and Stop buttons, and its closing, drive it,
 * and checking its connection, src/ui/connection-check.c, as its Check does,
 * against the fake's STUN servers and router too: run as `ping PYTHON
 * FAKE_SCRIPT`. It's built to wait a quarter of a second between pings, not a
 * second, a second for each answer, not 5, and to send a check's pings 3 times
 * at most, not 10.
 */
#include <arpa/inet.h>
#include <gio/gio.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "check.h"
#include "core/fields.h"
#include "core/json.h"
#include "fake.h"
#include "ui/connection-check.h"
#include "ui/ping-run.h"

/* A ping's answers for the exit node, 100.100.3.3: through Frankfurt's DERP server, then straight. */
#define SCRIPTED                                                                                   \
    "{\"pings\":{\"100.100.3.3\":[{\"derp\":1,\"latency\":0.0412},"                                \
    "{\"endpoint\":\"198.51.100.3:41641\",\"latency\":0.0127},"                                    \
    "{\"endpoint\":\"198.51.100.3:41641\",\"latency\":0.0119},"                                    \
    "{\"endpoint\":\"198.51.100.3:41641\",\"latency\":0.0123}]}}"

typedef struct {
    GMainLoop *loop;
    int changes;         /* times the run said it changed */
    gboolean stop_first; /* stop the run as its first ping ends, as Stop pressed then would */
    gboolean free_first; /* free it then, as a closed page does */
} Watch;

static void scenario(const fake_daemon *fake, const char *json)
{
    CHECK(fake_control(fake, "POST", "/fake/scenario", json) == 200);
}

static void on_changed(TsPingRun *run, gpointer data)
{
    Watch *w = data;

    w->changes++;
    if (w->stop_first) {
        ts_ping_run_stop(run);
        g_main_loop_quit(w->loop);
    } else if (w->free_first) {
        ts_ping_run_free(run);
        g_main_loop_quit(w->loop);
    } else if (ts_ping_run_get_state(run) != TS_PING_RUNNING) {
        g_main_loop_quit(w->loop);
    }
}

typedef struct {
    GMainLoop *loop;
    guint id; /* 0 once it has quit the loop */
} Timer;

static gboolean on_timer(gpointer data)
{
    Timer *t = data;

    t->id = 0;
    g_main_loop_quit(t->loop);
    return G_SOURCE_REMOVE;
}

/* Runs the main loop for ms, or till the watched run quits it. */
static void run_loop(Watch *w, guint ms)
{
    Timer t = {w->loop, 0};

    t.id = g_timeout_add(ms, on_timer, &t);
    g_main_loop_run(w->loop);
    g_clear_handle_id(&t.id, g_source_remove);
}

/* Pings ip as Ping does, and waits for the run's end: 20 seconds at most. */
static TsPingRun *ping_to(const ts_localapi_addr *addr, const char *ip, Watch *w)
{
    TsPingRun *run;

    w->loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start(addr, ip, on_changed, w);
    CHECK(ts_ping_run_get_state(run) == TS_PING_RUNNING);
    CHECK_STR(ts_ping_run_get_ip(run), ip);
    CHECK(ts_ping_run_get_pings(run)->len == 0 && ts_ping_run_get_error(run) == NULL);
    run_loop(w, 20000);
    CHECK(w->free_first || ts_ping_run_get_state(run) != TS_PING_RUNNING);
    return run;
}

/* The fake's LocalAPI requests since its scenario was set, as "METHOD PATH". */
static GPtrArray *requests(const fake_daemon *fake)
{
    GPtrArray *made = g_ptr_array_new_with_free_func(g_free);
    char *text = NULL;
    ts_json_doc doc;

    if (fake_control_body(fake, "GET", "/fake/requests", NULL, &text) == 200 && text != NULL &&
        ts_json_parse(&doc, text, strlen(text)) == TS_JSON_OK) {
        size_t n = ts_json_count(&doc, 0), r = ts_json_first(&doc, 0);

        for (size_t i = 0; i < n; i++, r = ts_json_skip(&doc, r)) {
            char *method = ts_json_get_string(&doc, ts_json_object_get(&doc, r, "method"));
            char *path = ts_json_get_string(&doc, ts_json_object_get(&doc, r, "path"));

            g_ptr_array_add(made, g_strdup_printf("%s %s", method, path));
            free(method);
            free(path);
        }
        ts_json_free(&doc);
    } else {
        CHECK(!"the fake listed its requests");
    }
    free(text);
    return made;
}

/* How many pings the fake holds without an answer, waiting for their clients to hang up. */
static int64_t held_pings(const fake_daemon *fake)
{
    char *text = NULL;
    ts_json_doc doc;
    int64_t held = -1;

    if (fake_control_body(fake, "GET", "/fake/held-pings", NULL, &text) == 200 && text != NULL &&
        ts_json_parse(&doc, text, strlen(text)) == TS_JSON_OK) {
        held = ts_field_int64(&doc, 0, "held");
        ts_json_free(&doc);
    }
    free(text);
    return held;
}

/* Waits up to ms for the fake to hold this many pings. */
static gboolean wait_held(const fake_daemon *fake, int64_t want, gint64 ms)
{
    gint64 end = g_get_monotonic_time() + ms * 1000;

    do {
        if (held_pings(fake) == want)
            return TRUE;
        g_usleep(10000);
    } while (g_get_monotonic_time() < end);
    return FALSE;
}

/* Whether tailscaled sees the client hang up well before the ping would time out: the request
 * was dropped, not left to its timeout. */
static gboolean hung_up(const fake_daemon *fake)
{
    return wait_held(fake, 0, TS_PING_TIMEOUT_MS / 2);
}

static const TsPinged *ping_at(TsPingRun *run, guint i)
{
    const GPtrArray *pings = ts_ping_run_get_pings(run);

    return i < pings->len ? pings->pdata[i] : NULL;
}

static gboolean is_reply(const TsPinged *p, ts_ping_via via, int64_t latency_us)
{
    return p != NULL && !p->timed_out && p->error == NULL && p->result.err != NULL &&
           p->result.err[0] == '\0' && p->result.via == via && p->result.latency_us == latency_us;
}

/* Four replies, the first through DERP, its region named from tailscaled's map, then straight
 * from the device; each ping goes TS_PING_INTERVAL_MS after the reply before it. */
static void test_replies(const fake_daemon *fake)
{
    Watch w = {0};
    gint64 start = g_get_monotonic_time();
    TsPingRun *run;
    GPtrArray *made;
    const TsPinged *p;

    scenario(fake, SCRIPTED);
    run = ping_to(&fake->addr, "100.100.3.3", &w);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE && ts_ping_run_get_error(run) == NULL);
    CHECK(w.changes == TS_PING_COUNT && ts_ping_run_get_pings(run)->len == TS_PING_COUNT);
    CHECK(g_get_monotonic_time() - start >= (TS_PING_COUNT - 1) * TS_PING_INTERVAL_MS * 1000);
    p = ping_at(run, 0);
    CHECK(is_reply(p, TS_PING_VIA_DERP, 41200));
    if (p != NULL && p->result.derp_code != NULL) {
        CHECK(p->result.derp_region == 1);
        CHECK_STR(p->result.derp_code, "fra");
        CHECK_STR(p->region_name, "Frankfurt");
    }
    CHECK(is_reply(ping_at(run, 1), TS_PING_VIA_DIRECT, 12700));
    CHECK(is_reply(ping_at(run, 2), TS_PING_VIA_DIRECT, 11900));
    CHECK(is_reply(ping_at(run, 3), TS_PING_VIA_DIRECT, 12300));
    for (guint i = 1; i < TS_PING_COUNT; i++) {
        p = ping_at(run, i);
        if (p != NULL && p->result.endpoint != NULL) {
            CHECK_STR(p->result.endpoint, "198.51.100.3:41641");
            CHECK(p->region_name == NULL);
        }
    }
    /* The pings as tailscale ping sends them, and the DERP map, read for the DERP reply. */
    made = requests(fake);
    CHECK(made->len == 5);
    if (made->len == 5) {
        CHECK_STR(made->pdata[0], "POST /localapi/v0/ping?ip=100.100.3.3&size=0&type=disco");
        CHECK_STR(made->pdata[1], "GET /localapi/v0/derpmap");
        for (guint i = 2; i < 5; i++)
            CHECK_STR(made->pdata[i], "POST /localapi/v0/ping?ip=100.100.3.3&size=0&type=disco");
    }
    g_ptr_array_unref(made);
    /* Done: stopping it changes nothing. */
    ts_ping_run_stop(run);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE);
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);
}

/* The way each device's status says it's reached, as tailscaled answers, with a DERP map that
 * has the exit node's home region. */
static void test_ways(const fake_daemon *fake)
{
    static const struct {
        const char *ip;
        ts_ping_via via;
        int64_t latency_us;
        const char *where;
    } devices[] = {
        {"100.100.2.2", TS_PING_VIA_DIRECT, 12300, "198.51.100.7:41641"},
        {"fd7a:115c:a1e0::2", TS_PING_VIA_DIRECT, 12300, "198.51.100.7:41641"},
        {"100.100.5.5", TS_PING_VIA_PEER_RELAY, 25100, "203.0.113.9:7777:vni:3"},
        {"100.100.3.3", TS_PING_VIA_DERP, 41200, "ams"},
    };

    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\"},"
                   "{\"id\":5,\"code\":\"ams\",\"name\":\"Amsterdam\"}]}}");
    for (size_t d = 0; d < G_N_ELEMENTS(devices); d++) {
        Watch w = {0};
        TsPingRun *run = ping_to(&fake->addr, devices[d].ip, &w);

        CHECK(ts_ping_run_get_state(run) == TS_PING_DONE);
        CHECK(ts_ping_run_get_pings(run)->len == TS_PING_COUNT);
        for (guint i = 0; i < ts_ping_run_get_pings(run)->len; i++) {
            const TsPinged *p = ping_at(run, i);

            CHECK(is_reply(p, devices[d].via, devices[d].latency_us));
            if (!is_reply(p, devices[d].via, devices[d].latency_us))
                continue;
            if (devices[d].via == TS_PING_VIA_DERP) {
                CHECK_STR(p->result.derp_code, devices[d].where);
                CHECK_STR(p->region_name, "Amsterdam");
                CHECK(p->result.derp_region == 5);
            } else {
                CHECK_STR(p->result.endpoint, devices[d].where);
            }
        }
        ts_ping_run_free(run);
        g_main_loop_unref(w.loop);
    }
}

/* A ping without an answer gives up after TS_PING_TIMEOUT_MS, and the next goes at once. */
static void test_timeouts(const fake_daemon *fake)
{
    Watch w = {0}, mixed = {0};
    gint64 start = g_get_monotonic_time(), took;
    TsPingRun *run;

    /* An offline device never answers. */
    scenario(fake, "{}");
    run = ping_to(&fake->addr, "100.100.6.6", &w);
    took = g_get_monotonic_time() - start;
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE && ts_ping_run_get_error(run) == NULL);
    CHECK(w.changes == TS_PING_COUNT && ts_ping_run_get_pings(run)->len == TS_PING_COUNT);
    for (guint i = 0; i < TS_PING_COUNT; i++) {
        const TsPinged *p = ping_at(run, i);
        CHECK(p != NULL && p->timed_out && p->error == NULL && p->result.err == NULL);
    }
    /* Each waited its whole time, and the next went at once, without the pause after a reply:
     * pauses would add (TS_PING_COUNT - 1) of them. */
    CHECK(took >= TS_PING_COUNT * TS_PING_TIMEOUT_MS * 1000);
    CHECK(took < (TS_PING_COUNT * TS_PING_TIMEOUT_MS + 2 * TS_PING_INTERVAL_MS) * 1000);
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);
    CHECK(wait_held(fake, 0, 2000));

    /* Nor does one ping of a run whose others are answered. */
    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"endpoint\":\"198.51.100.7:41641\"},"
                   "{\"silent\":true},{\"endpoint\":\"198.51.100.7:41641\",\"latency\":0.002}]}}");
    run = ping_to(&fake->addr, "100.100.2.2", &mixed);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE);
    CHECK(is_reply(ping_at(run, 0), TS_PING_VIA_DIRECT, 12300));
    CHECK(ping_at(run, 1) != NULL && ping_at(run, 1)->timed_out);
    CHECK(is_reply(ping_at(run, 2), TS_PING_VIA_DIRECT, 2000));
    CHECK(is_reply(ping_at(run, 3), TS_PING_VIA_DIRECT, 2000));
    ts_ping_run_free(run);
    g_main_loop_unref(mixed.loop);
}

/* What ends a run before every ping went: it says why, and sends no more. */
static void check_failed(const fake_daemon *fake, const ts_localapi_addr *addr, const char *ip,
                         guint replies, const char *error)
{
    Watch w = {0};
    TsPingRun *run = ping_to(addr, ip, &w);

    CHECK(ts_ping_run_get_state(run) == TS_PING_FAILED);
    CHECK_STR(ts_ping_run_get_error(run), error);
    CHECK(ts_ping_run_get_pings(run)->len == replies && w.changes == (int)replies + 1);
    if (fake != NULL) {
        GPtrArray *made = requests(fake);

        CHECK(made->len == replies + 1);
        g_ptr_array_unref(made);
    }
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);
}

static void test_failures(const fake_daemon *fake)
{
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    char spec[64], want[128];
    ts_localapi_addr nobody;
    Watch w = {0};
    TsPingRun *run;

    /* An address no device has: tailscaled says so. */
    scenario(fake, "{}");
    check_failed(fake, &fake->addr, "100.100.99.99", 0,
                 "tailscaled couldn't ping the device: no matching peer");
    /* An answer that isn't a PingResult, after a reply. */
    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"endpoint\":\"198.51.100.7:41641\"},"
                   "{\"raw\":\"{\\\"LatencySeconds\\\":-1}\"}]}}");
    check_failed(fake, &fake->addr, "100.100.2.2", 1,
                 "tailscaled's answer couldn't be read, or memory ran out.");
    /* An HTTP error. */
    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"status\":500,\"text\":\"engine stopped\\n\"}]}}");
    check_failed(fake, &fake->addr, "100.100.2.2", 0,
                 "tailscaled answered with status 500: engine stopped");
    /* No tailscaled at all. */
    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    close(fd);
    snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    CHECK(ts_localapi_addr_parse(spec, &nobody));
    snprintf(want, sizeof want, "Nothing is listening at %s. Is tailscaled running?", spec + 4);
    check_failed(NULL, &nobody, "100.100.2.2", 0, want);

    /* Without the DERP map, a DERP reply has only its region's code. */
    scenario(fake, "{\"netcheck\":{\"derp_map_status\":500},"
                   "\"pings\":{\"100.100.3.3\":[{\"derp\":1}]}}");
    run = ping_to(&fake->addr, "100.100.3.3", &w);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE);
    for (guint i = 0; i < TS_PING_COUNT; i++) {
        const TsPinged *p = ping_at(run, i);

        CHECK(is_reply(p, TS_PING_VIA_DERP, 41200));
        if (is_reply(p, TS_PING_VIA_DERP, 41200)) {
            CHECK_STR(p->result.derp_code, "fra");
            CHECK(p->region_name == NULL);
        }
    }
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);
}

/* Stop, pressed while a ping awaits its answer: the run ends at once, the request with it, and
 * the run says nothing more. */
static void test_stop(const fake_daemon *fake)
{
    Watch w = {0}, between = {0};
    TsPingRun *run;
    GPtrArray *made;

    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"silent\":true}]}}");
    w.loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start(&fake->addr, "100.100.2.2", on_changed, &w);
    CHECK(wait_held(fake, 1, 2000));
    ts_ping_run_stop(run);
    CHECK(ts_ping_run_get_state(run) == TS_PING_STOPPED && ts_ping_run_get_error(run) == NULL);
    CHECK(ts_ping_run_get_pings(run)->len == 0);
    CHECK(hung_up(fake));
    run_loop(&w, TS_PING_TIMEOUT_MS + 2 * TS_PING_INTERVAL_MS); /* past when it would have ended */
    CHECK(w.changes == 0 && ts_ping_run_get_state(run) == TS_PING_STOPPED);
    made = requests(fake);
    CHECK(made->len == 1);
    g_ptr_array_unref(made);
    ts_ping_run_stop(run); /* again: nothing to do */
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);

    /* Pressed in the wait between a reply and the next ping. */
    scenario(fake, "{}");
    between.stop_first = TRUE;
    run = ping_to(&fake->addr, "100.100.2.2", &between);
    CHECK(ts_ping_run_get_state(run) == TS_PING_STOPPED && between.changes == 1);
    CHECK(is_reply(ping_at(run, 0), TS_PING_VIA_DIRECT, 12300));
    run_loop(&between, 3 * TS_PING_INTERVAL_MS);
    CHECK(between.changes == 1 && ts_ping_run_get_pings(run)->len == 1);
    made = requests(fake);
    CHECK(made->len == 1);
    g_ptr_array_unref(made);
    ts_ping_run_free(run);
    g_main_loop_unref(between.loop);
}

/* A page that closes frees its run: while a ping awaits its answer, or from the run's own
 * callback. Neither calls back again, nor keeps the request going. */
static void test_free(const fake_daemon *fake)
{
    Watch w = {0}, inside = {0};
    TsPingRun *run;
    GPtrArray *made;

    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"silent\":true}]}}");
    w.loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start(&fake->addr, "100.100.2.2", on_changed, &w);
    CHECK(wait_held(fake, 1, 2000));
    ts_ping_run_free(run);
    CHECK(hung_up(fake));
    run_loop(&w, TS_PING_TIMEOUT_MS + 2 * TS_PING_INTERVAL_MS);
    CHECK(w.changes == 0);
    g_main_loop_unref(w.loop);

    scenario(fake, "{}");
    inside.free_first = TRUE;
    ping_to(&fake->addr, "100.100.2.2", &inside);
    run_loop(&inside, 3 * TS_PING_INTERVAL_MS);
    CHECK(inside.changes == 1);
    made = requests(fake);
    CHECK(made->len == 1);
    g_ptr_array_unref(made);
    g_main_loop_unref(inside.loop);
}

/* Pinging till a reply comes directly, as tailscale ping does: done at the first direct one, else
 * after every ping went. */
static void test_until_direct(const fake_daemon *fake)
{
    Watch w = {0}, relayed = {0}, offline = {0};
    TsPingRun *run;

    /* Through DERP, then straight: done after the second. */
    scenario(fake, SCRIPTED);
    w.loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start_until_direct(&fake->addr, "100.100.3.3", 10, on_changed, &w);
    run_loop(&w, 20000);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE && w.changes == 2);
    CHECK(ts_ping_run_get_pings(run)->len == 2 && is_reply(ping_at(run, 0), TS_PING_VIA_DERP, 41200) &&
          is_reply(ping_at(run, 1), TS_PING_VIA_DIRECT, 12700));
    ts_ping_run_free(run);
    g_main_loop_unref(w.loop);

    /* Through DERP every time: done once every ping went. */
    scenario(fake, "{\"pings\":{\"100.100.3.3\":[{\"derp\":1}]}}");
    relayed.loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start_until_direct(&fake->addr, "100.100.3.3", 3, on_changed, &relayed);
    run_loop(&relayed, 20000);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE && ts_ping_run_get_pings(run)->len == 3);
    for (guint i = 0; i < 3; i++)
        CHECK(is_reply(ping_at(run, i), TS_PING_VIA_DERP, 41200));
    ts_ping_run_free(run);
    g_main_loop_unref(relayed.loop);

    /* Never answered: every ping times out. */
    scenario(fake, "{}");
    offline.loop = g_main_loop_new(NULL, FALSE);
    run = ts_ping_run_start_until_direct(&fake->addr, "100.100.6.6", 2, on_changed, &offline);
    run_loop(&offline, 20000);
    CHECK(ts_ping_run_get_state(run) == TS_PING_DONE && ts_ping_run_get_pings(run)->len == 2);
    CHECK(ping_at(run, 0) != NULL && ping_at(run, 0)->timed_out && ping_at(run, 1) != NULL &&
          ping_at(run, 1)->timed_out);
    ts_ping_run_free(run);
    g_main_loop_unref(offline.loop);
    CHECK(wait_held(fake, 0, 2000));
}

/* ---- Checking the connection ---- */

typedef struct {
    GMainLoop *loop;
    int changes;
    int checking;              /* times it said it checks the network */
    gboolean stop_at_network;  /* stop it as it starts checking the network, as Stop pressed then would */
    gboolean free_at_network;  /* free it then, as a closed page does */
} CheckWatch;

static void on_check_changed(TsConnectionCheck *check, gpointer data)
{
    CheckWatch *w = data;

    w->changes++;
    if (ts_connection_check_get_state(check) == TS_CONNECTION_CHECKING_NETWORK) {
        w->checking++;
        if (w->stop_at_network) {
            ts_connection_check_stop(check);
            g_main_loop_quit(w->loop);
        } else if (w->free_at_network) {
            ts_connection_check_free(check);
            g_main_loop_quit(w->loop);
        }
    } else if (!ts_connection_check_running(check)) {
        g_main_loop_quit(w->loop);
    }
}

/* Checks the connection to ip, as Check does, its network probes going to the fake's servers,
 * and waits for the check's end: 30 seconds at most. */
static TsConnectionCheck *check_connection(const fake_daemon *fake, const char *ip, CheckWatch *w)
{
    ts_netcheck_options o;
    TsConnectionCheck *check;
    Timer t;

    CHECK(fake_netcheck_options(fake, &o)); /* never this machine's router */
    w->loop = g_main_loop_new(NULL, FALSE);
    check = ts_connection_check_start(&fake->addr, &o, ip, on_check_changed, w);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_PINGING &&
          ts_connection_check_running(check));
    CHECK_STR(ts_connection_check_get_ip(check), ip);
    CHECK(ts_connection_check_get_reply(check) == NULL && ts_connection_check_get_network(check) == NULL);
    t = (Timer){w->loop, 0};
    t.id = g_timeout_add(30000, on_timer, &t);
    g_main_loop_run(w->loop);
    g_clear_handle_id(&t.id, g_source_remove);
    return check;
}

/* Two regions, London's STUN server seeing this device at another port, and a router mapping no
 * port: a hard NAT. */
#define HARD_NAT                                                                                   \
    "\"netcheck\":{\"pmp\":false,\"pcp\":false,\"upnp\":false,\"regions\":["                   \
    "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.01},"                         \
    "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"delay\":0.02,\"mapped\":\"203.0.113.10:50000\"}]}"

/* Direct, relayed and why, as each device answers. */
static void test_connection_ways(const fake_daemon *fake)
{
    CheckWatch direct = {0}, derp = {0}, relay = {0}, relay_nat = {0}, mixed = {0}, none = {0};
    TsConnectionCheck *check;
    const TsPinged *reply;
    GPtrArray *made;

    /* Through DERP, then straight: direct, and nothing more is checked. */
    scenario(fake, SCRIPTED);
    check = check_connection(fake, "100.100.3.3", &direct);
    reply = ts_connection_check_get_reply(check);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && !ts_connection_check_relayed(check));
    CHECK(ts_connection_check_get_pinged(check) == 2 && direct.checking == 0 && direct.changes == 2);
    CHECK(ts_connection_check_pings_ended(check));
    CHECK(is_reply(reply, TS_PING_VIA_DIRECT, 12700) && reply != NULL && reply->result.endpoint != NULL);
    if (reply != NULL && reply->result.endpoint != NULL)
        CHECK_STR(reply->result.endpoint, "198.51.100.3:41641");
    CHECK(ts_connection_check_get_network(check) == NULL &&
          ts_connection_check_get_cause(check) == TS_RELAY_UNKNOWN &&
          ts_connection_check_get_error(check) == NULL);
    made = requests(fake); /* the pings, and the map for the DERP reply's region: no network check */
    CHECK(made->len == 3);
    g_ptr_array_unref(made);
    ts_connection_check_free(check);
    g_main_loop_unref(direct.loop);

    /* Through DERP every time, behind a hard NAT: relayed through Frankfurt, and that's why. */
    scenario(fake, "{\"pings\":{\"100.100.3.3\":[{\"derp\":1}]}," HARD_NAT "}");
    check = check_connection(fake, "100.100.3.3", &derp);
    reply = ts_connection_check_get_reply(check);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    CHECK(ts_connection_check_get_pinged(check) == TS_CONNECTION_PINGS && derp.checking == 1 &&
          derp.changes == TS_CONNECTION_PINGS + 1);
    CHECK(is_reply(reply, TS_PING_VIA_DERP, 41200));
    if (is_reply(reply, TS_PING_VIA_DERP, 41200)) {
        CHECK(reply->result.derp_region == 1);
        CHECK_STR(reply->region_name, "Frankfurt");
    }
    CHECK(ts_connection_check_get_network(check) != NULL &&
          ts_connection_check_get_network(check)->error == NULL);
    CHECK(ts_connection_check_get_cause(check) == TS_RELAY_HARD_NAT);
    ts_connection_check_free(check);
    g_main_loop_unref(derp.loop);

    /* Through a peer relay, with no STUN answer: relayed, but the reply came over UDP, so UDP isn't
     * blocked, whatever STUN found: it can't tell. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"}]}}");
    check = check_connection(fake, "100.100.5.5", &relay);
    reply = ts_connection_check_get_reply(check);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    CHECK(is_reply(reply, TS_PING_VIA_PEER_RELAY, 25100));
    CHECK(ts_connection_check_get_network(check) != NULL &&
          !ts_connection_check_get_network(check)->report.udp);
    CHECK(ts_connection_check_get_cause(check) == TS_RELAY_UNKNOWN);
    ts_connection_check_free(check);
    g_main_loop_unref(relay.loop);

    /* Through a peer relay, then through DERP, with no STUN answer: relayed through DERP, but a reply
     * came over UDP before, so UDP isn't blocked: it can't tell. */
    scenario(fake, "{\"pings\":{\"100.100.3.3\":[{\"peer_relay\":\"203.0.113.9:7777:vni:3\"},{\"derp\":1}]},"
                   "\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"}]}}");
    check = check_connection(fake, "100.100.3.3", &mixed);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    CHECK(is_reply(ts_connection_check_get_reply(check), TS_PING_VIA_DERP, 41200));
    CHECK(ts_connection_check_get_network(check) != NULL &&
          !ts_connection_check_get_network(check)->report.udp &&
          ts_connection_check_get_network(check)->report.stun_sent);
    CHECK(ts_connection_check_get_cause(check) == TS_RELAY_UNKNOWN);
    ts_connection_check_free(check);
    g_main_loop_unref(mixed.loop);

    /* Through a peer relay, behind a hard NAT: that's why. */
    scenario(fake, "{" HARD_NAT "}");
    check = check_connection(fake, "100.100.5.5", &relay_nat);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    CHECK(is_reply(ts_connection_check_get_reply(check), TS_PING_VIA_PEER_RELAY, 25100));
    CHECK(ts_connection_check_get_cause(check) == TS_RELAY_HARD_NAT);
    ts_connection_check_free(check);
    g_main_loop_unref(relay_nat.loop);

    /* No reply at all: done, with no way to tell, and nothing more checked. */
    scenario(fake, "{}");
    check = check_connection(fake, "100.100.6.6", &none);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && !ts_connection_check_relayed(check));
    CHECK(ts_connection_check_get_reply(check) == NULL && none.checking == 0 &&
          ts_connection_check_get_pinged(check) == TS_CONNECTION_PINGS &&
          ts_connection_check_get_network(check) == NULL);
    ts_connection_check_free(check);
    g_main_loop_unref(none.loop);
    CHECK(wait_held(fake, 0, 2000));
}

/* Runs the main loop for ms, or till the watched check quits it. */
static void run_check_loop(CheckWatch *w, guint ms)
{
    Timer t = {w->loop, 0};

    t.id = g_timeout_add(ms, on_timer, &t);
    g_main_loop_run(w->loop);
    g_clear_handle_id(&t.id, g_source_remove);
}

/* What ends a check otherwise: tailscaled can't ping, this device's network can't be checked, Stop,
 * and a page that closes. Each says what it found, and nothing more. */
static void test_connection_ends(const fake_daemon *fake)
{
    CheckWatch failed = {0}, unread = {0}, stopped = {0}, freed = {0}, pinging = {0};
    TsConnectionCheck *check;
    ts_netcheck_options o;
    GPtrArray *made;

    /* An address no device has: tailscaled says so. */
    scenario(fake, "{}");
    check = check_connection(fake, "100.100.99.99", &failed);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_FAILED && failed.changes == 1);
    CHECK_STR(ts_connection_check_get_error(check), "tailscaled couldn't ping the device: no matching peer");
    CHECK(!ts_connection_check_running(check) && ts_connection_check_get_reply(check) == NULL);
    ts_connection_check_stop(check); /* ended: nothing to do */
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_FAILED);
    ts_connection_check_free(check);
    g_main_loop_unref(failed.loop);

    /* The DERP map can't be read: relayed, but why can't be told, and the check says why. */
    scenario(fake, "{\"netcheck\":{\"derp_map_status\":500},\"pings\":{\"100.100.3.3\":[{\"derp\":1}]}}");
    check = check_connection(fake, "100.100.3.3", &unread);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    CHECK(ts_connection_check_get_network(check) != NULL &&
          ts_connection_check_get_network(check)->error != NULL &&
          g_str_has_prefix(ts_connection_check_get_network(check)->error,
                           "Tailscale's DERP servers couldn't be read: "));
    CHECK(ts_connection_check_get_cause(check) == TS_RELAY_UNKNOWN);
    ts_connection_check_free(check);
    g_main_loop_unref(unread.loop);

    /* Stop, pressed as the network check starts, which would take a second, as its one region
     * answers that late: it ends at once, and says nothing more. */
    scenario(fake, "{\"pings\":{\"100.100.3.3\":[{\"derp\":1}]},\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":1}]}}");
    stopped.stop_at_network = TRUE;
    check = check_connection(fake, "100.100.3.3", &stopped);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_STOPPED && stopped.checking == 1);
    /* The pings had ended: the way they found stays, for the page to show. */
    CHECK(ts_connection_check_get_network(check) == NULL && ts_connection_check_relayed(check) &&
          ts_connection_check_pings_ended(check));
    run_check_loop(&stopped, 2500); /* past the network check's end */
    CHECK(stopped.changes == TS_CONNECTION_PINGS && ts_connection_check_get_network(check) == NULL);
    ts_connection_check_free(check);
    g_main_loop_unref(stopped.loop);

    /* A page that closes as the network check starts frees its check, from the check's own
     * callback; the network check's end then reaches nothing. */
    freed.free_at_network = TRUE;
    check_connection(fake, "100.100.3.3", &freed);
    run_check_loop(&freed, 2500);
    CHECK(freed.changes == TS_CONNECTION_PINGS); /* one for each ping, the last's starting the network check */
    g_main_loop_unref(freed.loop);

    /* Stop, pressed while a ping awaits its answer: the request is dropped, and nothing more said. */
    scenario(fake, "{\"pings\":{\"100.100.2.2\":[{\"silent\":true}]}}");
    CHECK(fake_netcheck_options(fake, &o));
    pinging.loop = g_main_loop_new(NULL, FALSE);
    check = ts_connection_check_start(&fake->addr, &o, "100.100.2.2", on_check_changed, &pinging);
    CHECK(wait_held(fake, 1, 2000));
    ts_connection_check_stop(check);
    CHECK(ts_connection_check_get_state(check) == TS_CONNECTION_STOPPED && !ts_connection_check_running(check));
    CHECK(!ts_connection_check_pings_ended(check)); /* no way found */
    CHECK(hung_up(fake));
    run_check_loop(&pinging, TS_PING_TIMEOUT_MS + 2 * TS_PING_INTERVAL_MS);
    CHECK(pinging.changes == 0 && ts_connection_check_get_pinged(check) == 0);
    made = requests(fake);
    CHECK(made->len == 1);
    g_ptr_array_unref(made);
    ts_connection_check_free(check);
    g_main_loop_unref(pinging.loop);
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
        fprintf(stderr, "ping: couldn't start the fake tailscaled\n");
        return 1;
    }
    test_replies(&fake);
    test_ways(&fake);
    test_timeouts(&fake);
    test_failures(&fake);
    test_stop(&fake);
    test_free(&fake);
    test_until_direct(&fake);
    test_connection_ways(&fake);
    test_connection_ends(&fake);
    fake_stop(&fake);
    return check_report("ping");
}
