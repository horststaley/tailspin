#include "ipnbus.h"

#include <stdlib.h>
#include <string.h>

#include "json.h"

enum {
    PHASE_HEAD,    /* reading the answer's head */
    PHASE_STREAM,  /* 200: reading messages */
    PHASE_REFUSAL, /* another status: reading the body, which says why */
};

/* Where a chunked body is: in a chunk's size line, its data, or the trailer after the last. */
enum {
    CHUNK_SIZE,          /* its size, in hexadecimal digits */
    CHUNK_EXTENSION,     /* what follows the size on its line */
    CHUNK_SIZE_LF,       /* the line feed after the size line's carriage return */
    CHUNK_DATA,
    CHUNK_DATA_CR,       /* the line break after the data */
    CHUNK_DATA_LF,
    CHUNK_TRAILER_START, /* at a trailer line's start, after the last chunk */
    CHUNK_TRAILER,
    CHUNK_TRAILER_LF,
    CHUNK_END_LF,        /* the blank line's line feed, which ends the body */
};

void ts_ipnbus_reader_init(ts_ipnbus_reader *r)
{
    memset(r, 0, sizeof *r);
    r->phase = PHASE_HEAD;
    r->result = TS_IPNBUS_MORE;
}

void ts_ipnbus_reader_free(ts_ipnbus_reader *r)
{
    free(r->buf);
    free(r->refusal);
    memset(r, 0, sizeof *r);
}

/* Appends n bytes to the buffer, which grows, doubling, to hold them; false if memory ran out. */
static bool append(ts_ipnbus_reader *r, const char *data, size_t n)
{
    if (n > SIZE_MAX - r->len)
        return false;
    if (n > r->cap - r->len) {
        size_t cap = r->cap > 0 ? r->cap : 4096;
        char *bigger;

        while (cap - r->len < n)
            cap = cap <= SIZE_MAX / 2 ? cap * 2 : SIZE_MAX;
        bigger = realloc(r->buf, cap);
        if (bigger == NULL)
            return false;
        r->buf = bigger;
        r->cap = cap;
    }
    if (n > 0)
        memcpy(r->buf + r->len, data, n);
    r->len += n;
    return true;
}

/* Takes a stream's body bytes: each line goes to fn as it ends. */
static ts_ipnbus_result take_lines(ts_ipnbus_reader *r, const char *data, size_t n,
                                   ts_ipnbus_message_fn fn, void *fn_data)
{
    while (n > 0) {
        const char *end = memchr(data, '\n', n);
        size_t part = end != NULL ? (size_t)(end - data) : n;

        if (!r->skipping && part > TS_IPNBUS_MAX_MESSAGE - r->len) {
            /* Too long to keep: the rest of it is passed over too. */
            r->skipping = true;
            r->len = 0;
        }
        if (!r->skipping && !append(r, data, part))
            return TS_IPNBUS_ERR_NOMEM;
        if (end == NULL)
            break;
        data += part + 1;
        n -= part + 1;
        if (r->skipping) {
            r->skipping = false;
            if (!fn(NULL, 0, fn_data))
                return TS_IPNBUS_STOPPED;
        } else {
            size_t len = r->len;

            r->len = 0;
            if (len > 0 && r->buf[len - 1] == '\r')
                len--;
            if (len > 0 && !fn(r->buf, len, fn_data))
                return TS_IPNBUS_STOPPED;
        }
    }
    return TS_IPNBUS_MORE;
}

/* Takes a refusal's body bytes, keeping the first TS_IPNBUS_MAX_REFUSAL. */
static void take_refusal(ts_ipnbus_reader *r, const char *data, size_t n)
{
    size_t room = TS_IPNBUS_MAX_REFUSAL - r->refusal_len;
    size_t kept = n < room ? n : room;

    memcpy(r->refusal + r->refusal_len, data, kept);
    r->refusal_len += kept;
    r->refusal[r->refusal_len] = '\0';
}

