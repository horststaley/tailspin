/* Finding devices and services by the search entry's text. */
#include <glib.h>
#include <string.h>

#include "check.h"
#include "core/sidebar.h"
#include "ui/search.h"

static void check_fold(const char *text, const char *want)
{
    char *folded = ts_search_fold(text);

    CHECK_STR(folded, want);
    g_free(folded);
}

static void test_fold(void)
{
    check_fold("", "");
    check_fold("Laptop", "laptop");
    /* é composed, or as e and a combining accent, folds the same */
    check_fold("Caf\xc3\xa9", "cafe\xcc\x81");
    check_fold("Cafe\xcc\x81", "cafe\xcc\x81");
    check_fold("Stra\xc3\x9f" "e", "strasse");
    /* full-width letters, and a no-break and an ideographic space */
    check_fold("\xef\xbc\xac\xef\xbc\xa1\xef\xbc\xb0", "lap");
    check_fold("a\xc2\xa0" "b\xe3\x80\x80" "c", "a b c");
    check_fold("a\xff" "b", "a\xef\xbf\xbd" "b");
    /* characters that decompose to capitals: ™, ℌ and № */
    check_fold("Office\xe2\x84\xa2", "officetm");
    check_fold("\xe2\x84\x8c" "ost", "host");
    check_fold("\xe2\x84\x96" "5", "no5");
}

static void test_text(void)
{
    char *ips[] = {"100.64.0.1", "fd7a:115c:a1e0::1"};
    ts_peer peer;
    char *text;

    memset(&peer, 0, sizeof peer);
    peer.name = "Laptop";
    peer.host_name = "Alex\xe2\x80\x99s Laptop";
    peer.dns_name = "laptop.example.ts.net";
    peer.ips = ips;
    peer.n_ips = 2;
    peer.owner = "alex.r@example.com";
    peer.owner_name = "Alex Ren\xc3\xa9";
    text = ts_search_text(&peer);
    CHECK_STR(text, "laptop\nalex\xe2\x80\x99s laptop\nlaptop.example.ts.net\n100.64.0.1\n"
                    "fd7a:115c:a1e0::1\nalex rene\xcc\x81\nalex.r@example.com");
    /* By the person's name, as the sidebar's search finds a person's devices. */
    CHECK(ts_search_matches(text, "rene\xcc\x81"));
    CHECK(ts_search_matches(text, "alex.r"));
    g_free(text);

    peer.host_name = "";
    peer.dns_name = "";
    peer.n_ips = 0;
    peer.owner = "";
    peer.owner_name = "";
    text = ts_search_text(&peer);
    CHECK_STR(text, "laptop\n\n\n\n");
    g_free(text);
}

static void test_service_text(void)
{
    char *addrs[] = {"100.100.20.1", "fd7a:115c:a1e0::14:1"};
    char *ports[] = {"tcp:443", "udp:8125"};
    ts_service service;
    char *text;

    memset(&service, 0, sizeof service);
    service.name = "svc:intranet";
    service.label = "Caf\xc3\xa9 Intranet";
    service.addrs = addrs;
    service.n_addrs = 2;
    service.ports = ports;
    service.n_ports = 2;
    text = ts_search_service_text(&service, "intranet.example.ts.net");
    CHECK_STR(text, "cafe\xcc\x81 intranet\nsvc:intranet\nintranet.example.ts.net\n100.100.20.1\n"
                    "fd7a:115c:a1e0::14:1\ntcp:443\nudp:8125");
    CHECK(ts_search_matches(text, "443"));
    CHECK(ts_search_matches(text, "udp 8125"));
    CHECK(!ts_search_matches(text, "tcp:8125"));
    g_free(text);

    /* Without a DNS name, addresses or ports. */
    service.n_addrs = 0;
    service.n_ports = 0;
    text = ts_search_service_text(&service, NULL);
    CHECK_STR(text, "cafe\xcc\x81 intranet\nsvc:intranet\n");
    g_free(text);
}

