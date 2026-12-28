/* The core against the fake LocalAPI: run as `integration PYTHON FAKE_SCRIPT`. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "core/derpmap.h"
#include "core/fields.h"
#include "core/ipnbus.h"
#include "core/json.h"
#include "core/localapi.h"
#include "core/mullvad.h"
#include "core/netcheck.h"
#include "core/relay.h"
#include "core/ping.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "core/services.h"
#include "core/sidebar.h"
#include "core/ssh.h"
#include "core/status.h"
#include "core/suggest.h"
#include "core/taildrop.h"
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

/* The country of this name in a Mullvad list, or NULL. */
static const ts_mullvad_country *country_named(const ts_mullvad_list *list, const char *name)
{
    for (size_t i = 0; i < list->n_countries; i++) {
        if (strcmp(list->countries[i].name, name) == 0)
            return &list->countries[i];
    }
    return NULL;
}

/* Mullvad's exit nodes, listed by country and city, and one used and stopped as the Mullvad page's
 * switch for its city does: tailscaled then remembers it, for Use Exit Node to turn back on. */
static void test_mullvad_exit_node(const fake_daemon *fake)
{
    const ts_mullvad_country *germany;
    const ts_peer *used;
    ts_mullvad_list list;
    ts_prefs after;
    ts_status s;
    char text[256];

    scenario(fake, "{}");
    CHECK(fetch_status(fake, &s));
    CHECK(s.n_mullvad == 10 && ts_status_find_peer(&s, "nMullvad13CNTRL") == NULL);
    CHECK(ts_mullvad_build(&s, "nExit3CNTRL", &list));
    CHECK(list.n_countries == 5 && list.n_cities == 8);
    germany = country_named(&list, "Germany");
    CHECK(germany != NULL && germany->n_cities == 2 && germany->in_use_city == TS_MULLVAD_NONE);
    if (germany != NULL && germany->n_cities == 2) {
        const ts_mullvad_city *frankfurt = &list.cities[germany->first_city + 1];
        CHECK_STR(frankfurt->name, "Frankfurt");
        CHECK(frankfurt->n_nodes == 2);
        CHECK_STR(s.mullvad[frankfurt->node].id, "nMullvad13CNTRL");
    }
    ts_mullvad_clear(&list);
    ts_status_clear(&s);

    CHECK(edit(fake, ts_prefs_edit_exit_node("nMullvad13CNTRL"), &after));
    CHECK_STR(after.exit_node_id, "nMullvad13CNTRL");
    CHECK(fetch_status(fake, &s));
    used = ts_status_find_peer(&s, "nMullvad13CNTRL");
    CHECK(used != NULL && used->exit_node && ts_peer_is_mullvad(used));
    if (used != NULL)
        CHECK_STR(used->location.city, "Frankfurt");
    CHECK(s.n_mullvad == 10);
    CHECK(ts_mullvad_build(&s, after.exit_node_id, &list));
    germany = country_named(&list, "Germany");
    CHECK(germany != NULL && germany->n_cities == 2 && germany->in_use_city == germany->first_city + 1);
    if (germany != NULL && germany->in_use_city < list.n_cities) {
        const ts_mullvad_city *frankfurt = &list.cities[germany->in_use_city];
        CHECK(frankfurt->in_use_node < s.n_mullvad && s.mullvad[frankfurt->in_use_node].exit_node);
    }
    ts_mullvad_clear(&list);
    ts_prefs_clear(&after);
    ts_status_clear(&s);

    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 200);
    CHECK(!ts_prefs_uses_exit_node(&after));
    CHECK_STR(after.exit_node_prior, "nMullvad13CNTRL");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    CHECK(ts_status_find_peer(&s, "nMullvad13CNTRL") == NULL && s.n_mullvad == 10);
    for (size_t i = 0; i < s.n_mullvad; i++)
        CHECK(!s.mullvad[i].exit_node);
    ts_status_clear(&s);

    CHECK(use_exit_node(fake, true, &after, text, sizeof text) == 200);
    CHECK_STR(after.exit_node_id, "nMullvad13CNTRL");
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    used = ts_status_find_peer(&s, "nMullvad13CNTRL");
    CHECK(used != NULL && used->exit_node);
    ts_status_clear(&s);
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

/* Asks for the exit node recommended, with this method; the response's HTTP status, or 0 when none
 * came, with a 2xx answer parsed into *out (-1 if it can't be), else none, and its text in body. */
static int fetch_suggestion(const fake_daemon *fake, const char *method, ts_suggestion *out,
                            char *body, size_t size)
{
    ts_localapi_response r;
    int status;

    memset(out, 0, sizeof *out);
    request(fake, method, TS_SUGGEST_PATH, NULL, &r);
    status = r.error == TS_LOCALAPI_OK ? r.status : 0;
    if (ts_localapi_succeeded(&r) && !ts_suggestion_parse(r.body, r.body_len, out))
        status = -1;
    if (status != 200 && status != -1)
        ts_localapi_describe_failure(&fake->addr, &r, body, size);
    else
        snprintf(body, size, "%s", r.body != NULL ? r.body : "");
    ts_localapi_response_free(&r);
    return status;
}

/* The ID of the exit node recommended, or "" for none, or "-" when the fake didn't answer 200. */
#define CHECK_SUGGESTED(fake, expected)                                                         \
    do {                                                                                       \
        ts_suggestion check_g_;                                                                \
        char check_body_[512];                                                                 \
        int check_status_ = fetch_suggestion(fake, "GET", &check_g_, check_body_,              \
                                             sizeof check_body_);                              \
        CHECK_STR(check_status_ == 200 ? check_g_.id : "-", expected);                         \
        ts_suggestion_clear(&check_g_);                                                        \
    } while (0)

/* The exit node tailscaled recommends, as the fake picks it as tailscaled does: of those the control
 * server marks so, online and offering to be one, those with a home DERP region nearest by latency,
 * else, as Mullvad's have none, those nearest this device's home region, of the highest priority. */
static void test_suggestion(const fake_daemon *fake)
{
    ts_suggestion g;
    char body[512];

    scenario(fake, "{}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 200);
    CHECK_STR(g.id, "nMullvad13CNTRL"); /* Frankfurt's, as this device's home region is */
    CHECK_STR(g.name, "de-fra-wg-002.mullvad.ts.net.");
    /* As tailscaled's Go encoder writes it, its location too. */
    CHECK_STR(body, "{\"ID\":\"nMullvad13CNTRL\",\"Name\":\"de-fra-wg-002.mullvad.ts.net.\","
                    "\"Location\":{\"Country\":\"Germany\",\"CountryCode\":\"DE\","
                    "\"City\":\"Frankfurt\",\"CityCode\":\"FRA\",\"Latitude\":50.1109,"
                    "\"Longitude\":8.6821,\"Priority\":100}}\n");
    ts_suggestion_clear(&g);
    /* POST, as newer tailscaleds take it too; nothing else. */
    CHECK(fetch_suggestion(fake, "POST", &g, body, sizeof body) == 200);
    CHECK_STR(g.id, "nMullvad13CNTRL");
    ts_suggestion_clear(&g);
    CHECK(fetch_suggestion(fake, "PUT", &g, body, sizeof body) == 405);
    CHECK_STR(body, "tailscaled answered with status 405: want POST");
    ts_suggestion_clear(&g);

    /* As conditions change: that one goes offline, and the other in Frankfurt, of lower priority,
     * is next; back online, it's recommended again. */
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nMullvad13CNTRL\", \"online\": false}") ==
          200);
    CHECK_SUGGESTED(fake, "nMullvad12CNTRL");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nMullvad13CNTRL\", \"online\": true}") ==
          200);
    CHECK_SUGGESTED(fake, "nMullvad13CNTRL");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nosuch\", \"online\": true}") == 400);

    /* One with a home region goes before Mullvad's. */
    scenario(fake, "{\"suggestable\": [\"nExit3CNTRL\", \"nMullvad13CNTRL\"]}");
    CHECK_SUGGESTED(fake, "nExit3CNTRL");
    /* An offline one isn't recommended: backup-exit alone is, once it's online. Before 1.86,
     * offline, it is all the same. */
    scenario(fake, "{\"suggestable\": [\"nBackup4CNTRL\"]}");
    CHECK_SUGGESTED(fake, "");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nBackup4CNTRL\", \"online\": true}") ==
          200);
    CHECK_SUGGESTED(fake, "nBackup4CNTRL");
    scenario(fake, "{\"version\": \"1.84.2-t1a2b3c4d5-g6e7f8a9b0\", \"suggestable\": [\"nBackup4CNTRL\"]}");
    CHECK_SUGGESTED(fake, "nBackup4CNTRL");
    /* None marked: none to recommend, as tailscaled answers it. */
    scenario(fake, "{\"suggestable\": [\"nLaptop2CNTRL\"]}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 200);
    CHECK_STR(g.id, "");
    CHECK_STR(body, "{\"ID\":\"\",\"Name\":\"\"}\n");
    ts_suggestion_clear(&g);

    /* Disconnected, or connecting again, it still recommends one, from the network map it keeps;
     * without one, as before it has logged in, or as it starts, it can't recommend one yet. */
    scenario(fake, "{\"state\": \"stopped\"}");
    CHECK_SUGGESTED(fake, "nMullvad13CNTRL");
    scenario(fake, "{\"state\": \"starting\"}");
    CHECK_SUGGESTED(fake, "nMullvad13CNTRL");
    scenario(fake, "{\"state\": \"no-state\"}");
    CHECK_SUGGESTED(fake, "-");
    scenario(fake, "{\"state\": \"needs-login\"}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 500);
    CHECK_STR(body, "tailscaled answered with status 500: no preferred DERP, try again later");
    scenario(fake, "{\"suggest_error\": \"unable to suggest an exit node, try again later\"}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 500);
    CHECK_STR(body, "tailscaled answered with status 500: unable to suggest an exit node, try again "
                    "later");
    /* An answer cut short. */
    scenario(fake, "{\"broken_suggest\": true}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == -1);
    CHECK(g.id == NULL);
    /* tailscaled before 1.66 has no such request. */
    scenario(fake, "{\"version\": \"1.64.2-t1a2b3c4d5-g6e7f8a9b0\"}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 404);
    scenario(fake, "{\"old\": true}");
    CHECK(fetch_suggestion(fake, "GET", &g, body, sizeof body) == 404);
    scenario(fake, "{\"version\": \"1.66.0\"}");
    CHECK_SUGGESTED(fake, "nMullvad13CNTRL");
}

/* The version the status gives. */
static void check_version(const fake_daemon *fake, const char *version)
{
    ts_status s;

    CHECK(fetch_status(fake, &s));
    CHECK_STR(s.version, version);
    ts_status_clear(&s);
}

/* tailscaled 1.86 and newer choose the exit node themselves, the one they recommend, as conditions
 * change, till another is chosen or using one stops; they remember it then, for Use Exit Node. */
static void test_auto_exit_node(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_prefs after;
    ts_status s;
    char text[256];
    const ts_peer *used;

    scenario(fake, "{}");
    check_version(fake, "1.90.6-tdeadbeef-gcafef00d");
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), &after));
    CHECK_STR(after.auto_exit_node, "any");
    CHECK_STR(after.exit_node_id, "nMullvad13CNTRL");
    CHECK(ts_prefs_uses_auto_exit_node(&after));
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    used = ts_status_find_peer(&s, "nMullvad13CNTRL"); /* in use, so among the peers */
    CHECK(used != NULL && used->exit_node);
    ts_status_clear(&s);

    /* It moves to the next one recommended as that one goes offline. */
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nMullvad13CNTRL\", \"online\": false}") ==
          200);
    CHECK(fetch_prefs(fake, &after));
    CHECK_STR(after.exit_node_id, "nMullvad12CNTRL");
    ts_prefs_clear(&after);
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nMullvad13CNTRL\", \"online\": true}") ==
          200);

    /* Stopped, tailscaled remembers it chose it itself, and has it choose again. */
    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 200);
    CHECK_STR(after.exit_node_id, "");
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_prior, "auto:any");
    CHECK(!ts_prefs_uses_auto_exit_node(&after) && ts_prefs_can_toggle_exit_node(&after));
    ts_prefs_clear(&after);
    CHECK(use_exit_node(fake, true, &after, text, sizeof text) == 200);
    CHECK_STR(after.auto_exit_node, "any");
    CHECK_STR(after.exit_node_id, "nMullvad13CNTRL");
    ts_prefs_clear(&after);

    /* Choosing a node ends it, and so does choosing none, which forgets what was remembered. */
    CHECK(edit(fake, ts_prefs_edit_exit_node("nBackup4CNTRL"), &after));
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_id, "nBackup4CNTRL");
    ts_prefs_clear(&after);
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), NULL));
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), &after));
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_id, "");
    CHECK_STR(after.exit_node_prior, "");
    ts_prefs_clear(&after);

    /* With none recommended, it uses "auto:any", no node, which sends internet traffic nowhere,
     * till one is; turned off before then, the exit node goes too. */
    scenario(fake, "{\"suggestable\": []}");
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), NULL));
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), &after));
    CHECK_STR(after.exit_node_id, "auto:any");
    CHECK(ts_prefs_uses_auto_exit_node(&after) && ts_prefs_uses_exit_node(&after));
    ts_prefs_clear(&after);
    CHECK(fetch_status(fake, &s));
    for (size_t i = 0; i < s.n_peers; i++)
        CHECK(!s.peers[i].exit_node);
    ts_status_clear(&s);
    request(fake, "PATCH", "/localapi/v0/prefs", "{\"AutoExitNode\":\"\",\"AutoExitNodeSet\":true}", &r);
    CHECK(ts_localapi_succeeded(&r));
    ts_localapi_response_free(&r);
    CHECK(fetch_prefs(fake, &after));
    CHECK_STR(after.exit_node_id, "");
    CHECK(!ts_prefs_uses_auto_exit_node(&after));
    ts_prefs_clear(&after);

    /* While this device offers to be an exit node, tailscaled takes it all the same, as it checks
     * the exit node an edit names, not the one it then chooses; then, using one and offering one
     * at once, it refuses every edit after, which is why Tailspin's actions don't ask it to. */
    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), NULL));
    CHECK(fetch_prefs(fake, &after));
    CHECK(edit(fake, ts_prefs_edit_advertise_exit_node(&after, true), NULL));
    ts_prefs_clear(&after);
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), &after));
    CHECK_STR(after.exit_node_id, "nMullvad13CNTRL");
    CHECK(ts_prefs_advertises_exit_node(&after));
    ts_prefs_clear(&after);
    request(fake, "PATCH", "/localapi/v0/prefs", "{\"WantRunning\":false,\"WantRunningSet\":true}", &r);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 400: Cannot advertise an exit node and use an "
                    "exit node at the same time.");
    ts_localapi_response_free(&r);
    CHECK(use_exit_node(fake, false, &after, text, sizeof text) == 200); /* stopping still goes */
    ts_prefs_clear(&after);

    /* While tailscaled's own policy picks the exit node, it refuses Automatic, as it refuses
     * choosing another node. */
    scenario(fake, "{\"syspolicy\": {\"ExitNodeID\": \"nExit3CNTRL\"}}");
    request(fake, "PATCH", "/localapi/v0/prefs", "{\"AutoExitNode\":\"any\",\"AutoExitNodeSet\":true}", &r);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 400: exit node cannot be changed: managed by "
                    "policy");
    ts_localapi_response_free(&r);
    CHECK(fetch_prefs(fake, &after));
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_id, "nExit3CNTRL");
    ts_prefs_clear(&after);

    /* tailscaled before 1.86 doesn't know the field, and its JSON decoder skips it: the edit
     * changes nothing, but answers as if it went, its policy picking the exit node or not. */
    scenario(fake, "{\"version\": \"1.84.2-t1a2b3c4d5-g6e7f8a9b0\", \"syspolicy\": {\"ExitNodeID\": "
                   "\"nExit3CNTRL\"}}");
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), &after));
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_id, "nExit3CNTRL");
    ts_prefs_clear(&after);
    scenario(fake, "{\"version\": \"1.84.2-t1a2b3c4d5-g6e7f8a9b0\"}");
    check_version(fake, "1.84.2-t1a2b3c4d5-g6e7f8a9b0");
    CHECK(edit(fake, ts_prefs_edit_auto_exit_node(), &after));
    CHECK_STR(after.auto_exit_node, "");
    CHECK_STR(after.exit_node_id, "nExit3CNTRL");
    CHECK(!ts_prefs_uses_auto_exit_node(&after));
    ts_prefs_clear(&after);
    /* Its version lasts through a login, as tailscaled's does. */
    CHECK(fake_control(fake, "POST", "/fake/complete-login", NULL) == 200);
    check_version(fake, "1.84.2-t1a2b3c4d5-g6e7f8a9b0");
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

