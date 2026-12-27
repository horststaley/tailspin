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

/* What the account goes by, as the actions match it: the label without its escapes. */
static void check_title(const char *id, const char *name, const char *tailnet, const char *want)
{
    ts_profile profile = {(char *)id, (char *)name, (char *)tailnet};
    char *title = ts_account_title(&profile);

    CHECK_STR(title, want);
    g_free(title);
}

static void check_escape(const char *text, const char *want)
{
    char *escaped = ts_menu_escape(text);

    CHECK_STR(escaped, want);
    g_free(escaped);
}

static void test_label(void)
{
    check_escape("a_b__c", "a__b____c");
    check_escape("_", "__");
    check_escape("", "");
    check_label("a1b2", "alex@example.com", "Example Tailnet",
                "alex@example.com (Example Tailnet)");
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
    check_title("c3d4", "alex_w@work.example", "work_net", "alex_w@work.example (work_net)");
    check_title("a1b2", "alex@example.com", "alex@example.com", "alex@example.com");
    check_title("a1b2", "", "Example Tailnet", "a1b2 (Example Tailnet)");
}

static void test_offer_add(void)
{
    ts_profile saved = {"a1b2", "alex@example.com", "Example Tailnet"};
    ts_profile fresh = {"", "", ""};

    CHECK(ts_accounts_offer_add(&saved));
    CHECK(!ts_accounts_offer_add(&fresh));
}

/* A dialog acts on the account it spoke of alone; with none named, only while tailscaled still
 * shows none, as the account it shows since may not be the one current as the dialog opened. */
static void test_is_current(void)
{
    ts_profile alex = {"a1b2", "alex@example.com", "Example Tailnet"};
    ts_profile work = {"c3d4", "alex@work.example", "Work"};
    ts_profile near = {"a1b9", "alex@near.example", "Near"};     /* the same but for its end */
    ts_profile longer = {"a1b2c3", "alex@long.example", "Long"}; /* alex's ID, then more */

    CHECK(ts_account_is_current("a1b2", &alex));
    CHECK(!ts_account_is_current("a1b2", &work));
    CHECK(!ts_account_is_current("a1b2", &near));
    CHECK(!ts_account_is_current("a1b2", &longer));
    CHECK(!ts_account_is_current("a1b2", NULL));
    CHECK(!ts_account_is_current(NULL, &work));
    CHECK(ts_account_is_current(NULL, NULL));
}

static void check_word(const char *word, const char *want)
{
    char *quoted = ts_shell_word(word);

    CHECK_STR(quoted, want);
    g_free(quoted);
}

static void test_shell_word(void)
{
    check_word("alex", "alex");
    check_word("alex.w-2_x@corp", "alex.w-2_x@corp");
    check_word("https://hs.example.com:8080/a,b=c+d%20", "https://hs.example.com:8080/a,b=c+d%20");
    /* winbind's DOMAIN\user, and names with spaces, which a shell would split or unescape */
    check_word("CORP\\alex", "'CORP\\alex'");
    check_word("alex smith", "'alex smith'");
    check_word("it's", "'it'\\''s'");
    check_word("~alex", "'~alex'");
    check_word("$(id)", "'$(id)'");
    check_word("", "''");
}

static void check_add_command(const char *user, const char *control_url, const char *want)
{
    char *command = ts_add_account_command(user, control_url);

    CHECK_STR(command, want);
    g_free(command);
}

static void test_commands(void)
{
    char *command = ts_operator_command("alex");

    CHECK_STR(command, "sudo tailscale set --operator=alex");
    g_free(command);
    command = ts_operator_command("CORP\\alex");
    CHECK_STR(command, "sudo tailscale set --operator='CORP\\alex'");
    g_free(command);

    check_add_command("alex", NULL, "sudo tailscale login --operator=alex");
    check_add_command("alex", "https://hs.example.com",
                      "sudo tailscale login --operator=alex --login-server=https://hs.example.com");
    check_add_command("CORP\\alex", NULL, "sudo tailscale login --operator='CORP\\alex'");
    /* The control server's address comes from tailscaled; quoted, no shell reads into it. */
    check_add_command("alex", "https://hs.example.com/$(id)'; rm",
                      "sudo tailscale login --operator=alex "
                      "--login-server='https://hs.example.com/$(id)'\\''; rm'");
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    test_label();
    test_offer_add();
    test_is_current();
    test_shell_word();
    test_commands();
    return check_report("accounts");
}
