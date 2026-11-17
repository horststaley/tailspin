/* The core against the fake LocalAPI: run as `integration PYTHON FAKE_SCRIPT`. */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "core/json.h"
#include "core/localapi.h"
#include "core/prefs.h"
#include "core/sidebar.h"
#include "core/status.h"
#include "fake.h"

#define TIMEOUT_MS 10000

static const char *python;
static const char *script;

static void request(const fake_daemon *fake, const char *method, const char *path,
                    const char *body, ts_localapi_response *resp)
{
    ts_localapi_request(&fake->addr, method, path, body, body != NULL ? strlen(body) : 0,
                        TIMEOUT_MS, TS_LOCALAPI_MAX_RESPONSE, resp);
}

/* The fetch and edit helpers leave their output empty when they fail, so
 * the checks after them fail instead of reading garbage. */
static bool fetch_status(const fake_daemon *fake, ts_status *status)
{
    ts_localapi_response r;
    bool ok;

    memset(status, 0, sizeof *status);
    request(fake, "GET", "/localapi/v0/status", NULL, &r);
    ok = ts_localapi_succeeded(&r) && ts_status_parse(r.body, r.body_len, status);
    ts_localapi_response_free(&r);
    return ok;
}

static bool fetch_prefs(const fake_daemon *fake, ts_prefs *prefs)
{
    ts_localapi_response r;
    bool ok;

    memset(prefs, 0, sizeof *prefs);
    request(fake, "GET", "/localapi/v0/prefs", NULL, &r);
    ok = ts_localapi_succeeded(&r) && ts_prefs_parse(r.body, r.body_len, prefs);
    ts_localapi_response_free(&r);
    return ok;
}

/* Sends an edit (and frees it); on success parses the prefs tailscaled answers with. */
static bool edit(const fake_daemon *fake, char *body, ts_prefs *after)
{
    ts_localapi_response r;
    bool ok;

    if (after != NULL)
        memset(after, 0, sizeof *after);
    if (body == NULL)
        return false;
    request(fake, "PATCH", "/localapi/v0/prefs", body, &r);
    free(body);
    ok = ts_localapi_succeeded(&r) && (after == NULL || ts_prefs_parse(r.body, r.body_len, after));
    ts_localapi_response_free(&r);
    return ok;
}

static void scenario(const fake_daemon *fake, const char *json)
{
    CHECK(fake_control(fake, "POST", "/fake/scenario", json) == 200);
}

static ts_backend_state backend_state(const fake_daemon *fake)
{
    ts_status s;
    ts_backend_state state = TS_BACKEND_UNKNOWN;

    if (fetch_status(fake, &s)) {
        state = s.backend_state;
        ts_status_clear(&s);
    }
    return state;
}

static void test_status(const fake_daemon *fake)
{
    ts_status s;
    const ts_peer *cafe;

    scenario(fake, "{}");
    CHECK(fetch_status(fake, &s));
    CHECK(s.backend_state == TS_BACKEND_RUNNING && s.have_self && s.n_peers == 6);
    CHECK_STR(s.self.name, "workstation");
    CHECK_STR(s.tailnet, "example-tailnet.ts.net");
    /* tailscaled sends names as raw UTF-8, as the fake does. */
    cafe = ts_status_find_peer(&s, "nCafe7CNTRL");
    CHECK(cafe != NULL);
    if (cafe != NULL)
        CHECK_STR(cafe->name,
                  "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80");
    ts_status_clear(&s);
}

static void test_chunked_status(const fake_daemon *fake)
{
    ts_status s;
    const ts_peer *laptop;

    scenario(fake, "{\"chunked\":true}");
    CHECK(fetch_status(fake, &s));
    CHECK(s.n_peers == 6);
    laptop = ts_status_find_peer(&s, "nLaptop2CNTRL");
    CHECK(laptop != NULL && strcmp(laptop->name, "laptop") == 0);
    ts_status_clear(&s);
}

