/*
 * The administrator's policy for Tailspin: a key file root keeps,
 * /etc/tailspin/policy.ini, whose one group, [Policy], locks or hides what
 * Tailspin can change (see core/policy.h), as each key says. GLib alone, so
 * the tests can read their own.
 */
#ifndef TAILSPIN_POLICY_FILE_H
#define TAILSPIN_POLICY_FILE_H

#include <glib.h>

#include "core/policy.h"

/* The group the policy's keys go in. */
#define TS_POLICY_GROUP "Policy"

/* The policy as read. */
typedef struct {
    ts_policy policy;
    /* Why, when policy.state is TS_POLICY_FAILED, for people, naming the file: "PATH couldn't be
     * read: REASON" or "PATH isn't a valid policy: REASON". Else NULL. */
    char *error;
} TsPolicy;

/* Where Tailspin reads its policy: /etc/tailspin/policy.ini, but in the tests' build. */
const char *ts_policy_file_path(void);

/*
 * Reads the policy at path. Nothing there, nor in place of a folder on the
 * way, is no policy; a file that can't be read, or isn't a valid policy,
 * locks every item, and says why: a link to a file, or a folder, that isn't
 * there, a file where a folder should be, one that isn't a regular file, or
 * is over 64 KiB, holds a NUL byte or isn't a key file, has no [Policy]
 * group, as an empty file, or a group other than it, a key there of none of
 * the items, or one set twice, or a value other than show, lock and hide.
 * Values may have spaces around them. Never NULL.
 */
TsPolicy *ts_policy_read(const char *path);
void ts_policy_free(TsPolicy *policy);

/* What a refused action says after what failed: "Couldn't switch accounts: WHY". */
char *ts_policy_refusal(const TsPolicy *policy);

/* What a locked item says of itself: "Locked by this computer's administrator". */
const char *ts_policy_lock_reason(const TsPolicy *policy);

/* What an item that tailscaled's policy sets says of itself, naming the setting, key. */
char *ts_policy_enforced_reason(ts_policy_item item, const char *key);

/* What the window says of a policy that couldn't be read, or isn't valid, naming the file and
 * what's wrong; NULL for any other. */
char *ts_policy_banner(const TsPolicy *policy);

#endif
