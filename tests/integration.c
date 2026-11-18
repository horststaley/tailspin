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
#include "core/profiles.h"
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

/* Turns using an exit node on or off; on success parses the prefs tailscaled
 * answers with, else describes the failure in text. Returns the status, or 0. */
static int use_exit_node(const fake_daemon *fake, bool use, ts_prefs *after, char *text,
                         size_t text_size)
{
    ts_localapi_response r;
    int status;

    memset(after, 0, sizeof *after);
    request(fake, "POST", ts_prefs_use_exit_node_path(use), NULL, &r);
    status = r.error == TS_LOCALAPI_OK ? r.status : 0;
    if (ts_localapi_succeeded(&r))
        CHECK(ts_prefs_parse(r.body, r.body_len, after));
    else
        ts_localapi_describe_failure(&fake->addr, &r, text, text_size);
    ts_localapi_response_free(&r);
    return status;
}

/* "Use Exit Node": off, tailscaled remembers the exit node, and on uses it again. */
static void test_use_exit_node(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_prefs after;
    ts_status s;
    char text[256];

    scenario(fake, "{}");
    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 200);
    CHECK(!ts_prefs_uses_exit_node(&after) && ts_prefs_can_toggle_exit_node(&after));
    CHECK_STR(after.exit_node_prior, "nExit3CNTRL");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    for (size_t i = 0; i < s.n_peers; i++)
        CHECK(!s.peers[i].exit_node);
    ts_status_clear(&s);
    /* Off again changes nothing. */
    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 200);
    CHECK_STR(after.exit_node_prior, "nExit3CNTRL");
    ts_prefs_clear(&after);

    CHECK(use_exit_node(fake, true, &after, text, sizeof text) == 200);
    CHECK_STR(after.exit_node_id, "nExit3CNTRL");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    CHECK(ts_status_find_peer(&s, "nExit3CNTRL") != NULL &&
          ts_status_find_peer(&s, "nExit3CNTRL")->exit_node);
    ts_status_clear(&s);

    /* Clearing the exit node with an edit forgets it, so there's none to turn on. */
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), &after));
    CHECK(!ts_prefs_can_toggle_exit_node(&after));
    ts_prefs_clear(&after);
    CHECK(use_exit_node(fake, true, &after, text, sizeof text) == 500);
    CHECK_STR(text, "tailscaled answered with status 500: no exit node IP to enable & prior exit "
                    "node IP was never resolved an a node");

    /* Clients can't set what tailscaled remembers themselves. */
    request(fake, "PATCH", "/localapi/v0/prefs",
            "{\"InternalExitNodePrior\":\"nExit3CNTRL\",\"InternalExitNodePriorSet\":true}", &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 400);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 400: can't set Internal fields");
    ts_localapi_response_free(&r);

    request(fake, "POST", "/localapi/v0/set-use-exit-node-enabled?enabled=maybe", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 400);
    ts_localapi_response_free(&r);
    request(fake, "GET", ts_prefs_use_exit_node_path(true), NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 405);
    ts_localapi_response_free(&r);

    /* Only root and the operator may. */
    scenario(fake, "{\"deny_writes\":true}");
    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 403);
    CHECK_STR(text, "tailscaled answered with status 403: access denied");
    CHECK(fetch_status(fake, &s));
    CHECK(ts_status_find_peer(&s, "nExit3CNTRL") != NULL &&
          ts_status_find_peer(&s, "nExit3CNTRL")->exit_node);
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
    CHECK(!ts_can_log_out(s.backend_state, &p));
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

/* Reads the current profile and the saved ones, as the window's fetch does. */
static bool fetch_profiles(const fake_daemon *fake, ts_profile *current, ts_profile **profiles,
                           size_t *n)
{
    ts_localapi_response r;
    bool ok;

    *profiles = NULL;
    *n = 0;
    request(fake, "GET", "/localapi/v0/profiles/current", NULL, &r);
    ok = r.error == TS_LOCALAPI_OK && r.status == 200 &&
         ts_profile_parse(r.body, r.body_len, current);
    ts_localapi_response_free(&r);
    if (!ok)
        return false;
    request(fake, "GET", "/localapi/v0/profiles/", NULL, &r);
    ok = r.error == TS_LOCALAPI_OK && r.status == 200 &&
         ts_profiles_parse(r.body, r.body_len, profiles, n);
    ts_localapi_response_free(&r);
    if (!ok)
        ts_profile_clear(current);
    return ok;
}

/* Asks tailscaled to switch to a profile; returns the status it answered, or 0. */
static int switch_profile(const fake_daemon *fake, const char *id, char *text, size_t text_size)
{
    char *path = ts_profile_switch_path(id);
    ts_localapi_response r;
    int status;

    if (path == NULL)
        return 0;
    request(fake, "POST", path, NULL, &r);
    status = r.error == TS_LOCALAPI_OK ? r.status : 0;
    if (text != NULL)
        ts_localapi_describe_failure(&fake->addr, &r, text, text_size);
    ts_localapi_response_free(&r);
    free(path);
    return status;
}