/* The headers tailscaled checks, and the body, of the request Tailspin sends. */
static void test_request_shape(const fake_daemon *fake)
{
    char *text = NULL;
    ts_json_doc doc;
    size_t req, n;

    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_flag(TS_PREF_ROUTE_ALL, true), NULL));
    CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &text) == 200);
    CHECK(text != NULL && ts_json_parse(&doc, text, strlen(text)) == TS_JSON_OK);
    if (text == NULL || doc.tokens == NULL) {
        free(text);
        return;
    }
    n = ts_json_count(&doc, 0);
    CHECK(n == 1);
    req = ts_json_first(&doc, 0);
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "method"), "PATCH"));
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "path"), "/localapi/v0/prefs"));
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "host"),
                                "local-tailscaled.sock"));
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "connection"), "close"));
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "content_type"),
                                "application/json"));
    CHECK(ts_json_type_at(&doc, ts_json_object_get(&doc, req, "origin")) == TS_JSON_NULL);
    CHECK(ts_json_type_at(&doc, ts_json_object_get(&doc, req, "referer")) == TS_JSON_NULL);
    CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "body"),
                                "{\"RouteAll\":true,\"RouteAllSet\":true}"));
    ts_json_free(&doc);
    free(text);
}

static void test_connect_and_disconnect(const fake_daemon *fake)
{
    ts_prefs after;

    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, false), &after));
    CHECK(!after.want_running);
    ts_prefs_clear(&after);
    CHECK(backend_state(fake) == TS_BACKEND_STOPPED);
    CHECK(edit(fake, ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, true), &after));
    CHECK(after.want_running);
    ts_prefs_clear(&after);
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);
}

static void test_flags(const fake_daemon *fake)
{
    static const ts_pref_flag flags[] = {TS_PREF_ROUTE_ALL, TS_PREF_CORP_DNS,
                                         TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS};
    ts_prefs p;

    scenario(fake, "{}");
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++) {
        for (int value = 0; value < 2; value++) {
            bool got;
            CHECK(edit(fake, ts_prefs_edit_flag(flags[i], value), NULL));
            CHECK(fetch_prefs(fake, &p));
            got = flags[i] == TS_PREF_ROUTE_ALL ? p.route_all
                  : flags[i] == TS_PREF_CORP_DNS ? p.corp_dns
                                                 : p.exit_node_allow_lan_access;
            CHECK(got == (value != 0));
            CHECK(p.want_running);
            ts_prefs_clear(&p);
        }
    }
}

static void test_exit_node(const fake_daemon *fake)
{
    ts_prefs after;
    ts_status s;

    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_exit_node("nBackup4CNTRL"), &after));
    CHECK_STR(after.exit_node_id, "nBackup4CNTRL");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    CHECK(ts_status_find_peer(&s, "nBackup4CNTRL") != NULL &&
          ts_status_find_peer(&s, "nBackup4CNTRL")->exit_node);
    CHECK(ts_status_find_peer(&s, "nExit3CNTRL") != NULL &&
          !ts_status_find_peer(&s, "nExit3CNTRL")->exit_node);
    ts_status_clear(&s);

    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), &after));
    CHECK_STR(after.exit_node_id, "");
    CHECK_STR(after.exit_node_ip, "");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    for (size_t i = 0; i < s.n_peers; i++)
        CHECK(!s.peers[i].exit_node);
    ts_status_clear(&s);
}

static void test_advertise_exit_node(const fake_daemon *fake)
{
    ts_prefs before, after;

    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), NULL));
    CHECK(fetch_prefs(fake, &before));
    CHECK(!ts_prefs_advertises_exit_node(&before));
    CHECK(edit(fake, ts_prefs_edit_advertise_exit_node(&before, true), &after));
    CHECK(ts_prefs_advertises_exit_node(&after));
    CHECK(after.n_advertise_routes == 3 && strcmp(after.advertise_routes[0], "192.168.50.0/24") == 0);
    ts_prefs_clear(&before);
    CHECK(edit(fake, ts_prefs_edit_advertise_exit_node(&after, false), &before));
    CHECK(!ts_prefs_advertises_exit_node(&before));
    CHECK(before.n_advertise_routes == 1);
    ts_prefs_clear(&before);
    ts_prefs_clear(&after);
}