/* Hands body bytes on, to the messages or to the refusal. */
static ts_ipnbus_result take(ts_ipnbus_reader *r, const char *data, size_t n,
                             ts_ipnbus_message_fn fn, void *fn_data)
{
    if (r->phase == PHASE_REFUSAL) {
        take_refusal(r, data, n);
        return TS_IPNBUS_MORE;
    }
    return take_lines(r, data, n, fn, fn_data);
}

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

/*
 * Decodes a chunked body's bytes, handing the data on: TS_IPNBUS_MORE while the body goes on,
 * TS_IPNBUS_ENDED once its last chunk and trailer came, or why it can't go on.
 */
static ts_ipnbus_result take_chunked(ts_ipnbus_reader *r, const char *data, size_t n,
                                     ts_ipnbus_message_fn fn, void *fn_data)
{
    size_t i = 0;

    while (i < n) {
        char c = data[i];

        switch (r->chunk_state) {
        case CHUNK_SIZE: {
            int h = hex_value(c);

            if (h >= 0) {
                if (r->chunk_left > (UINT64_MAX - (uint64_t)h) / 16)
                    return TS_IPNBUS_ERR_MALFORMED;
                r->chunk_left = r->chunk_left * 16 + (uint64_t)h;
                r->chunk_digits = true;
            } else if (!r->chunk_digits) {
                return TS_IPNBUS_ERR_MALFORMED;
            } else if (c == ';' || c == ' ' || c == '\t') {
                r->chunk_state = CHUNK_EXTENSION;
            } else if (c == '\r') {
                r->chunk_state = CHUNK_SIZE_LF;
            } else {
                return TS_IPNBUS_ERR_MALFORMED;
            }
            i++;
            break;
        }
        case CHUNK_EXTENSION:
            if (c == '\r')
                r->chunk_state = CHUNK_SIZE_LF;
            i++;
            break;
        case CHUNK_SIZE_LF:
            if (c != '\n')
                return TS_IPNBUS_ERR_MALFORMED;
            r->chunk_state = r->chunk_left == 0 ? CHUNK_TRAILER_START : CHUNK_DATA;
            i++;
            break;
        case CHUNK_DATA: {
            size_t avail = n - i;
            size_t part = r->chunk_left < avail ? (size_t)r->chunk_left : avail;
            ts_ipnbus_result result = take(r, data + i, part, fn, fn_data);

            if (result != TS_IPNBUS_MORE)
                return result;
            i += part;
            r->chunk_left -= part;
            if (r->chunk_left == 0)
                r->chunk_state = CHUNK_DATA_CR;
            break;
        }
        case CHUNK_DATA_CR:
            if (c != '\r')
                return TS_IPNBUS_ERR_MALFORMED;
            r->chunk_state = CHUNK_DATA_LF;
            i++;
            break;
        case CHUNK_DATA_LF:
            if (c != '\n')
                return TS_IPNBUS_ERR_MALFORMED;
            r->chunk_state = CHUNK_SIZE;
            r->chunk_left = 0;
            r->chunk_digits = false;
            i++;
            break;
        case CHUNK_TRAILER_START:
            r->chunk_state = c == '\r' ? CHUNK_END_LF : CHUNK_TRAILER;
            i++;
            break;
        case CHUNK_TRAILER:
            if (c == '\r')
                r->chunk_state = CHUNK_TRAILER_LF;
            i++;
            break;
        case CHUNK_TRAILER_LF:
            if (c != '\n')
                return TS_IPNBUS_ERR_MALFORMED;
            r->chunk_state = CHUNK_TRAILER_START;
            i++;
            break;
        case CHUNK_END_LF:
        default:
            return c == '\n' ? TS_IPNBUS_ENDED : TS_IPNBUS_ERR_MALFORMED;
        }
    }
    return TS_IPNBUS_MORE;
}

