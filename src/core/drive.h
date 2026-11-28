/*
 * Taildrive: the folders this device shares with the tailnet, as tailscaled 1.64 and newer keep
 * them for the account in use. GET /localapi/v0/drive/shares lists them by name; PUT adds one, or
 * replaces the one of its name; POST renames one; DELETE removes one. tailscaled answers each with
 * 403 while the tailnet's policy doesn't give this device the drive:share attribute, and an older
 * one, or one built without Taildrive, with 404. Other devices reach a share as the tailnet's
 * policy grants them tailscale.com/cap/drive, at /TAILNET/DEVICE/NAME on Taildrive's WebDAV
 * server, which tailscaled runs at 100.100.100.100:8080 for this device's apps, while it's
 * connected, and which lists other devices' shares to a device the policy gives drive:access.
 */
#ifndef TAILSPIN_DRIVE_H
#define TAILSPIN_DRIVE_H

#include <stdbool.h>
#include <stddef.h>

#define TS_DRIVE_SHARES_PATH "/localapi/v0/drive/shares"

/* The node attributes the tailnet's policy gives a device that may share folders, and one that may
 * open other devices' shares. */
#define TS_DRIVE_SHARE_ATTR "drive:share"
#define TS_DRIVE_ACCESS_ATTR "drive:access"

/* The grant through which the tailnet's policy lets devices reach others' shares. */
#define TS_DRIVE_GRANT "tailscale.com/cap/drive"

/* Taildrive's WebDAV server, as GVfs names it. */
#define TS_DRIVE_URI "dav://100.100.100.100:8080/"

/* A share. Strings are never NULL. */
typedef struct {
    char *name; /* how other devices see it, as tailscaled keeps it: see ts_drive_name_normalize */
    char *path; /* the folder on this device */
    char *as;   /* the user whose rights tailscaled reads and writes the folder with; "" for none */
} ts_drive_share;

typedef struct {
    ts_drive_share *shares; /* as tailscaled lists them, by name */
    size_t n_shares;
} ts_drive_shares;

/*
 * Parses tailscaled's list: a JSON array of shares, {"name": NAME, "path": PATH, "who": USER},
 * or null for none. tailscaled leaves out a field that's empty, and fields Tailspin doesn't know,
 * as bookmarkData, are passed over. On failure, when the answer isn't such an array or null, an
 * element isn't an object, a share has no name, a name, path or user isn't a string or holds
 * U+0000, or memory runs out, returns false and leaves *out empty. *out mustn't overlap
 * json[0, len), as it's emptied first.
 */
bool ts_drive_shares_parse(const char *json, size_t len, ts_drive_shares *out);
void ts_drive_shares_clear(ts_drive_shares *shares);

/* The share named name, or NULL. */
const ts_drive_share *ts_drive_shares_find(const ts_drive_shares *shares, const char *name);

/* What tailscaled makes of a share's name. */
typedef enum {
    TS_DRIVE_NAME_OK,
    TS_DRIVE_NAME_EMPTY,   /* nothing but spaces */
    TS_DRIVE_NAME_INVALID, /* a character tailscaled refuses */
} ts_drive_name_check;

/*
 * Writes text into out, which has room for strlen(text) + 1 bytes and mustn't overlap text, as
 * tailscaled keeps a share's name: in lower case, without the spaces around it. tailscaled takes
 * the letters a to z, the digits, the underscore, parentheses and spaces in it, and refuses the
 * rest. Tailspin takes ASCII alone, so it may refuse a name tailscaled takes, as one with a
 * no-break space at its end, but makes the same of each name it takes. out is "" unless
 * TS_DRIVE_NAME_OK.
 */
ts_drive_name_check ts_drive_name_normalize(const char *text, char *out);

/*
 * A share's name for a folder named folder, which tailscaled takes and the shares taken don't have
 * (taken may be NULL): its name in lower case, each run of characters tailscaled refuses as one
 * underscore, without spaces around it; "folder" for a name with neither a letter nor a digit
 * left; and " (2)", " (3)" and so on after it while that's taken. malloc'd; NULL if memory ran out.
 */
char *ts_drive_name_for_folder(const char *folder, const ts_drive_shares *taken);

/* The body of the PUT that shares the folder at path, UTF-8, as name: {"name":NAME,"path":PATH}.
 * malloc'd; NULL if path isn't UTF-8, or memory ran out. */
char *ts_drive_share_body(const char *name, const char *path);

/* The body of the POST that renames the share from to to: ["FROM","TO"]. malloc'd; NULL if a name
 * isn't UTF-8, or memory ran out. */
char *ts_drive_rename_body(const char *from, const char *to);

/*
 * Where the file manager finds the folders other devices share with this one, through GVfs: the
 * tailnet's folder on Taildrive's server, TS_DRIVE_URI, the tailnet's name, as the status gives
 * it, and a slash, the name's bytes but letters, digits, "-", ".", "_" and "~" percent-encoded, and
 * the dots of a name of dots alone, which would name another folder; or TS_DRIVE_URI alone for no
 * name. malloc'd; NULL if memory ran out.
 */
char *ts_drive_folder_uri(const char *tailnet);

#endif