/* tailscaled won't let a device use an exit node and offer itself as one at once. */
static void test_exit_node_conflict(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_prefs p;
    char text[256];
    char *body;

    scenario(fake, "{}");
    CHECK(fetch_prefs(fake, &p));
    CHECK(p.exit_node_id != NULL && p.exit_node_id[0] != '\0');
    body = ts_prefs_edit_advertise_exit_node(&p, true);
    ts_prefs_clear(&p);
    request(fake, "PATCH", "/localapi/v0/prefs", body, &r);
    free(body);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 400);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 400: Cannot advertise an exit node and use "
                    "an exit node at the same time.");
    ts_localapi_response_free(&r);
    CHECK(fetch_prefs(fake, &p));
    CHECK(p.n_advertise_routes == 1 && !ts_prefs_advertises_exit_node(&p));

    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), NULL));
    ts_prefs_clear(&p);
    CHECK(fetch_prefs(fake, &p));
    CHECK(edit(fake, ts_prefs_edit_advertise_exit_node(&p, true), NULL));
    ts_prefs_clear(&p);
    body = ts_prefs_edit_exit_node("nExit3CNTRL");
    request(fake, "PATCH", "/localapi/v0/prefs", body, &r);
    free(body);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 400);
    ts_localapi_response_free(&r);
    CHECK(fetch_prefs(fake, &p));
    CHECK_STR(p.exit_node_id, "");
    ts_prefs_clear(&p);
}

static void test_permission_denied(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_prefs p;
    char text[256];
    char *body = ts_prefs_edit_flag(TS_PREF_ROUTE_ALL, true);

    scenario(fake, "{\"deny_writes\":true}");
    request(fake, "PATCH", "/localapi/v0/prefs", body, &r);
    free(body);
    CHECK(!ts_localapi_succeeded(&r));
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 403: prefs write access denied");
    ts_localapi_response_free(&r);

    request(fake, "POST", "/localapi/v0/login-interactive", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_response_free(&r);

    CHECK(fetch_prefs(fake, &p));
    CHECK(!p.route_all);
    ts_prefs_clear(&p);
}

static void test_login(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_status s;
    ts_prefs p;

    scenario(fake, "{\"state\":\"needs-login\"}");
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN);
    CHECK(!ts_logged_in(s.backend_state, &p)); /* there's nothing to log out of */
    CHECK_STR(s.auth_url, "");
    CHECK(s.n_peers == 0);
    ts_status_clear(&s);
    ts_prefs_clear(&p);

    request(fake, "POST", "/localapi/v0/login-interactive", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204 && r.body_len == 0);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK_STR(s.auth_url, "https://login.example.invalid/a/0123456789abcdef");
    ts_status_clear(&s);

    CHECK(fake_control(fake, "POST", "/fake/complete-login", NULL) == 200);
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);
}