/* Takes body bytes as the answer's framing says: TS_IPNBUS_ENDED once the body is whole. */
static ts_ipnbus_result take_body(ts_ipnbus_reader *r, const char *data, size_t n,
                                  ts_ipnbus_message_fn fn, void *fn_data)
{
    switch (r->framing) {
    case TS_HTTP_BODY_NONE:
        return TS_IPNBUS_ENDED;
    case TS_HTTP_BODY_CHUNKED:
        return take_chunked(r, data, n, fn, fn_data);
    case TS_HTTP_BODY_LENGTH: {
        size_t part = r->left < n ? (size_t)r->left : n;
        ts_ipnbus_result result = take(r, data, part, fn, fn_data);

        if (result != TS_IPNBUS_MORE)
            return result;
        r->left -= part;
        return r->left == 0 ? TS_IPNBUS_ENDED : TS_IPNBUS_MORE;
    }
    case TS_HTTP_BODY_CLOSE:
    default:
        return take(r, data, n, fn, fn_data);
    }
}

/* What the body's end means: the stream's end, or a refusal read whole. */
static ts_ipnbus_result body_ended(const ts_ipnbus_reader *r)
{
    return r->phase == PHASE_REFUSAL ? TS_IPNBUS_REFUSED : TS_IPNBUS_ENDED;
}

/*
 * Where the n bytes of s are first in buf[0, len), which they aren't in buf[0, searched): only
 * where they would end past those is looked at. SIZE_MAX if nowhere.
 */
static size_t find_after(const char *buf, size_t searched, size_t len, const char *s, size_t n)
{
    for (size_t i = searched >= n ? searched - n + 1 : 0; i + n <= len; i++) {
        if (buf[i] == s[0] && memcmp(buf + i, s, n) == 0)
            return i;
    }
    return SIZE_MAX;
}

/* Parses the head's first len bytes. */
static ts_http_error parse_head(ts_ipnbus_reader *r, size_t len, ts_http_head *head)
{
    r->head_parses++;
    return ts_http_parse_head(r->buf, len, head);
}

/*
 * Takes head bytes, n of data; once the head is whole, the rest of data is the body's: *body_off is
 * where in data it starts, and the answer's status says what it is. TS_IPNBUS_MORE while the head
 * is still to come, or once it came, with *body_off at most n.
 *
 * The head is whole at its first empty line, whose end only what just came can hold, so only that
 * and the 3 bytes before it are searched for it: the head is searched about once, however it comes.
 * It's parsed once whole, and before that only where it could first show that the answer isn't
 * HTTP's, to refuse it at once: as its first 5 bytes come, and as its first line ends, which alone
 * is parsed then, so that when something is refused doesn't hang on how the answer was cut. A bad
 * line after the first is refused as the head ends.
 */
static ts_ipnbus_result take_head(ts_ipnbus_reader *r, const char *data, size_t n,
                                  size_t *body_off)
{
    size_t before = r->len;
    size_t room = TS_IPNBUS_MAX_HEAD - r->len;
    size_t part = n < room ? n : room;
    ts_http_head head;

    *body_off = n;
    if (!append(r, data, part))
        return TS_IPNBUS_ERR_NOMEM;
    if (find_after(r->buf, before, r->len, "\r\n\r\n", 4) == SIZE_MAX) {
        size_t checked = (before < 5 && r->len >= 5) ? 5 : 0;

        if (!r->line_ended) {
            size_t line = find_after(r->buf, before, r->len, "\r\n", 2);

            if (line != SIZE_MAX) {
                r->line_ended = true;
                checked = line + 2;
            }
        }
        if (checked > 0 && parse_head(r, checked, &head) == TS_HTTP_ERR_MALFORMED)
            return TS_IPNBUS_ERR_MALFORMED;
        return r->len < TS_IPNBUS_MAX_HEAD ? TS_IPNBUS_MORE : TS_IPNBUS_ERR_MALFORMED;
    }
    if (parse_head(r, r->len, &head) != TS_HTTP_OK)
        return TS_IPNBUS_ERR_MALFORMED;
    /* The head ends past what the last call had, which didn't hold its end. */
    *body_off = head.body_off > before ? head.body_off - before : 0;
    r->len = 0;
    r->status = head.status;
    r->framing = head.framing;
    r->left = head.content_length;
    if (head.status == 200) {
        r->phase = PHASE_STREAM;
        return TS_IPNBUS_MORE;
    }
    r->refusal = malloc(TS_IPNBUS_MAX_REFUSAL + 1);
    if (r->refusal == NULL)
        return TS_IPNBUS_ERR_NOMEM;
    r->refusal[0] = '\0';
    r->phase = PHASE_REFUSAL;
    return TS_IPNBUS_MORE;
}

