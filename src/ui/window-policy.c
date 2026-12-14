#include "ui/window-policy.h"

#include "core/drive.h"
#include "core/prefs.h"
#include "core/status.h"
#include "core/suggest.h"
#include "ui/exit-node-menu.h"
#include "ui/file-sharing-page.h"
#include "ui/sharing-page.h"
#include "ui/tray-status.h"

struct _TsWindowPolicy {
    TsPolicy *policy; /* the administrator's, as last read */
    ts_item_state item_states[TS_POLICY_N_ITEMS]; /* by it, and tailscaled's, as last read */
    char *item_reasons[TS_POLICY_N_ITEMS];        /* why each locked one is, or NULL */
    char *banner; /* why everything is locked, when the policy can't be used, or NULL */
};

TsWindowPolicy *ts_window_policy_new(void)
{
    return g_new0(TsWindowPolicy, 1);
}

void ts_window_policy_free(TsWindowPolicy *policy)
{
    ts_policy_free(policy->policy);
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        g_free(policy->item_reasons[i]);
    g_free(policy->banner);
    g_free(policy);
}

void ts_window_policy_read(TsWindowPolicy *policy, const TsSnapshot *snapshot)
{
    static const ts_prefs no_prefs;
    const ts_daemon_policy *daemon = snapshot != NULL ? &snapshot->daemon_policy : NULL;
    const ts_prefs *prefs = snapshot != NULL ? &snapshot->prefs : &no_prefs;

    ts_policy_free(policy->policy);
    policy->policy = ts_policy_read(ts_policy_file_path());
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        ts_policy_item item = (ts_policy_item)i;
        const char *key = daemon != NULL ? ts_daemon_policy_sets(daemon, item, prefs) : NULL;

        policy->item_states[i] =
            ts_policy_item_state(&policy->policy->policy, daemon, item, prefs);
        g_clear_pointer(&policy->item_reasons[i], g_free);
        if (policy->item_states[i] == TS_ITEM_LOCKED)
            policy->item_reasons[i] = g_strdup(ts_policy_lock_reason(policy->policy));
        else if (policy->item_states[i] == TS_ITEM_ENFORCED && key != NULL)
            policy->item_reasons[i] = ts_policy_enforced_reason(item, key);
    }
    g_free(policy->banner);
    policy->banner = ts_policy_banner(policy->policy);
}

const TsPolicy *ts_window_policy_get(const TsWindowPolicy *policy)
{
    return policy->policy;
}

ts_item_state ts_window_policy_state(const TsWindowPolicy *policy, ts_policy_item item)
{
    return policy->item_states[item];
}

const char *ts_window_policy_reason(const TsWindowPolicy *policy, ts_policy_item item)
{
    return policy->item_reasons[item];
}

const char *ts_window_policy_banner(const TsWindowPolicy *policy)
{
    return policy->banner;
}

gboolean ts_window_logged_out_idle(const TsSnapshot *snapshot, gboolean login_pending,
                                   gboolean changing)
{
    return snapshot != NULL && ts_logged_out(snapshot->status.backend_state, &snapshot->prefs) &&
           !login_pending && !changing;
}

gboolean ts_window_policy_can_change_control_server(const TsWindowPolicy *policy,
                                                    const TsSnapshot *snapshot,
                                                    gboolean login_pending, gboolean changing)
{
    return ts_window_logged_out_idle(snapshot, login_pending, changing) &&
           policy->item_states[TS_POLICY_CONTROL_SERVER] == TS_ITEM_SHOWN;
}

void ts_window_policy_enabled(const TsWindowPolicy *policy, const TsSnapshot *snapshot,
                              gboolean login_pending, gboolean changing, TsWindowEnabled *out)
{
    const ts_item_state *states = policy->item_states;

    /* What the policies lock, or hide, can't be done. */
    out->logout = snapshot != NULL && !changing && states[TS_POLICY_LOG_OUT] == TS_ITEM_SHOWN &&
                  ts_can_log_out(snapshot->status.backend_state, &snapshot->prefs);
    out->account = snapshot != NULL && snapshot->have_profiles && !changing &&
                   states[TS_POLICY_ACCOUNTS] == TS_ITEM_SHOWN;
    out->add_account = states[TS_POLICY_ACCOUNTS] == TS_ITEM_SHOWN;
    out->admin_console = snapshot != NULL && states[TS_POLICY_ADMIN_CONSOLE] == TS_ITEM_SHOWN &&
                         ts_prefs_admin_console_url(&snapshot->prefs) != NULL;
    out->use_exit_node = snapshot != NULL && !changing &&
                         states[TS_POLICY_EXIT_NODES] == TS_ITEM_SHOWN &&
                         ts_use_exit_node_available(&snapshot->prefs, &snapshot->status,
                                                    &snapshot->suggestion);
    out->uses_exit_node = snapshot != NULL && ts_prefs_uses_exit_node(&snapshot->prefs);
    out->show_this_device = ts_tray_device_address(snapshot) != NULL;
    out->copy_address = ts_tray_device_address(snapshot) != NULL;
    out->exit_node = ts_exit_node_can_pick(snapshot) && !changing &&
                     states[TS_POLICY_EXIT_NODES] == TS_ITEM_SHOWN;
    out->offer_route =
        snapshot != NULL && !changing && states[TS_POLICY_OFFER_ROUTES] == TS_ITEM_SHOWN;
    out->share_port = snapshot != NULL && !changing && states[TS_POLICY_SERVE] == TS_ITEM_SHOWN &&
                      ts_sharing_unavailable(snapshot) == TS_SHARING_AVAILABLE;
    out->share_folder = snapshot != NULL && !changing &&
                        states[TS_POLICY_TAILDRIVE] == TS_ITEM_SHOWN &&
                        ts_file_sharing_unavailable(snapshot) == TS_FILE_SHARING_AVAILABLE;
    out->open_shared_folders = snapshot != NULL && states[TS_POLICY_TAILDRIVE] != TS_ITEM_HIDDEN &&
                               ts_drive_access_problem(snapshot) == NULL;
    out->control_server =
        ts_window_policy_can_change_control_server(policy, snapshot, login_pending, changing);
}
