/*
 * tailscaled's IPN bus, the stream of events `tailscale status --watch` reads: GET
 * /localapi/v0/watch-ipn-bus answers 200, then sends each ipn.Notify as a line of JSON, in a
 * chunked body that lasts as long as the watch does. tailscaled 1.34 added it; older ones answer
 * 404, and 1.34 to 1.42 answer 403 to a user who isn't root or its operator. What it tells, and
 * what it doesn't, so that it's read instead:
 *
 * - tailscaled's state, its prefs, a login finished or awaiting the user, problems it reports,
 *   the files it receives, the exit node it recommends, and, from 1.102 on, its system policy;
 * - this device's and the others' changes, joining and leaving: until 1.96, as its whole network
 *   map; in 1.98, as that, or for a watch that asks for them, as Tailspin's does, as each device's
 *   changes but for whole network maps; from 1.100 on, on Linux, as this device's own node, and
 *   each device that changed, only to a watch that asks for them;
 * - the folders this device shares through Taildrive, as they change, from 1.64 on;
 * - never which way traffic to each device goes, nor whether any goes, nor the bytes counted for
 *   it, nor what this device shares through Tailscale Serve (its serve configuration), nor the
 *   Tailscale Services this device can reach, nor a file another app deleted, nor an account
 *   another app removed but the one in use. The status, the serve configuration and the files are
 *   read every so often, the services as the devices change, and everything once a minute, which
 *   also covers a message tailscaled dropped: before 1.104, it drops those a watch's queue has no
 *   room for.
 *
 * Reading the stream is pure here: the reader takes the answer's bytes as they come, in whatever
 * pieces, and hands on each message; ts_notify_parse says what one tells of.
 */
#ifndef TAILSPIN_IPNBUS_H
#define TAILSPIN_IPNBUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "http.h"
#include "status.h"

/*
 * The ipn.NotifyWatchOpt bits Tailspin asks for: the first message carries tailscaled's state and
 * its prefs; no private keys, which 1.54 to 1.90 refuse to stream to a user who isn't root or its
 * operator, unless asked; each device's changes too (1.98), as small patches where they fit
 * (1.100); and tailscaled's system policy, first and as it changes (1.102). A tailscaled takes the
 * bits it knows and passes over the others. Never asked for: the initial network map, which 1.104
 * refuses, and engine updates, which have tailscaled read its own counters every 2 seconds, and
 * send them, even while nothing moves.
 */
#define TS_IPNBUS_INITIAL_STATE (UINT64_C(1) << 1)
#define TS_IPNBUS_INITIAL_PREFS (UINT64_C(1) << 2)
#define TS_IPNBUS_NO_PRIVATE_KEYS (UINT64_C(1) << 4)
#define TS_IPNBUS_PEER_CHANGES (UINT64_C(1) << 12)
#define TS_IPNBUS_PEER_PATCHES (UINT64_C(1) << 15)
#define TS_IPNBUS_POLICY (UINT64_C(1) << 17)
#define TS_IPNBUS_MASK                                                                             \
    (TS_IPNBUS_INITIAL_STATE | TS_IPNBUS_INITIAL_PREFS | TS_IPNBUS_NO_PRIVATE_KEYS |               \
     TS_IPNBUS_PEER_CHANGES | TS_IPNBUS_PEER_PATCHES | TS_IPNBUS_POLICY)

/* The request, with that mask in decimal. */
#define TS_IPNBUS_PATH "/localapi/v0/watch-ipn-bus?mask=167958"

/*
 * The same, with tailscaled's rate limit too, which 1.80 to 1.100 take, sending a busy tailnet's
 * network maps and device changes at most every 3 seconds, and 1.102 and newer refuse with 400,
 * 1.102 as Tailspin asks for devices' changes too: Tailspin asks for it first, and asks without it
 * once refused.
 */
#define TS_IPNBUS_RATE_LIMIT (UINT64_C(1) << 8)
#define TS_IPNBUS_LIMITED_PATH "/localapi/v0/watch-ipn-bus?mask=168214"

/* While the stream is up, how long apart Tailspin reads everything, in microseconds: what the
 * stream never tells, such as an account another app removed, and what tailscaled dropped. */
#define TS_IPNBUS_FULL_READ_US (INT64_C(60) * 1000000)

/* How much sooner than its time a read may come, in microseconds, as timers that count whole
 * seconds fire up to a quarter of a second early. */
#define TS_IPNBUS_SLACK_US (INT64_C(500000))

/* The most of the answer's head the reader takes. */
#define TS_IPNBUS_MAX_HEAD (64u * 1024u)

/* The longest message the reader keeps; a longer one, as the network map of a very large tailnet
 * an old tailscaled sends, is passed over, as one unread. */
#define TS_IPNBUS_MAX_MESSAGE (16u * 1024u * 1024u)

/* The most of a refusal's body the reader keeps, which says why. */
#define TS_IPNBUS_MAX_REFUSAL 4096u

