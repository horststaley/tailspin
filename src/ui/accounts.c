#include "ui/accounts.h"

#include <glib/gi18n.h>
#include <string.h>

const char *const ts_add_account_label = N_("A_dd an Account…");
const char *const ts_not_operator_heading = N_("Not This Account's Operator");
const char *const ts_add_account_heading = N_("Add an Account");

char *ts_menu_escape(const char *text)
{
    char **parts = g_strsplit(text, "_", -1);
    char *escaped = g_strjoinv("__", parts);

    g_strfreev(parts);
    return escaped;
}

char *ts_account_title(const ts_profile *profile)
{
    const char *name = profile->name[0] != '\0' ? profile->name : profile->id;

    return profile->tailnet[0] != '\0' && strcmp(profile->tailnet, name) != 0
               ? g_strdup_printf("%s (%s)", name, profile->tailnet)
               : g_strdup(name);
}

char *ts_account_label(const ts_profile *profile)
{
    char *title = ts_account_title(profile);
    char *escaped = ts_menu_escape(title);

    g_free(title);
    return escaped;
}

gboolean ts_accounts_offer_add(const ts_profile *current)
{
    return current->id[0] != '\0';
}

gboolean ts_account_is_current(const char *account, const ts_profile *current)
{
    return account == NULL || (current != NULL && strcmp(account, current->id) == 0);
}

char *ts_shell_word(const char *word)
{
    for (const char *p = word; *p != '\0'; p++) {
        if (!g_ascii_isalnum(*p) && strchr("_@%+=:,./-", *p) == NULL)
            return g_shell_quote(word);
    }
    return word[0] != '\0' ? g_strdup(word) : g_strdup("''");
}

char *ts_operator_command(const char *user)
{
    char *quoted = ts_shell_word(user);
    char *command = g_strdup_printf("sudo tailscale set --operator=%s", quoted);

    g_free(quoted);
    return command;
}

char *ts_add_account_command(const char *user, const char *control_url)
{
    char *quoted_user = ts_shell_word(user), *quoted_url, *command;

    if (control_url == NULL) {
        command = g_strdup_printf("sudo tailscale login --operator=%s", quoted_user);
    } else {
        quoted_url = ts_shell_word(control_url);
        command = g_strdup_printf("sudo tailscale login --operator=%s --login-server=%s",
                                  quoted_user, quoted_url);
        g_free(quoted_url);
    }
    g_free(quoted_user);
    return command;
}