/* A subnet route offered, and one taken back, keep the routes offered and the exit node's: the
 * edits as the window sends them, read back from tailscaled's prefs. */
static void test_offer_routes(const fake_daemon *fake)
{
    char route[TS_PREFIX_TEXT_SIZE];
    ts_prefs before, after;

    scenario(fake, "{}");
    CHECK(edit(fake, ts_prefs_edit_exit_node(NULL), NULL));
    CHECK(fetch_prefs(fake, &before));
    CHECK(edit(fake, ts_prefs_edit_advertise_exit_node(&before, true), &after));
    ts_prefs_clear(&before);
    CHECK(ts_prefs_check_route(&after, " FD00:0::/8 ", false, route) == TS_ROUTE_OK);
    CHECK_STR(route, "fd00::/8");
    CHECK(edit(fake, ts_prefs_edit_add_route(&after, route), &before));
    CHECK(before.n_advertise_routes == 4 && strcmp(before.advertise_routes[0], "192.168.50.0/24") == 0 &&
          strcmp(before.advertise_routes[3], "fd00::/8") == 0);
    CHECK(ts_prefs_advertises_exit_node(&before));
    CHECK(ts_prefs_check_route(&before, "fd00::/8", false, route) == TS_ROUTE_OFFERED);
    ts_prefs_clear(&after);
    CHECK(edit(fake, ts_prefs_edit_remove_route(&before, "192.168.50.0/24"), &after));
    CHECK(after.n_advertise_routes == 3 && strcmp(after.advertise_routes[2], "fd00::/8") == 0);
    CHECK(ts_prefs_advertises_exit_node(&after));
    CHECK(ts_prefs_check_route(&after, "192.168.50.0/24", false, route) == TS_ROUTE_OK);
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

/* The login link tailscaled has once asked for one, as Log In asks: "" if it has none. */
static char *login_link(const fake_daemon *fake)
{
    ts_status s;
    char *link = NULL;

    CHECK(fake_control(fake, "POST", "/localapi/v0/login-interactive", NULL) == 204);
    if (fetch_status(fake, &s)) {
        link = strdup(s.auth_url);
        ts_status_clear(&s);
    }
    return link;
}

/* Restarts tailscaled's login, as Tailspin does once it has changed the control server. */
static int start(const fake_daemon *fake)
{
    return fake_control(fake, "POST", "/localapi/v0/start", "{}");
}

/* The control server, changed while logged out: the edit alone leaves the login on the server
 * tailscaled started with; restarting it moves it to the new one. */
static void test_control_server(const fake_daemon *fake)
{
    char *url = NULL;
    char *link;
    ts_prefs p;

    scenario(fake, "{\"state\": \"needs-login\"}");
    CHECK(ts_prefs_check_control_url(" https://Headscale.example.com/ ", &url) == TS_CONTROL_URL_OK);
    CHECK(edit(fake, ts_prefs_edit_control_url(url), &p));
    CHECK_STR(p.control_url, "https://headscale.example.com");
    CHECK(!ts_prefs_tailscale_control(&p) && ts_prefs_admin_console_url(&p) == NULL);
    ts_prefs_clear(&p);
    free(url);
    link = login_link(fake);
    CHECK_STR(link, "https://login.example.invalid/a/0123456789abcdef"); /* the old server's */
    free(link);
    CHECK(start(fake) == 204);
    link = login_link(fake);
    CHECK_STR(link, "https://headscale.example.com/a/0123456789abcdef");
    free(link);

    /* Back to Tailscale's. */
    CHECK(ts_prefs_check_control_url("https://login.tailscale.com", &url) == TS_CONTROL_URL_TAILSCALE);
    CHECK(edit(fake, ts_prefs_edit_control_url(url), &p));
    CHECK(ts_prefs_tailscale_control(&p));
    ts_prefs_clear(&p);
    free(url);
    CHECK(start(fake) == 204);
    link = login_link(fake);
    CHECK_STR(link, "https://login.example.invalid/a/0123456789abcdef");
    free(link);

    /* Logged out, the profile names no operator: neither is allowed. */
    scenario(fake, "{\"state\": \"needs-login\", \"deny_writes\": true}");
    CHECK(!edit(fake, ts_prefs_edit_control_url("https://headscale.example.com"), NULL));
    CHECK(start(fake) == 403);
    CHECK(fetch_prefs(fake, &p));
    CHECK_STR(p.control_url, "https://controlplane.tailscale.com");
    ts_prefs_clear(&p);

    /* tailscaled's own policy names the server: an edit leaves it as the policy has it. */
    scenario(fake, "{\"state\": \"needs-login\", \"syspolicy\": {\"LoginURL\": \"https://hs.policy.example\"}}");
    CHECK(edit(fake, ts_prefs_edit_control_url("https://headscale.example.com"), &p));
    CHECK_STR(p.control_url, "https://hs.policy.example");
    ts_prefs_clear(&p);
    CHECK(start(fake) == 204);
    link = login_link(fake);
    CHECK_STR(link, "https://hs.policy.example/a/0123456789abcdef");
    free(link);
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

static int64_t now_us(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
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

    request(fake, "GET", "/fake/nul-etag", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_PROTOCOL && r.body == NULL && r.etag == NULL);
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

/* An IPv6 address: the connection reaches the port asked for, which listens but never answers,
 * so the request times out once connected. Left out where the machine has no IPv6 loopback. */
static void test_ipv6_address(void)
{
    struct sockaddr_in6 sin6;
    socklen_t len = sizeof sin6;
    int fd = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), peer;
    char spec[80];
    ts_localapi_addr addr;
    ts_localapi_response r;

    memset(&sin6, 0, sizeof sin6);
    sin6.sin6_family = AF_INET6;
    sin6.sin6_addr = in6addr_loopback;
    if (fd < 0 || bind(fd, (struct sockaddr *)&sin6, sizeof sin6) != 0 || listen(fd, 1) != 0 ||
        getsockname(fd, (struct sockaddr *)&sin6, &len) != 0) {
        fprintf(stderr, "integration: no IPv6 loopback here, so no IPv6 address is tried\n");
        if (fd >= 0)
            close(fd);
        return;
    }
    snprintf(spec, sizeof spec, "tcp:[::1]:%u", (unsigned)ntohs(sin6.sin6_port));
    CHECK(ts_localapi_addr_parse(spec, &addr));
    ts_localapi_request(&addr, "GET", "/localapi/v0/status", NULL, 0, 300,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_TIMEOUT);
    ts_localapi_response_free(&r);
    peer = accept(fd, NULL, NULL); /* the request's connection came to this port */
    CHECK(peer >= 0);
    if (peer >= 0)
        close(peer);
    close(fd);
}

/* Addresses ts_localapi_addr_parse doesn't give, made by hand: a host that isn't a numeric address
 * fails with EINVAL before any socket is made, and the longest path that fits is taken whole, to
 * a socket that isn't there. A longer path can't be held, so ENAMETOOLONG can't be reached. */
static void test_unparsed_addresses(void)
{
    ts_localapi_addr addr;
    ts_localapi_response r;

    memset(&addr, 0, sizeof addr);
    addr.kind = TS_ADDR_TCP;
    snprintf(addr.host, sizeof addr.host, "localhost");
    snprintf(addr.port, sizeof addr.port, "80");
    ts_localapi_request(&addr, "GET", "/localapi/v0/status", NULL, 0, TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &r);
    CHECK(r.error == TS_LOCALAPI_ERR_SOCKET && r.sys_errno == EINVAL);
    ts_localapi_response_free(&r);

    memset(&addr, 0, sizeof addr);
    addr.kind = TS_ADDR_UNIX;
    addr.path[0] = '/';
    memset(addr.path + 1, 'x', sizeof addr.path - 2);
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
    rows = calloc(s.n_peers + 2, sizeof *rows);
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, s.n_peers + 2);
    CHECK(n == s.n_peers + 2); /* this device, every peer, and Mullvad's exit nodes */
    CHECK(n > 0 && rows[0].peer == TS_SIDEBAR_SELF);
    for (size_t i = 2; i < n; i++) {
        CHECK(rows[i - 1].section <= rows[i].section);
        if (rows[i].peer == TS_SIDEBAR_MULLVAD) /* last among the exit nodes */
            CHECK(rows[i].section == TS_SECTION_EXIT_NODES && i + 1 < n &&
                  rows[i + 1].section > TS_SECTION_EXIT_NODES);
        else if (rows[i - 1].peer != TS_SIDEBAR_MULLVAD && rows[i - 1].section == rows[i].section)
            CHECK(compare_ignoring_case(s.peers[rows[i - 1].peer].name, s.peers[rows[i].peer].name) <= 0);
    }
    free(rows);
    ts_status_clear(&s);
}

/* A tailnet of several people, two of them going by one name, with tagged devices, as the fake
 * serves it: its devices by person, as the status's User map names them, this device's owner's
 * first, then the others by name, then the tagged ones; the exit nodes in none. */
static void test_people(const fake_daemon *fake)
{
    static const struct {
        ts_group_kind kind;
        const char *name, *login;
        bool same_name;
    } want[] = {
        {TS_GROUP_PERSON, "Alex Example", "alex@example.com", false},
        {TS_GROUP_PERSON, "Chris Morgan", "chris@example.com", true},
        {TS_GROUP_PERSON, "Chris Morgan", "cmorgan@example.org", true},
        {TS_GROUP_PERSON, "Jordan Lee", "jordan@example.com", false},
        {TS_GROUP_PERSON, "Robin Park", "robin@example.com", false},
        {TS_GROUP_PERSON, "Sam Rivera", "sam@example.com", false},
        {TS_GROUP_TAGGED, "Tagged Devices", "tagged-devices", false},
    };
    static const char *const rows_by_person[] = {
        "laptop", "pixel", "chris-laptop", "morgan-laptop", "jordan-desktop", "jordan-pixel",
        "jordan-tablet", "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80",
        "sams-macbook", "sams-iphone", "ci-runner", "home-router", "storage", "office-printer",
    };
    const size_t n_want = sizeof want / sizeof want[0];
    ts_status s;
    ts_group groups[32];
    ts_sidebar_entry rows[40];
    size_t row_groups[40], n, n_groups, first = 0;

    scenario(fake, "{\"people\":true}");
    CHECK(fetch_status(fake, &s));
    CHECK(s.n_peers == 16);
    n_groups = ts_sidebar_groups(&s, groups, 32);
    CHECK(n_groups == n_want);
    for (size_t g = 0; g < n_groups && n_groups == n_want; g++) {
        const ts_peer *peer = &s.peers[groups[g].peer];

        CHECK(groups[g].kind == want[g].kind && groups[g].same_name == want[g].same_name);
        CHECK_STR(ts_person_name(peer), want[g].name);
        CHECK_STR(peer->owner, want[g].login);
    }
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 40);
    ts_sidebar_group_rows(&s, groups, n_groups, rows, n, row_groups);
    while (first < n && rows[first].section != TS_SECTION_ONLINE) {
        CHECK(row_groups[first] == TS_SIDEBAR_NO_GROUP); /* this device's, the exit nodes'... */
        first++;
    }
    CHECK(n - first == sizeof rows_by_person / sizeof rows_by_person[0]);
    for (size_t i = first; i < n && n - first == sizeof rows_by_person / sizeof rows_by_person[0];
         i++) {
        const ts_peer *device = &s.peers[rows[i].peer];
        const ts_group *group = row_groups[i] < n_groups ? &groups[row_groups[i]] : NULL;

        CHECK_STR(device->name, rows_by_person[i - first]);
        CHECK(group != NULL && (i == first || row_groups[i - 1] <= row_groups[i]));
        /* In its own group: the tagged devices', or its owner's, of the two Chris Morgans too. */
        if (group != NULL)
            CHECK(group->kind == TS_GROUP_TAGGED
                      ? device->tagged
                      : !device->tagged && s.peers[group->peer].user_id == device->user_id &&
                            strcmp(s.peers[group->peer].owner, device->owner) == 0);
    }
    ts_status_clear(&s);
}

/* GETs the services; the response's HTTP status, or 0 when none came, with the services parsed
 * from a 2xx answer into *out, else none, and the answer's text in body, if not NULL. */
static int fetch_services(const fake_daemon *fake, ts_services *out, char *body, size_t size)
{
    ts_localapi_response r;
    int status;

    memset(out, 0, sizeof *out);
    request(fake, "GET", TS_SERVICES_PATH, NULL, &r);
    status = r.error == TS_LOCALAPI_OK ? r.status : 0;
    if (ts_localapi_succeeded(&r) && !ts_services_parse(r.body, r.body_len, out))
        status = -1;
    if (body != NULL)
        snprintf(body, size, "%s", r.body != NULL ? r.body : "");
    ts_localapi_response_free(&r);
    return status;
}

/* The services this device can reach, as the fake lists them as tailscaled does, and the device
 * whose routes carry each one's addresses, from the status. */
static void test_services(const fake_daemon *fake)
{
    ts_localapi_response r;
    ts_services list;
    ts_status s;
    size_t hosts[8];
    char body[1024];

    scenario(fake, "{}");
    CHECK(fetch_services(fake, &list, body, sizeof body) == 200);
    /* As tailscaled's encoder writes them: compact, by name, with <, > and & escaped. */
    CHECK(strncmp(body, "{\"svc:intranet\":{\"Name\":\"svc:intranet\",\"DisplayName\":\"Intranet\","
                        "\"Addrs\":[\"100.100.20.1\",\"fd7a:115c:a1e0::14:1\"],",
                  strlen("{\"svc:intranet\":{\"Name\":\"svc:intranet\",\"DisplayName\":\"Intranet\","
                         "\"Addrs\":[\"100.100.20.1\",\"fd7a:115c:a1e0::14:1\"],")) == 0);
    CHECK(strstr(body, "\"DisplayName\":\"Team \\u003cWiki\\u003e \\u0026 Docs\"") != NULL);
    CHECK(strlen(body) > 2 && strcmp(body + strlen(body) - 2, "}\n") == 0);
    CHECK(list.n_services == 4);
    CHECK(fetch_status(fake, &s));
    for (size_t i = 0; i < list.n_services; i++) {
        size_t n = ts_service_hosts(&s, &list.services[i], hosts, 8);

        if (strcmp(list.services[i].name, "svc:metrics") == 0)
            CHECK(n == 0);
        else
            CHECK(n == 1 && hosts[0] < s.n_peers && strcmp(s.peers[hosts[0]].id, "nRouter5CNTRL") == 0);
    }
    ts_status_clear(&s);
    ts_services_clear(&list);

    /* Only GET. */
    request(fake, "POST", TS_SERVICES_PATH, "", &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 405);
    CHECK(r.body != NULL && strcmp(r.body, "only GET allowed\n") == 0);
    ts_localapi_response_free(&r);

    /* An account switched to has its own network map, though it doesn't run, whose tailnet has
     * none; back, they're there. */
    CHECK(switch_profile(fake, "c3d4", NULL, 0) == 204);
    CHECK(fetch_services(fake, &list, body, sizeof body) == 200 && list.n_services == 0);
    CHECK_STR(body, "{}\n");
    CHECK(switch_profile(fake, "a1b2", NULL, 0) == 204);
    CHECK(fetch_services(fake, &list, NULL, 0) == 200 && list.n_services == 4);
    ts_services_clear(&list);

    /* After a logout, tailscaled is on a new profile, without a network map; a login brings one. */
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);
    CHECK(fetch_services(fake, &list, NULL, 0) == 503);
    CHECK(fake_control(fake, "POST", "/fake/complete-login", NULL) == 200);
    CHECK(fetch_services(fake, &list, NULL, 0) == 200 && list.n_services == 4);
    ts_services_clear(&list);

    /* None before a login, or before the first network map comes; a logout that failed keeps
     * the network map, which a restart then lacks. */
    scenario(fake, "{\"state\":\"needs-login\"}");
    CHECK(fetch_services(fake, &list, NULL, 0) == 503);
    scenario(fake, "{\"state\":\"no-state\"}");
    CHECK(fetch_services(fake, &list, NULL, 0) == 503);
    scenario(fake, "{\"logout_fails\":true}");
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 500);
    ts_localapi_response_free(&r);
    CHECK(fetch_services(fake, &list, NULL, 0) == 200 && list.n_services == 4);
    ts_services_clear(&list);
    CHECK(fake_control(fake, "POST", "/fake/restart", NULL) == 200);
    CHECK(fetch_services(fake, &list, NULL, 0) == 503);

    /* tailscaled before 1.98 hasn't the request, nor before 1.64, whatever account it's on. */
    scenario(fake, "{\"pre_services\":true}");
    CHECK(fetch_services(fake, &list, body, sizeof body) == 404);
    CHECK_STR(body, "404 page not found\n");
    request(fake, "PUT", "/localapi/v0/profiles/", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 201);
    ts_localapi_response_free(&r);
    CHECK(fetch_services(fake, &list, NULL, 0) == 404);
    CHECK(fake_control(fake, "POST", "/fake/complete-login", NULL) == 200);
    CHECK(fetch_services(fake, &list, NULL, 0) == 404);
    scenario(fake, "{\"old\":true}");
    CHECK(fetch_services(fake, &list, NULL, 0) == 404);
    request(fake, "POST", "/localapi/v0/logout", NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 204);
    ts_localapi_response_free(&r);
    CHECK(fetch_services(fake, &list, NULL, 0) == 404);

    /* Sent in chunks, as tailscaled sends an answer of more than 2 KiB. */
    scenario(fake, "{\"chunked\":true}");
    CHECK(fetch_services(fake, &list, NULL, 0) == 200 && list.n_services == 4);
    ts_services_clear(&list);

    /* None; and an answer cut short, which can't be read. */
    scenario(fake, "{\"services\":{}}");
    CHECK(fetch_services(fake, &list, body, sizeof body) == 200 && list.n_services == 0);
    CHECK_STR(body, "{}\n");
    scenario(fake, "{\"broken_services\":true}");
    CHECK(fetch_services(fake, &list, NULL, 0) == -1 && list.n_services == 0 && list.services == NULL);
}

