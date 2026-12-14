#include "taildrop.h"

#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "i18n.h"
#include "json.h"

/* tailscaled's limit on a name's length, in bytes. */
#define MAX_NAME 255
/* The least a sent name is cut to, should a sender's ID leave less. */
#define MIN_NAME 16

ts_taildrop_target ts_taildrop_target_from_int(int64_t n)
{
    return n >= TS_TAILDROP_AVAILABLE && n <= TS_TAILDROP_OTHER_USER ? (ts_taildrop_target)n
                                                                     : TS_TAILDROP_UNKNOWN;
}

bool ts_taildrop_can_send(ts_taildrop_target target)
{
    return target == TS_TAILDROP_AVAILABLE || target == TS_TAILDROP_UNKNOWN;
}

const char *ts_taildrop_target_reason(ts_taildrop_target target)
{
    switch (target) {
    case TS_TAILDROP_NO_NETMAP:
        return _("Tailscale hasn't loaded the tailnet yet.");
    case TS_TAILDROP_NOT_RUNNING:
        return _("Tailscale isn't connected.");
    case TS_TAILDROP_MISSING_CAP:
        return _("Sharing files isn't turned on for this tailnet.");
    case TS_TAILDROP_OFFLINE:
        return _("The device is offline.");
    case TS_TAILDROP_NO_PEER_INFO:
        return _("Tailscale doesn't know enough about the device yet.");
    case TS_TAILDROP_UNSUPPORTED_OS:
        return _("The device can't receive files.");
    case TS_TAILDROP_NO_PEER_API:
        return _("The device doesn't take files now.");
    case TS_TAILDROP_OTHER_USER:
        return _("It's someone else's device, and the tailnet doesn't let you send it files.");
    case TS_TAILDROP_UNKNOWN:
    case TS_TAILDROP_AVAILABLE:
    default:
        return "";
    }
}

/* Whether c is unreserved (RFC 3986), which a path holds as it is. */
static bool unreserved(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == '_' || c == '~';
}

/* Adds s's length with every byte but an unreserved one as %XX to *len: false, leaving *len, if
 * the sum wouldn't fit a size_t. */
static bool add_escaped_len(size_t *len, const char *s)
{
    size_t sum = *len;

    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        size_t step = unreserved(*p) ? 1 : 3;
        if (sum > SIZE_MAX - step)
            return false;
        sum += step;
    }
    *len = sum;
    return true;
}

/* Writes s at out with every byte but an unreserved one as %XX, with no NUL: how many bytes. */
static size_t put_escaped(char *out, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t at = 0;

    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if (unreserved(c)) {
            out[at++] = (char)c;
        } else {
            out[at++] = '%';
            out[at++] = hex[c >> 4];
            out[at++] = hex[c & 15];
        }
    }
    return at;
}

bool ts_taildrop_name_ok(const char *s)
{
    return s[0] != '\0' && strcmp(s, ".") != 0 && strcmp(s, "..") != 0 && strchr(s, '/') == NULL;
}

#define PUT_PREFIX "/localapi/v0/file-put/"

/* The length of ts_taildrop_put_path's path, with its NUL: false if it wouldn't fit a size_t. */
static bool put_path_len(const char *stable_id, const char *name, size_t *len)
{
    *len = sizeof PUT_PREFIX + 1; /* and the '/' between */
    return add_escaped_len(len, stable_id) && add_escaped_len(len, name);
}

/* Writes ts_taildrop_put_path's path at out, put_path_len's bytes. */
static void put_put_path(char *out, const char *stable_id, const char *name)
{
    size_t at = sizeof PUT_PREFIX - 1;

    memcpy(out, PUT_PREFIX, at);
    at += put_escaped(out + at, stable_id);
    out[at++] = '/';
    at += put_escaped(out + at, name);
    out[at] = '\0';
}

