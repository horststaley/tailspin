/* Taildrop, Tailscale's file sharing: what tailscaled's LocalAPI file requests take and give. */
#ifndef TAILSPIN_TAILDROP_H
#define TAILSPIN_TAILDROP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Whether files can be sent to a peer, as status's TaildropTarget says (ipnstate.TaildropTargetStatus). */
typedef enum {
    TS_TAILDROP_UNKNOWN = 0, /* tailscaled didn't say, as an older one doesn't */
    TS_TAILDROP_AVAILABLE = 1,
    TS_TAILDROP_NO_NETMAP = 2,
    TS_TAILDROP_NOT_RUNNING = 3,
    TS_TAILDROP_MISSING_CAP = 4, /* the tailnet doesn't let this device share files */
    TS_TAILDROP_OFFLINE = 5,
    TS_TAILDROP_NO_PEER_INFO = 6,
    TS_TAILDROP_UNSUPPORTED_OS = 7,
    TS_TAILDROP_NO_PEER_API = 8,
    TS_TAILDROP_OTHER_USER = 9, /* someone else's, and the access controls don't make it a target */
} ts_taildrop_target;

/* The target from status's number; one tailscaled may add later is unknown. */
ts_taildrop_target ts_taildrop_target_from_int(int64_t n);

/* Whether to offer sending files to a peer: available, or unknown, when tailscaled decides. */
bool ts_taildrop_can_send(ts_taildrop_target target);

/* Why files can't be sent to such a peer, for people; "" when they can. */
const char *ts_taildrop_target_reason(ts_taildrop_target target);

/* The waiting files' list. */
#define TS_TAILDROP_FILES_PATH "/localapi/v0/files/"

/* Whether s is one path segment that names something in its folder: not empty, ".", ".." or
 * holding a '/'. */
bool ts_taildrop_name_ok(const char *s);

/* "/localapi/v0/file-put/ID/NAME", both percent-escaped; malloc'd, NULL if either fails
 * ts_taildrop_name_ok or memory ran out. */
char *ts_taildrop_put_path(const char *stable_id, const char *name);

/* "/localapi/v0/files/NAME", NAME percent-escaped; malloc'd, NULL if it fails ts_taildrop_name_ok
 * or memory ran out. */
char *ts_taildrop_file_path(const char *name);

/*
 * A name the receiving device takes for a file called local_name here, which
 * may hold any bytes but '/', sent from the device whose stable ID is
 * sender_id, to a device that runs Windows or not: valid UTF-8, without
 * / \ : * " < > | or control and format characters, which become '_', nor
 * spaces at either end; not ".", "..", or ending in ".partial" or ".deleted";
 * short enough that the receiver's unfinished copy, "NAME.SENDER_ID.partial",
 * takes at most 255 bytes, cut before the extension; and for Windows, without
 * '?', which becomes '_' too, and not a device's name, such as "con" or "aux.c",
 * which gets a '_' after it. Without Unicode's tables, a character Unicode
 * hasn't assigned stays, and the receiver refuses the name; but U+2065, which
 * lies among the format characters U+2060 to U+206F, becomes '_' with them.
 * malloc'd, NULL if memory ran out.
 */
char *ts_taildrop_send_name(const char *local_name, const char *sender_id, bool to_windows);

/*
 * Whether a response is tailscaled's own refusal of a file request, 403 "file
 * access denied", as it answers a user who isn't root or its operator; the
 * receiving device's 403, which file-put relays, says something else.
 */
bool ts_taildrop_access_denied(int status, const char *body, size_t len);

typedef struct {
    char *name; /* as tailscaled names it, unescaped */
    int64_t size;
} ts_waiting_file;

/*
 * Parses the files tailscaled received and keeps for this device's user: an
 * array, or null for none. On failure returns false with *out NULL, *n 0.
 */
bool ts_taildrop_parse_waiting(const char *json, size_t len, ts_waiting_file **out, size_t *n);
void ts_waiting_files_free(ts_waiting_file *files, size_t n);

#endif
