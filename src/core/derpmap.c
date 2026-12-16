#include "derpmap.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "json.h"

/* The largest region ID tailscale takes: JavaScript's largest safe integer. */
#define MAX_REGION_ID ((((int64_t)1) << 53) - 1)

static void node_clear(ts_derp_node *n)
{
    free(n->host_name);
    free(n->ipv4);
    free(n->ipv6);
    free(n->stun_test_ip);
}

static void region_clear(ts_derp_region *r)
{
    free(r->code);
    free(r->name);
    for (size_t i = 0; i < r->n_nodes; i++)
        node_clear(&r->nodes[i]);
    free(r->nodes);
}

void ts_derp_map_clear(ts_derp_map *map)
{
    for (size_t i = 0; i < map->n_regions; i++)
        region_clear(&map->regions[i]);
    free(map->regions);
    map->regions = NULL;
    map->n_regions = 0;
}

/* A region ID from a map's key, string token i, in *id: an integer more than 0, else 0. A key
 * holding U+0000 is found before the copy is tried, so that a copy that fails failed for want of
 * memory: false then. */
static bool region_id(const ts_json_doc *doc, size_t i, int64_t *id)
{
    char *key;

    *id = 0;
    if (ts_json_string_holds_nul(doc, i))
        return true;
    key = ts_json_get_string(doc, i);
    if (key == NULL)
        return false;
    for (size_t k = 0; key[k] != '\0'; k++) {
        if (key[k] < '0' || key[k] > '9' || *id > (MAX_REGION_ID - (key[k] - '0')) / 10) {
            *id = 0;
            break;
        }
        *id = *id * 10 + (key[k] - '0');
    }
    free(key);
    return true;
}

/* A JSON number token's value, read without the locale's decimal point. */
static bool number_value(const ts_json_doc *doc, size_t i, double *out)
{
    const char *s;
    size_t n, k = 0;
    double value = 0;
    long exp = 0, e = 0;
    bool negative = false, exp_negative = false;

    if (ts_json_type_at(doc, i) != TS_JSON_NUMBER)
        return false;
    s = doc->src + doc->tokens[i].start;
    n = doc->tokens[i].end - doc->tokens[i].start;
    if (k < n && s[k] == '-') {
        negative = true;
        k++;
    }
    for (; k < n && s[k] >= '0' && s[k] <= '9'; k++) {
        if (value < 1e17)
            value = value * 10 + (s[k] - '0');
        else
            exp++;
    }
    if (k < n && s[k] == '.') {
        for (k++; k < n && s[k] >= '0' && s[k] <= '9'; k++) {
            if (value < 1e17) {
                value = value * 10 + (s[k] - '0');
                exp--;
            }
        }
    }
    if (k < n && (s[k] == 'e' || s[k] == 'E')) {
        k++;
        if (k < n && (s[k] == '+' || s[k] == '-'))
            exp_negative = s[k++] == '-';
        for (; k < n && s[k] >= '0' && s[k] <= '9'; k++) {
            if (e < 10000)
                e = e * 10 + (s[k] - '0');
        }
    }
    exp += exp_negative ? -e : e;
    for (; exp > 0 && value < 1e308; exp--)
        value *= 10;
    for (; exp < 0 && value > 0; exp++)
        value /= 10;
    *out = negative ? -value : value;
    return true;
}

static bool parse_node(const ts_json_doc *doc, size_t obj, ts_derp_node *n)
{
    if (!ts_field_string(doc, obj, "HostName", &n->host_name) ||
        !ts_field_string(doc, obj, "IPv4", &n->ipv4) ||
        !ts_field_string(doc, obj, "IPv6", &n->ipv6) ||
        !ts_field_string(doc, obj, "STUNTestIP", &n->stun_test_ip))
        return false;
    n->stun_port = ts_field_int64(doc, obj, "STUNPort");
    n->derp_port = ts_field_int64(doc, obj, "DERPPort");
    n->stun_only = ts_field_bool(doc, obj, "STUNOnly");
    n->can_port80 = ts_field_bool(doc, obj, "CanPort80");
    return true;
}