char *ts_taildrop_put_path(const char *stable_id, const char *name)
{
    size_t len;
    char *path;

    if (!ts_taildrop_name_ok(stable_id) || !ts_taildrop_name_ok(name) ||
        !put_path_len(stable_id, name, &len))
        return NULL;
    path = malloc(len);
    if (path != NULL)
        put_put_path(path, stable_id, name);
    return path;
}

/* The length of ts_taildrop_file_path's path, with its NUL: false if it wouldn't fit a size_t. */
static bool file_path_len(const char *name, size_t *len)
{
    *len = sizeof TS_TAILDROP_FILES_PATH;
    return add_escaped_len(len, name);
}

/* Writes ts_taildrop_file_path's path at out, file_path_len's bytes. */
static void put_file_path(char *out, const char *name)
{
    size_t at = sizeof TS_TAILDROP_FILES_PATH - 1;

    memcpy(out, TS_TAILDROP_FILES_PATH, at);
    at += put_escaped(out + at, name);
    out[at] = '\0';
}

char *ts_taildrop_file_path(const char *name)
{
    size_t len;
    char *path;

    if (!ts_taildrop_name_ok(name) || !file_path_len(name, &len))
        return NULL;
    path = malloc(len);
    if (path != NULL)
        put_file_path(path, name);
    return path;
}

/*
 * Decodes the UTF-8 sequence at s[0, n): its code point and length, or -1
 * when it isn't one: truncated, overlong, a surrogate, or past U+10FFFF.
 */
static int32_t decode_utf8(const unsigned char *s, size_t n, size_t *len)
{
    int32_t cp;
    size_t need;

    if (s[0] < 0x80) {
        *len = 1;
        return s[0];
    }
    if (s[0] >= 0xC2 && s[0] <= 0xDF) {
        need = 2;
        cp = s[0] & 0x1F;
    } else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
        need = 3;
        cp = s[0] & 0x0F;
    } else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
        need = 4;
        cp = s[0] & 0x07;
    } else {
        return -1;
    }
    if (n < need)
        return -1;
    for (size_t i = 1; i < need; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return -1;
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    if ((need == 3 && cp < 0x800) || (need == 4 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF))
        return -1;
    *len = need;
    return cp;
}

/*
 * Whether tailscaled refuses the character in a name: what Windows forbids, and
 * what isn't graphic, as far as Tailspin can tell without Unicode's tables:
 * controls, the format characters of Unicode 17 (the tables of Go 1.27, which
 * tailscale v1.104.7 is built with; the tag characters among them), line and
 * paragraph separators, private use, noncharacters. Characters Unicode hasn't
 * assigned it can't tell.
 */
static bool refused_char(int32_t cp)
{
    if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F))
        return true;
    switch (cp) {
    case '/':
    case '\\':
    case ':':
    case '*':
    case '"':
    case '<':
    case '>':
    case '|':
    case 0xAD:
    case 0x61C:
    case 0x180E:
    case 0xFEFF:
        return true;
    default:
        break;
    }
    return (cp >= 0x600 && cp <= 0x605) || cp == 0x6DD || cp == 0x70F ||
           (cp >= 0x890 && cp <= 0x891) || cp == 0x8E2 || (cp >= 0x200B && cp <= 0x200F) ||
           (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) ||
           (cp >= 0xFFF9 && cp <= 0xFFFB) || cp == 0x110BD || cp == 0x110CD ||
           (cp >= 0x13430 && cp <= 0x1343F) || (cp >= 0x1BCA0 && cp <= 0x1BCA3) ||
           (cp >= 0x1D173 && cp <= 0x1D17A) || cp == 0xE0001 || (cp >= 0xE0020 && cp <= 0xE007F) ||
           (cp >= 0xE000 && cp <= 0xF8FF) || cp >= 0xF0000 || (cp >= 0xFDD0 && cp <= 0xFDEF) ||
           (cp & 0xFFFE) == 0xFFFE;
}

