#include "ui/accounts.h"

#include <string.h>

char *ts_account_label(const ts_profile *profile)
{
    const char *name = profile->name[0] != '\0' ? profile->name : profile->id;
    char *label = profile->tailnet[0] != '\0' && strcmp(profile->tailnet, name) != 0
                      ? g_strdup_printf("%s (%s)", name, profile->tailnet)
                      : g_strdup(name);
    char **parts = g_strsplit(label, "_", -1);
    char *escaped = g_strjoinv("__", parts);

    g_strfreev(parts);
    g_free(label);
    return escaped;
}

gboolean ts_accounts_offer_add(const ts_profile *current)
{
    return current->id[0] != '\0';
}

char *ts_add_account_command(const char *user, const char *control_url)
{
    char *quoted, *command;

    if (control_url == NULL)
        return g_strdup_printf("sudo tailscale login --operator=%s", user);
    quoted = g_shell_quote(control_url);
    command = g_strdup_printf("sudo tailscale login --operator=%s --login-server=%s", user, quoted);
    g_free(quoted);
    return command;
}