typedef enum {
    TS_IPNBUS_MORE,          /* every byte taken: more may come */
    TS_IPNBUS_ENDED,         /* the stream ended, as tailscaled ends it: no more will come */
    TS_IPNBUS_STOPPED,       /* the message callback said to stop */
    TS_IPNBUS_REFUSED,       /* tailscaled answered with a status other than 200, all of it read */
    TS_IPNBUS_ERR_MALFORMED, /* the answer isn't HTTP, or its head is too long, or a chunk is bad */
    TS_IPNBUS_ERR_TRUNCATED, /* the connection ended in the answer's head, or in a refusal's body */
    TS_IPNBUS_ERR_NOMEM,
} ts_ipnbus_result;

/*
 * Called with each message: a line of JSON, without its line break, of len bytes, which the
 * reader keeps only for the call; or json NULL and len 0 for one longer than
 * TS_IPNBUS_MAX_MESSAGE, passed over. Returns false to stop reading.
 */
typedef bool (*ts_ipnbus_message_fn)(const char *json, size_t len, void *data);

/* The reader: its fields are its own, but status, refusal and refusal_len, which it sets. */
typedef struct {
    int phase;
    ts_http_framing framing;
    uint64_t left;    /* a body with a length: its bytes still to come */
    int chunk_state;
    uint64_t chunk_left; /* in a chunk: its bytes still to come; in its size: the size so far */
    bool chunk_digits;   /* its size has a digit */
    char *buf;        /* the answer's head as it comes, then the message as it comes */
    size_t len;
    size_t cap;
    bool line_ended;  /* the head's first line has ended */
    unsigned head_parses; /* how many times the head was parsed, which the tests count */
    bool skipping;    /* in a message too long to keep */
    ts_ipnbus_result result; /* once it isn't TS_IPNBUS_MORE, every call returns it */
    int status;       /* the answer's status, once its head came; 0 before */
    char *refusal;    /* a refusal's body, at most TS_IPNBUS_MAX_REFUSAL bytes, NUL-terminated; NULL
                       * till the answer's head says it's one. ts_ipnbus_reader_free frees it,
                       * unless the caller takes it, setting it to NULL, to free it itself */
    size_t refusal_len;
} ts_ipnbus_reader;

void ts_ipnbus_reader_init(ts_ipnbus_reader *r);
void ts_ipnbus_reader_free(ts_ipnbus_reader *r);

/*
 * Takes the next n bytes of tailscaled's answer, data being NULL only if n is 0: its head, then its
 * body, chunked, of a length or till the connection ends, each line of which goes to fn, as it
 * ends, with data. Lines that are empty are passed over, as is a carriage return before a line's
 * break. Returns TS_IPNBUS_MORE while the stream goes on; else why it ended, and the same again for
 * each call after, which takes nothing.
 */
ts_ipnbus_result ts_ipnbus_reader_feed(ts_ipnbus_reader *r, const char *data, size_t n,
                                       ts_ipnbus_message_fn fn, void *fn_data);

/*
 * The connection ended after what came: TS_IPNBUS_ENDED for a stream, whose body the connection's
 * end ends, or which it cuts short, a message left unfinished being dropped; TS_IPNBUS_REFUSED for
 * a refusal whose body it ends; TS_IPNBUS_ERR_TRUNCATED before the head, or a refusal's body, came
 * whole. A result already reached stands.
 */
ts_ipnbus_result ts_ipnbus_reader_close(ts_ipnbus_reader *r);

/* What a message tells of: these, or'd. Each is a field of the message that isn't null. */
enum {
    TS_NOTIFY_STATE = 1u << 0,      /* State: tailscaled's state, in state */
    TS_NOTIFY_PREFS = 1u << 1,      /* Prefs */
    TS_NOTIFY_LOGGED_IN = 1u << 2,  /* LoginFinished */
    TS_NOTIFY_LOGIN_URL = 1u << 3,  /* BrowseToURL: a login awaits the user */
    TS_NOTIFY_DEVICES = 1u << 4,    /* NetMap, SelfChange, PeerChanges, PeersChanged, PeersRemoved,
                                     * PeerChangedPatch, UserProfiles or InitialStatus */
    TS_NOTIFY_FILES = 1u << 5,      /* IncomingFiles: files coming, or come */
    TS_NOTIFY_HEALTH = 1u << 6,     /* Health: the problems it reports */
    TS_NOTIFY_SUGGESTION = 1u << 7, /* SuggestedExitNode */
    TS_NOTIFY_POLICY = 1u << 8,     /* Policy: its system policy */
    TS_NOTIFY_ENGINE = 1u << 9,     /* Engine: its counters, which another watch may ask for */
    TS_NOTIFY_ERROR = 1u << 10,     /* ErrMessage, in error */
    TS_NOTIFY_UNREAD = 1u << 11,    /* a message too long to keep, or that isn't a JSON object: what
                                     * it tells of isn't known */
    TS_NOTIFY_FILES_WAITING = 1u << 12, /* FilesWaiting: files wait to be saved, which tailscaled
                                         * says with every message while they do, so that it's a
                                         * change only to a reader that knows of none */
    TS_NOTIFY_DRIVE = 1u << 13, /* DriveShares: the folders this device shares through Taildrive,
                                 * which tailscaled sends as they change, and 1.64 to 1.72 with
                                 * each network map too */
};