ts_ipnbus_result ts_ipnbus_reader_feed(ts_ipnbus_reader *r, const char *data, size_t n,
                                       ts_ipnbus_message_fn fn, void *fn_data)
{
    ts_ipnbus_result result;

    if (r->result != TS_IPNBUS_MORE)
        return r->result;
    if (r->phase == PHASE_HEAD) {
        size_t body_off;

        result = take_head(r, data, n, &body_off);
        if (result != TS_IPNBUS_MORE || r->phase == PHASE_HEAD) {
            r->result = result;
            return result;
        }
        data += body_off;
        n -= body_off;
        /* A body that's none, or empty, ends with the head. */
        if (r->framing == TS_HTTP_BODY_NONE ||
            (r->framing == TS_HTTP_BODY_LENGTH && r->left == 0)) {
            r->result = body_ended(r);
            return r->result;
        }
    }
    if (n == 0)
        return TS_IPNBUS_MORE;
    result = take_body(r, data, n, fn, fn_data);
    if (result == TS_IPNBUS_ENDED)
        result = body_ended(r);
    r->result = result;
    return result;
}

ts_ipnbus_result ts_ipnbus_reader_close(ts_ipnbus_reader *r)
{
    if (r->result != TS_IPNBUS_MORE)
        return r->result;
    if (r->phase == PHASE_HEAD)
        r->result = TS_IPNBUS_ERR_TRUNCATED;
    else if (r->phase == PHASE_STREAM)
        r->result = TS_IPNBUS_ENDED;
    else
        r->result = r->framing == TS_HTTP_BODY_CLOSE ? TS_IPNBUS_REFUSED : TS_IPNBUS_ERR_TRUNCATED;
    return r->result;
}

/* ---- A message ---- */

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static size_t skip_space(const char *s, size_t i, size_t len)
{
    while (i < len && is_space(s[i]))
        i++;
    return i;
}

/* Past a string, s[i] being its opening quote. */
static size_t skip_string(const char *s, size_t i, size_t len)
{
    for (i++; i < len; i++) {
        if (s[i] == '\\')
            i++;
        else if (s[i] == '"')
            return i + 1;
    }
    return len;
}

/* Past a value, starting at s[i]: in JSON already found valid, its brackets match. */
static size_t skip_value(const char *s, size_t i, size_t len)
{
    size_t depth = 0;

    if (i < len && s[i] == '"')
        return skip_string(s, i, len);
    if (i < len && s[i] != '{' && s[i] != '[') {
        while (i < len && !is_space(s[i]) && s[i] != ',' && s[i] != '}' && s[i] != ']')
            i++;
        return i;
    }
    while (i < len) {
        char c = s[i];

        if (c == '"') {
            i = skip_string(s, i, len);
            continue;
        }
        if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (depth <= 1)
                return i + 1;
            depth--;
        }
        i++;
    }
    return len;
}

/* Whether s[start, end) is the JSON string "name", unescaped as it's written, as Go writes keys. */
static bool key_is(const char *s, size_t start, size_t end, const char *name)
{
    size_t n = strlen(name);

    return end - start == n + 2 && memcmp(s + start + 1, name, n) == 0;
}

