/*
 * The window's reading of the administrator's policy: how each item shows by it and by tailscaled's
 * policy, and why; and which of the window's actions that leaves enabled. Only these functions
 * change it.
 */
#ifndef TAILSPIN_WINDOW_POLICY_H
#define TAILSPIN_WINDOW_POLICY_H

#include <glib.h>

#include "core/policy.h"
#include "ui/client.h"
#include "ui/policy-file.h"

typedef struct _TsWindowPolicy TsWindowPolicy;

/* Before a read, no policy, and every item shown, with no reason. */
TsWindowPolicy *ts_window_policy_new(void);
void ts_window_policy_free(TsWindowPolicy *policy);

/* Reads the administrator's policy again, and works out how each item shows, by it and by
 * tailscaled's policy as snapshot, if not NULL, read it, and why, and the banner. */
void ts_window_policy_read(TsWindowPolicy *policy, const TsSnapshot *snapshot);

/* The policy last read, or NULL before a read. */
const TsPolicy *ts_window_policy_get(const TsWindowPolicy *policy);

/* How an item, which must be one, shows, and why it's locked or enforced, or NULL. */
ts_item_state ts_window_policy_state(const TsWindowPolicy *policy, ts_policy_item item);
const char *ts_window_policy_reason(const TsWindowPolicy *policy, ts_policy_item item);

/* Why everything is locked, when the policy can't be used, or NULL. */
const char *ts_window_policy_banner(const TsWindowPolicy *policy);

/* Whether snapshot, the last read that worked, or NULL, shows this device logged out
 * (ts_logged_out), and no login link is awaited, nor a logout or a switch (changing): as the
 * control server may be changed, the policies aside. */
gboolean ts_window_logged_out_idle(const TsSnapshot *snapshot, gboolean login_pending,
                                   gboolean changing);

/* Whether the login page's Change… may change the control server: logged out and idle, as above,
 * and as the policies show the item. */
gboolean ts_window_policy_can_change_control_server(const TsWindowPolicy *policy,
                                                    const TsSnapshot *snapshot,
                                                    gboolean login_pending, gboolean changing);

/* Which of the window's actions are enabled, and their states. */
typedef struct {
    gboolean logout;
    gboolean account;
    gboolean add_account;
    gboolean admin_console;
    gboolean use_exit_node;
    gboolean uses_exit_node; /* use-exit-node's state */
    gboolean show_this_device;
    gboolean copy_address;
    gboolean exit_node; /* its state is ts_exit_node_choice's */
    gboolean offer_route;
    gboolean share_port;
    gboolean share_folder;
    gboolean open_shared_folders;
    gboolean control_server;
} TsWindowEnabled;

/* The actions enabled for snapshot, the last read that worked, or NULL, under the policy last
 * read, while a login link is awaited, or a logout or a switch (changing), or not. */
void ts_window_policy_enabled(const TsWindowPolicy *policy, const TsSnapshot *snapshot,
                              gboolean login_pending, gboolean changing, TsWindowEnabled *out);

#endif