/* CI sets TAILSPIN_REQUIRE_UNIX_SOCKETS, where they work, so these tests can't skip there. */
static void skip_unix_tests(const char *why)
{
    printf("integration: skipped the Unix socket tests: %s\n", why);
    CHECK(getenv("TAILSPIN_REQUIRE_UNIX_SOCKETS") == NULL);
}

static void check_refusals(const fake_daemon *fake);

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
        scenario(&fake, "{\"deny_writes\":true,\"refuse_delay\":0.2}");
        check_refusals(&fake);
        scenario(&fake, "{\"deny_writes\":true,\"refuse_delay\":0.2,\"chunked\":true}");
        check_refusals(&fake);
        fake_stop(&fake);
    } else if (started == 0) {
        skip_unix_tests("Unix sockets aren't available here");
    }
    rmdir(dir);
}

/* ---- Taildrop ---- */

/* A request body: text, or n bytes where byte i is i % 251, as the fake makes a waiting file's. */
typedef struct {
    const char *text;
    uint64_t at, n;
} body_reader;

static ssize_t read_body(void *data, char *buf, size_t n)
{
    body_reader *b = data;
    size_t i;

    for (i = 0; i < n && b->at < b->n; i++, b->at++)
        buf[i] = b->text != NULL ? b->text[b->at] : (char)(b->at % 251);
    return (ssize_t)i;
}

static uint32_t pattern_adler32(uint64_t n)
{
    uint32_t a = 1, b = 0;

    for (uint64_t i = 0; i < n; i++) {
        a = (a + (uint32_t)(i % 251)) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

typedef struct {
    uint64_t last, total;
    int calls;
    bool backwards, total_changed;
    int cancel_fd;     /* written once the progress reaches cancel_at, unless -1 */
    uint64_t cancel_at;
} progress_log;

static void on_progress(uint64_t done, uint64_t total, void *data)
{
    progress_log *log = data;

    if (log->calls > 0 && total != log->total)
        log->total_changed = true;
    log->calls++;
    if (done < log->last)
        log->backwards = true;
    log->last = done;
    log->total = total;
    if (log->cancel_fd >= 0 && done >= log->cancel_at) {
        CHECK(write(log->cancel_fd, "x", 1) == 1);
        log->cancel_fd = -1;
    }
}

/* The cancel pipe's write end, which the timer cancel_after sets writes to, unless -1. */
static volatile sig_atomic_t alarm_cancel_fd = -1;

static void on_alarm(int sig)
{
    ssize_t n;

    (void)sig;
    if (alarm_cancel_fd >= 0) {
        n = write(alarm_cancel_fd, "x", 1);
        (void)n;
    }
}

/* Writes to fd in ms milliseconds, as a cancel comes while a request waits. */
static void cancel_after(int fd, int ms)
{
    struct sigaction sa;
    struct itimerval timer = {.it_value = {.tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000}};

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alarm;
    sigemptyset(&sa.sa_mask);
    CHECK(sigaction(SIGALRM, &sa, NULL) == 0);
    alarm_cancel_fd = fd;
    CHECK(setitimer(ITIMER_REAL, &timer, NULL) == 0);
}

/* The status tailscaled answered, or minus the error; its body's first line goes to text. */
static int stream_result(ts_localapi_response *r, char *text, size_t size)
{
    int result = r->error == TS_LOCALAPI_OK ? r->status : -(int)r->error;

    if (text != NULL && size > 0) {
        size_t n = r->body != NULL ? strcspn(r->body, "\n") : 0;
        if (n >= size)
            n = size - 1;
        memcpy(text, r->body != NULL ? r->body : "", n);
        text[n] = '\0';
    }
    ts_localapi_response_free(r);
    return result;
}

/* Sends a file, waiting up to answer_ms for the answer once it's sent (0: as long as it takes). */
static int put_file_answer(const fake_daemon *fake, const char *id, const char *name,
                           body_reader *body, int cancel_fd, int idle_ms, int answer_ms,
                           progress_log *log, char *text, size_t size)
{
    char *path = ts_taildrop_put_path(id, name);
    ts_localapi_stream s = {
        .read = read_body,
        .read_data = body,
        .body_len = body->n,
        .response_fd = -1,
        .cancel_fd = cancel_fd,
        .idle_timeout_ms = idle_ms,
        .answer_timeout_ms = answer_ms,
        .progress = on_progress,
        .progress_data = log,
    };
    ts_localapi_response r;

    CHECK(path != NULL);
    if (path == NULL)
        return 0;
    ts_localapi_request_stream(&fake->addr, "PUT", path, &s, TS_LOCALAPI_MAX_RESPONSE, &r);
    free(path);
    return stream_result(&r, text, size);
}

static int put_file(const fake_daemon *fake, const char *id, const char *name, body_reader *body,
                    int cancel_fd, int idle_ms, progress_log *log, char *text, size_t size)
{
    return put_file_answer(fake, id, name, body, cancel_fd, idle_ms, idle_ms, log, text, size);
}

/* The i-th file the fake was sent: its peer, name, size and Adler-32. */
static bool sent_file(const fake_daemon *fake, size_t i, char *peer, char *name, int64_t *size,
                      int64_t *adler, size_t *count)
{
    char *body = NULL;
    ts_json_doc doc;
    bool ok = false;

    peer[0] = name[0] = '\0';
    *size = *adler = -1;
    *count = 0;
    if (fake_control_body(fake, "GET", "/fake/sent", NULL, &body) != 200 || body == NULL ||
        ts_json_parse(&doc, body, strlen(body)) != TS_JSON_OK) {
        free(body);
        return false;
    }
    *count = ts_json_count(&doc, 0);
    if (i < *count) {
        size_t item = ts_json_first(&doc, 0);
        char *s;
        for (size_t k = 0; k < i; k++)
            item = ts_json_skip(&doc, item);
        s = ts_json_get_string(&doc, ts_json_object_get(&doc, item, "peer"));
        snprintf(peer, 64, "%s", s != NULL ? s : "");
        free(s);
        s = ts_json_get_string(&doc, ts_json_object_get(&doc, item, "name"));
        snprintf(name, 256, "%s", s != NULL ? s : "");
        free(s);
        ok = ts_json_get_int64(&doc, ts_json_object_get(&doc, item, "size"), size) &&
             ts_json_get_int64(&doc, ts_json_object_get(&doc, item, "adler32"), adler);
    }
    ts_json_free(&doc);
    free(body);
    return ok;
}

static const ts_peer *find(const ts_status *s, const char *id)
{
    return ts_status_find_peer(s, id);
}

static ts_taildrop_target target_of(const fake_daemon *fake, const char *id)
{
    ts_status s;
    ts_taildrop_target target = (ts_taildrop_target)-1;

    if (fetch_status(fake, &s)) {
        if (find(&s, id) != NULL)
            target = find(&s, id)->taildrop_target;
        ts_status_clear(&s);
    }
    return target;
}

static void test_taildrop_targets(const fake_daemon *fake)
{
    scenario(fake, "{}");
    CHECK(target_of(fake, "nLaptop2CNTRL") == TS_TAILDROP_AVAILABLE);
    CHECK(target_of(fake, "nExit3CNTRL") == TS_TAILDROP_AVAILABLE);
    CHECK(target_of(fake, "nBackup4CNTRL") == TS_TAILDROP_OFFLINE);
    CHECK(target_of(fake, "nRouter5CNTRL") == TS_TAILDROP_OTHER_USER);
    scenario(fake, "{\"report_targets\":false}");
    CHECK(target_of(fake, "nLaptop2CNTRL") == TS_TAILDROP_UNKNOWN);
    scenario(fake, "{\"taildrop\":false}");
    CHECK(target_of(fake, "nLaptop2CNTRL") == TS_TAILDROP_MISSING_CAP);
    scenario(fake, "{\"state\":\"stopped\"}");
    CHECK(target_of(fake, "nLaptop2CNTRL") == TS_TAILDROP_NOT_RUNNING);
}

/* Where ssh goes for the device id, as the fake's status and prefs have it (ts_ssh_host): malloc'd,
 * or NULL for nowhere. */
static char *ssh_host_of(const fake_daemon *fake, const char *id)
{
    ts_status s;
    ts_prefs prefs;
    char *host = NULL;

    if (!fetch_status(fake, &s))
        return NULL;
    if (fetch_prefs(fake, &prefs)) {
        const ts_peer *p = ts_status_find_peer(&s, id);
        const char *found = p != NULL ? ts_ssh_host(&s, &prefs, p) : NULL;

        host = found != NULL ? strdup(found) : NULL;
        ts_prefs_clear(&prefs);
    }
    ts_status_clear(&s);
    return host;
}

static void check_ssh_host(const fake_daemon *fake, const char *id, const char *want)
{
    char *host = ssh_host_of(fake, id);

    if (want == NULL)
        CHECK(host == NULL);
    else
        CHECK_STR(host, want);
    free(host);
}

/*
 * The devices that offer SSH, as the fake's status lists their host keys, as tailscaled's does for
 * the devices that run Tailscale SSH: the Linux servers, the offline one too, at their MagicDNS
 * names; at their addresses without Tailscale DNS, or MagicDNS; and a device that starts running
 * it, or stops, as the fake makes them.
 */
static void test_ssh_devices(const fake_daemon *fake)
{
    scenario(fake, "{}");
    check_ssh_host(fake, "nExit3CNTRL", "exit-amsterdam.example-tailnet.ts.net");
    check_ssh_host(fake, "nBackup4CNTRL", "backup-exit.example-tailnet.ts.net");
    check_ssh_host(fake, "nRouter5CNTRL", "home-router.example-tailnet.ts.net");
    check_ssh_host(fake, "nLaptop2CNTRL", NULL);
    check_ssh_host(fake, "nPhone6CNTRL", NULL);
    check_ssh_host(fake, "nCafe7CNTRL", NULL);
    CHECK(edit(fake, ts_prefs_edit_flag(TS_PREF_CORP_DNS, false), NULL));
    check_ssh_host(fake, "nRouter5CNTRL", "100.100.5.5");
    check_ssh_host(fake, "nBackup4CNTRL", "100.100.4.4");
    check_ssh_host(fake, "nLaptop2CNTRL", NULL);
    scenario(fake, "{\"magic_dns\":false}");
    check_ssh_host(fake, "nExit3CNTRL", "100.100.3.3");
    scenario(fake, "{}");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\":\"nLaptop2CNTRL\",\"ssh\":true}") == 200);
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\":\"nRouter5CNTRL\",\"ssh\":false}") == 200);
    check_ssh_host(fake, "nLaptop2CNTRL", "laptop.example-tailnet.ts.net");
    check_ssh_host(fake, "nRouter5CNTRL", NULL);
    check_ssh_host(fake, "nExit3CNTRL", "exit-amsterdam.example-tailnet.ts.net");
    scenario(fake, "{}");
    check_ssh_host(fake, "nRouter5CNTRL", "home-router.example-tailnet.ts.net");
    check_ssh_host(fake, "nLaptop2CNTRL", NULL);
}

/*
 * tailscaled's refusal of a send, as the fake makes it with deny_writes, comes
 * through, though tailscaled, like the fake, then resets the connection for
 * the body it didn't read: of 32 KiB, all sent before the answer as the
 * sockets hold it, and of 32 MiB, whose sending fails.
 */
static void check_refusals(const fake_daemon *fake)
{
    char text[256];
    progress_log log;
    body_reader body;

    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){NULL, 0, 32u << 10};
    CHECK(put_file(fake, "nLaptop2CNTRL", "some.bin", &body, -1, TIMEOUT_MS, &log, text,
                   sizeof text) == 403);
    CHECK_STR(text, "file access denied");
    body = (body_reader){NULL, 0, 32u << 20};
    CHECK(put_file(fake, "nLaptop2CNTRL", "huge.bin", &body, -1, TIMEOUT_MS, &log, text,
                   sizeof text) == 403);
    CHECK_STR(text, "file access denied");
}

