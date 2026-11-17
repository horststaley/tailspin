/* The accounts as the main menu lists them. */
#include <glib.h>

#include "check.h"
#include "ui/accounts.h"

static void check_label(const char *id, const char *name, const char *tailnet, const char *want)
{
    ts_profile profile = {(char *)id, (char *)name, (char *)tailnet};
    char *label = ts_account_label(&profile);

    CHECK_STR(label, want);
    g_free(label);
}

static void test_label(void)
{
    check_label("a1b2", "alex@example.com", "Example Tailnet", "alex@example.com (Example Tailnet)");
    check_label("a1b2", "alex@example.com", "", "alex@example.com");
    /* A tailnet named like the account, as a personal one is, isn't repeated. */
    check_label("a1b2", "alex@example.com", "alex@example.com", "alex@example.com");
    /* Without a name, the ID stands in. */
    check_label("a1b2", "", "Example Tailnet", "a1b2 (Example Tailnet)");
    check_label("a1b2", "", "", "a1b2");
    /* Underscores are doubled, else the menu would take each for a mnemonic. */
    check_label("c3d4", "alex_w@work.example", "work_net", "alex__w@work.example (work__net)");
    check_label("c3d4", "__", "", "____");
    check_label("c3d4", "caf\xc3\xa9", "\xe4\xb8\xad", "caf\xc3\xa9 (\xe4\xb8\xad)");
}

static void test_offer_add(void)
{
    ts_profile saved = {"a1b2", "alex@example.com", "Example Tailnet"};
    ts_profile fresh = {"", "", ""};

    CHECK(ts_accounts_offer_add(&saved));
    CHECK(!ts_accounts_offer_add(&fresh));
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    test_label();
    test_offer_add();
    return check_report("accounts");
}
