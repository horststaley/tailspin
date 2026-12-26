#include "services.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "fields.h"
#include "json.h"
#include "sidebar.h"
#include "strbuf.h"

#define NAME_PREFIX "svc:"

static void service_clear(ts_service *s)
{
    free(s->name);
    free(s->label);
    ts_strings_free(s->addrs, s->n_addrs);
    ts_strings_free(s->ports, s->n_ports);
    memset(s, 0, sizeof *s);
}

void ts_services_clear(ts_services *services)
{
    for (size_t i = 0; i < services->n_services; i++)
        service_clear(&services->services[i]);
    free(services->services);
    memset(services, 0, sizeof *services);
}

/* The name without "svc:", or NULL if it doesn't start with "svc:" and a label. */
static const char *bare_name(const char *name)
{
    size_t n = strlen(NAME_PREFIX);

    if (strncmp(name, NAME_PREFIX, n) != 0 || name[n] == '\0')
        return NULL;
    return name + n;
}

/* Leaves the empty strings out of a list, as they say nothing. */
static void drop_empty(char **strings, size_t *n)
{
    size_t kept = 0;

    for (size_t i = 0; i < *n; i++) {
        if (strings[i][0] == '\0')
            free(strings[i]);
        else
            strings[kept++] = strings[i];
    }
    *n = kept;
}

/* Fills *out from the entry whose key is token key, its value an object; its name is "" when it
 * has none. False only when memory runs out. */
static bool service_from(const ts_json_doc *doc, size_t key, ts_service *out)
{
    size_t obj = key + 1;
    char *display = NULL;
    const char *bare;
    bool ok;

    memset(out, 0, sizeof *out);
    ok = ts_field_string(doc, obj, "Name", &out->name) &&
         ts_field_string(doc, obj, "DisplayName", &display) &&
         ts_field_strings(doc, obj, "Addrs", &out->addrs, &out->n_addrs) &&
         ts_field_strings(doc, obj, "Ports", &out->ports, &out->n_ports);
    /* Else its key names it, unless the key holds U+0000, which is found before the copy is tried,
     * so that a copy that fails failed for want of memory. */
    if (ok && out->name[0] == '\0' && !ts_json_string_holds_nul(doc, key)) {
        free(out->name);
        out->name = ts_json_get_string(doc, key);
        ok = out->name != NULL;
    }
    if (ok) {
        bare = bare_name(out->name);
        out->label = strdup(display[0] != '\0' ? display : bare != NULL ? bare : out->name);
        ok = out->label != NULL;
    }
    free(display);
    if (!ok) {
        service_clear(out);
        return false;
    }
    drop_empty(out->addrs, &out->n_addrs);
    drop_empty(out->ports, &out->n_ports);
    return true;
}

static int compare_services(const void *p, const void *q)
{
    const ts_service *a = p, *b = q;
    int c = ts_compare_ignoring_case(a->label, b->label);

    if (c == 0)
        c = strcmp(a->label, b->label);
    if (c == 0)
        c = strcmp(a->name, b->name);
    return c;
}

bool ts_services_parse(const char *json, size_t len, ts_services *out)
{
    ts_json_doc doc;
    ts_json_type type;
    size_t count, key;
    bool ok = true;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    type = ts_json_type_at(&doc, 0);
    if (type != TS_JSON_OBJECT && type != TS_JSON_NULL) {
        ts_json_free(&doc);
        return false;
    }
    count = ts_json_count(&doc, 0);
    key = ts_json_first(&doc, 0);
    if (count > 0) {
        out->services = calloc(count, sizeof *out->services);
        ok = out->services != NULL;
    }
    for (size_t m = 0; ok && m < count && key != TS_JSON_NONE; m++) {
        ts_service *s = &out->services[out->n_services];

        if (ts_json_type_at(&doc, key + 1) == TS_JSON_OBJECT) {
            ok = service_from(&doc, key, s);
            if (ok && (s->name[0] == '\0' || ts_services_find(out, s->name) != NULL))
                service_clear(s);
            else if (ok)
                out->n_services++;
        }
        key = ts_json_skip(&doc, key + 1);
    }
    ts_json_free(&doc);
    if (!ok) {
        ts_services_clear(out);
        return false;
    }
    if (out->n_services == 0) {
        free(out->services);
        out->services = NULL;
    } else if (out->n_services > 1) {
        qsort(out->services, out->n_services, sizeof *out->services, compare_services);
    }
    return true;
}