static void test_taildrop_send(const fake_daemon *fake)
{
    char text[256], peer[64], name[256];
    progress_log log;
    body_reader body;
    int64_t size, adler;
    size_t count;
    int cancel[2];

    scenario(fake, "{}");
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){"hello", 0, 5};
    CHECK(put_file(fake, "nLaptop2CNTRL", "hello world.txt", &body, -1, TIMEOUT_MS, &log, text,
                   sizeof text) == 200);
    CHECK(log.last == 5 && log.total == 5 && !log.backwards);
    CHECK(sent_file(fake, 0, peer, name, &size, &adler, &count) && count == 1);
    CHECK_STR(peer, "nLaptop2CNTRL");
    CHECK_STR(name, "hello world.txt");
    CHECK(size == 5);

    /* A megabyte goes in pieces, each counted. */
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){NULL, 0, 1u << 20};
    CHECK(put_file(fake, "nExit3CNTRL", "big.bin", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          200);
    CHECK(log.last == (1u << 20) && log.calls >= 16 && !log.backwards);
    CHECK(log.total == (1u << 20) && !log.total_changed);
    CHECK(sent_file(fake, 1, peer, name, &size, &adler, &count) && count == 2);
    CHECK_STR(name, "big.bin");
    CHECK(size == (1 << 20) && adler == (int64_t)pattern_adler32(1u << 20));

    /* What tailscaled refuses, answering before it reads the body. */
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){"x", 0, 1};
    CHECK(put_file(fake, "nRouter5CNTRL", "a.txt", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          404);
    CHECK_STR(text, "node not found");
    /* An offline device of this user's is tried, and its proxy answers 502. */
    body = (body_reader){"x", 0, 1};
    CHECK(put_file(fake, "nBackup4CNTRL", "a.txt", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          502);
    CHECK_STR(text, "");
    body = (body_reader){"x", 0, 1};
    CHECK(put_file(fake, "nLaptop2CNTRL", "a:b", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          400);
    CHECK_STR(text, "invalid filename");
    /* The receiver keeps it as NAME.nSelf1CNTRL.partial, 255 bytes at most. */
    {
        char long_name[300];
        char *sent;

        memset(long_name, 'n', 236);
        long_name[236] = '\0';
        body = (body_reader){"x", 0, 1};
        CHECK(put_file(fake, "nLaptop2CNTRL", long_name, &body, -1, TIMEOUT_MS, &log, text,
                       sizeof text) == 400);
        CHECK_STR(text, "invalid filename");
        sent = ts_taildrop_send_name(long_name, "nSelf1CNTRL", false);
        CHECK(sent != NULL && strlen(sent) == 235);
        body = (body_reader){"x", 0, 1};
        CHECK(sent != NULL && put_file(fake, "nLaptop2CNTRL", sent, &body, -1, TIMEOUT_MS, &log,
                                       text, sizeof text) == 200);
        free(sent);
    }
    scenario(fake, "{\"state\":\"stopped\"}");
    body = (body_reader){"x", 0, 1};
    CHECK(put_file(fake, "nLaptop2CNTRL", "a.txt", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          500);
    CHECK_STR(text, "not connected to the tailnet");
    scenario(fake, "{\"taildrop\":false}");
    body = (body_reader){"x", 0, 1};
    CHECK(put_file(fake, "nLaptop2CNTRL", "a.txt", &body, -1, TIMEOUT_MS, &log, text, sizeof text) ==
          500);
    CHECK_STR(text, "file sharing not enabled by Tailscale admin");
    /* Refusals, answered once a body the sockets hold is all sent; one without
     * a length ends at the reset, as it's whole. */
    scenario(fake, "{\"deny_writes\":true,\"refuse_delay\":0.2}");
    check_refusals(fake);
    scenario(fake, "{\"deny_writes\":true,\"refuse_delay\":0.2,\"chunked\":true}");
    check_refusals(fake);

    /* Cancelled on the way. */
    scenario(fake, "{\"put_delay\":0.05}");
    CHECK(pipe(cancel) == 0);
    memset(&log, 0, sizeof log);
    log.cancel_fd = cancel[1];
    log.cancel_at = 128u << 10;
    body = (body_reader){NULL, 0, 8u << 20};
    CHECK(put_file(fake, "nLaptop2CNTRL", "cancelled.bin", &body, cancel[0], TIMEOUT_MS, &log,
                   text, sizeof text) == -(int)TS_LOCALAPI_ERR_CANCELLED);
    CHECK(log.last < (8u << 20));
    close(cancel[0]);
    close(cancel[1]);

    /* Cancelled while the device takes none of it: the fake reads none of the
     * body for a second, then refuses it; the cancel, which comes while the
     * sockets are full, ends the wait for room at once. */
    scenario(fake, "{\"deny_writes\":true,\"refuse_delay\":1}");
    CHECK(pipe(cancel) == 0);
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){NULL, 0, 32u << 20};
    cancel_after(cancel[1], 200);
    CHECK(put_file(fake, "nLaptop2CNTRL", "stuck.bin", &body, cancel[0], TIMEOUT_MS, &log, text,
                   sizeof text) == -(int)TS_LOCALAPI_ERR_CANCELLED);
    alarm_cancel_fd = -1;
    close(cancel[0]);
    close(cancel[1]);

    /* Once the body is sent, the answer may take longer than the idle timeout, as
     * the device compares the file; a limit for it still applies, and a cancel. */
    scenario(fake, "{\"answer_delay\":1}");
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){"late", 0, 4};
    CHECK(put_file_answer(fake, "nLaptop2CNTRL", "late.txt", &body, -1, 300, 0, &log, text,
                          sizeof text) == 200);
    body = (body_reader){"late", 0, 4};
    CHECK(put_file_answer(fake, "nLaptop2CNTRL", "later.txt", &body, -1, 300, 300, &log, text,
                          sizeof text) == -(int)TS_LOCALAPI_ERR_TIMEOUT);
    CHECK(pipe(cancel) == 0);
    memset(&log, 0, sizeof log);
    log.cancel_fd = cancel[1];
    log.cancel_at = 4;
    body = (body_reader){"late", 0, 4};
    CHECK(put_file_answer(fake, "nLaptop2CNTRL", "never.txt", &body, cancel[0], 300, 0, &log, text,
                          sizeof text) == -(int)TS_LOCALAPI_ERR_CANCELLED);
    close(cancel[0]);
    close(cancel[1]);

    /* Nothing moves for longer than the idle timeout: the fake reads a piece a second. */
    scenario(fake, "{\"put_delay\":1}");
    memset(&log, 0, sizeof log);
    log.cancel_fd = -1;
    body = (body_reader){NULL, 0, 256u << 10};
    CHECK(put_file(fake, "nLaptop2CNTRL", "slow.bin", &body, -1, 300, &log, text, sizeof text) ==
          -(int)TS_LOCALAPI_ERR_TIMEOUT);
}

static int list_waiting(const fake_daemon *fake, ts_waiting_file **files, size_t *n)
{
    ts_localapi_response r;
    int status;

    *files = NULL;
    *n = 0;
    request(fake, "GET", TS_TAILDROP_FILES_PATH, NULL, &r);
    status = r.error == TS_LOCALAPI_OK ? r.status : -1;
    if (ts_localapi_succeeded(&r))
        CHECK(ts_taildrop_parse_waiting(r.body, r.body_len, files, n));
    ts_localapi_response_free(&r);
    return status;
}

static int file_request(const fake_daemon *fake, const char *method, const char *name, int fd,
                        progress_log *log, char *text, size_t size)
{
    char *path = ts_taildrop_file_path(name);
    ts_localapi_stream s = {
        .response_fd = fd,
        .cancel_fd = -1,
        .idle_timeout_ms = TIMEOUT_MS,
        .answer_timeout_ms = TIMEOUT_MS,
        .progress = on_progress,
        .progress_data = log,
    };
    ts_localapi_response r;

    CHECK(path != NULL);
    if (path == NULL)
        return 0;
    ts_localapi_request_stream(&fake->addr, method, path, &s, TS_LOCALAPI_MAX_RESPONSE, &r);
    free(path);
    return stream_result(&r, text, size);
}

static void test_taildrop_receive(const fake_daemon *fake)
{
    const char *tmp = getenv("TMPDIR");
    char path[256], text[256];
    ts_waiting_file *files;
    progress_log log;
    size_t n;
    int fd;

    scenario(fake, "{\"waiting\":[{\"name\":\"b c.bin\",\"size\":300000},"
                   "{\"name\":\"a.txt\",\"data\":\"hello\"}]}");
    CHECK(list_waiting(fake, &files, &n) == 200 && n == 2);
    if (n == 2) {
        CHECK_STR(files[0].name, "a.txt");
        CHECK(files[0].size == 5);
        CHECK_STR(files[1].name, "b c.bin");
        CHECK(files[1].size == 300000);
    }
    ts_waiting_files_free(files, n);

    snprintf(path, sizeof path, "%s/tailspin-file-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        unsigned char buf[4096];
        uint64_t at = 0;
        bool same = true;
        ssize_t got;

        memset(&log, 0, sizeof log);
        log.cancel_fd = -1;
        CHECK(file_request(fake, "GET", "b c.bin", fd, &log, text, sizeof text) == 200);
        CHECK(log.last == 300000 && log.total == 300000 && !log.backwards && !log.total_changed);
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        while ((got = read(fd, buf, sizeof buf)) > 0) {
            for (ssize_t i = 0; i < got; i++, at++)
                same = same && buf[i] == at % 251;
        }
        CHECK(at == 300000 && same);

        /* An error's body is kept as text, and nothing is written. */
        CHECK(ftruncate(fd, 0) == 0);
        CHECK(file_request(fake, "GET", "missing", fd, &log, text, sizeof text) == 500);
        CHECK_STR(text, "open missing: no such file or directory");
        CHECK(lseek(fd, 0, SEEK_END) == 0);
        close(fd);
        CHECK(unlink(path) == 0);
    }

    CHECK(file_request(fake, "DELETE", "a.txt", -1, &log, text, sizeof text) == 204);
    CHECK(list_waiting(fake, &files, &n) == 200 && n == 1);
    ts_waiting_files_free(files, n);
    /* tailscaled takes a file that's gone as deleted. */
    CHECK(file_request(fake, "DELETE", "a.txt", -1, &log, text, sizeof text) == 204);

    scenario(fake, "{}");
    CHECK(list_waiting(fake, &files, &n) == 200 && n == 0 && files == NULL);
    scenario(fake, "{\"deny_writes\":true}");
    CHECK(list_waiting(fake, &files, &n) == 403);
}

/* ---- The network check ---- */

/* Where the fake's network check servers are, and what they were sent. */
typedef struct {
    uint16_t pxp_port, upnp_port, http_port;
    bool ipv6;
    int64_t stun_requests, bad_requests;
    size_t http_requests;
    char **router_handled; /* each request the router has dealt with, as "nat_pmp 41234" */
    size_t n_router_handled;
    char *challenge; /* the first captive portal request's X-Tailscale-Challenge */
    char *pcp_client;
} netcheck_fake;

static bool fake_netcheck(const fake_daemon *fake, netcheck_fake *out)
{
    char *body = NULL;
    ts_json_doc doc;
    bool ok = false;

    memset(out, 0, sizeof *out);
    if (fake_control_body(fake, "GET", "/fake/netcheck", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        size_t requests = ts_json_object_get(&doc, 0, "http_requests");
        out->pxp_port = (uint16_t)ts_field_int64(&doc, 0, "pxp_port");
        out->upnp_port = (uint16_t)ts_field_int64(&doc, 0, "upnp_port");
        out->http_port = (uint16_t)ts_field_int64(&doc, 0, "http_port");
        out->ipv6 = ts_field_bool(&doc, 0, "ipv6");
        out->stun_requests = ts_field_int64(&doc, 0, "stun_requests");
        out->bad_requests = ts_field_int64(&doc, 0, "bad_requests");
        out->http_requests = ts_json_count(&doc, requests);
        ok = ts_field_strings(&doc, 0, "router_handled", &out->router_handled, &out->n_router_handled);
        ok = ok && ts_field_string(&doc, 0, "pcp_client", &out->pcp_client);
        if (out->http_requests > 0)
            ok = ok && ts_field_string(&doc, ts_json_first(&doc, requests), "challenge", &out->challenge);
        ts_json_free(&doc);
    }
    free(body);
    return ok;
}

static void netcheck_fake_clear(netcheck_fake *f)
{
    free(f->challenge);
    free(f->pcp_client);
    ts_strings_free(f->router_handled, f->n_router_handled);
}

/* When the last check run began: no later than its own start. */
static int64_t netcheck_began_us;

/* How a check asks the fake's router about port mapping. */
typedef enum {
    ROUTER_UNASKED, /* not at all, as where no router is found */
    ROUTER_ASKED,   /* as the check does, which counts the answers that come in its 250 ms */
    ROUTER_AWAITED, /* so, with the check's first wait held till the router has dealt with each request */
} router_ask;

static const fake_daemon *router_fake;

/* Checks the network against the fake's DERP map, its router and its HTTP server: never this
 * machine's; the system's IP versions as system_v4 and system_v6 say, unknown to look; asking the
 * router as router says. */
static ts_netcheck_error run_netcheck_with(const fake_daemon *fake, int cancel_fd, ts_found system_v4,
                                           ts_found system_v6, router_ask router, ts_netcheck_report *report)
{
    ts_localapi_response r;
    ts_derp_map map;
    ts_netcheck_options o;
    ts_netcheck_error err;

    memset(&map, 0, sizeof map);
    request(fake, "GET", TS_DERP_MAP_PATH, NULL, &r);
    CHECK(ts_localapi_succeeded(&r) && ts_derp_map_parse(r.body, r.body_len, &map));
    ts_localapi_response_free(&r);
    CHECK(fake_netcheck_options(fake, &o));
    o.system_v4 = system_v4;
    o.system_v6 = system_v6;
    o.no_router = router == ROUTER_UNASKED;
    router_fake = router == ROUTER_AWAITED ? fake : NULL;
    netcheck_began_us = now_us();
    err = ts_netcheck_run(&map, &o, cancel_fd, report);
    router_fake = NULL;
    ts_derp_map_clear(&map);
    return err;
}

static ts_netcheck_error run_netcheck_as(const fake_daemon *fake, int cancel_fd, ts_found system_v4,
                                         ts_found system_v6, ts_netcheck_report *report)
{
    return run_netcheck_with(fake, cancel_fd, system_v4, system_v6, ROUTER_ASKED, report);
}

static ts_netcheck_error run_netcheck(const fake_daemon *fake, int cancel_fd, ts_netcheck_report *report)
{
    return run_netcheck_as(fake, cancel_fd, TS_FOUND_UNKNOWN, TS_FOUND_UNKNOWN, report);
}

/* A check whose test needs the router's answers, or the record of its requests: as run_netcheck,
 * but waiting for the router. */
static ts_netcheck_error run_netcheck_awaiting_router(const fake_daemon *fake, ts_netcheck_report *report)
{
    return run_netcheck_with(fake, -1, TS_FOUND_UNKNOWN, TS_FOUND_UNKNOWN, ROUTER_AWAITED, report);
}

static const ts_netcheck_latency *latency_of(const ts_netcheck_report *r, int64_t id)
{
    for (size_t i = 0; i < r->n_latencies; i++) {
        if (r->latencies[i].region_id == id)
            return &r->latencies[i];
    }
    return NULL;
}

/* A captive portal check's result, run with two regions answering at once and a third late. */
static ts_found captive_check(const fake_daemon *fake, const char *mode)
{
    char json[512];
    ts_netcheck_report report;
    ts_found found = TS_FOUND_UNKNOWN;
    netcheck_fake where;

    snprintf(json, sizeof json,
             "{\"netcheck\":{\"captive\":\"%s\",\"regions\":["
             "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.005},"
             "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"delay\":0.01},"
             "{\"id\":3,\"code\":\"syd\",\"name\":\"Sydney\",\"delay\":0.3}]}}",
             mode);
    scenario(fake, json);
    if (run_netcheck(fake, -1, &report) == TS_NETCHECK_OK) {
        found = report.captive_portal;
        CHECK(report.udp && report.n_latencies == 3 && latency_of(&report, 3) != NULL &&
              latency_of(&report, 3)->latency_us >= 300000);
        ts_netcheck_report_clear(&report);
    }
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests >= 1);
    netcheck_fake_clear(&where);
    return found;
}

/*
 * poll, which this test is linked with wrapped: the C library's, but that, once armed by the test
 * below, it makes the network check's cancel fd readable just as tcp_start looks at it; and once
 * armed with router_fake, it holds the check's first wait for the router. Only
 * tcp_start polls the cancel fd alone, without a timeout, right after the main loop's own such
 * poll, with no poll of the sockets between: that second poll in a row gets the byte first.
 */
int __real_poll(struct pollfd *fds, nfds_t n, int timeout);
int __wrap_poll(struct pollfd *fds, nfds_t n, int timeout);

static int cancel_read = -1, cancel_write = -1;
static bool cancel_polled_last, cancel_written;

/*
 * Armed with the fake, the next poll that waits, the network check main loop's first, is held till
 * the fake's router has dealt with, read and answered if it answers, each of the check's requests:
 * NAT-PMP's, PCP's, and UPnP's discovery at the router and at the group. They're told from an
 * earlier check's, which the fake may read late, by the port they came from, one of the polled
 * sockets'. It asks for 2 s at most. That poll asks for the router's socket already, as the check's
 * 250 ms for the router were still to come as it began, so the check reads the answers however late
 * the fake sent them.
 */
#define ROUTER_REQUESTS 4

/* Whether the fake's router has dealt with all the check's requests, from a port in ports. */
static bool router_done(const fake_daemon *fake, const uint16_t *ports, size_t n_ports)
{
    netcheck_fake where;
    bool done = false;

    if (fake_netcheck(fake, &where)) {
        for (size_t p = 0; p < n_ports && !done; p++) {
            size_t n = 0;
            for (size_t i = 0; i < where.n_router_handled; i++) {
                const char *port = strrchr(where.router_handled[i], ' ');
                n += port != NULL && strtol(port + 1, NULL, 10) == ports[p];
            }
            done = n >= ROUTER_REQUESTS;
        }
    }
    netcheck_fake_clear(&where);
    return done;
}

static void wait_for_router(const fake_daemon *fake, const struct pollfd *fds, nfds_t n)
{
    const struct timespec pause = {0, 5000000};
    int64_t until = now_ms() + 2000;
    uint16_t ports[8];
    size_t n_ports = 0;

    for (nfds_t i = 0; i < n && n_ports < sizeof ports / sizeof ports[0]; i++) {
        struct sockaddr_storage at;
        socklen_t len = sizeof at;
        int type = 0;
        socklen_t type_len = sizeof type;

        if (getsockopt(fds[i].fd, SOL_SOCKET, SO_TYPE, &type, &type_len) == 0 && type == SOCK_DGRAM &&
            getsockname(fds[i].fd, (struct sockaddr *)&at, &len) == 0 && at.ss_family == AF_INET)
            ports[n_ports++] = ntohs(((const struct sockaddr_in *)&at)->sin_port);
    }
    while (!router_done(fake, ports, n_ports) && now_ms() < until)
        nanosleep(&pause, NULL);
}

int __wrap_poll(struct pollfd *fds, nfds_t n, int timeout)
{
    bool cancel_poll = cancel_read >= 0 && n == 1 && timeout == 0 && fds[0].fd == cancel_read;

    if (router_fake != NULL && timeout != 0) {
        const fake_daemon *fake = router_fake;

        router_fake = NULL; /* once, and not for the fake's own requests */
        wait_for_router(fake, fds, n);
    }

    if (cancel_poll && cancel_polled_last && !cancel_written) {
        char b = 'x';
        cancel_written = write(cancel_write, &b, 1) == 1;
    }
    if (cancel_read >= 0)
        cancel_polled_last = cancel_poll;
    return __real_poll(fds, n, timeout);
}

/*
 * A cancel that comes as the check, with no STUN answer by its 3 s, turns to TCP: tcp_start sees
 * it and opens nothing, and nothing else is left to wait for, yet the check ends cancelled, with
 * the report cleared, as when the main loop sees it. Its STUN server is a socket that never
 * answers; it has no server for plain HTTP, and asks no router.
 */
static void test_netcheck_cancel_in_tcp_start(void)
{
    int pipefd[2] = {-1, -1};
    int stun = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t at_len = sizeof at;
    char host[] = "local", v4[] = "127.0.0.1", v6[] = "none", test_ip[] = "";
    char code[] = "loc", name[] = "Local";
    ts_derp_node node = {.host_name = host, .ipv4 = v4, .ipv6 = v6, .stun_test_ip = test_ip};
    ts_derp_region region = {.id = 1, .code = code, .name = name, .nodes = &node, .n_nodes = 1};
    ts_derp_map map = {.regions = &region, .n_regions = 1};
    ts_netcheck_options options = {
        .system_v4 = TS_FOUND_YES, .system_v6 = TS_FOUND_NO, .no_router = true};
    ts_netcheck_report report;
    ts_netcheck_error result;

    CHECK(stun >= 0 && pipe(pipefd) == 0);
    CHECK(bind(stun, (struct sockaddr *)&at, sizeof at) == 0 &&
          getsockname(stun, (struct sockaddr *)&at, &at_len) == 0);
    node.stun_port = ntohs(at.sin_port);
    cancel_read = pipefd[0];
    cancel_write = pipefd[1];
    cancel_polled_last = cancel_written = false;
    result = ts_netcheck_run(&map, &options, pipefd[0], &report);
    cancel_read = cancel_write = -1;
    CHECK(cancel_written); /* tcp_start was reached, and saw the cancel */
    CHECK(result == TS_NETCHECK_CANCELLED);
    CHECK(report.n_latencies == 0 && report.latencies == NULL && !report.over_tcp);
    if (result == TS_NETCHECK_OK)
        ts_netcheck_report_clear(&report);
    close(pipefd[0]);
    close(pipefd[1]);
    close(stun);
}

static void test_netcheck(const fake_daemon *fake)
{
    ts_netcheck_report report;
    netcheck_fake where;
    const ts_netcheck_latency *fra, *lhr;
    int64_t t0, took_us;
    int cancel[2];
    char json[1024];

    /* Four regions answering, the router answering NAT-PMP and UPnP. A latency is a round trip the
     * fake makes as long as its region's delay at least, and the check's time at most: load may
     * lengthen it, and so order the nearest regions otherwise, or bring a region's answer over one
     * IP version after the check, which needs it no longer, has ended. */
    scenario(fake, "{}");
    t0 = now_ms();
    CHECK(run_netcheck_awaiting_router(fake, &report) == TS_NETCHECK_OK);
    took_us = now_us() - netcheck_began_us;
    CHECK(now_ms() - t0 < 2000);
    CHECK(report.udp && report.stun_sent && report.ipv4 && !report.over_tcp);
    CHECK_STR(report.global_v4, "203.0.113.10:41641");
    CHECK(report.mapping_varies_by_dest_ip == TS_FOUND_NO);
    CHECK(report.nat_pmp == TS_FOUND_YES && report.upnp == TS_FOUND_YES && report.pcp == TS_FOUND_NO);
    CHECK(report.captive_portal == TS_FOUND_UNKNOWN); /* three regions answered first */
    CHECK(report.n_latencies == 4);
    if (report.n_latencies == 4) {
        static const int64_t delays_ms[] = {12, 21, 83, 161}; /* regions 1 to 4's */
        CHECK(report.preferred_region == report.latencies[0].region_id); /* the nearest */
        for (size_t i = 0; i < 4; i++) {
            const ts_netcheck_latency *lat = latency_of(&report, (int64_t)i + 1);
            CHECK(lat != NULL && lat->latency_us >= delays_ms[i] * 1000 && lat->latency_us < took_us &&
                  (lat->latency_us == lat->v4_us || lat->latency_us == lat->v6_us) &&
                  (lat->v4_us == -1 || lat->v4_us >= lat->latency_us) &&
                  (lat->v6_us == -1 || lat->v6_us >= lat->latency_us));
            if (i > 0) /* shortest first */
                CHECK(report.latencies[i - 1].latency_us <= report.latencies[i].latency_us);
        }
    }
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.bad_requests == 0 && where.stun_requests >= 4);
    CHECK_STR(where.pcp_client, "::ffff:127.0.0.1");
    CHECK(report.os_has_ipv6 == where.ipv6); /* an IPv6 socket binds to ::1, as the fake's does */
    if (where.ipv6) { /* loopback has IPv6 here */
        CHECK(report.ipv6);
        CHECK_STR(report.global_v6, "[2001:db8::10]:41641");
        /* a region's, not the nearest's alone, whose answer over IPv6 load may bring too late */
        bool v6_measured = false;
        for (size_t i = 0; i < report.n_latencies; i++)
            v6_measured = v6_measured || report.latencies[i].v6_us >= 0;
        CHECK(report.n_latencies == 4 && v6_measured);
    } else {
        CHECK(!report.ipv6 && report.global_v6[0] == '\0');
    }
    netcheck_fake_clear(&where);
    ts_netcheck_report_clear(&report);

    /* London's STUN server sees this device at another port: the mapping varies by destination.
     * Scores scale latencies: Frankfurt's 5 makes London preferred, while Frankfurt stays first,
     * unless load lengthens London's round trip fivefold, or Frankfurt's past London's. Frankfurt's
     * first two requests are lost: the third, 200 ms in, gets there, its round trip counted from it. */
    scenario(fake, "{\"netcheck\":{\"pcp\":true,\"upnp\":false,\"pmp\":false,\"scores\":{\"1\":5},\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.01,\"drop\":2},"
                   "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"delay\":0.03,"
                   "\"mapped\":\"203.0.113.10:50000\",\"answer\":\"mapped\"}]}}");
    CHECK(run_netcheck_awaiting_router(fake, &report) == TS_NETCHECK_OK);
    took_us = now_us() - netcheck_began_us;
    CHECK(report.mapping_varies_by_dest_ip == TS_FOUND_YES);
    fra = latency_of(&report, 1);
    lhr = latency_of(&report, 2);
    CHECK(report.n_latencies == 2 && fra != NULL && lhr != NULL);
    if (report.n_latencies == 2 && fra != NULL && lhr != NULL) {
        CHECK(report.latencies[0].latency_us <= report.latencies[1].latency_us);
        CHECK(report.preferred_region == (fra->latency_us * 5 <= lhr->latency_us ? 1 : 2));
        CHECK(fra->latency_us >= 10000 && fra->latency_us <= took_us - 200000);
        CHECK(lhr->latency_us >= 30000);
    }
    CHECK(report.pcp == TS_FOUND_YES && report.nat_pmp == TS_FOUND_NO && report.upnp == TS_FOUND_NO);
    CHECK(report.captive_portal == TS_FOUND_NO); /* one region had answered 200 ms in */
    ts_netcheck_report_clear(&report);

    /* Answers that aren't successes, or don't parse, count as none: their regions are last, unmeasured,
     * after three seconds; with fewer than three answering, the captive portal check runs. An avoided
     * region is measured; one not to be measured isn't listed. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":5,\"code\":\"a\",\"name\":\"A\",\"delay\":0.02,\"avoid\":true},"
                   "{\"id\":6,\"code\":\"b\",\"name\":\"B\",\"answer\":\"error\",\"answer6\":\"error\"},"
                   "{\"id\":7,\"code\":\"c\",\"name\":\"C\",\"answer\":\"garbage\",\"answer6\":\"garbage\"},"
                   "{\"id\":8,\"code\":\"d\",\"name\":\"D\",\"no_measure\":true},"
                   "{\"id\":9,\"code\":\"e\",\"name\":\"E\",\"delay\":0.01}]}}");
    t0 = now_ms();
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(now_ms() - t0 >= 2900 && now_ms() - t0 < 4500);
    CHECK(report.udp && report.n_latencies == 4);
    if (report.n_latencies == 4) {
        /* E's and A's first, nearest first, as load may make A's; the nearest preferred */
        int64_t first = report.latencies[0].region_id, second = report.latencies[1].region_id;
        CHECK(((first == 9 && second == 5) || (first == 5 && second == 9)) &&
              report.latencies[0].latency_us <= report.latencies[1].latency_us &&
              latency_of(&report, 9)->latency_us >= 10000 && latency_of(&report, 5)->latency_us >= 20000);
        CHECK(report.preferred_region == first);
        CHECK(report.latencies[2].region_id == 6 && report.latencies[2].latency_us == -1 &&
              report.latencies[2].v4_us == -1 && report.latencies[2].v6_us == -1);
        CHECK(report.latencies[3].region_id == 7 && report.latencies[3].latency_us == -1);
    }
    CHECK(latency_of(&report, 8) == NULL);
    CHECK(report.captive_portal == TS_FOUND_NO); /* the fake answers as a DERP server does */
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 3); /* B's, C's and E's servers: not A's, avoided, nor D's, not measured */
    if (where.challenge != NULL) {
        char want[64];
        snprintf(want, sizeof want, "ts_127.0.0.1:%u", (unsigned)where.http_port);
        CHECK_STR(where.challenge, want);
    }
    netcheck_fake_clear(&where);

    /* Six regions, none answering 200 ms in: the captive portal check asks five of their servers. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"a\",\"name\":\"A\",\"delay\":0.4},"
                   "{\"id\":2,\"code\":\"b\",\"name\":\"B\",\"delay\":0.4},"
                   "{\"id\":3,\"code\":\"c\",\"name\":\"C\",\"delay\":0.4},"
                   "{\"id\":4,\"code\":\"d\",\"name\":\"D\",\"delay\":0.4},"
                   "{\"id\":5,\"code\":\"e\",\"name\":\"E\",\"delay\":0.4},"
                   "{\"id\":6,\"code\":\"f\",\"name\":\"F\",\"delay\":0.4}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.udp && report.n_latencies == 6 && report.captive_portal == TS_FOUND_NO);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 5);
    netcheck_fake_clear(&where);

    /* A region measured over IPv4, while another answered over IPv6, gets no more IPv6 requests,
     * as tailscale's would-it-help rule has it: its silence over IPv6 doesn't hold the check up. */
    CHECK(fake_netcheck(fake, &where));
    if (where.ipv6) {
        scenario(fake, "{\"netcheck\":{\"regions\":["
                       "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.01,\"answer6\":\"none\"},"
                       "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"delay\":0.02}]}}");
        t0 = now_ms();
        CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
        CHECK(now_ms() - t0 < 1500);
        CHECK(report.ipv6 && report.n_latencies == 2 && latency_of(&report, 1) != NULL &&
              latency_of(&report, 1)->v4_us >= 0 && latency_of(&report, 1)->v6_us == -1);
        ts_netcheck_report_clear(&report);

        /* And over IPv4: a region measured over IPv6 still gets IPv4 requests while whether the
         * mapping varies is unknown, so London's second, its first lost, tells it; then none, so
         * Sydney's silence over IPv4 doesn't hold the check up either. */
        scenario(fake, "{\"netcheck\":{\"regions\":["
                       "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\"},"
                       "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"drop4\":1},"
                       "{\"id\":3,\"code\":\"syd\",\"name\":\"Sydney\",\"answer\":\"none\"}]}}");
        t0 = now_ms();
        CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
        CHECK(now_ms() - t0 < 1500);
        CHECK(report.mapping_varies_by_dest_ip == TS_FOUND_NO);
        CHECK(report.n_latencies == 3 && latency_of(&report, 2) != NULL && latency_of(&report, 2)->v4_us >= 0 &&
              latency_of(&report, 3) != NULL && latency_of(&report, 3)->v4_us == -1 &&
              latency_of(&report, 3)->v6_us >= 0);
        ts_netcheck_report_clear(&report);
    }
    netcheck_fake_clear(&where);

    /* Two regions, both answering at once over IPv4 alone: every region has answered, so the
     * captive portal check isn't needed, though fewer than three answered, and asks nothing. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"ipv6\":false},"
                   "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"ipv6\":false}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.udp && report.n_latencies == 2 && report.captive_portal == TS_FOUND_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 0);
    netcheck_fake_clear(&where);

    /* The captive portal check's answers: one not 204, or without the challenge's response, is a
     * captive portal's. */
    CHECK(captive_check(fake, "ok") == TS_FOUND_NO);
    CHECK(captive_check(fake, "portal") == TS_FOUND_YES);
    CHECK(captive_check(fake, "no_header") == TS_FOUND_YES);
    /* Read leniently, as Go's HTTP client reads them: lines ended by line feeds alone, a header's
     * name in any case, and a redirect told by its status line however long its head. */
    CHECK(captive_check(fake, "lf") == TS_FOUND_NO);
    CHECK(captive_check(fake, "lf_redirect") == TS_FOUND_YES);
    CHECK(captive_check(fake, "redirect_big") == TS_FOUND_YES);
    CHECK(captive_check(fake, "two_headers") == TS_FOUND_YES); /* the first counts, as Go's Header.Get has it */

    /* No server answers plain HTTP: the captive portal check asks none, and finds nothing either
     * way: unknown. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.3,\"can_port80\":false}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.udp && report.captive_portal == TS_FOUND_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 0);
    netcheck_fake_clear(&where);

    /* A STUN server alone, though the map says it answers plain HTTP, is asked nothing over TCP:
     * the captive portal check asks no server, and finds nothing either way. */
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                   "\"delay\":0.3,\"stun_only\":true}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.udp && report.captive_portal == TS_FOUND_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 0);
    netcheck_fake_clear(&where);

    /* A server named without addresses isn't looked up by the check, its caller's job: nothing goes
     * to it, and the check ends at once. */
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                   "\"hostname\":\"localhost\",\"addresses\":false}]}}");
    t0 = now_ms();
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(now_ms() - t0 < 1500);
    CHECK(!report.udp && !report.stun_sent && report.n_latencies == 1 && report.latencies[0].latency_us == -1);
    CHECK(report.captive_portal == TS_FOUND_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.stun_requests == 0 && where.http_requests == 0);
    netcheck_fake_clear(&where);

    /* UDP blocked: no STUN answer, so latencies are measured over TCP, each region's the round trip
     * of a request for /generate_204 to its server, from the request to the answer's first byte,
     * counted as the server answered the challenge; the nearest preferred. And the answer read
     * leniently, its lines ended by line feeds alone and its header's name in lower case. */
    for (int m = 0; m < 2; m++) {
        snprintf(json, sizeof json,
                 "{\"netcheck\":{\"captive\":\"%s\",\"http_delay\":0.1,\"regions\":["
                 "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"},"
                 "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\",\"answer6\":\"none\"}]}}",
                 m == 0 ? "ok" : "lf");
        scenario(fake, json);
        CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
        CHECK(!report.udp && report.stun_sent && !report.ipv4 && !report.ipv6 && report.over_tcp);
        CHECK(report.global_v4[0] == '\0' && report.mapping_varies_by_dest_ip == TS_FOUND_UNKNOWN);
        CHECK(report.n_latencies == 2);
        for (size_t i = 0; i < report.n_latencies; i++) {
            CHECK(report.latencies[i].latency_us >= 100000 && report.latencies[i].latency_us < 2000000);
            CHECK(!report.latencies[i].by_connect && report.latencies[i].v4_us == -1);
        }
        CHECK(report.preferred_region == report.latencies[0].region_id);
        CHECK(report.captive_portal == TS_FOUND_NO);
        ts_netcheck_report_clear(&report);
        CHECK(fake_netcheck(fake, &where));
        CHECK(where.stun_requests > 0 && where.http_requests >= 4); /* the captive portal check's two too */
        netcheck_fake_clear(&where);
    }

    /* Behind a captive portal, or a box on the way answering HTTP otherwise than the DERP servers
     * would, or without the challenge's response: no request counts, so each region's latency is
     * its connection's alone, marked so, and no region is preferred by it. */
    for (int m = 0; m < 2; m++) {
        snprintf(json, sizeof json,
                 "{\"netcheck\":{\"captive\":\"%s\",\"regions\":["
                 "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"},"
                 "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\",\"answer6\":\"none\"}]}}",
                 m == 0 ? "portal" : "no_header");
        scenario(fake, json);
        CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
        CHECK(!report.udp && report.over_tcp && report.n_latencies == 2);
        for (size_t i = 0; i < report.n_latencies; i++)
            CHECK(report.latencies[i].latency_us >= 0 && report.latencies[i].by_connect);
        CHECK(report.preferred_region == 0);
        CHECK(report.captive_portal == TS_FOUND_YES);
        ts_netcheck_report_clear(&report);
    }

    /* UDP blocked, Frankfurt avoided: measured over STUN, it would be, but not over TCP, as
     * tailscale's fallback leaves it out; London is the nearest. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\",\"avoid\":true},"
                   "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\",\"answer6\":\"none\"}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.over_tcp && latency_of(&report, 1) != NULL && latency_of(&report, 1)->latency_us == -1);
    CHECK(latency_of(&report, 2) != NULL && latency_of(&report, 2)->latency_us >= 0 && report.preferred_region == 2);
    ts_netcheck_report_clear(&report);

    /* No server answering plain HTTP: the connections' times, marked so, as nothing better can be
     * had; nothing preferred; and no captive portal check. */
    scenario(fake, "{\"netcheck\":{\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\",\"can_port80\":false}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.over_tcp && report.n_latencies == 1 && report.latencies[0].latency_us >= 0 &&
          report.latencies[0].by_connect);
    CHECK(report.preferred_region == 0 && report.captive_portal == TS_FOUND_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.http_requests == 0);
    netcheck_fake_clear(&where);

    /* As on a network with IPv6 alone: a DERP server that takes TCP over IPv6 but not IPv4 is
     * connected to over both at once, and the connection over IPv6 timed. */
    CHECK(fake_netcheck(fake, &where));
    if (where.ipv6) {
        scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                       "\"answer\":\"none\",\"answer6\":\"none\",\"can_port80\":false,\"derp_ipv6_only\":true}]}}");
        CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
        CHECK(report.over_tcp && report.n_latencies == 1 && report.latencies[0].latency_us >= 0 &&
              report.latencies[0].by_connect);
        ts_netcheck_report_clear(&report);
    }
    netcheck_fake_clear(&where);

    /* UDP blocked and the DERP servers refusing TCP: nothing measured, nothing preferred; a
     * captive portal check whose server never answers finds none, in its three seconds; and the
     * latency's request, never answered either, waits out the check's five. */
    scenario(fake, "{\"netcheck\":{\"captive\":\"silent\",\"derp_tcp\":false,\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"}]}}");
    t0 = now_ms();
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(now_ms() - t0 >= 4900 && now_ms() - t0 < 6500);
    CHECK(report.over_tcp && report.n_latencies == 1 && report.latencies[0].latency_us == -1);
    CHECK(report.preferred_region == 0 && report.captive_portal == TS_FOUND_NO);
    ts_netcheck_report_clear(&report);

    /* No region to measure: a map that's null, as before a netmap, or all not to be measured. */
    scenario(fake, "{\"netcheck\":{\"derp_map\":null}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_NO_REGIONS);
    CHECK(report.latencies == NULL && report.n_latencies == 0);
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"x\",\"name\":\"X\",\"no_measure\":true}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_NO_REGIONS);

    /* Cancelled: at once, though regions would take three seconds. */
    snprintf(json, sizeof json, "%s",
             "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"x\",\"name\":\"X\",\"answer\":\"none\"}]}}");
    scenario(fake, json);
    CHECK(pipe(cancel) == 0);
    CHECK(write(cancel[1], "x", 1) == 1);
    t0 = now_ms();
    CHECK(run_netcheck(fake, cancel[0], &report) == TS_NETCHECK_CANCELLED);
    CHECK(now_ms() - t0 < 1000 && report.latencies == NULL);
    close(cancel[0]);
    close(cancel[1]);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.stun_requests == 0 && where.bad_requests == 0 && where.pcp_client != NULL &&
          where.pcp_client[0] == '\0'); /* nothing went out */
    netcheck_fake_clear(&where);

    /* A server that isn't a test's, at 127.0.0.2: probed over a version only where the system has
     * an address of it, as tailscale's plan has it. */
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                   "\"test_node\":false,\"ipv6\":false}]}}");
    CHECK(run_netcheck_as(fake, -1, TS_FOUND_YES, TS_FOUND_NO, &report) == TS_NETCHECK_OK);
    CHECK(report.udp && report.ipv4 && report.n_latencies == 1 && report.latencies[0].v4_us >= 0);
    ts_netcheck_report_clear(&report);
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                   "\"test_node\":false,\"ipv6\":false}]}}");
    CHECK(run_netcheck_as(fake, -1, TS_FOUND_NO, TS_FOUND_NO, &report) == TS_NETCHECK_OK);
    CHECK(!report.udp && report.n_latencies == 1 && report.latencies[0].v4_us == -1);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.stun_requests == 0);
    netcheck_fake_clear(&where);
    if (where.ipv6) { /* and over IPv6, where loopback has it */
        scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                       "\"test_node\":false}]}}");
        CHECK(run_netcheck_as(fake, -1, TS_FOUND_NO, TS_FOUND_YES, &report) == TS_NETCHECK_OK);
        CHECK(report.ipv6 && !report.ipv4 && report.n_latencies == 1 && report.latencies[0].v6_us >= 0 &&
              report.latencies[0].v4_us == -1);
        ts_netcheck_report_clear(&report);
    }

    /* A router answering UPnP's discovery only at the multicast group, here 127.0.0.2: found, as
     * the discovery goes to the group too. */
    scenario(fake, "{\"netcheck\":{\"upnp_group_only\":true}}");
    {
        ts_localapi_response r;
        ts_derp_map map;
        ts_netcheck_options o;

        memset(&map, 0, sizeof map);
        request(fake, "GET", TS_DERP_MAP_PATH, NULL, &r);
        CHECK(ts_localapi_succeeded(&r) && ts_derp_map_parse(r.body, r.body_len, &map));
        ts_localapi_response_free(&r);
        CHECK(fake_netcheck_options(fake, &o));
        CHECK(inet_pton(AF_INET, "127.0.0.2", &o.upnp_group) == 1);
        router_fake = fake;
        CHECK(ts_netcheck_run(&map, &o, -1, &report) == TS_NETCHECK_OK);
        router_fake = NULL;
        CHECK(report.upnp == TS_FOUND_YES && report.nat_pmp == TS_FOUND_YES);
        ts_netcheck_report_clear(&report);
        o.upnp_group.s_addr = o.gateway.s_addr; /* asked at the router alone, it doesn't answer */
        CHECK(ts_netcheck_run(&map, &o, -1, &report) == TS_NETCHECK_OK);
        CHECK(report.upnp == TS_FOUND_NO);
        ts_netcheck_report_clear(&report);
        ts_derp_map_clear(&map);
    }

    /* A router that answers none of them, the fake's: none of the port mapping protocols found,
     * though it was asked. */
    scenario(fake, "{\"netcheck\":{\"pmp\":false,\"pcp\":false,\"upnp\":false}}");
    CHECK(run_netcheck_awaiting_router(fake, &report) == TS_NETCHECK_OK);
    CHECK(report.upnp == TS_FOUND_NO && report.nat_pmp == TS_FOUND_NO && report.pcp == TS_FOUND_NO);
    CHECK(report.udp);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.pcp_client != NULL && where.pcp_client[0] != '\0'); /* PCP's request came */
    netcheck_fake_clear(&where);
}