static bool parse_region(const ts_json_doc *doc, size_t obj, ts_derp_region *r)
{
    size_t nodes = ts_json_object_get(doc, obj, "Nodes");
    size_t count = ts_json_type_at(doc, nodes) == TS_JSON_ARRAY ? ts_json_count(doc, nodes) : 0;
    size_t i = ts_json_first(doc, nodes);

    if (!ts_field_string(doc, obj, "RegionCode", &r->code) ||
        !ts_field_string(doc, obj, "RegionName", &r->name))
        return false;
    r->avoid = ts_field_bool(doc, obj, "Avoid");
    r->no_measure_no_home = ts_field_bool(doc, obj, "NoMeasureNoHome");
    if (count == 0)
        return true;
    r->nodes = calloc(count, sizeof *r->nodes);
    if (r->nodes == NULL)
        return false;
    for (size_t m = 0; m < count && i != TS_JSON_NONE; m++, i = ts_json_skip(doc, i)) {
        if (ts_json_type_at(doc, i) != TS_JSON_OBJECT)
            continue;
        if (!parse_node(doc, i, &r->nodes[r->n_nodes])) {
            node_clear(&r->nodes[r->n_nodes]);
            return false;
        }
        r->n_nodes++;
    }
    return true;
}

static int compare_regions(const void *a, const void *b)
{
    int64_t x = ((const ts_derp_region *)a)->id, y = ((const ts_derp_region *)b)->id;

    return (x > y) - (x < y);
}

/* The regions' scores from HomeParams.RegionScore, keyed as Regions is. False only when memory runs
 * out. */
static bool parse_scores(const ts_json_doc *doc, ts_derp_map *map)
{
    size_t params = ts_json_object_get(doc, 0, "HomeParams");
    size_t scores = ts_json_type_at(doc, params) == TS_JSON_OBJECT
                        ? ts_json_object_get(doc, params, "RegionScore")
                        : TS_JSON_NONE;
    size_t count = ts_json_type_at(doc, scores) == TS_JSON_OBJECT ? ts_json_count(doc, scores) : 0;
    size_t key = ts_json_first(doc, scores);

    for (size_t m = 0; m < count && key != TS_JSON_NONE; m++) {
        int64_t id;
        double score;

        if (!region_id(doc, key, &id))
            return false;
        for (size_t r = 0; id > 0 && r < map->n_regions; r++) {
            /* not one so large it reads as infinite, which would make a latency of 0 NaN */
            if (map->regions[r].id == id && number_value(doc, key + 1, &score) && score > 0 &&
                isfinite(score))
                map->regions[r].score = score;
        }
        key = ts_json_skip(doc, key + 1);
    }
    return true;
}

bool ts_derp_map_parse(const char *json, size_t len, ts_derp_map *out)
{
    ts_json_doc doc;
    size_t regions, count, key;
    bool ok = true;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    if (ts_json_type_at(&doc, 0) == TS_JSON_NULL) {
        ts_json_free(&doc);
        return true;
    }
    if (ts_json_type_at(&doc, 0) != TS_JSON_OBJECT) {
        ts_json_free(&doc);
        return false;
    }
    regions = ts_json_object_get(&doc, 0, "Regions");
    count = ts_json_type_at(&doc, regions) == TS_JSON_OBJECT ? ts_json_count(&doc, regions) : 0;
    key = ts_json_first(&doc, regions);
    if (count > 0) {
        out->regions = calloc(count, sizeof *out->regions);
        ok = out->regions != NULL;
    }
    for (size_t m = 0; ok && m < count && key != TS_JSON_NONE; m++) {
        int64_t id;
        ts_derp_region *r = &out->regions[out->n_regions];

        ok = region_id(&doc, key, &id);
        if (ok && id > 0 && ts_derp_map_find(out, id) == NULL &&
            ts_json_type_at(&doc, key + 1) == TS_JSON_OBJECT) {
            r->id = id;
            ok = parse_region(&doc, key + 1, r);
            out->n_regions++;
        }
        key = ts_json_skip(&doc, key + 1);
    }
    if (ok)
        ok = parse_scores(&doc, out);
    if (ok) {
        if (out->n_regions > 1)
            qsort(out->regions, out->n_regions, sizeof *out->regions, compare_regions);
    } else {
        ts_derp_map_clear(out);
    }
    ts_json_free(&doc);
    return ok;
}

const ts_derp_region *ts_derp_map_find(const ts_derp_map *map, int64_t id)
{
    for (size_t i = 0; i < map->n_regions; i++) {
        if (map->regions[i].id == id)
            return &map->regions[i];
    }
    return NULL;
}