static void test_profiles(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_profile current;
    ts_profile *profiles;
    size_t n;
    ts_status s;
    ts_prefs p;
    char text[256];

    scenario(fake, "{}");
    CHECK(fetch_profiles(fake, &current, &profiles, &n));
    CHECK_STR(current.id, "a1b2");
    CHECK_STR(current.name, "alex@example.com");
    CHECK(n == 2);
    if (n == 2) {
        CHECK_STR(profiles[0].id, "a1b2");
        CHECK_STR(profiles[0].tailnet, "example-tailnet.ts.net"); /* no display name: the domain */
        CHECK_STR(profiles[1].id, "c3d4");
        CHECK_STR(profiles[1].name, "alex_w@work.example");
        CHECK_STR(profiles[1].tailnet, "Work");
    }
    ts_profile_clear(&current);
    ts_profiles_free(profiles, n);

    /* Switching loads the other account's own prefs and state. */
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 204);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_STOPPED && !p.want_running && s.n_peers == 0);
    CHECK_STR(s.tailnet, "work.example");
    CHECK_STR(p.node_id, "nWork1CNTRL");
    CHECK_STR(p.exit_node_id, "");
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    CHECK(fetch_profiles(fake, &current, &profiles, &n));
    CHECK_STR(current.id, "c3d4");
    CHECK(n == 2);
    ts_profile_clear(&current);
    ts_profiles_free(profiles, n);
    /* Switching to the current account changes nothing. */
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 204);
    CHECK(backend_state(fake) == TS_BACKEND_STOPPED);
    /* And back: the first account is as it was left. */
    CHECK(switch_profile(fake, "a1b2", NULL, 0) == 204);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_RUNNING && s.n_peers > 0 && p.want_running);
    CHECK_STR(s.tailnet, "example-tailnet.ts.net");
    CHECK_STR(p.node_id, "nSelf1CNTRL");
    CHECK_STR(p.exit_node_id, "nExit3CNTRL");
    ts_status_clear(&s);
    ts_prefs_clear(&p);

    CHECK(switch_profile(fake, "zz99", text, sizeof text) == 500);
    CHECK_STR(text, "tailscaled answered with status 500: profile not found");
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);

    /* Only root and the operator may see the accounts or switch. */
    scenario(fake, "{\"deny_writes\":true}");
    request(fake, "GET", "/localapi/v0/profiles/", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 403: profiles access denied");
    ts_localapi_response_free(&r);
    request(fake, "GET", "/localapi/v0/profiles/current", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_response_free(&r);
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 403);
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);

    /* Each account names its own operator: switched to one that doesn't name
     * the client, it may neither see the accounts nor switch back. */
    scenario(fake, "{\"work_operator\":false}");
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 204);
    CHECK(fetch_prefs(fake, &p));
    CHECK_STR(p.operator_user, "");
    ts_prefs_clear(&p);
    request(fake, "GET", "/localapi/v0/profiles/current", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_response_free(&r);
    CHECK(switch_profile(fake, "a1b2", NULL, 0) == 403);
    CHECK(backend_state(fake) == TS_BACKEND_STOPPED);

    /* Logging in to another account begins with a new profile: unsaved, with the
     * default prefs, so the client that was the operator may no longer write. */
    scenario(fake, "{}");
    request(fake, "PUT", "/localapi/v0/profiles/", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 201 && r.body_len == 0);
    ts_localapi_response_free(&r);
    CHECK(fetch_status(fake, &s));
    CHECK(fetch_prefs(fake, &p));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN && p.logged_out);
    CHECK_STR(p.node_id, "");
    CHECK_STR(p.operator_user, "");
    ts_status_clear(&s);
    ts_prefs_clear(&p);
    request(fake, "GET", "/localapi/v0/profiles/", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 403);
    ts_localapi_response_free(&r);
    /* Root still sees both saved accounts, and can switch back. */
    scenario(fake, "{\"root\":true}");
    request(fake, "PUT", "/localapi/v0/profiles/", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 201);
    ts_localapi_response_free(&r);
    CHECK(fetch_profiles(fake, &current, &profiles, &n));
    CHECK_STR(current.id, "");
    CHECK(n == 2);
    ts_profile_clear(&current);
    ts_profiles_free(profiles, n);
    CHECK(switch_profile(fake, "a1b2", NULL, 0) == 204);
    CHECK(backend_state(fake) == TS_BACKEND_RUNNING);

    /* Logging out deletes the current account alone, and switches to a new profile. */
    scenario(fake, "{\"root\":true}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);
    CHECK(fetch_profiles(fake, &current, &profiles, &n));
    CHECK_STR(current.id, "");
    CHECK(n == 1);
    if (n == 1)
        CHECK_STR(profiles[0].id, "c3d4");
    ts_profile_clear(&current);
    ts_profiles_free(profiles, n);
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 204);
    CHECK(backend_state(fake) == TS_BACKEND_STOPPED);

    /* A device that never logged in has no saved accounts. */
    scenario(fake, "{\"state\":\"needs-login\"}");
    CHECK(fetch_profiles(fake, &current, &profiles, &n));
    CHECK_STR(current.id, "");
    CHECK(n == 0 && profiles == NULL);
    ts_profile_clear(&current);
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
    test_use_exit_node(&fake);
    test_advertise_exit_node(&fake);
    test_exit_node_conflict(&fake);
    test_permission_denied(&fake);
    test_login(&fake);
    test_logout(&fake);
    test_profiles(&fake);
    test_failures(&fake);
    test_big_tailnet(&fake);
    fake_stop(&fake);

    test_refused();
    test_missing_socket();
    test_unix_transport();
    return check_report("integration");
}