/* Whether Go's unicode.IsSpace counts the character as a space; controls are gone by then. */
static bool is_space(int32_t cp)
{
    return cp == ' ' || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
           cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

static bool ends_with(const char *s, size_t n, const char *suffix)
{
    size_t m = strlen(suffix);

    return n >= m && memcmp(s + n - m, suffix, m) == 0;
}

/* The length of the longest whole UTF-8 prefix of s[0, n) at most max bytes long. */
static size_t utf8_cut(const char *s, size_t n, size_t max)
{
    if (n <= max)
        return n;
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80)
        max--;
    return max;
}

/* Where s[start, end) ends without the spaces at its end. */
static size_t trim_end(const char *s, size_t start, size_t end)
{
    while (end > start) {
        size_t back = 1, step = 1;
        int32_t cp;
        while (back < end - start && back < 4 && ((unsigned char)s[end - back] & 0xC0) == 0x80)
            back++;
        cp = decode_utf8((const unsigned char *)s + end - back, back, &step);
        if (cp < 0 || step != back || !is_space(cp))
            break;
        end -= back;
    }
    return end;
}

/*
 * Cuts s, len bytes and NUL-terminated, to at most max bytes, before its
 * extension if a short one is there, and without spaces at the end of what's
 * left before it: the new length.
 */
static size_t cut(char *s, size_t len, size_t max)
{
    const char *dot;
    size_t ext, stem;

    if (len <= max)
        return len;
    dot = strrchr(s, '.');
    ext = dot != NULL && dot != s ? len - (size_t)(dot - s) : 0;
    if (ext > 32 || ext + 32 > max)
        ext = 0;
    stem = trim_end(s, 0, utf8_cut(s, len - ext, max - ext));
    memmove(s + stem, s + len - ext, ext);
    s[stem + ext] = '\0';
    return stem + ext;
}

/* Whether s[0, n) equals lower, an ASCII word in lower case, in any case. */
static bool equal_fold(const char *s, size_t n, const char *lower)
{
    if (n != strlen(lower))
        return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] - 'A' + 'a') : s[i];
        if (c != lower[i])
            return false;
    }
    return true;
}

/*
 * Whether Windows keeps the name s[0, n) for a device, as Go's filepath.IsLocal
 * has them: CON, PRN, AUX, NUL, COM1 to COM9 and LPT1 to LPT9, with ¹, ² or ³
 * too, CONIN$ and CONOUT$, in any case.
 */
static bool windows_device(const char *s, size_t n)
{
    static const char *const devices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};

    for (size_t i = 0; i < sizeof devices / sizeof devices[0]; i++) {
        if (equal_fold(s, n, devices[i]))
            return true;
    }
    if (n < 4 || !(equal_fold(s, 3, "com") || equal_fold(s, 3, "lpt")))
        return false;
    return (n == 4 && s[3] >= '1' && s[3] <= '9') ||
           (n == 5 && (memcmp(s + 3, "\xC2\xB9", 2) == 0 || memcmp(s + 3, "\xC2\xB2", 2) == 0 ||
                       memcmp(s + 3, "\xC2\xB3", 2) == 0));
}

/* The bytes name_to_send may write for a name of n bytes, with its NUL: a '_' may come after a
 * device's name, and another after ".partial" or ".deleted"; or "file". */
static size_t name_to_send_cap(size_t n)
{
    return n + 3 > sizeof "file" ? n + 3 : sizeof "file";
}

/* Writes ts_taildrop_send_name's name, and a NUL, at out, which holds name_to_send_cap bytes of
 * local_name's length: its length. */