static gboolean matches(const char *text, const char *query)
{
    char *folded_text = ts_search_fold(text);
    char *folded_query = ts_search_fold(query);
    gboolean found = ts_search_matches(folded_text, folded_query);

    g_free(folded_query);
    g_free(folded_text);
    return found;
}

static void test_matches(void)
{
    const char *text = "Laptop\nAlex\xe2\x80\x99s Laptop\nlaptop.example.ts.net\n100.64.0.1";

    CHECK(matches(text, ""));
    CHECK(matches(text, " \t "));
    CHECK(matches("", ""));
    CHECK(!matches("", "a"));
    CHECK(matches(text, "lap"));
    CHECK(matches(text, "LAPTOP"));
    CHECK(matches(text, "  example  "));
    CHECK(matches(text, "100.64"));
    /* every word, wherever it is */
    CHECK(matches(text, "laptop 100.64.0.1"));
    CHECK(matches(text, "100.64.0.1 laptop"));
    CHECK(matches(text, "alex laptop"));
    CHECK(!matches(text, "laptop 100.65"));
    CHECK(!matches(text, "desktop"));
    /* a word doesn't run on from one line to the next */
    CHECK(!matches(text, "net100"));
    CHECK(matches(text, "ts.net 100"));
    CHECK(matches(text, "laptop\xc2\xa0" "100.64"));
    CHECK(matches("Caf\xc3\xa9", "CAFE\xcc\x81"));
    CHECK(matches("Cafe\xcc\x81", "caf\xc3\xa9"));
    CHECK(matches("Caf\xc3\xa9", "cafe"));
    CHECK(matches("Stra\xc3\x9f" "e", "STRASSE"));
    CHECK(matches("Office\xe2\x84\xa2", "office tm"));
    CHECK(matches("Office\xe2\x84\xa2", "\xe2\x84\xa2"));
}

/* The rows the sidebar shows for a search, in the order a search lists them: the pinned it finds
 * first, as Pinned, in the order pinned, whatever their sections, then the others it finds in their
 * sections; it finds them all, pinned or not. */
static void test_pinned_first(void)
{
    static const char *const names[] = {"web-a", "web-b", "web-c", "db", "web-d", "web-e"};
    static const char *const ids[] = {"n1", "n2", "n3", "n4", "n5", "n6"};
    static const char *const pinned[] = {"n5", "n4", "n3"};
    static const char *const found_web[] = {"web-d", "web-c", "web-a", "web-b", "web-e"};
    ts_peer peers[6];
    ts_status status;
    ts_pins pins = {pinned, 3};
    ts_sidebar_entry rows[8];
    size_t places[8], shown[8];
    char *query = ts_search_fold("WEB");
    size_t n, found = 0;

    memset(peers, 0, sizeof peers);
    memset(&status, 0, sizeof status);
    for (size_t i = 0; i < 6; i++) {
        peers[i].name = (char *)names[i];
        peers[i].id = (char *)ids[i];
        peers[i].host_name = peers[i].dns_name = peers[i].owner = peers[i].owner_name = "";
        peers[i].online = i < 4; /* web-d, pinned, and web-e are offline */
    }
    status.peers = peers;
    status.n_peers = 6;
    n = ts_sidebar_build(&status, NULL, &pins, NULL, false, rows, 8);
    CHECK(n == 6);
    ts_sidebar_search_order(rows, n, places);
    for (size_t i = 0; i < n; i++)
        shown[places[i]] = i;
    for (size_t i = 0; i < n; i++) {
        const ts_sidebar_entry *row = &rows[shown[i]];
        char *text = ts_search_text(&peers[row->peer]);

        if (ts_search_matches(text, query)) {
            CHECK(found < 5 && strcmp(peers[row->peer].name, found_web[found]) == 0);
            /* The two pinned it finds first, web-d though it's offline, then the rest. */
            CHECK((row->pin != TS_PINS_NONE) == (found < 2));
            found++;
        }
        g_free(text);
    }
    CHECK(found == 5);
    g_free(query);
}