/* The likely reason a relayed connection has, from a network check against the fake's servers
 * as scenario stages them, its reply having come through DERP, over TCP, asking the fake's router
 * about port mapping as router says; with expect, the explanation it gives is checked too. */
static ts_relay_cause relay_cause(const fake_daemon *fake, const char *scenario_json, router_ask router,
                                  const char *expect)
{
    ts_netcheck_report report;
    ts_relay_cause cause = TS_RELAY_UNKNOWN;

    scenario(fake, scenario_json);
    CHECK(run_netcheck_with(fake, -1, TS_FOUND_UNKNOWN, TS_FOUND_UNKNOWN, router, &report) ==
          TS_NETCHECK_OK);
    if (report.latencies != NULL) {
        cause = ts_relay_cause_of(&report, false);
        ts_netcheck_report_clear(&report);
    }
    if (expect != NULL)
        CHECK_STR(ts_relay_describe(cause)->explanation, expect);
    return cause;
}

/* Two regions, London's STUN server seeing this device at MAPPED, and a router answering ROUTER. */
#define RELAY_SCENARIO(mapped, router)                                                             \
    "{\"netcheck\":{" router ",\"regions\":["                                                   \
    "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.01},"                     \
    "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"delay\":0.02,\"mapped\":\"" mapped "\"}]}}"
