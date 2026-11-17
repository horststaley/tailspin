#include "profiles.h"

#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "json.h"
#include "strbuf.h"

/* Fills *out from the profile at token obj; false only when memory runs out. */
static bool profile_from(const ts_json_doc *doc, size_t obj, ts_profile *out)
{
    size_t network = ts_json_object_get(doc, obj, "NetworkProfile");
    bool ok;

    memset(out, 0, sizeof *out);
    ok = ts_field_string(doc, obj, "ID", &out->id) &&
         ts_field_string(doc, obj, "Name", &out->name) &&
         ts_field_string(doc, network, "DisplayName", &out->tailnet);
    if (ok && out->tailnet[0] == '\0') {
        /* As tailscale's own command does, the domain name stands in for a missing display name. */
        free(out->tailnet);
        ok = ts_field_string(doc, network, "DomainName", &out->tailnet);
    }
    if (!ok)
        ts_profile_clear(out);
    return ok;
}

bool ts_profile_parse(const char *json, size_t len, ts_profile *out)
{
    ts_json_doc doc;
    ts_json_type type;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    type = ts_json_type_at(&doc, 0);
    ok = (type == TS_JSON_OBJECT || type == TS_JSON_NULL) && profile_from(&doc, 0, out);
    ts_json_free(&doc);
    return ok;
}

void ts_profile_clear(ts_profile *profile)
{
    free(profile->id);
    free(profile->name);
    free(profile->tailnet);
    memset(profile, 0, sizeof *profile);
}

bool ts_profiles_parse(const char *json, size_t len, ts_profile **out, size_t *n)
{
    ts_json_doc doc;
    ts_json_type type;
    ts_profile *profiles = NULL;
    size_t count, i, kept = 0;
    bool ok = true;

    *out = NULL;
    *n = 0;
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    type = ts_json_type_at(&doc, 0);
    if (type != TS_JSON_ARRAY && type != TS_JSON_NULL) {
        ts_json_free(&doc);
        return false;
    }
    count = type == TS_JSON_ARRAY ? ts_json_count(&doc, 0) : 0;
    if (count > 0) {
        profiles = calloc(count, sizeof *profiles);
        ok = profiles != NULL;
    }
    i = ts_json_first(&doc, 0);
    for (size_t m = 0; ok && m < count && i != TS_JSON_NONE; m++, i = ts_json_skip(&doc, i)) {
        if (ts_json_type_at(&doc, i) != TS_JSON_OBJECT)
            continue;
        ok = profile_from(&doc, i, &profiles[kept]);
        if (!ok)
            break;
        if (profiles[kept].id[0] == '\0') /* nothing to switch to */
            ts_profile_clear(&profiles[kept]);
        else
            kept++;
    }
    ts_json_free(&doc);
    if (!ok) {
        ts_profiles_free(profiles, kept);
        return false;
    }
    if (kept == 0) {
        free(profiles);
        profiles = NULL;
    }
    *out = profiles;
    *n = kept;
    return true;
}

void ts_profiles_free(ts_profile *profiles, size_t n)
{
    if (profiles == NULL)
        return;
    for (size_t i = 0; i < n; i++)
        ts_profile_clear(&profiles[i]);
    free(profiles);
}

char *ts_profile_switch_path(const char *id)
{
    static const char hex[] = "0123456789ABCDEF";
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "/localapi/v0/profiles/");
    for (const unsigned char *p = (const unsigned char *)id; *p != '\0'; p++) {
        /* Letters and digits stand for themselves, so no ID can make a "." or ".." segment. */
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) {
            ts_strbuf_append(&b, (const char *)p, 1);
        } else {
            const char escaped[3] = {'%', hex[*p >> 4], hex[*p & 15]};
            ts_strbuf_append(&b, escaped, sizeof escaped);
        }
    }
    return ts_strbuf_finish(&b, NULL);
}