static void test_has_words(void)
{
    CHECK(!ts_search_has_words(""));
    CHECK(!ts_search_has_words(" \t\n"));
    CHECK(ts_search_has_words("a"));
    CHECK(ts_search_has_words("  web "));
}

/* The icon each device's row shows, in the sidebar and the desktop's search. */
static void test_device_icon(void)
{
    ts_peer peer;

    memset(&peer, 0, sizeof peer);
    CHECK_STR(ts_search_device_icon(&peer, TRUE), "computer-symbolic");
    CHECK_STR(ts_search_device_icon(&peer, FALSE), "network-offline-symbolic");
    peer.online = true;
    CHECK_STR(ts_search_device_icon(&peer, FALSE), "network-wired-symbolic");
    peer.exit_node_option = true;
    CHECK_STR(ts_search_device_icon(&peer, FALSE), "network-vpn-symbolic");
    peer.online = false;
    CHECK_STR(ts_search_device_icon(&peer, FALSE), "network-vpn-disabled-symbolic");
    /* The exit node in use, though it's offline. */
    peer.exit_node = true;
    CHECK_STR(ts_search_device_icon(&peer, FALSE), "network-vpn-symbolic");
    CHECK_STR(ts_search_device_icon(&peer, TRUE), "computer-symbolic");
}

/* A group's heading: the person's name, with the login name where another person goes by the same
 * name and it tells them apart; Tagged Devices; Unknown Owner. */
static void test_group_title(void)
{
    ts_peer peers[4];
    ts_status status;
    static const struct {
        ts_group group;
        const char *name, *login, *want;
    } cases[] = {
        {{TS_GROUP_PERSON, 0, false}, "Sam Lee", NULL, "Sam Lee"},
        {{TS_GROUP_PERSON, 0, true}, "Sam Lee", "sam@example.com", "Sam Lee (sam@example.com)"},
        /* Named by login name alone, or with no login name to tell apart by. */
        {{TS_GROUP_PERSON, 1, true}, "jo@example.com", NULL, "jo@example.com"},
        {{TS_GROUP_PERSON, 2, true}, "Lee", NULL, "Lee"},
        {{TS_GROUP_TAGGED, 3, false}, "Tagged Devices", NULL, "Tagged Devices"},
        {{TS_GROUP_UNKNOWN, 3, false}, "Unknown Owner", NULL, "Unknown Owner"},
        /* Not a device of the status. */
        {{TS_GROUP_PERSON, 4, true}, "Unknown Owner", NULL, "Unknown Owner"},
    };

    memset(peers, 0, sizeof peers);
    memset(&status, 0, sizeof status);
    peers[0].owner = "sam@example.com";
    peers[0].owner_name = "Sam Lee";
    peers[1].owner = "jo@example.com";
    peers[1].owner_name = "";
    peers[2].owner = "";
    peers[2].owner_name = "Lee";
    peers[3].owner = "tagged-devices";
    peers[3].owner_name = "Tagged Devices";
    status.peers = peers;
    status.n_peers = 4;
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        char *name = ts_search_group_name(&status, &cases[i].group);
        char *title = ts_search_group_title(&status, &cases[i].group);
        const char *login = ts_search_group_login(&status, &cases[i].group);

        CHECK_STR(name, cases[i].name);
        CHECK(cases[i].login == NULL ? login == NULL : g_strcmp0(login, cases[i].login) == 0);
        CHECK_STR(title, cases[i].want);
        g_free(title);
        g_free(name);
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    test_fold();
    test_text();
    test_service_text();
    test_matches();
    test_pinned_first();
    test_has_words();
    test_device_icon();
    test_group_title();
    return check_report("search");
}