const ts_service *ts_services_find(const ts_services *services, const char *name)
{
    for (size_t i = 0; name != NULL && i < services->n_services; i++) {
        if (strcmp(services->services[i].name, name) == 0)
            return &services->services[i];
    }
    return NULL;
}

char *ts_service_dns_name(const ts_service *service, const char *magic_dns_suffix)
{
    const char *bare = bare_name(service->name);
    size_t start = strspn(magic_dns_suffix, "."), end = strlen(magic_dns_suffix);
    ts_strbuf b;

    while (end > start && magic_dns_suffix[end - 1] == '.')
        end--;
    if (bare == NULL || end == start)
        return NULL;
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, bare);
    ts_strbuf_append(&b, ".", 1);
    ts_strbuf_append(&b, magic_dns_suffix + start, end - start);
    return ts_strbuf_finish(&b, NULL);
}

/* Reads an IPv4 or IPv6 address: its family, and its bytes into addr. */
static bool parse_address(const char *text, int *family, unsigned char addr[16])
{
    if (inet_pton(AF_INET, text, addr) == 1)
        *family = AF_INET;
    else if (inet_pton(AF_INET6, text, addr) == 1)
        *family = AF_INET6;
    else
        return false;
    return true;
}

/* Reads a prefix that is one address alone, "ADDR/32" or "ADDR/128", as parse_address does. */
static bool parse_single(const char *prefix, int *family, unsigned char addr[16])
{
    const char *slash = strchr(prefix, '/');
    char text[INET6_ADDRSTRLEN];
    size_t n;

    if (slash == NULL)
        return false;
    n = (size_t)(slash - prefix);
    if (n >= sizeof text)
        return false;
    memcpy(text, prefix, n);
    text[n] = '\0';
    return parse_address(text, family, addr) &&
           strcmp(slash + 1, *family == AF_INET ? "32" : "128") == 0;
}

bool ts_peer_hosts_service(const ts_peer *peer, const ts_service *service)
{
    for (size_t i = 0; i < peer->n_allowed_ips; i++) {
        unsigned char routed[16];
        int family;

        if (!parse_single(peer->allowed_ips[i], &family, routed))
            continue;
        for (size_t j = 0; j < service->n_addrs; j++) {
            unsigned char addr[16];
            int addr_family;

            if (parse_address(service->addrs[j], &addr_family, addr) && addr_family == family &&
                memcmp(addr, routed, family == AF_INET ? 4 : 16) == 0)
                return true;
        }
    }
    return false;
}

bool ts_route_is_tailscale_address(const char *route)
{
    static const unsigned char ula[6] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
    unsigned char addr[16];
    int family;

    if (!parse_single(route, &family, addr))
        return false;
    if (family == AF_INET6)
        return memcmp(addr, ula, sizeof ula) == 0;
    return addr[0] == 100 && (addr[1] & 0xc0) == 64 && !(addr[1] == 115 && (addr[2] & 0xfe) == 92);
}

/* Orders peers as the sidebar does: by name ignoring ASCII case, then by stable ID. */
static int compare_hosts(const ts_peer *a, const ts_peer *b)
{
    int c = ts_compare_ignoring_case(a->name, b->name);

    return c != 0 ? c : strcmp(a->id, b->id);
}

size_t ts_service_hosts(const ts_status *status, const ts_service *service, size_t *hosts,
                        size_t cap)
{
    size_t n = 0, first_peer;

    if (status->have_self && ts_peer_hosts_service(&status->self, service)) {
        if (cap > 0)
            hosts[0] = TS_SERVICE_HOST_SELF;
        n++;
    }
    first_peer = n;
    for (size_t i = 0; i < status->n_peers; i++) {
        size_t written = n < cap ? n : cap, j = written;

        /* A stable ID listed twice is the first peer's alone, as everywhere else. */
        if (!ts_peer_hosts_service(&status->peers[i], service) ||
            !ts_status_lists_first(status, &status->peers[i]))
            continue;
        while (j > first_peer && compare_hosts(&status->peers[hosts[j - 1]], &status->peers[i]) > 0)
            j--;
        if (j < cap) {
            /* When the list is full, its last host makes way. */
            size_t end = written < cap ? written : cap - 1;

            memmove(&hosts[j + 1], &hosts[j], (end - j) * sizeof *hosts);
            hosts[j] = i;
        }
        n++;
    }
    return n;
}
