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