/* tailscaled's ipn.State, a number: TS_BACKEND_UNKNOWN for one Tailspin doesn't know. */
static ts_backend_state state_of(const char *s, size_t start, size_t end)
{
    static const ts_backend_state states[] = {
        TS_BACKEND_NO_STATE,          TS_BACKEND_UNKNOWN, /* InUseOtherUser */
        TS_BACKEND_NEEDS_LOGIN,       TS_BACKEND_NEEDS_MACHINE_AUTH,
        TS_BACKEND_STOPPED,           TS_BACKEND_STARTING,
        TS_BACKEND_RUNNING,
    };

    if (end - start == 1 && s[start] >= '0' && s[start] <= '6')
        return states[s[start] - '0'];
    return TS_BACKEND_UNKNOWN;
}

/* A string value, unescaped, malloc'd: "" for another kind of value, or one holding U+0000. NULL
 * only when memory runs out. */
static char *string_of(const char *s, size_t start, size_t end)
{
    ts_json_doc doc;
    char *text;

    if (start >= end || s[start] != '"')
        return strdup("");
    switch (ts_json_parse(&doc, s + start, end - start)) {
    case TS_JSON_OK:
        /* A copy of one without U+0000 fails only for want of memory. */
        text = ts_json_string_holds_nul(&doc, 0) ? strdup("") : ts_json_get_string(&doc, 0);
        ts_json_free(&doc);
        return text;
    case TS_JSON_ERR_NOMEM:
        return NULL;
    default:
        return strdup("");
    }
}

/* The fields that tell of devices, as each tailscaled has them: PeerChanges is 1.98's alone. */
static const char *const device_fields[] = {
    "NetMap",           "SelfChange",   "PeerChanges",  "PeersChanged", "PeersRemoved",
    "PeerChangedPatch", "UserProfiles", "InitialStatus",
};

/* What a field, not null, tells of: 0 for one Tailspin passes over. */
static unsigned tells_of(const char *s, size_t key, size_t key_end)
{
    static const struct {
        const char *name;
        unsigned tells;
    } fields[] = {
        {"State", TS_NOTIFY_STATE},
        {"Prefs", TS_NOTIFY_PREFS},
        {"LoginFinished", TS_NOTIFY_LOGGED_IN},
        {"BrowseToURL", TS_NOTIFY_LOGIN_URL},
        {"FilesWaiting", TS_NOTIFY_FILES_WAITING},
        {"IncomingFiles", TS_NOTIFY_FILES},
        {"Health", TS_NOTIFY_HEALTH},
        {"SuggestedExitNode", TS_NOTIFY_SUGGESTION},
        {"Policy", TS_NOTIFY_POLICY},
        {"Engine", TS_NOTIFY_ENGINE},
        {"ErrMessage", TS_NOTIFY_ERROR},
        {"DriveShares", TS_NOTIFY_DRIVE},
    };

    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        if (key_is(s, key, key_end, fields[i].name))
            return fields[i].tells;
    }
    for (size_t i = 0; i < sizeof device_fields / sizeof device_fields[0]; i++) {
        if (key_is(s, key, key_end, device_fields[i]))
            return TS_NOTIFY_DEVICES;
    }
    return 0;
}