static size_t name_to_send(char *out, const char *local_name, const char *sender_id, bool to_windows)
{
    const unsigned char *s = (const unsigned char *)local_name;
    /* The receiver keeps the file as "NAME.SENDER_ID.partial" till it's all there. */
    size_t partial = (sender_id[0] != '\0' ? 1 + strlen(sender_id) : 0) + strlen(".partial");
    size_t max = partial + MIN_NAME <= MAX_NAME ? MAX_NAME - partial : MIN_NAME;
    size_t n = strlen(local_name), start = 0, end, len = 0;

    /* Characters tailscaled refuses become '_', and '?', which Windows refuses
     * where tailscaled doesn't, for a Windows device. */
    for (size_t i = 0; i < n;) {
        size_t step = 1;
        int32_t cp = decode_utf8(s + i, n - i, &step);
        if (cp < 0 || refused_char(cp) || (to_windows && cp == '?')) {
            out[len++] = '_';
        } else {
            memcpy(out + len, local_name + i, step);
            len += step;
        }
        i += step;
    }
    out[len] = '\0';

    /* Without spaces at either end. */
    for (;;) {
        size_t step = 1;
        int32_t cp = start < len ? decode_utf8((unsigned char *)out + start, len - start, &step) : -1;
        if (cp < 0 || !is_space(cp))
            break;
        start += step;
    }
    end = trim_end(out, start, len);
    memmove(out, out + start, end - start);
    len = end - start;
    out[len] = '\0';

    len = cut(out, len, max);

    /* A device's name on Windows, before any extension, gets a '_' after it;
     * a cut that follows keeps it, as such a name is short. */
    if (to_windows) {
        size_t device = trim_end(out, 0, strcspn(out, "."));
        if (windows_device(out, device)) {
            memmove(out + device + 1, out + device, len - device + 1);
            out[device] = '_';
            len = cut(out, len + 1, max);
        }
    }

    if (len == 0 || strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        memcpy(out, "file", sizeof "file");
        return sizeof "file" - 1;
    }
    if (ends_with(out, len, ".partial") || ends_with(out, len, ".deleted")) {
        if (len == max) /* its last letter gives way */
            len--;
        out[len++] = '_';
        out[len] = '\0';
    }
    return len;
}

char *ts_taildrop_send_name(const char *local_name, const char *sender_id, bool to_windows)
{
    size_t n = strlen(local_name);
    char *out;

    if (n > SIZE_MAX - 3)
        return NULL;
    out = malloc(name_to_send_cap(n));
    if (out != NULL)
        name_to_send(out, local_name, sender_id, to_windows);
    return out;
}

bool ts_taildrop_access_denied(int status, const char *body, size_t len)
{
    static const char text[] = "file access denied";
    size_t n = sizeof text - 1;

    if (status != 403 || body == NULL)
        return false;
    /* Go's http.Error ends the text with a newline. */
    while (len > 0 && (body[len - 1] == '\n' || body[len - 1] == '\r'))
        len--;
    return len == n && memcmp(body, text, n) == 0;
}

bool ts_taildrop_parse_waiting(const char *json, size_t len, ts_waiting_file **out, size_t *n)
{
    ts_json_doc doc;
    ts_json_type type;
    ts_waiting_file *files = NULL;
    size_t count = 0, i;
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
        files = calloc(count, sizeof *files);
        ok = files != NULL;
    }
    i = ts_json_first(&doc, 0);
    for (size_t m = 0; ok && m < count && i != TS_JSON_NONE; m++, i = ts_json_skip(&doc, i)) {
        ok = ts_json_type_at(&doc, i) == TS_JSON_OBJECT &&
             ts_field_string(&doc, i, "Name", &files[m].name) && files[m].name[0] != '\0';
        if (ok)
            files[m].size = ts_field_int64(&doc, i, "Size");
    }
    ts_json_free(&doc);
    if (!ok) {
        ts_waiting_files_free(files, count);
        return false;
    }
    *out = files;
    *n = count;
    return true;
}

void ts_waiting_files_free(ts_waiting_file *files, size_t n)
{
    for (size_t i = 0; files != NULL && i < n; i++)
        free(files[i].name);
    free(files);
}