typedef struct {
    unsigned tells;         /* TS_NOTIFY_*: what it tells of */
    ts_backend_state state; /* with TS_NOTIFY_STATE: TS_BACKEND_UNKNOWN for one Tailspin doesn't
                             * know, as InUseOtherUser, which Linux never has */
    char *error;            /* with TS_NOTIFY_ERROR: ErrMessage, malloc'd; else NULL */
    char *suggested;        /* with TS_NOTIFY_SUGGESTION: the exit node recommended, by stable ID,
                             * malloc'd, "" for no string; else NULL */
} ts_notify;

/*
 * Reads a message, json NULL and len 0 for one passed over as too long: what it tells of, as
 * TS_NOTIFY_UNREAD for one that isn't a JSON object; false, with *out cleared, only when memory
 * runs out. Fields it doesn't know are passed over.
 */
bool ts_notify_parse(const char *json, size_t len, ts_notify *out);
void ts_notify_clear(ts_notify *notify);

/* What a read of tailscaled's state reads besides its status, which every read reads: these,
 * or'd. */
enum {
    TS_READ_PREFS = 1u << 0,
    TS_READ_PROFILES = 1u << 1,   /* the accounts */
    TS_READ_FILES = 1u << 2,      /* the files received, waiting to be saved */
    TS_READ_SERVICES = 1u << 3,   /* the Tailscale Services this device can reach */
    TS_READ_SHARES = 1u << 4,     /* what this device shares */
    TS_READ_POLICY = 1u << 5,     /* tailscaled's system policy */
    TS_READ_SUGGESTION = 1u << 6, /* the exit node it recommends, when it's time to ask */
    TS_READ_DRIVE = 1u << 7,      /* the folders this device shares through Taildrive */
};
#define TS_READ_ALL                                                                                \
    (TS_READ_PREFS | TS_READ_PROFILES | TS_READ_FILES | TS_READ_SERVICES | TS_READ_SHARES |        \
     TS_READ_POLICY | TS_READ_SUGGESTION | TS_READ_DRIVE)

/*
 * Whether a message that tells this calls for a read of tailscaled's state, and of what, in *reads
 * (TS_READ_*): everything after a change of state or prefs, a login finished, an error, or one
 * unread; the services and the exit node recommended after the devices change; the exit node
 * recommended when a message tells of one; the files as they come; its policy as it changes;
 * Taildrive's shares as they change; the status alone for a login awaited and its problems. Engine
 * updates, which another watch may ask for, call for none, nor files said to wait, which the reader
 * that knows of none adds as TS_NOTIFY_FILES.
 */
bool ts_notify_reads(unsigned tells, unsigned *reads);

/* Whether the read a message that tells this calls for may wait, spaced from the read before it,
 * as a large tailnet's tailscaled sends such messages many times a second, as its own rate limit
 * for watches spaced them only from 1.80 to 1.100 (TS_IPNBUS_RATE_LIMIT): one that tells of devices
 * alone, or of Taildrive's shares, which 1.64 to 1.72 send with each network map, or is unread, as
 * an old tailscaled's network map too long to keep is. Engine updates aside, as they call for none,
 * and files said to wait, as every message says so while they do. */
bool ts_notify_spaced(unsigned tells);

/*
 * What the stream doesn't tell, which a read every so often keeps up to date besides the status,
 * which has each device's connection and traffic: what this device shares; the files waiting, one
 * of which another app may delete unsaid; the exit node recommended, once it's time to ask; and
 * tailscaled's system policy, unless policy_streamed, as from 1.102 on.
 */
unsigned ts_ipnbus_unstreamed_reads(bool policy_streamed);

/*
 * Whether a read that begins at now, in microseconds, reads everything while the stream is up,
 * full_at being when the last read of everything began: as TS_IPNBUS_FULL_READ_US has gone by
 * since, but for TS_IPNBUS_SLACK_US; or as it would go by before the read after, which comes
 * next_us later, as the poll's next does, so that everything is read within the minute. next_us is
 * 0 for a read with none after it to wait for.
 */
bool ts_ipnbus_read_all(int64_t full_at, int64_t now, int64_t next_us);

/* How long to wait before watching again after failures failed tries in a row, 1 or more, in
 * milliseconds: a second, then twice as long each time, up to a minute. */
int ts_ipnbus_backoff_ms(unsigned failures);

#endif