bool ts_notify_parse(const char *json, size_t len, ts_notify *out)
{
    size_t ntokens = 0, i;

    memset(out, 0, sizeof *out);
    out->state = TS_BACKEND_UNKNOWN;
    /* Checked whole, without keeping its tokens, which a large message has many of: its fields are
     * then found by their brackets. */
    if (json == NULL || ts_json_tokenize(json, len, NULL, 0, &ntokens) != TS_JSON_OK) {
        out->tells = TS_NOTIFY_UNREAD;
        return true;
    }
    i = skip_space(json, 0, len);
    if (i >= len || json[i] != '{') {
        out->tells = TS_NOTIFY_UNREAD;
        return true;
    }
    i = skip_space(json, i + 1, len);
    while (i < len && json[i] == '"') {
        size_t key = i, key_end = skip_string(json, i, len), value, value_end;
        unsigned tells;

        i = skip_space(json, key_end, len);
        if (i >= len || json[i] != ':')
            break;
        value = skip_space(json, i + 1, len);
        value_end = skip_value(json, value, len);
        tells = tells_of(json, key, key_end);
        if (tells != 0 && !(value_end - value == 4 && memcmp(json + value, "null", 4) == 0)) {
            out->tells |= tells;
            if (tells == TS_NOTIFY_STATE)
                out->state = state_of(json, value, value_end);
            if (tells == TS_NOTIFY_ERROR || tells == TS_NOTIFY_SUGGESTION) {
                char **text = tells == TS_NOTIFY_ERROR ? &out->error : &out->suggested;

                free(*text);
                *text = string_of(json, value, value_end);
                if (*text == NULL) {
                    ts_notify_clear(out);
                    return false;
                }
            }
        }
        i = skip_space(json, value_end, len);
        if (i < len && json[i] == ',')
            i = skip_space(json, i + 1, len);
    }
    return true;
}

void ts_notify_clear(ts_notify *notify)
{
    free(notify->error);
    free(notify->suggested);
    memset(notify, 0, sizeof *notify);
    notify->state = TS_BACKEND_UNKNOWN;
}

bool ts_notify_reads(unsigned tells, unsigned *reads)
{
    unsigned r = 0;
    bool read = false;

    if ((tells & (TS_NOTIFY_STATE | TS_NOTIFY_PREFS | TS_NOTIFY_LOGGED_IN | TS_NOTIFY_ERROR |
                  TS_NOTIFY_UNREAD)) != 0) {
        *reads = TS_READ_ALL;
        return true;
    }
    if ((tells & TS_NOTIFY_DEVICES) != 0) {
        r |= TS_READ_SERVICES | TS_READ_SUGGESTION;
        read = true;
    }
    if ((tells & TS_NOTIFY_FILES) != 0) {
        r |= TS_READ_FILES;
        read = true;
    }
    if ((tells & TS_NOTIFY_POLICY) != 0) {
        r |= TS_READ_POLICY;
        read = true;
    }
    if ((tells & TS_NOTIFY_SUGGESTION) != 0) {
        r |= TS_READ_SUGGESTION;
        read = true;
    }
    if ((tells & TS_NOTIFY_DRIVE) != 0) {
        r |= TS_READ_DRIVE;
        read = true;
    }
    if ((tells & (TS_NOTIFY_LOGIN_URL | TS_NOTIFY_HEALTH)) != 0)
        read = true;
    *reads = r;
    return read;
}

bool ts_notify_spaced(unsigned tells)
{
    unsigned frequent = TS_NOTIFY_DEVICES | TS_NOTIFY_UNREAD | TS_NOTIFY_DRIVE;
    unsigned others = tells & ~(frequent | TS_NOTIFY_ENGINE | TS_NOTIFY_FILES_WAITING);

    return others == 0 && (tells & frequent) != 0;
}

unsigned ts_ipnbus_unstreamed_reads(bool policy_streamed)
{
    unsigned reads = TS_READ_SHARES | TS_READ_FILES | TS_READ_SUGGESTION;

    return policy_streamed ? reads : reads | TS_READ_POLICY;
}

bool ts_ipnbus_read_all(int64_t full_at, int64_t now, int64_t next_us)
{
    if (now - full_at >= TS_IPNBUS_FULL_READ_US - TS_IPNBUS_SLACK_US)
        return true;
    return next_us > 0 && full_at + TS_IPNBUS_FULL_READ_US < now + next_us - TS_IPNBUS_SLACK_US;
}

int ts_ipnbus_backoff_ms(unsigned failures)
{
    int ms = 1000;

    for (unsigned i = 1; i < failures && ms < 60000; i++)
        ms *= 2;
    return ms < 60000 ? ms : 60000;
}
