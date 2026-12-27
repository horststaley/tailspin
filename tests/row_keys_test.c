/* The keys the window's pages keep of what their rows show. */
#include <glib.h>

#include "check.h"
#include "ui/row-keys.h"

static gboolean same_list_key(char *const *a, size_t n_a, char *const *b, size_t n_b)
{
    char *key_a = ts_row_list_key(a, n_a), *key_b = ts_row_list_key(b, n_b);
    gboolean same = strcmp(key_a, key_b) == 0;

    g_free(key_a);
    g_free(key_b);
    return same;
}

/* Lists whose items, joined with line breaks, read the same, as a peer's addresses, routes or
 * health messages may hold one, give other keys; the same list gives the same key. */
static void test_list_key(void)
{
    char *one[] = {"a\nb"}, *two[] = {"a", "b"}, *empty[] = {""}, *ab[] = {"a", "b"};

    CHECK(!same_list_key(one, 1, two, 2));
    CHECK(!same_list_key(empty, 1, NULL, 0));
    CHECK(!same_list_key(two, 1, two, 2));
    CHECK(same_list_key(two, 2, ab, 2));
    CHECK(same_list_key(NULL, 0, NULL, 0));
}

static char *share_key(const char *problem, const char *name, const char *host, const char *mount,
                       const char *target)
{
    ts_share share = {TS_SHARE_PROXY, 443, (char *)host, (char *)mount, (char *)target,
                      true, false, false};

    return ts_share_rows_key(problem, name, TRUE, &share, 1);
}

static void check_shares_differ(char *a, char *b)
{
    CHECK(strcmp(a, b) != 0);
    g_free(a);
    g_free(b);
}

/* Shares whose strings, joined with spaces, read the same give other keys, so that a share's Stop
 * button never stays on a share no longer listed; and so do this device's names and the problem. */
static void test_share_key(void)
{
    ts_share share = {TS_SHARE_PROXY, 443, "", "/", "http://127.0.0.1:3000", true, false, false};
    char *a, *b;

    check_shares_differ(share_key(NULL, "d", "", "/a b", "c"),
                        share_key(NULL, "d", "", "/a", "b c"));
    check_shares_differ(share_key(NULL, "d", "a b", "/", "c"),
                        share_key(NULL, "d", "a", "b /", "c"));
    check_shares_differ(share_key(NULL, "a\n1", "", "/", "c"), share_key("a", "1", "", "/", "c"));
    /* A problem and a name that, joined with a line break, read the same. */
    check_shares_differ(share_key("a", "b\nc", "", "/", "c"), share_key("a\nb", "c", "", "/", "c"));
    check_shares_differ(share_key(NULL, NULL, "", "/", "c"), share_key(NULL, "d", "", "/", "c"));
    a = ts_share_rows_key(NULL, "d", TRUE, &share, 1);
    b = ts_share_rows_key(NULL, "d", TRUE, &share, 1);
    CHECK_STR(a, b);
    g_free(b);
    /* Unread, the shares aren't in it. */
    b = ts_share_rows_key(NULL, "d", FALSE, &share, 1);
    CHECK(strcmp(a, b) != 0);
    g_free(a);
    a = ts_share_rows_key(NULL, "d", FALSE, NULL, 0);
    CHECK_STR(a, b);
    g_free(a);
    g_free(b);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    test_list_key();
    test_share_key();
    return check_report("row-keys");
}
