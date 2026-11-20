#include "suggest.h"

#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "json.h"

/* tailscaled chooses the exit node itself from 1.86 on. */
#define AUTO_EXIT_NODE_MAJOR 1u
#define AUTO_EXIT_NODE_MINOR 86u

bool ts_suggestion_parse(const char *json, size_t len, ts_suggestion *out)
{
    ts_json_doc doc;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    ok = ts_json_type_at(&doc, 0) == TS_JSON_OBJECT &&
         ts_field_string(&doc, 0, "ID", &out->id) && ts_field_string(&doc, 0, "Name", &out->name);
    ts_json_free(&doc);
    if (!ok)
        ts_suggestion_clear(out);
    return ok;
}

void ts_suggestion_clear(ts_suggestion *suggestion)
{
    free(suggestion->id);
    free(suggestion->name);
    memset(suggestion, 0, sizeof *suggestion);
}

static const ts_peer *find_in(const ts_peer *nodes, size_t n, const char *id)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(nodes[i].id, id) == 0)
            return &nodes[i];
    }
    return NULL;
}

const ts_peer *ts_suggestion_find(const ts_suggestion *suggestion, const ts_status *status)
{
    const ts_peer *node;

    if (suggestion->id == NULL || suggestion->id[0] == '\0')
        return NULL;
    node = find_in(status->peers, status->n_peers, suggestion->id);
    if (node == NULL)
        node = find_in(status->mullvad, status->n_mullvad, suggestion->id);
    return node != NULL && node->exit_node_option ? node : NULL;
}

bool ts_use_exit_node_available(const ts_prefs *prefs, const ts_status *status,
                                const ts_suggestion *suggestion)
{
    bool recommended = ts_suggestion_find(suggestion, status) != NULL;

    if (!ts_prefs_uses_exit_node(prefs) && ts_prefs_remembers_auto_exit_node(prefs))
        return recommended;
    return ts_prefs_can_toggle_exit_node(prefs) || recommended;
}

/* Reads a decimal number of up to 9 digits at *p, and moves *p past it. */
static bool read_number(const char **p, unsigned *out)
{
    const char *s = *p;
    unsigned n = 0;
    size_t digits = 0;

    while (*s >= '0' && *s <= '9') {
        if (++digits > 9)
            return false;
        n = n * 10u + (unsigned)(*s - '0');
        s++;
    }
    if (digits == 0)
        return false;
    *p = s;
    *out = n;
    return true;
}

bool ts_version_at_least(const char *version, unsigned major, unsigned minor)
{
    const char *p = version;
    unsigned a, b;

    if (p == NULL || !read_number(&p, &a) || *p++ != '.' || !read_number(&p, &b))
        return false;
    return a > major || (a == major && b >= minor);
}

bool ts_auto_exit_node_supported(const char *version)
{
    return ts_version_at_least(version, AUTO_EXIT_NODE_MAJOR, AUTO_EXIT_NODE_MINOR);
}

bool ts_is_auto_exit_node(const char *target)
{
    const char *auto_exit_node = TS_AUTO_EXIT_NODE;

    if (target == NULL)
        return false;
    for (;; target++, auto_exit_node++) {
        char c = *target;

        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != *auto_exit_node)
            return false;
        if (c == '\0')
            return true;
    }
}
