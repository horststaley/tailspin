#include "ui/search.h"

#include <string.h>

/* Words are split at ASCII spaces; folding turns most others, such as no-break
 * and ideographic spaces, into U+0020. */
#define SPACES " \t\n\r\f\v"

char *ts_search_fold(const char *text)
{
    char *valid = g_utf8_make_valid(text, -1);
    char *normal = g_utf8_normalize(valid, -1, G_NORMALIZE_ALL);
    char *folded = g_utf8_casefold(normal, -1);

    g_free(normal);
    g_free(valid);
    return folded;
}

char *ts_search_text(const ts_peer *peer)
{
    GString *text = g_string_new(NULL);
    char *folded;

    g_string_append_printf(text, "%s\n%s\n%s", peer->name, peer->host_name, peer->dns_name);
    for (size_t i = 0; i < peer->n_ips; i++)
        g_string_append_printf(text, "\n%s", peer->ips[i]);
    folded = ts_search_fold(text->str);
    g_string_free(text, TRUE);
    return folded;
}

char *ts_search_service_text(const ts_service *service, const char *dns_name)
{
    GString *text = g_string_new(NULL);
    char *folded;

    g_string_append_printf(text, "%s\n%s\n%s", service->label, service->name,
                           dns_name != NULL ? dns_name : "");
    for (size_t i = 0; i < service->n_addrs; i++)
        g_string_append_printf(text, "\n%s", service->addrs[i]);
    for (size_t i = 0; i < service->n_ports; i++)
        g_string_append_printf(text, "\n%s", service->ports[i]);
    folded = ts_search_fold(text->str);
    g_string_free(text, TRUE);
    return folded;
}

gboolean ts_search_has_words(const char *query)
{
    return query[strspn(query, SPACES)] != '\0';
}

const char *ts_search_device_icon(const ts_peer *peer, gboolean is_self)
{
    if (is_self)
        return "computer-symbolic";
    if (peer->exit_node)
        return "network-vpn-symbolic";
    if (peer->exit_node_option)
        return peer->online ? "network-vpn-symbolic" : "network-vpn-disabled-symbolic";
    return peer->online ? "network-wired-symbolic" : "network-offline-symbolic";
}

const ts_peer *ts_search_row_device(const ts_status *status, const ts_sidebar_entry *row)
{
    if (row->peer == TS_SIDEBAR_SELF)
        return &status->self;
    if (row->peer == TS_SIDEBAR_MULLVAD_NODE)
        return &status->mullvad[row->node];
    return &status->peers[row->peer];
}

gboolean ts_search_matches(const char *text, const char *query)
{
    const char *p = query + strspn(query, SPACES);

    while (*p != '\0') {
        size_t n = strcspn(p, SPACES);
        char *word = g_strndup(p, n);
        gboolean found = strstr(text, word) != NULL;

        g_free(word);
        if (!found)
            return FALSE;
        p += n;
        p += strspn(p, SPACES);
    }
    return TRUE;
}