static void test_logout(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_status s;
    ts_prefs p;
    char text[256];

    /* Without a login, tailscaled answers 204 and changes nothing. */
    scenario(fake, "{\"state\":\"needs-login\"}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);
    request(fake, "POST", "/localapi/v0/login-interactive", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);

    scenario(fake, "{\"deny_writes\":true}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 403: logout access denied");
    ts_localapi_response_free(&r);
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);

    scenario(fake, "{}");
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(ts_can_log_out(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204 && r.body_len == 0);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN && s.n_peers == 0);
    /* tailscaled resets every pref as it logs out, the login, the operator and the control
     * server too, so the user who was the operator may no longer log in. */
    CHECK(fetch_prefs(fake, &p));
    CHECK(p.logged_out && !p.want_running);
    CHECK(!ts_logged_in(s.backend_state, &p));
    CHECK_STR(p.node_id, "");
    CHECK_STR(p.operator_user, "");
    CHECK_STR(p.control_url, "");
    CHECK(p.n_advertise_routes == 0 && strcmp(p.exit_node_id, "") == 0);
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    request(fake, "POST", "/localapi/v0/login-interactive", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_response_free(&r);

    /* A logout that can't reach the control server leaves tailscaled stopped and still
     * logged in. */
    scenario(fake, "{\"logout_fails\":true}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_STOPPED && ts_logged_in(s.backend_state, &p));
    CHECK(!ts_can_log_out(s.backend_state, &p)); /* not until tailscaled restarts */
    CHECK(p.logged_out && !p.want_running);
    CHECK_STR(p.node_id, "nSelf1CNTRL");
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    /* Trying again fails, though the control server can now be reached: tailscaled's
     * control client dropped the login. */
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 500: no nodekey to log out");
    ts_localapi_response_free(&r);
    /* Restarted, it waits for a login, though it still holds one, and can log out again. */
    CHECK(fake_control(fake, "POST", "/fake/restart", NULL) == 200);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN && ts_logged_in(s.backend_state, &p));
    /* That looks the same as a logout begun without a network map (below), so Tailspin
     * leaves finishing it to the tailscale command, which this request stands for. */
    CHECK(!ts_can_log_out(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN && !ts_logged_in(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);

    /* With a network map, as while waiting for an admin's approval, a failed logout
     * leaves tailscaled stopped. */
    scenario(fake, "{\"state\":\"needs-machine-auth\",\"logout_fails\":true}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_STOPPED && ts_logged_in(s.backend_state, &p));
    CHECK(!ts_can_log_out(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);

    /* Without a network map, a logout shows NeedsLogin as soon as it begins. */
    scenario(fake, "{\"state\":\"no-state\",\"logout_fails\":true}");
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NO_STATE && ts_can_log_out(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN && ts_logged_in(s.backend_state, &p));
    CHECK(!ts_can_log_out(s.backend_state, &p));
    ts_status_clear(&s);
    ts_prefs_clear(&p);
}

static int64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_failures(const fake_daemon *fake)
{
    ts_localapi_response r;
    char text[256];
    int64_t start;

    request(fake, "GET", "/fake/json-error", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500 && !ts_localapi_succeeded(&r));
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 500: something broke");
    ts_localapi_response_free(&r);

    request(fake, "GET", "/localapi/v0/no-such-endpoint", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 404);
    ts_localapi_response_free(&r);

    request(fake, "GET", "/fake/garbage", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_PROTOCOL && r.body == NULL);
    ts_localapi_response_free(&r);

    request(fake, "GET", "/fake/truncated", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_PROTOCOL);
    ts_localapi_response_free(&r);

    start = now_ms();
    ts_localapi_request(&fake->addr, "GET", "/fake/slow?ms=2000", NULL, 0, 300,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_TIMEOUT);
    CHECK(now_ms() - start < 2000);
    ts_localapi_response_free(&r);

    ts_localapi_request(&fake->addr, "GET", "/localapi/v0/status", NULL, 0, TIMEOUT_MS, 1000, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_TOO_LARGE && r.body == NULL);
    ts_localapi_response_free(&r);

    ts_localapi_request(&fake->addr, "GET", "bad path", NULL, 0, TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_REQUEST);
    ts_localapi_response_free(&r);
}

/* A port nothing listens on: bound once, then released. */
static void test_refused(void)
{
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    char spec[64], text[256], want[128];
    ts_localapi_addr addr;
    ts_localapi_response r;

    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    close(fd);
    snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    CHECK(ts_localapi_addr_parse(spec, &addr));
    ts_localapi_request(&addr, "GET", "/localapi/v0/status", NULL, 0, TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_SOCKET && r.sys_errno == ECONNREFUSED);
    ts_localapi_describe_failure(&addr, &r, text, sizeof text);
    snprintf(want, sizeof want, "Nothing is listening at %s. Is tailscaled running?", spec + 4);
    CHECK_STR(text, want);
    ts_localapi_response_free(&r);
}

static void test_missing_socket(void)
{
    ts_localapi_addr addr;
    ts_localapi_response r;

    CHECK(ts_localapi_addr_parse("unix:/nonexistent-tailspin-test/tailscaled.sock", &addr));
    ts_localapi_request(&addr, "GET", "/localapi/v0/status", NULL, 0, TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    /* EPERM where a sandbox forbids Unix sockets altogether. */
    CHECK(r.error == TS_LOCALAPI_ERR_SOCKET && (r.sys_errno == ENOENT || r.sys_errno == EPERM));
    ts_localapi_response_free(&r);
}

static int compare_ignoring_case(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z')
            ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z')
            cb += 'a' - 'A';
        if (ca != cb || ca == 0)
            return ca - cb;
    }
}

static void test_big_tailnet(const fake_daemon *fake)
{
    ts_status s;
    ts_sidebar_entry *rows;
    size_t n;

    scenario(fake, "{\"extra_peers\":2000,\"chunked\":true}");
    CHECK(fetch_status(fake, &s));
    CHECK(s.n_peers == 2006);
    rows = calloc(s.n_peers + 1, sizeof *rows);
    n = ts_sidebar_build(&s, rows, s.n_peers + 1);
    CHECK(n == s.n_peers + 1);
    CHECK(n > 0 && rows[0].peer == TS_SIDEBAR_SELF);
    for (size_t i = 2; i < n; i++) {
        const ts_peer *a = &s.peers[rows[i - 1].peer], *b = &s.peers[rows[i].peer];
        CHECK(rows[i - 1].section <= rows[i].section);
        if (rows[i - 1].section == rows[i].section)
            CHECK(compare_ignoring_case(a->name, b->name) <= 0);
    }
    free(rows);
    ts_status_clear(&s);
}

/* CI sets TAILSPIN_REQUIRE_UNIX_SOCKETS, where they work, so these tests can't skip there. */
static void skip_unix_tests(const char *why)
{
    printf("integration: skipped the Unix socket tests: %s\n", why);
    CHECK(getenv("TAILSPIN_REQUIRE_UNIX_SOCKETS") == NULL);
}

static void test_unix_transport(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], spec[300];
    fake_daemon fake;
    ts_status s;
    int started;

    snprintf(dir, sizeof dir, "%s/tailspin-test-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    if (mkdtemp(dir) == NULL) {
        skip_unix_tests("no temporary folder");
        return;
    }
    snprintf(spec, sizeof spec, "unix:%s/tailscaled.sock", dir);
    if (strlen(spec) - 5 >= sizeof(((ts_localapi_addr *)0)->path)) {
        skip_unix_tests("the temporary folder's path is too long");
        rmdir(dir);
        return;
    }
    started = fake_start(&fake, python, script, spec);
    CHECK(started >= 0);
    if (started == 1) {
        CHECK(fetch_status(&fake, &s));
        CHECK(s.n_peers == 6);
        ts_status_clear(&s);
        fake_stop(&fake);
    } else if (started == 0) {
        skip_unix_tests("Unix sockets aren't available here");
    }
    rmdir(dir);
}

int main(int argc, char **argv)
{
    fake_daemon fake;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 3) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT\n", argv[0]);
        return 2;
    }
    python = argv[1];
    script = argv[2];
    if (fake_start(&fake, python, script, "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, "integration: couldn't start the fake tailscaled\n");
        return 1;
    }
    test_status(&fake);
    test_chunked_status(&fake);
    test_request_shape(&fake);
    test_connect_and_disconnect(&fake);
    test_flags(&fake);
    test_exit_node(&fake);
    test_advertise_exit_node(&fake);
    test_exit_node_conflict(&fake);
    test_permission_denied(&fake);
    test_login(&fake);
    test_logout(&fake);
    test_failures(&fake);
    test_big_tailnet(&fake);
    fake_stop(&fake);

    test_refused();
    test_missing_socket();
    test_unix_transport();
    return check_report("integration");
}
