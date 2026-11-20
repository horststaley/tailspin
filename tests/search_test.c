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
    text = ts_search_text(&peer);
    CHECK_STR(text, "laptop\nalex\xe2\x80\x99s laptop\nlaptop.example.ts.net\n100.64.0.1\n"
                    "fd7a:115c:a1e0::1");
    g_free(text);

    peer.host_name = "";
    peer.dns_name = "";
    peer.n_ips = 0;
    text = ts_search_text(&peer);
    CHECK_STR(text, "laptop\n\n");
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

/* The rows the sidebar shows for a search, as its filter shows them: in the sidebar's order, so
 * among what the search finds, the pinned come first, and it finds the others all the same. */
static void test_pinned_first(void)
{
    static const char *const names[] = {"web-a", "web-b", "web-c", "db", "web-d"};
    static const char *const ids[] = {"n1", "n2", "n3", "n4", "n5"};
    static const char *const pinned[] = {"n4", "n3", "n5"};
    static const char *const found_web[] = {"web-c", "web-a", "web-b", "web-d"};
    ts_peer peers[5];
    ts_status status;
    ts_pins pins = {pinned, 3, NULL, 0};
    ts_sidebar_entry rows[7];
    char *query = ts_search_fold("WEB");
    size_t n, found = 0;

    memset(peers, 0, sizeof peers);
    memset(&status, 0, sizeof status);
    for (size_t i = 0; i < 5; i++) {
        peers[i].name = (char *)names[i];
        peers[i].id = (char *)ids[i];
        peers[i].host_name = peers[i].dns_name = "";
        peers[i].online = i != 4; /* web-d is offline, pinned first in its section */
    }
    status.peers = peers;
    status.n_peers = 5;
    n = ts_sidebar_build(&status, NULL, &pins, rows, 7);
    CHECK(n == 5);
    for (size_t i = 0; i < n; i++) {
        char *text = ts_search_text(&peers[rows[i].peer]);

        if (ts_search_matches(text, query)) {
            CHECK(found < 4 && strcmp(peers[rows[i].peer].name, found_web[found]) == 0);
            CHECK((rows[i].pin != TS_PINS_NONE) == (found == 0 || found == 3));
            found++;
        }
        g_free(text);
    }
    CHECK(found == 4);
    g_free(query);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    test_fold();
    test_text();
    test_service_text();
    test_matches();
    test_pinned_first();
    return check_report("search");
}
