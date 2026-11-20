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

bool ts_suggestion_copy(const ts_suggestion *from, ts_suggestion *to)
{
    to->id = strdup(from->id != NULL ? from->id : "");
    to->name = strdup(from->name != NULL ? from->name : "");
    if (to->id != NULL && to->name != NULL)
        return true;
    ts_suggestion_clear(to);
    return false;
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
    return node != NULL && node->exit_node_option && node->online ? node : NULL;
}

bool ts_use_exit_node_available(const ts_prefs *prefs, const ts_status *status,
                                const ts_suggestion *suggestion)
{
    bool recommended = ts_suggestion_find(suggestion, status) != NULL;

    if (!ts_prefs_uses_exit_node(prefs) && ts_prefs_remembers_auto_exit_node(prefs))
        return recommended;
    return ts_prefs_can_toggle_exit_node(prefs) || recommended;
}

/* How many exit nodes the status lists online, Mullvad's among them. */
static size_t online_exit_nodes(const ts_status *status)
{
    size_t n = 0;

    for (size_t i = 0; i < status->n_peers; i++)
        n += status->peers[i].exit_node_option && status->peers[i].online;
    for (size_t i = 0; i < status->n_mullvad; i++)
        n += status->mullvad[i].exit_node_option && status->mullvad[i].online;
    return n;
}

/* The exit node in use, by stable ID, "" for none, as while tailscaled hasn't chosen one yet. */
static const char *exit_node_in_use(const ts_status *status)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        if (status->peers[i].exit_node)
            return status->peers[i].id;
    }
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (status->mullvad[i].exit_node)
            return status->mullvad[i].id;
    }
    return "";
}

/* This device's stable ID, "" before tailscaled knows it. */
static const char *self_id(const ts_status *status)
{
    return status->have_self && status->self.id != NULL ? status->self.id : "";
}

void ts_suggestion_asked_set(ts_suggestion_asked *asked, const ts_status *status,
                             const ts_suggestion *suggestion, int64_t now)
{
    free(asked->self_id);
    free(asked->exit_node);
    asked->self_id = strdup(self_id(status));
    asked->exit_node = strdup(exit_node_in_use(status));
    asked->asked = asked->self_id != NULL && asked->exit_node != NULL; /* else it asks again */
    asked->state = status->backend_state;
    asked->recommended = ts_suggestion_find(suggestion, status) != NULL;
    asked->exit_nodes = online_exit_nodes(status);
    asked->at = now;
}

void ts_suggestion_asked_clear(ts_suggestion_asked *asked)
{
    free(asked->self_id);
    free(asked->exit_node);
    memset(asked, 0, sizeof *asked);
}

bool ts_suggestion_due(const ts_suggestion_asked *asked, const ts_status *status,
                       const ts_suggestion *suggestion, int64_t now)
{
    if (!asked->asked || status->backend_state != asked->state ||
        strcmp(self_id(status), asked->self_id) != 0)
        return true;
    if (status->backend_state != TS_BACKEND_RUNNING)
        return false;
    if (now - asked->at >= TS_SUGGEST_KEEP_US || now < asked->at)
        return true;
    /* Another in use, as when tailscaled moves Automatic to the one it recommends now, though the
     * one before is still online: once, as the next ask notes it. */
    if (strcmp(exit_node_in_use(status), asked->exit_node) != 0)
        return true;
    /* One gone offline, or out of the tailnet: tailscaled recommends another from 1.86 on. One
     * offline when it was recommended, as older ones may recommend, which counts as none, waits
     * its minute, unless another comes online, which tailscaled may recommend. */
    if (asked->recommended)
        return ts_suggestion_find(suggestion, status) == NULL;
    return online_exit_nodes(status) > asked->exit_nodes;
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