#define NO_ROUTER_MAPPING "\"pmp\":false,\"pcp\":false,\"upnp\":false"

/* Each likely reason for a relay, staged with the fake's STUN servers and router as the network
 * check's tests stage them, gives its explanation; and where they don't show one, it says it can't
 * tell. */
static void test_relay_reasons(const fake_daemon *fake)
{
    static const char udp_blocked[] =
        "{\"netcheck\":{\"regions\":["
        "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\",\"answer6\":\"none\"},"
        "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\",\"answer6\":\"none\"}]}}";
    netcheck_fake where;
    ts_netcheck_report report;

    /* No STUN server answers over UDP: blocked. */
    CHECK(relay_cause(fake, udp_blocked, ROUTER_ASKED,
                      "No DERP server answered this device over UDP, which direct connections need.") ==
          TS_RELAY_UDP_BLOCKED);
    /* But a reply that came over UDP, through a peer relay, shows UDP gets out: it can't tell. */
    scenario(fake, udp_blocked);
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(!report.udp && report.stun_sent && ts_relay_cause_of(&report, true) == TS_RELAY_UNKNOWN);
    ts_netcheck_report_clear(&report);
    /* Nor is it blocked where no STUN request went out, as when no server has an address, which the
     * check's caller looks up: it can't tell. */
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\","
                   "\"addresses\":false}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(!report.udp && !report.stun_sent && ts_relay_cause_of(&report, false) == TS_RELAY_UNKNOWN);
    ts_netcheck_report_clear(&report);

    /* London's server sees this device at another port than Frankfurt's, and the router, asked,
     * maps no port: a hard NAT, which may be the router's or a provider's past it. */
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:50000", NO_ROUTER_MAPPING), ROUTER_ASKED,
                      "The DERP servers it talks to see it at different addresses or ports, so other "
                      "devices can't tell where to reach it, and its router offers no port mapping to "
                      "get past that.") ==
          TS_RELAY_HARD_NAT);
    /* And at another address. */
    CHECK(relay_cause(fake, RELAY_SCENARIO("198.51.100.20:41641", NO_ROUTER_MAPPING), ROUTER_ASKED, NULL) ==
          TS_RELAY_HARD_NAT);
    /* Where no router is asked, as where the gateway isn't a private address, a hard NAT still,
     * whose advice isn't the router's, as tailscaled maps no port then either. */
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:50000", NO_ROUTER_MAPPING), ROUTER_UNASKED,
                      "The DERP servers it talks to see it at different addresses or ports, so other "
                      "devices can't tell where to reach it, and no router was found at a private "
                      "address, as a home router's is, the only kind Tailscale maps a port through.") ==
          TS_RELAY_HARD_NAT_UNASKED);
    /* With a router that maps ports, UPnP's, NAT-PMP's or PCP's, tailscaled gets past it: it can't
     * tell. */
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:50000", "\"pmp\":false,\"pcp\":false,\"upnp\":true"),
                      ROUTER_AWAITED, NULL) == TS_RELAY_UNKNOWN);
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:50000", "\"pmp\":true,\"pcp\":false,\"upnp\":false"),
                      ROUTER_AWAITED, NULL) == TS_RELAY_UNKNOWN);
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:50000", "\"pmp\":false,\"pcp\":true,\"upnp\":false"),
                      ROUTER_AWAITED, NULL) == TS_RELAY_UNKNOWN);

    /* Both servers see this device at one address, the fake's default, but the router maps no
     * port. Its requests awaited, so that none reaches the next check's router late. */
    CHECK(relay_cause(fake, RELAY_SCENARIO("203.0.113.10:41641", NO_ROUTER_MAPPING), ROUTER_AWAITED,
                      "This device's address and port don't vary with the server, but its router offers "
                      "no UPnP, NAT-PMP or PCP, through which a device behind a hard NAT could still "
                      "reach it directly.") == TS_RELAY_NO_PORT_MAPPING);

    /* One address, but no router asked: port mapping is unknown, the fake's router hears nothing,
     * and it can't tell. */
    scenario(fake, RELAY_SCENARIO("203.0.113.10:41641", NO_ROUTER_MAPPING));
    CHECK(run_netcheck_with(fake, -1, TS_FOUND_UNKNOWN, TS_FOUND_UNKNOWN, ROUTER_UNASKED, &report) ==
          TS_NETCHECK_OK);
    CHECK(report.mapping_varies_by_dest_ip == TS_FOUND_NO && report.upnp == TS_FOUND_UNKNOWN &&
          report.nat_pmp == TS_FOUND_UNKNOWN && report.pcp == TS_FOUND_UNKNOWN);
    CHECK(ts_relay_cause_of(&report, false) == TS_RELAY_UNKNOWN);
    ts_netcheck_report_clear(&report);
    CHECK(fake_netcheck(fake, &where));
    CHECK(where.pcp_client != NULL && where.pcp_client[0] == '\0');
    netcheck_fake_clear(&where);

    /* Nothing found here: UDP gets through at one address, and the router maps ports, as the fake's
     * does unless told otherwise. */
    CHECK(relay_cause(fake, "{}", ROUTER_AWAITED,
                      "This device's network check doesn't show what keeps the connection from being "
                      "direct: the cause may be on the device's own network.") == TS_RELAY_UNKNOWN);
    /* One region, so too few answers to tell whether the address varies: it can't tell, though the
     * router maps no port. */
    CHECK(relay_cause(fake,
                      "{\"netcheck\":{" NO_ROUTER_MAPPING ",\"regions\":["
                      "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"delay\":0.01}]}}",
                      ROUTER_ASKED, NULL) == TS_RELAY_UNKNOWN);
    /* Nor with one server's answers alone: Frankfurt's, held till its second request over IPv4 came,
     * answer each, and the check, as tailscale's, takes the address for not varying, London being
     * silent; but no two servers were compared. */
    scenario(fake, "{\"netcheck\":{" NO_ROUTER_MAPPING ",\"regions\":["
                   "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"hold4\":2},"
                   "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\",\"answer6\":\"none\"}]}}");
    CHECK(run_netcheck(fake, -1, &report) == TS_NETCHECK_OK);
    CHECK(report.mapping_varies_by_dest_ip == TS_FOUND_NO && report.upnp == TS_FOUND_NO);
    CHECK(ts_relay_cause_of(&report, false) == TS_RELAY_UNKNOWN);
    ts_netcheck_report_clear(&report);
    /* UDP gets through over IPv6 alone, where loopback has it: it can't tell either. */
    CHECK(fake_netcheck(fake, &where));
    if (where.ipv6)
        CHECK(relay_cause(fake,
                          "{\"netcheck\":{" NO_ROUTER_MAPPING ",\"regions\":["
                          "{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\",\"answer\":\"none\"},"
                          "{\"id\":2,\"code\":\"lhr\",\"name\":\"London\",\"answer\":\"none\"}]}}",
                          ROUTER_ASKED, NULL) == TS_RELAY_UNKNOWN);
    netcheck_fake_clear(&where);
}

/* ---- Pings ---- */

/*
 * Pings ip once, as Tailspin does: tailscaled's HTTP status, with its answer
 * in *out when it's 200; 0 for a 200 answer that isn't a PingResult; or the
 * request's error, negated, when no answer came.
 */
static int ping_ip(const fake_daemon *fake, const char *ip, int timeout_ms, ts_ping_result *out)
{
    char *path = ts_ping_path(ip);
    ts_localapi_response r;
    int status;

    memset(out, 0, sizeof *out);
    CHECK(path != NULL);
    if (path == NULL)
        return -100;
    ts_localapi_request(&fake->addr, "POST", path, NULL, 0, timeout_ms, TS_LOCALAPI_MAX_RESPONSE, &r);
    free(path);
    status = r.error == TS_LOCALAPI_OK ? r.status : -(int)r.error;
    if (status == 200 && !ts_ping_parse(r.body, r.body_len, out))
        status = 0;
    ts_localapi_response_free(&r);
    return status;
}

