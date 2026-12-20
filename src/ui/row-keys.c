#include "ui/row-keys.h"

#include <string.h>

void ts_row_key_add(GString *key, const char *text)
{
    if (text == NULL)
        text = "";
    g_string_append_printf(key, "%zu %s ", strlen(text), text);
}

char *ts_row_list_key(char *const *items, size_t n)
{
    GString *key = g_string_new(NULL);

    for (size_t i = 0; i < n; i++)
        ts_row_key_add(key, items[i]);
    return g_string_free(key, FALSE);
}

char *ts_share_rows_key(const char *problem, const char *name, gboolean have,
                        const ts_share *shares, size_t n)
{
    GString *key = g_string_new(NULL);

    ts_row_key_add(key, problem);
    ts_row_key_add(key, name);
    g_string_append_printf(key, "%d ", have);
    for (size_t i = 0; have && i < n; i++) {
        const ts_share *s = &shares[i];

        g_string_append_printf(key, "%d %u %d %d %d ", (int)s->kind, (unsigned)s->port, s->https,
                               s->funnel, s->foreground);
        ts_row_key_add(key, s->host);
        ts_row_key_add(key, s->mount);
        ts_row_key_add(key, s->target);
    }
    return g_string_free(key, FALSE);
}
