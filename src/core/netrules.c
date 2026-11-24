#include "netrules.h"

#include <string.h>

#include "suggest.h"

/* The most bytes of a kind's ID; 0 for a kind out of range. */
static size_t id_max(ts_network_kind kind)
{
    switch (kind) {
    case TS_NETWORK_WIFI:
        return TS_SSID_MAX;
    case TS_NETWORK_WIRED:
        return TS_CONNECTION_ID_MAX;
    default:
        return 0;
    }
}

bool ts_network_key(ts_network_kind kind, const unsigned char *id, size_t len,
                    char key[TS_NETWORK_KEY_SIZE])
{
    static const char hex[] = "0123456789ABCDEF";
    size_t max = id_max(kind), n;
    const char *prefix;

    key[0] = '\0';
    if (max == 0 || id == NULL || len == 0 || len > max)
        return false;
    prefix = kind == TS_NETWORK_WIFI ? TS_NETWORK_WIFI_PREFIX : TS_NETWORK_WIRED_PREFIX;
    n = strlen(prefix);
    memcpy(key, prefix, n);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = id[i];

        if (c < 0x20 || c > 0x7e || c == '%') {
            key[n++] = '%';
            key[n++] = hex[c >> 4];
            key[n++] = hex[c & 0x0f];
        } else {
            key[n++] = (char)c;
        }
    }
    key[n] = '\0';
    return true;
}

/* A hex digit's value, in either case; -1 for any other character. */
static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool ts_network_key_parse(const char *key, ts_network_kind *kind,
                          unsigned char id[TS_CONNECTION_ID_MAX], size_t *len)
{
    unsigned char bytes[TS_CONNECTION_ID_MAX];
    ts_network_kind k;
    const char *p;
    size_t n = 0, max;

    if (key == NULL)
        return false;
    if (strncmp(key, TS_NETWORK_WIFI_PREFIX, sizeof TS_NETWORK_WIFI_PREFIX - 1) == 0) {
        k = TS_NETWORK_WIFI;
        p = key + sizeof TS_NETWORK_WIFI_PREFIX - 1;
    } else if (strncmp(key, TS_NETWORK_WIRED_PREFIX, sizeof TS_NETWORK_WIRED_PREFIX - 1) == 0) {
        k = TS_NETWORK_WIRED;
        p = key + sizeof TS_NETWORK_WIRED_PREFIX - 1;
    } else {
        return false;
    }
    max = id_max(k);
    while (*p != '\0') {
        if (n == max)
            return false;
        if (*p == '%') {
            /* The second digit is read only after a first one, never past the end. */
            int high = hex_value(p[1]), low = high >= 0 ? hex_value(p[2]) : -1;

            if (low < 0)
                return false;
            bytes[n++] = (unsigned char)(high * 16 + low);
            p += 3;
        } else {
            bytes[n++] = (unsigned char)*p++;
        }
    }
    if (n == 0)
        return false;
    *kind = k;
    memcpy(id, bytes, n);
    *len = n;
    return true;
}

static const char *or_empty(const char *text)
{
    return text != NULL ? text : "";
}

bool ts_netrule_exit_node_changed(const char *seen_id, const char *seen_auto,
                                  const ts_prefs *now)
{
    const char *auto_now = or_empty(now->auto_exit_node);

    if (strcmp(or_empty(seen_auto), auto_now) != 0)
        return true;
    if (auto_now[0] != '\0') /* tailscaled chooses it itself, both times */
        return false;
    return strcmp(or_empty(seen_id), or_empty(now->exit_node_id)) != 0;
}

ts_netrule ts_netrule_decide(ts_trust trust, const char *chosen, const ts_prefs *prefs)
{
    switch (trust) {
    case TS_TRUST_TRUSTED:
        return ts_prefs_uses_exit_node(prefs) ? TS_NETRULE_STOP_EXIT_NODE : TS_NETRULE_NOTHING;
    case TS_TRUST_UNTRUSTED:
        if (chosen == NULL || chosen[0] == '\0')
            return TS_NETRULE_NOTHING;
        if (ts_is_auto_exit_node(chosen))
            return ts_prefs_uses_auto_exit_node(prefs) ? TS_NETRULE_NOTHING
                                                       : TS_NETRULE_USE_EXIT_NODE;
        if (!ts_prefs_uses_auto_exit_node(prefs) && prefs->exit_node_id != NULL &&
            strcmp(prefs->exit_node_id, chosen) == 0)
            return TS_NETRULE_NOTHING;
        return TS_NETRULE_USE_EXIT_NODE;
    case TS_TRUST_NONE:
    default:
        return TS_NETRULE_NOTHING;
    }
}