/* A request servePing turns down: its status, and what it says, as Tailspin tells it. */
static void check_ping_refused(const fake_daemon *fake, const char *method, const char *query,
                               const char *why)
{
    char path[256], text[256], want[256];
    ts_localapi_response r;

    snprintf(path, sizeof path, "/localapi/v0/ping%s", query);
    request(fake, method, path, NULL, &r);
    CHECK(r.error == TS_LOCALAPI_OK && r.status == 400);
    ts_localapi_describe_failure(&fake->addr, &r, text, sizeof text);
    snprintf(want, sizeof want, "tailscaled answered with status 400: %s", why);
    CHECK_STR(text, want);
    ts_localapi_response_free(&r);
}

static void test_ping(const fake_daemon *fake)
{
    ts_ping_result r;
    char *text = NULL;
    ts_json_doc doc;
    int64_t start;

    scenario(fake, "{}");
    /* Straight from the laptop, at the endpoint its status gives, over IPv4 or IPv6. */
    CHECK(ping_ip(fake, "100.100.2.2", TIMEOUT_MS, &r) == 200);
    CHECK(r.via == TS_PING_VIA_DIRECT && r.latency_us == 12300 && !r.local_ip);
    CHECK_STR(r.err, "");
    CHECK_STR(r.endpoint, "198.51.100.7:41641");
    ts_ping_result_clear(&r);
    CHECK(ping_ip(fake, "fd7a:115c:a1e0::2", TIMEOUT_MS, &r) == 200 && r.via == TS_PING_VIA_DIRECT);
    ts_ping_result_clear(&r);
    /* Through the router's peer relay. */
    CHECK(ping_ip(fake, "100.100.5.5", TIMEOUT_MS, &r) == 200);
    CHECK(r.via == TS_PING_VIA_PEER_RELAY && r.latency_us == 25100);
    CHECK_STR(r.endpoint, "203.0.113.9:7777:vni:3");
    ts_ping_result_clear(&r);
    /* Relayed by DERP in its home region, Amsterdam's, which the fake's DERP map hasn't: tailscaled
     * has no server to send it through, so it never answers. */
    CHECK(ping_ip(fake, "100.100.3.3", 300, &r) == -(int)TS_LOCALAPI_ERR_TIMEOUT);
    /* This device, and an address no device has. */
    CHECK(ping_ip(fake, "100.100.1.1", TIMEOUT_MS, &r) == 200 && r.local_ip);
    CHECK_STR(r.err, "100.100.1.1 is local Tailscale IP");
    ts_ping_result_clear(&r);
    CHECK(ping_ip(fake, "100.100.99.99", TIMEOUT_MS, &r) == 200 && !r.local_ip);
    CHECK_STR(r.err, "no matching peer");
    ts_ping_result_clear(&r);
    /* An offline device never answers, nor one the status gives no way to: tailscaled
     * waits till the client gives up. */
    start = now_ms();
    CHECK(ping_ip(fake, "100.100.6.6", 300, &r) == -(int)TS_LOCALAPI_ERR_TIMEOUT);
    CHECK(ping_ip(fake, "100.100.7.7", 300, &r) == -(int)TS_LOCALAPI_ERR_TIMEOUT);
    CHECK(now_ms() - start < 3000);

    /* The request, as tailscale ping sends it: a POST without a body. */
    CHECK(fake_control_body(fake, "GET", "/fake/requests", NULL, &text) == 200);
    CHECK(text != NULL && ts_json_parse(&doc, text, strlen(text)) == TS_JSON_OK);
    if (text != NULL && doc.tokens != NULL) {
        size_t req = ts_json_first(&doc, 0);

        CHECK(ts_json_count(&doc, 0) == 8);
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "method"), "POST"));
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "path"),
                                    "/localapi/v0/ping?ip=100.100.2.2&size=0&type=disco"));
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "host"),
                                    "local-tailscaled.sock"));
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "connection"), "close"));
        CHECK(ts_json_type_at(&doc, ts_json_object_get(&doc, req, "content_type")) == TS_JSON_NULL);
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "body"), ""));
        req = ts_json_skip(&doc, req);
        CHECK(ts_json_string_equals(&doc, ts_json_object_get(&doc, req, "path"),
                                    "/localapi/v0/ping?ip=fd7a%3A115c%3Aa1e0%3A%3A2&size=0&type=disco"));
        ts_json_free(&doc);
    }
    free(text);

    /* Answers scripted in turn, the last kept: a region the map names, an endpoint, an answer
     * that isn't a PingResult, an HTTP error, and tailscaled's reason there's no reply. */
    scenario(fake, "{\"pings\":{\"100.100.3.3\":[{\"derp\":1,\"latency\":0.0412},"
                   "{\"endpoint\":\"198.51.100.3:41641\",\"latency\":0.0127},"
                   "{\"raw\":\"{\\\"LatencySeconds\\\":\\\"soon\\\"}\"},"
                   "{\"status\":500,\"text\":\"engine stopped\\n\"},{\"err\":\"unknown peer\"}]}}");
    CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 200);
    CHECK(r.via == TS_PING_VIA_DERP && r.derp_region == 1 && r.latency_us == 41200);
    CHECK_STR(r.derp_code, "fra");
    ts_ping_result_clear(&r);
    CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 200 && r.via == TS_PING_VIA_DIRECT &&
          r.latency_us == 12700);
    CHECK_STR(r.endpoint, "198.51.100.3:41641");
    ts_ping_result_clear(&r);
    CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 0 && r.err == NULL);
    CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 500);
    for (int i = 0; i < 2; i++) {
        CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 200);
        CHECK_STR(r.err, "unknown peer");
        ts_ping_result_clear(&r);
    }

    /* With Amsterdam's region in the map, the exit node's ping comes through it. */
    scenario(fake, "{\"netcheck\":{\"regions\":[{\"id\":1,\"code\":\"fra\",\"name\":\"Frankfurt\"},"
                   "{\"id\":5,\"code\":\"ams\",\"name\":\"Amsterdam\"}]}}");
    CHECK(ping_ip(fake, "100.100.3.3", TIMEOUT_MS, &r) == 200);
    CHECK(r.via == TS_PING_VIA_DERP && r.derp_region == 5 && r.latency_us == 41200);
    CHECK_STR(r.derp_code, "ams");
    CHECK_STR(r.endpoint, "");
    ts_ping_result_clear(&r);

    /* Other types of ping don't say which way they came. */
    {
        ts_localapi_response resp;

        request(fake, "POST", "/localapi/v0/ping?ip=100.100.2.2&size=0&type=TSMP", NULL, &resp);
        CHECK(ts_localapi_succeeded(&resp) && ts_ping_parse(resp.body, resp.body_len, &r));
        CHECK(r.via == TS_PING_VIA_UNKNOWN && r.latency_us == 12300);
        ts_ping_result_clear(&r);
        ts_localapi_response_free(&resp);
    }
    /* What servePing checks first. */
    check_ping_refused(fake, "GET", "?ip=100.100.2.2&size=0&type=disco", "want POST");
    check_ping_refused(fake, "POST", "?size=0&type=disco", "missing 'ip' parameter");
    check_ping_refused(fake, "POST", "?ip=laptop&size=0&type=disco", "invalid IP");
    check_ping_refused(fake, "POST", "?ip=100.100.2.2&size=0", "missing 'type' parameter");
    check_ping_refused(fake, "POST", "?ip=100.100.2.2&size=many&type=disco",
                       "invalid 'size' parameter");
    check_ping_refused(fake, "POST", "?ip=100.100.2.2&size=8&type=TSMP",
                       "'size' parameter is only supported with disco pings");

    /* Disconnected, tailscaled's engine has no peer to ping. */
    scenario(fake, "{\"state\":\"stopped\"}");
    CHECK(ping_ip(fake, "100.100.2.2", TIMEOUT_MS, &r) == 200);
    CHECK_STR(r.err, "no matching peer");
    ts_ping_result_clear(&r);
    scenario(fake, "{}");
}

/* ---- tailscaled's IPN bus ---- */

/* A watch's cancel pipe, which an alarm writes to, so that a message that never comes ends the
 * watch rather than the test's run. */
static int watch_cancel[2] = {-1, -1};

static void on_watch_alarm(int sig)
{
    char byte = 0;
    ssize_t written;

    (void)sig;
    written = write(watch_cancel[1], &byte, 1);
    (void)written;
}

/* A step of a scripted watch: what its message must tell, exactly, and its state with
 * TS_NOTIFY_STATE; then the requests to make of the fake, if any, which the next message tells
 * of. */
typedef struct {
    unsigned tells;
    ts_backend_state state;
    const char *method;
    const char *path;
    const char *body;
    int pause_ms; /* how long to wait before the request, the stream quiet meanwhile */
    const char *then_method; /* a request to make after it, or NULL */
    const char *then_path;
    const char *then_body;
    const char *has;   /* text the message must hold, or NULL */
    const char *lacks; /* text it mustn't, or NULL */
} watch_step;

typedef struct {
    const fake_daemon *fake;
    const watch_step *steps;
    size_t n_steps;
    size_t at;      /* the steps whose messages came */
    char *error;    /* the last message's ErrMessage, if it had one */
} watch_script;

/* Whether a message holds text. */
static bool holds(const char *json, size_t len, const char *text)
{
    char *copy = json != NULL ? strndup(json, len) : NULL;
    bool found = copy != NULL && strstr(copy, text) != NULL;

    free(copy);
    return found;
}

static bool on_script_message(const char *json, size_t len, void *data)
{
    watch_script *w = data;
    ts_notify n;

    CHECK(ts_notify_parse(json, len, &n));
    if (w->at < w->n_steps) {
        const watch_step *step = &w->steps[w->at];

        if (n.tells != step->tells || ((n.tells & TS_NOTIFY_STATE) != 0 && n.state != step->state))
            fprintf(stderr, "watch step %zu: told %#x, state %d; want %#x, state %d: %.200s\n",
                    w->at, n.tells, (int)n.state, step->tells, (int)step->state,
                    json != NULL ? json : "(unread)");
        CHECK(n.tells == step->tells);
        CHECK((n.tells & TS_NOTIFY_STATE) == 0 || n.state == step->state);
        if (step->has != NULL)
            CHECK(holds(json, len, step->has));
        if (step->lacks != NULL)
            CHECK(json != NULL && !holds(json, len, step->lacks));
        if (step->pause_ms > 0) {
            struct timespec pause = {step->pause_ms / 1000, (step->pause_ms % 1000) * 1000000L};
            nanosleep(&pause, NULL);
        }
        if (step->path != NULL)
            CHECK(fake_control(w->fake, step->method, step->path, step->body) / 100 == 2);
        if (step->then_method != NULL) {
            int status = fake_control(w->fake, step->then_method, step->then_path, step->then_body);

            CHECK(status / 100 == 2);
        }
    }
    free(w->error);
    w->error = n.error != NULL ? strdup(n.error) : NULL;
    ts_notify_clear(&n);
    w->at++;
    return w->at < w->n_steps;
}

/* Watches the fake's bus, at path, for up to 10 seconds, making each step's request as its
 * message comes: resp->error, as ts_localapi_watch gives it, with timeout_ms for the head. */
static ts_localapi_error run_watch_at(const fake_daemon *fake, const char *path, int timeout_ms,
                                      const watch_step *steps, size_t n_steps, watch_script *w,
                                      ts_localapi_response *resp)
{
    char drained[16];

    memset(w, 0, sizeof *w);
    w->fake = fake;
    w->steps = steps;
    w->n_steps = n_steps;
    while (read(watch_cancel[0], drained, sizeof drained) > 0)
        ;
    alarm(10);
    ts_localapi_watch(&fake->addr, path, timeout_ms, watch_cancel[0], on_script_message, w, resp);
    alarm(0);
    return resp->error;
}

static ts_localapi_error run_watch(const fake_daemon *fake, const watch_step *steps, size_t n_steps,
                                   watch_script *w, ts_localapi_response *resp)
{
    return run_watch_at(fake, TS_IPNBUS_PATH, TIMEOUT_MS, steps, n_steps, w, resp);
}

#define N_STEPS(steps) (sizeof(steps) / sizeof((steps)[0]))
#define INITIAL (TS_NOTIFY_STATE | TS_NOTIFY_PREFS)

static void watch_setup(void)
{
    struct sigaction sa;

    if (pipe(watch_cancel) != 0) {
        perror("pipe");
        exit(1);
    }
    fcntl(watch_cancel[0], F_SETFL, O_NONBLOCK);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_watch_alarm;
    sigaction(SIGALRM, &sa, NULL);
}

/* Connecting and disconnecting, as another app does, the stream quiet between, longer than the
 * watch waits for its head: each change comes as tailscaled's state and prefs, at once. */
#define DISCONNECT "{\"WantRunning\":false,\"WantRunningSet\":true}"
#define CONNECT "{\"WantRunning\":true,\"WantRunningSet\":true}"
static void test_bus_connect(const fake_daemon *fake)
{
    static const watch_step steps[] = {
        {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "PATCH",
         .path = "/localapi/v0/prefs", .body = DISCONNECT, .pause_ms = 600},
        {.tells = INITIAL, .state = TS_BACKEND_STOPPED, .method = "PATCH",
         .path = "/localapi/v0/prefs", .body = CONNECT},
        {.tells = INITIAL, .state = TS_BACKEND_RUNNING},
    };
    watch_script w;
    ts_localapi_response r;
    char *watchers = NULL;

    scenario(fake, "{\"version\":\"1.104.7\"}");
    CHECK(run_watch_at(fake, TS_IPNBUS_PATH, 300, steps, N_STEPS(steps), &w, &r) ==
          TS_LOCALAPI_OK);
    CHECK(r.status == 200 && r.body == NULL && w.at == N_STEPS(steps));
    ts_localapi_response_free(&r);
    free(w.error);
    /* The fake tailscaled has no watch left once it sees the watch hang up, within a second. */
    for (int i = 0; i < 20; i++) {
        struct timespec pause = {0, 50 * 1000 * 1000};

        free(watchers);
        watchers = NULL;
        if (fake_control_body(fake, "GET", "/fake/watchers", NULL, &watchers) == 200 &&
            watchers != NULL && strstr(watchers, "mask") == NULL)
            break;
        nanosleep(&pause, NULL);
    }
    CHECK(watchers != NULL && strstr(watchers, "mask") == NULL);
    free(watchers);
}

/* Devices changing, as patches from 1.100 on, to a watch that asks for them, as Tailspin's does;
 * before, as tailscaled's whole network map, which 1.98 sends with its own changes too. Which way
 * traffic goes, which the bus doesn't carry, changes unsaid: the next message is the device going
 * offline, made after it; then the exit node chosen, as prefs. */
#define PATH_CHANGE "{\"id\":\"nLaptop2CNTRL\",\"active\":false,\"cur_addr\":\"\"}"
#define GOES_OFFLINE "{\"id\":\"nLaptop2CNTRL\",\"online\":false}"
#define NO_EXIT_NODE "{\"ExitNodeID\":\"\",\"ExitNodeIDSet\":true}"
static void test_bus_devices(const fake_daemon *fake)
{
    /* How each version says a device went offline: 1.98, to a watch that asks for devices'
     * changes, as PeerChanges, its alone; from 1.100 on, as a patch; before, as a network map. */
    static const struct {
        const char *version;
        const char *has, *lacks;
    } versions[] = {
        {"1.104.7", "\"PeerChangedPatch\"", "\"NetMap\""},
        {"1.100.2", "\"PeerChangedPatch\"", "\"NetMap\""},
        {"1.98.1", "\"PeerChanges\"", "\"NetMap\""},
        {"1.90.6", "\"NetMap\"", "\"PeerChange"},
    };
    watch_script w;
    ts_localapi_response r;

    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) {
        char json[64];
        watch_step steps[] = {
            /* Only from 1.102 on does the first message have the policy. */
            {.tells = INITIAL | (i == 0 ? TS_NOTIFY_POLICY : 0), .state = TS_BACKEND_RUNNING,
             .method = "POST", .path = "/fake/peer", .body = PATH_CHANGE, .then_method = "POST",
             .then_path = "/fake/peer", .then_body = GOES_OFFLINE},
            {.tells = TS_NOTIFY_DEVICES, .method = "PATCH", .path = "/localapi/v0/prefs",
             .body = NO_EXIT_NODE, .has = versions[i].has, .lacks = versions[i].lacks},
            {.tells = TS_NOTIFY_PREFS},
        };

        snprintf(json, sizeof json, "{\"version\":\"%s\"}", versions[i].version);
        scenario(fake, json);
        CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
              w.at == N_STEPS(steps));
        ts_localapi_response_free(&r);
        free(w.error);
    }
    /* A watch that asks for no device changes, on 1.104, isn't told of them: the next message is
     * the prefs'. */
    {
        static const watch_step steps[] = {
            {.tells = INITIAL, .state = TS_BACKEND_RUNNING, .method = "POST", .path = "/fake/peer",
             .body = GOES_OFFLINE, .then_method = "PATCH", .then_path = "/localapi/v0/prefs",
             .then_body = NO_EXIT_NODE},
            {.tells = TS_NOTIFY_PREFS},
        };

        scenario(fake, "{\"version\":\"1.104.7\"}");
        CHECK(run_watch_at(fake, "/localapi/v0/watch-ipn-bus?mask=6", TIMEOUT_MS, steps,
                           N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
              w.at == N_STEPS(steps));
        ts_localapi_response_free(&r);
        free(w.error);
    }
}

/* A device that starts running Tailscale SSH is told of as its devices' change, whole, not as a
 * patch, so that the window reads the status again, which lists its host keys. */
static void test_bus_ssh(const fake_daemon *fake)
{
    static const watch_step steps[] = {
        {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "POST",
         .path = "/fake/peer", .body = "{\"id\":\"nLaptop2CNTRL\",\"ssh\":true}"},
        {.tells = TS_NOTIFY_DEVICES, .has = "\"PeersChanged\"", .lacks = "\"PeerChangedPatch\""},
    };
    watch_script w;
    ts_localapi_response r;
    unsigned reads = 0;

    scenario(fake, "{\"version\":\"1.104.7\"}");
    CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
          w.at == N_STEPS(steps));
    ts_localapi_response_free(&r);
    free(w.error);
    CHECK(ts_notify_reads(TS_NOTIFY_DEVICES, &reads));
    check_ssh_host(fake, "nLaptop2CNTRL", "laptop.example-tailnet.ts.net");
}

/* A login needed, as the node's key expires; its link, as Log In asks for one; and the login
 * finished. */
static void test_bus_login(const fake_daemon *fake)
{
    static const watch_step steps[] = {
        {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "POST",
         .path = "/fake/expire-key"},
        {.tells = TS_NOTIFY_STATE, .state = TS_BACKEND_NEEDS_LOGIN, .method = "POST",
         .path = "/localapi/v0/login-interactive"},
        {.tells = TS_NOTIFY_LOGIN_URL, .method = "POST", .path = "/fake/complete-login"},
        {.tells = TS_NOTIFY_STATE | TS_NOTIFY_LOGGED_IN, .state = TS_BACKEND_RUNNING},
    };
    static const watch_step waiting[] = {
        /* A watch begun while a login waits gets its link first. */
        {.tells = INITIAL | TS_NOTIFY_LOGIN_URL | TS_NOTIFY_POLICY,
         .state = TS_BACKEND_NEEDS_LOGIN},
    };
    watch_script w;
    ts_localapi_response r;

    scenario(fake, "{\"version\":\"1.104.7\"}");
    CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
          w.at == N_STEPS(steps));
    ts_localapi_response_free(&r);
    free(w.error);
    scenario(fake, "{\"version\":\"1.104.7\",\"state\":\"needs-login\"}");
    CHECK(fake_control(fake, "POST", "/localapi/v0/login-interactive", NULL) == 204);
    CHECK(run_watch(fake, waiting, N_STEPS(waiting), &w, &r) == TS_LOCALAPI_OK && w.at == 1);
    ts_localapi_response_free(&r);
    free(w.error);
}

/* Files that come, said again with each message while they wait; tailscaled's policy as it
 * changes, from 1.102 on; and engine updates another watch asked for. */
#define NEVER_EXIT_NODE "\"syspolicy\":{\"AdvertiseExitNode\":\"never\"}"
static void test_bus_files_and_policy(const fake_daemon *fake)
{
    static const watch_step steps[] = {
        {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "POST",
         .path = "/fake/waiting", .body = "{\"name\":\"notes.txt\",\"size\":18}"},
        {.tells = TS_NOTIFY_FILES | TS_NOTIFY_FILES_WAITING, .method = "POST", .path = "/fake/engine"},
        {.tells = TS_NOTIFY_ENGINE, .method = "PATCH", .path = "/localapi/v0/prefs",
         .body = NO_EXIT_NODE},
        {.tells = TS_NOTIFY_PREFS | TS_NOTIFY_FILES_WAITING, .method = "POST",
         .path = "/fake/scenario", .body = "{\"version\":\"1.104.7\"," NEVER_EXIT_NODE "}"},
        /* Another state of the same tailscaled: its prefs back to the fixture's, no files, and its
         * policy told. */
        {.tells = TS_NOTIFY_PREFS | TS_NOTIFY_POLICY},
    };
    static const watch_step older[] = {
        /* Before 1.102, the first message has no policy. */
        {.tells = INITIAL, .state = TS_BACKEND_RUNNING},
    };
    watch_script w;
    ts_localapi_response r;

    scenario(fake, "{\"version\":\"1.104.7\"}");
    CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
          w.at == N_STEPS(steps));
    ts_localapi_response_free(&r);
    free(w.error);
    scenario(fake, "{\"version\":\"1.100.2\"," NEVER_EXIT_NODE "}");
    CHECK(run_watch(fake, older, N_STEPS(older), &w, &r) == TS_LOCALAPI_OK && w.at == 1);
    ts_localapi_response_free(&r);
    free(w.error);
}

/* The stream ending, as tailscaled stops, ends it, or closes a watch that fell behind, which it
 * says first; tailscaled restarting, or another one in its place; and a watch begun again, which
 * starts over with the state as it is. */
static void test_bus_drop_and_resume(const fake_daemon *fake)
{
    static const struct {
        const char *how;
        size_t messages;
        const char *error;
    } drops[] = {
        {"{\"how\":\"close\"}", 1, NULL},
        {"{\"how\":\"end\"}", 1, NULL},
        {"{\"how\":\"fell-behind\"}", 2, "IPN bus consumer fell behind; closing watch"},
    };
    watch_script w;
    ts_localapi_response r;

    scenario(fake, "{\"version\":\"1.104.7\"}");
    for (size_t i = 0; i < sizeof drops / sizeof drops[0]; i++) {
        watch_step steps[] = {
            {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "POST",
             .path = "/fake/drop-watchers", .body = drops[i].how},
            {.tells = TS_NOTIFY_ERROR},
            {.tells = 0}, /* never comes */
        };

        /* It ends after what came: a whole stream, not an error, though cut short. */
        CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK);
        CHECK(r.status == 200 && w.at == drops[i].messages);
        CHECK(drops[i].error == NULL ? w.error == NULL
                                     : w.error != NULL && strcmp(w.error, drops[i].error) == 0);
        ts_localapi_response_free(&r);
        free(w.error);
    }
    /* Started again, while tailscaled is stopped, its first message says so; tailscaled restarting
     * ends the stream, as its connections end. */
    CHECK(fake_control(fake, "PATCH", "/localapi/v0/prefs", DISCONNECT) == 200);
    {
        static const watch_step steps[] = {
            {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_STOPPED, .method = "POST",
             .path = "/fake/restart"},
            {.tells = 0}, /* never comes */
        };

        CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
              r.status == 200 && w.at == 1);
        ts_localapi_response_free(&r);
        free(w.error);
    }
    /* A scenario of another version, as another tailscaled, ends the watch too. */
    {
        static const watch_step steps[] = {
            {.tells = INITIAL | TS_NOTIFY_POLICY, .state = TS_BACKEND_RUNNING, .method = "POST",
             .path = "/fake/scenario", .body = "{\"version\":\"1.90.6\"}"},
            {.tells = 0}, /* never comes */
        };

        scenario(fake, "{\"version\":\"1.104.7\"}");
        CHECK(run_watch(fake, steps, N_STEPS(steps), &w, &r) == TS_LOCALAPI_OK &&
              r.status == 200 && w.at == 1);
        ts_localapi_response_free(&r);
        free(w.error);
    }
}

/* What makes Tailspin fall back to reading: a tailscaled too old for the bus, one that refuses the
 * client, one that refuses a bit 1.104 no longer takes, or the rate limit beside devices' changes,
 * as 1.102 does, and one whose stream isn't chunked as it says; and a watch cancelled, which stops
 * at once though the stream is quiet. */
static void test_bus_fallback(const fake_daemon *fake)
{
    static const watch_step none[] = {{.tells = 0}};
    static const watch_step quiet[] = {
        {.tells = INITIAL, .state = TS_BACKEND_RUNNING},
        {.tells = 0}, /* never comes */
    };
    struct itimerval second = {{0, 0}, {1, 0}};
    watch_script w;
    ts_localapi_response r;
    char message[512], drained[16];
    int64_t started;

    scenario(fake, "{\"version\":\"1.32.3\"}");
    CHECK(run_watch(fake, none, 1, &w, &r) == TS_LOCALAPI_OK && r.status == 404 && w.at == 0);
    ts_localapi_describe_failure(&fake->addr, &r, message, sizeof message);
    CHECK_STR(message, "tailscaled answered with status 404: 404 page not found");
    ts_localapi_response_free(&r);
    free(w.error);

    scenario(fake, "{\"bus\":\"refuse\"}");
    CHECK(run_watch(fake, none, 1, &w, &r) == TS_LOCALAPI_OK && r.status == 403 && w.at == 0);
    CHECK(r.body != NULL && strcmp(r.body, "watch ipn bus access denied\n") == 0);
    ts_localapi_response_free(&r);
    free(w.error);

    scenario(fake, "{\"version\":\"1.104.7\"}");
    CHECK(run_watch_at(fake, "/localapi/v0/watch-ipn-bus?mask=258", TIMEOUT_MS, none, 1, &w,
                       &r) == TS_LOCALAPI_OK);
    CHECK(r.status == 400 && w.at == 0 && r.body != NULL &&
          strstr(r.body, "NotifyRateLimit") != NULL);
    ts_localapi_response_free(&r);
    free(w.error);
    /* 1.102 refuses it beside devices' changes, as Tailspin asks for them, and 1.100 takes it. */
    scenario(fake, "{\"version\":\"1.102.1\"}");
    CHECK(run_watch_at(fake, TS_IPNBUS_LIMITED_PATH, TIMEOUT_MS, none, 1, &w, &r) ==
          TS_LOCALAPI_OK);
    CHECK(r.status == 400 && w.at == 0 && r.body != NULL &&
          strstr(r.body, "incompatible") != NULL);
    ts_localapi_response_free(&r);
    free(w.error);
    {
        static const watch_step first[] = {{.tells = INITIAL, .state = TS_BACKEND_RUNNING}};

        scenario(fake, "{\"version\":\"1.100.2\"}");
        CHECK(run_watch_at(fake, TS_IPNBUS_LIMITED_PATH, TIMEOUT_MS, first, 1, &w, &r) ==
                  TS_LOCALAPI_OK &&
              r.status == 200 && w.at == 1);
        ts_localapi_response_free(&r);
        free(w.error);
    }

    scenario(fake, "{\"bus\":\"garbage\"}");
    CHECK(run_watch(fake, none, 1, &w, &r) == TS_LOCALAPI_ERR_PROTOCOL && w.at == 0);
    ts_localapi_response_free(&r);
    free(w.error);

    /* An alarm a second on cancels it. */
    scenario(fake, "{}");
    while (read(watch_cancel[0], drained, sizeof drained) > 0)
        ;
    memset(&w, 0, sizeof w);
    w.fake = fake;
    w.steps = quiet;
    w.n_steps = N_STEPS(quiet);
    started = now_ms();
    setitimer(ITIMER_REAL, &second, NULL);
    CHECK(ts_localapi_watch(&fake->addr, TS_IPNBUS_PATH, TIMEOUT_MS, watch_cancel[0],
                            on_script_message, &w, &r) == TS_LOCALAPI_ERR_CANCELLED);
    CHECK(w.at == 1 && now_ms() - started < 5000);
    ts_localapi_response_free(&r);
    free(w.error);
}

/* A user who isn't root or tailscaled's operator: refused before 1.44; from 1.54 to 1.90, refused
 * unless the watch asks for no private keys, as Tailspin's does; and the rate limit, which 1.80 to
 * 1.100 take, and 1.102 and newer refuse (see test_bus_fallback). */
static void test_bus_not_operator(const fake_daemon *fake)
{
    static const struct {
        const char *version;
        const char *path;
        int status;
        const char *says;
    } cases[] = {
        {"1.42.0", TS_IPNBUS_PATH, 403, "denied\n"},
        {"1.44.0", "/localapi/v0/watch-ipn-bus?mask=6", 200, NULL},
        {"1.54.0", TS_IPNBUS_PATH, 200, NULL},
        {"1.54.0", "/localapi/v0/watch-ipn-bus?mask=6", 403,
         "watch IPN bus access denied, must set ipn.NotifyNoPrivateKeys when not running as "
         "admin/root or operator\n"},
        {"1.90.6", TS_IPNBUS_LIMITED_PATH, 200, NULL},
        {"1.90.6", "/localapi/v0/watch-ipn-bus?mask=6", 403, NULL},
        {"1.92.0", "/localapi/v0/watch-ipn-bus?mask=6", 200, NULL},
    };
    static const watch_step first[] = {{.tells = INITIAL, .state = TS_BACKEND_RUNNING}};
    watch_script w;
    ts_localapi_response r;

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char json[96];

        snprintf(json, sizeof json, "{\"version\":\"%s\",\"deny_writes\":true}",
                 cases[i].version);
        scenario(fake, json);
        CHECK(run_watch_at(fake, cases[i].path, TIMEOUT_MS, first, 1, &w, &r) == TS_LOCALAPI_OK);
        if (r.status != cases[i].status)
            fprintf(stderr, "watch as no operator, %s, %s: status %d\n", cases[i].version,
                    cases[i].path, r.status);
        CHECK(r.status == cases[i].status && w.at == (cases[i].status == 200 ? 1u : 0u));
        if (cases[i].says != NULL)
            CHECK(r.body != NULL && strcmp(r.body, cases[i].says) == 0);
        ts_localapi_response_free(&r);
        free(w.error);
    }
    /* Root may watch any of them without. */
    scenario(fake, "{\"version\":\"1.54.0\",\"deny_writes\":true,\"root\":true}");
    CHECK(run_watch_at(fake, "/localapi/v0/watch-ipn-bus?mask=6", TIMEOUT_MS, first, 1, &w, &r) ==
              TS_LOCALAPI_OK &&
          r.status == 200 && w.at == 1);
    ts_localapi_response_free(&r);
    free(w.error);
    scenario(fake, "{}");
}

static void test_bus_unreachable(void)
{
    ts_localapi_addr addr;
    ts_localapi_response r;
    watch_script w;
    static const watch_step none[] = {{.tells = 0}};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin;
    socklen_t len = sizeof sin;
    char spec[64];

    /* A port nothing listens on: one bound, then closed. */
    memset(&sin, 0, sizeof sin);
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 &&
          getsockname(fd, (struct sockaddr *)&sin, &len) == 0);
    snprintf(spec, sizeof spec, "tcp:127.0.0.1:%u", (unsigned)ntohs(sin.sin_port));
    close(fd);
    CHECK(ts_localapi_addr_parse(spec, &addr));
    memset(&w, 0, sizeof w);
    w.steps = none;
    w.n_steps = 1;
    CHECK(ts_localapi_watch(&addr, TS_IPNBUS_PATH, TIMEOUT_MS, -1, on_script_message, &w, &r) ==
          TS_LOCALAPI_ERR_SOCKET);
    CHECK(r.sys_errno == ECONNREFUSED && w.at == 0);
    ts_localapi_response_free(&r);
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
    test_mullvad_exit_node(&fake);
    test_use_exit_node(&fake);
    test_suggestion(&fake);
    test_auto_exit_node(&fake);
    test_advertise_exit_node(&fake);
    test_offer_routes(&fake);
    test_exit_node_conflict(&fake);
    test_permission_denied(&fake);
    test_login(&fake);
    test_logout(&fake);
    test_control_server(&fake);
    test_profiles(&fake);
    test_failures(&fake);
    test_big_tailnet(&fake);
    test_people(&fake);
    test_services(&fake);
    test_taildrop_targets(&fake);
    test_ssh_devices(&fake);
    test_taildrop_send(&fake);
    test_taildrop_receive(&fake);
    test_netcheck(&fake);
    test_netcheck_cancel_in_tcp_start();
    test_relay_reasons(&fake);
    test_ping(&fake);
    watch_setup();
    test_bus_connect(&fake);
    test_bus_devices(&fake);
    test_bus_ssh(&fake);
    test_bus_login(&fake);
    test_bus_files_and_policy(&fake);
    test_bus_drop_and_resume(&fake);
    test_bus_fallback(&fake);
    test_bus_not_operator(&fake);
    fake_stop(&fake);
    test_bus_unreachable();

    test_refused();
    test_missing_socket();
    test_ipv6_address();
    test_unparsed_addresses();
    test_unix_transport();
    return check_report("integration");
}
