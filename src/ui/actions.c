#include "ui/actions.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/prefs.h"
#include "core/profiles.h"
#include "core/status.h"
#include "core/suggest.h"
#include "ui/accounts.h"
#include "ui/client.h"
#include "ui/policy-file.h"
#include "ui/search.h"

/* An action no policy item covers. */
#define NO_ITEM TS_POLICY_N_ITEMS

static const struct {
    const char *name;
    gboolean takes_target;
    const char *what;    /* what failed, for people */
    ts_policy_item item; /* what of it the administrator's policy can lock, or NO_ITEM */
} action_info[TS_N_ACTIONS] = {
    [TS_ACTION_CONNECT] = {"connect", FALSE, N_("Couldn't connect"), NO_ITEM},
    [TS_ACTION_DISCONNECT] = {"disconnect", FALSE, N_("Couldn't disconnect"), NO_ITEM},
    [TS_ACTION_USE_EXIT_NODE] = {"use-exit-node", FALSE, N_("Couldn't turn on the exit node"),
                                 TS_POLICY_EXIT_NODES},
    [TS_ACTION_EXIT_NODE] = {"exit-node", TRUE, N_("Couldn't change the exit node"),
                             TS_POLICY_EXIT_NODES},
    [TS_ACTION_STOP_USING_EXIT_NODE] = {"stop-using-exit-node", FALSE,
                                        N_("Couldn't stop using the exit node"), TS_POLICY_EXIT_NODES},
    [TS_ACTION_SWITCH_ACCOUNT] = {"switch-account", TRUE, N_("Couldn't switch accounts"),
                                  TS_POLICY_ACCOUNTS},
};

static const GDBusErrorEntry error_entries[] = {
    {TS_ACTIONS_ERROR_FAILED, "io.github.horststaley.Tailspin.Error.Failed"},
    {TS_ACTIONS_ERROR_REFUSED, "io.github.horststaley.Tailspin.Error.Refused"},
    {TS_ACTIONS_ERROR_NOT_OPERATOR, "io.github.horststaley.Tailspin.Error.NotOperator"},
    {TS_ACTIONS_ERROR_NO_EXIT_NODE, "io.github.horststaley.Tailspin.Error.NoExitNode"},
    {TS_ACTIONS_ERROR_NO_ACCOUNT, "io.github.horststaley.Tailspin.Error.NoAccount"},
    {TS_ACTIONS_ERROR_NOT_LOGGED_IN, "io.github.horststaley.Tailspin.Error.NotLoggedIn"},
    {TS_ACTIONS_ERROR_NOT_APPROVED, "io.github.horststaley.Tailspin.Error.NotApproved"},
    {TS_ACTIONS_ERROR_LOCKED, "io.github.horststaley.Tailspin.Error.Locked"},
};

GQuark ts_actions_error_quark(void)
{
    static gsize quark;

    g_dbus_error_register_error_domain("ts-actions-error-quark", &quark, error_entries,
                                       G_N_ELEMENTS(error_entries));
    return (GQuark)quark;
}

const char *ts_action_get_name(ts_action action)
{
    g_return_val_if_fail(action < TS_N_ACTIONS, NULL);
    return action_info[action].name;
}

gboolean ts_action_from_name(const char *name, ts_action *action)
{
    for (int i = 0; i < TS_N_ACTIONS; i++) {
        if (strcmp(action_info[i].name, name) == 0) {
            *action = (ts_action)i;
            return TRUE;
        }
    }
    return FALSE;
}

gboolean ts_action_takes_target(ts_action action)
{
    g_return_val_if_fail(action < TS_N_ACTIONS, FALSE);
    return action_info[action].takes_target;
}

const char *ts_action_get_failure(ts_action action)
{
    g_return_val_if_fail(action < TS_N_ACTIONS, NULL);
    return _(action_info[action].what);
}

const char *ts_action_failure_reason(ts_action action, const char *message)
{
    char *prefix;
    const char *why = message;

    g_return_val_if_fail(action < TS_N_ACTIONS, message);
    /* What failed, as each of the actions' errors puts it before why: with "%s: %s" alone. */
    prefix = g_strdup_printf(_("%s: %s"), ts_action_get_failure(action), "");
    if (g_str_has_prefix(message, prefix))
        why += strlen(prefix);
    g_free(prefix);
    return why;
}

struct _TsActions {
    GObject parent_instance;

    ts_localapi_addr addr;
    GQueue runs;      /* the actions asked for, as GTasks: the first runs while running is set */
    gboolean running;
    gboolean starting; /* the first waiting starts from the main loop, as start_waiting */
    /* held while the action runs, or NULL; while starting, that held by the one that ended */
    GApplication *app;
};

G_DEFINE_FINAL_TYPE(TsActions, ts_actions, G_TYPE_OBJECT)

enum { STARTED, SENT, DONE, N_SIGNALS };
static guint signals[N_SIGNALS];

/* An action asked for: its GTask's data. */
typedef struct {
    ts_action action;
    char *target;
    GVariant *platform_data; /* what the one who asked said of itself, or NULL */
    gboolean sent;           /* a change went to tailscaled for it */
} Run;

static void run_free(gpointer data)
{
    Run *run = data;

    g_free(run->target);
    if (run->platform_data != NULL)
        g_variant_unref(run->platform_data);
    g_free(run);
}

static const char *what(const Run *run)
{
    return _(action_info[run->action].what);
}

static void start_next(TsActions *self);

/* Starts the first action waiting, then lets go of the hold of the one that ended before it, once
 * the next holds the application in turn. */
static gboolean start_waiting(gpointer data)
{
    TsActions *self = data;
    GApplication *app = g_steal_pointer(&self->app);

    self->starting = FALSE;
    start_next(self);
    if (app != NULL) {
        g_application_release(app);
        g_object_unref(app);
    }
    return G_SOURCE_REMOVE;
}

/* Ends the action running: error, which it takes, says why it couldn't be done, else NULL. */
static void finish(TsActions *self, GTask *task, GError *error)
{
    Run *run = g_task_get_task_data(task);
    GApplication *app = g_steal_pointer(&self->app);

    g_queue_pop_head(&self->runs);
    self->running = FALSE;
    /* The next starts from the main loop, not from here: else actions that end as they start,
     * refused, would end in one chain of calls as deep as the queue is long. */
    if (!g_queue_is_empty(&self->runs)) {
        self->starting = TRUE;
        self->app = g_steal_pointer(&app);
        g_idle_add_full(G_PRIORITY_DEFAULT, start_waiting, g_object_ref(self), g_object_unref);
    }
    g_signal_emit(self, signals[DONE], 0, run->action, run->sent, error, run->platform_data);
    if (error != NULL)
        g_task_return_error(task, error);
    else
        g_task_return_boolean(task, TRUE);
    g_object_unref(task);
    if (app != NULL) {
        g_application_release(app);
        g_object_unref(app);
    }
}

static void fail(TsActions *self, GTask *task, TsActionsError code, const char *reason)
{
    Run *run = g_task_get_task_data(task);

    /* Translators: what failed, then why, as "Couldn't connect: Cancelled."; keep that order. */
    finish(self, task, g_error_new(TS_ACTIONS_ERROR, code, _("%s: %s"), what(run), reason));
}

/* error, which it takes, with what failed before why, as fail puts them. */
static GError *what_and_why(const Run *run, GError *error)
{
    GError *both = g_error_new(error->domain, error->code, _("%s: %s"), what(run), error->message);

    g_error_free(error);
    return both;
}

/* Why tailscaled's answer, which wasn't 2xx, or its absence means the action wasn't done. */
static GError *response_error(TsActions *self, const Run *run, const ts_localapi_response *resp)
{
    char reason[512];

    if (resp->error == TS_LOCALAPI_OK && resp->status == 403)
        return g_error_new(TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NOT_OPERATOR, _("%s: %s"), what(run),
                           run->action == TS_ACTION_SWITCH_ACCOUNT
                               ? _("only root and Tailscale's operator can switch accounts.")
                               : _("only root and Tailscale's operator can change its settings."));
    ts_localapi_describe_failure(&self->addr, resp, reason, sizeof reason);
    return g_error_new(TS_ACTIONS_ERROR,
                       resp->error == TS_LOCALAPI_OK ? TS_ACTIONS_ERROR_REFUSED
                                                     : TS_ACTIONS_ERROR_FAILED,
                       _("%s: %s"), what(run), reason);
}

static void on_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    TsActions *self = TS_ACTIONS(source);
    GTask *task = data;
    ts_localapi_response *resp = ts_client_send_finish(result);

    if (resp == NULL) { /* only a cancel does that, and the actions never cancel */
        fail(self, task, TS_ACTIONS_ERROR_FAILED, _("Cancelled."));
        return;
    }
    finish(self, task,
           ts_localapi_succeeded(resp) ? NULL
                                       : response_error(self, g_task_get_task_data(task), resp));
    ts_client_response_free(resp);
}

/* Counts the change as gone to tailscaled, for "sent" and "done". */
static void mark_sent(TsActions *self, GTask *task)
{
    Run *run = g_task_get_task_data(task);

    run->sent = TRUE;
    g_signal_emit(self, signals[SENT], 0, run->action);
}

static void send_change(TsActions *self, GTask *task, const char *method, const char *path,
                        const char *body)
{
    mark_sent(self, task);
    ts_client_send_async(&self->addr, method, path, body, TS_LOCALAPI_TIMEOUT_MS, self, NULL,
                         on_sent, task);
}

/* Sends a prefs edit made by ts_prefs_edit_*, and frees it; NULL means memory ran out. */
static void send_edit(TsActions *self, GTask *task, char *body)
{
    if (body == NULL) {
        fail(self, task, TS_ACTIONS_ERROR_FAILED, _("Out of memory."));
        return;
    }
    send_change(self, task, "PATCH", "/localapi/v0/prefs", body);
    free(body);
}

/* ---- Finding the device or the account a target names ---- */

/* The ways a target names a device, the surest first. */
typedef enum { BY_ID, BY_ADDRESS, BY_DNS_NAME, BY_NAME, BY_HOST_NAME, N_WAYS } Way;

typedef struct {
    const char *text;
    char *folded;          /* as the search folds it, so case doesn't count */
    char *folded_dns;      /* that without the trailing dot a MagicDNS name may be written with */
    GInetAddress *address; /* the target as an address, or NULL */
} Target;

static void target_init(Target *t, const char *text)
{
    t->text = text;
    t->folded = ts_search_fold(text);
    t->folded_dns = g_strdup(t->folded);
    if (g_str_has_suffix(t->folded_dns, "."))
        t->folded_dns[strlen(t->folded_dns) - 1] = '\0';
    t->address = g_inet_address_new_from_string(text);
}

static void target_clear(Target *t)
{
    g_free(t->folded);
    g_free(t->folded_dns);
    g_clear_object(&t->address);
}

static gboolean folds_to(const char *text, const char *folded)
{
    char *f;
    gboolean same;

    if (text[0] == '\0')
        return FALSE;
    f = ts_search_fold(text);
    same = strcmp(f, folded) == 0;
    g_free(f);
    return same;
}

static gboolean has_address(const ts_peer *node, GInetAddress *address)
{
    for (size_t i = 0; i < node->n_ips; i++) {
        GInetAddress *a = g_inet_address_new_from_string(node->ips[i]);
        gboolean same = a != NULL && g_inet_address_equal(a, address);

        g_clear_object(&a);
        if (same)
            return TRUE;
    }
    return FALSE;
}

static gboolean node_matches(const ts_peer *node, Way way, const Target *t)
{
    switch (way) {
    case BY_ID:
        return strcmp(node->id, t->text) == 0;
    case BY_ADDRESS:
        return t->address != NULL && has_address(node, t->address);
    case BY_DNS_NAME:
        return folds_to(node->dns_name, t->folded_dns);
    case BY_NAME:
        return folds_to(node->name, t->folded);
    case BY_HOST_NAME:
        return folds_to(node->host_name, t->folded);
    case N_WAYS:
    default:
        return FALSE;
    }
}

/* Whether a node may be the exit node: a peer that offers to be one. */
static gboolean offers_exit_node(const ts_status *status, const ts_peer *node)
{
    return node != &status->self && node->exit_node_option;
}

/* Says why the target names no exit node, given how many devices that offer none it names
 * (others), and the last of them (other). */
static void no_exit_node(const ts_status *status, const Target *t, guint others,
                         const ts_peer *other, GError **error)
{
    if (others == 1 && other == &status->self)
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("this device can't be its own exit node."));
    else if (others == 1)
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("\"%s\" doesn't offer an exit node."), other->name);
    else if (others > 1)
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("no device called \"%s\" offers an exit node."), t->text);
    else if (t->address != NULL)
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("no device in the tailnet has the address %s."), t->text);
    else
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("there's no device called \"%s\" in the tailnet."), t->text);
}

/*
 * The exit node the target names, Mullvad's too, the surest way any device is
 * named: of those named that way, the one exit node; else NULL, with error
 * saying why: no device goes by it, the one that does offers no exit node or
 * is this device, or more than one exit node goes by it.
 */
static const ts_peer *find_exit_node(const ts_status *status, const char *text, GError **error)
{
    GPtrArray *nodes = g_ptr_array_new();
    const ts_peer *found = NULL, *other = NULL;
    guint exits = 0, others = 0;
    Target t;

    if (status->have_self) /* else it's all zeros, its strings NULL */
        g_ptr_array_add(nodes, (gpointer)&status->self);
    /* A stable ID listed twice names the first device alone, which the exit node set by it is. */
    for (size_t i = 0; i < status->n_peers; i++) {
        if (ts_status_lists_first(status, &status->peers[i]))
            g_ptr_array_add(nodes, &status->peers[i]);
    }
    for (size_t i = 0; i < status->n_mullvad; i++) { /* the one in use is among the peers too */
        if (ts_status_find_peer(status, status->mullvad[i].id) == NULL &&
            ts_status_lists_first(status, &status->mullvad[i]))
            g_ptr_array_add(nodes, &status->mullvad[i]);
    }
    target_init(&t, text);
    for (int way = 0; way < N_WAYS && exits + others == 0; way++) {
        for (guint i = 0; i < nodes->len; i++) {
            const ts_peer *node = g_ptr_array_index(nodes, i);

            if (!node_matches(node, (Way)way, &t))
                continue;
            if (offers_exit_node(status, node)) {
                exits++;
                found = node;
            } else {
                others++;
                other = node;
            }
        }
    }
    if (exits > 1)
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                    _("more than one exit node is called \"%s\"; give its MagicDNS name or "
                      "Tailscale address instead."),
                    text);
    else if (exits == 0)
        no_exit_node(status, &t, others, other, error);
    target_clear(&t);
    g_ptr_array_unref(nodes);
    return exits == 1 ? found : NULL;
}

/* The ways a target names an account, the surest first. */
typedef enum { BY_PROFILE_ID, BY_TITLE, BY_ACCOUNT_NAME, N_ACCOUNT_WAYS } AccountWay;

static gboolean account_matches(const ts_profile *profile, AccountWay way, const Target *t)
{
    char *title;
    gboolean same;

    switch (way) {
    case BY_PROFILE_ID:
        return strcmp(profile->id, t->text) == 0;
    case BY_TITLE:
        title = ts_account_title(profile);
        same = folds_to(title, t->folded);
        g_free(title);
        return same;
    case BY_ACCOUNT_NAME:
        return folds_to(profile->name, t->folded);
    case N_ACCOUNT_WAYS:
    default:
        return FALSE;
    }
}

/* Says that more than one of the accounts found goes by the target, and how to
 * tell them apart: by their tailnets too, unless two go by the same title, as
 * the same account logged in twice would, and then by their IDs. */
static void several_accounts(GPtrArray *found, const char *text, GError **error)
{
    char *hint = ts_account_title(g_ptr_array_index(found, 0));
    gboolean alike = FALSE;

    for (guint i = 0; i < found->len && !alike; i++) {
        char *title = ts_account_title(g_ptr_array_index(found, i));
        char *folded = ts_search_fold(title);

        for (guint j = i + 1; j < found->len && !alike; j++) {
            char *other = ts_account_title(g_ptr_array_index(found, j));

            alike = folds_to(other, folded);
            g_free(other);
        }
        g_free(folded);
        g_free(title);
    }
    if (alike) {
        GString *ids = g_string_new(NULL);

        for (guint i = 0; i < found->len; i++)
            g_string_append_printf(ids, "%s%s", i > 0 ? ", " : "",
                                   ((const ts_profile *)g_ptr_array_index(found, i))->id);
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_ACCOUNT,
                    _("more than one account is called \"%s\"; give its ID instead: %s."), text,
                    ids->str);
        g_string_free(ids, TRUE);
    } else {
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_ACCOUNT,
                    _("more than one account is called \"%s\"; give its tailnet too, as in \"%s\"."),
                    text, hint);
    }
    g_free(hint);
}

/* The saved account the target names the surest way any is named; else NULL,
 * with error saying none goes by it, or more than one does. */
static const ts_profile *find_account(const TsSnapshot *snapshot, const char *text, GError **error)
{
    GPtrArray *found = g_ptr_array_new();
    const ts_profile *account = NULL;
    Target t;

    target_init(&t, text);
    for (int way = 0; way < N_ACCOUNT_WAYS && found->len == 0; way++) {
        for (size_t i = 0; i < snapshot->n_profiles; i++) {
            if (account_matches(&snapshot->profiles[i], (AccountWay)way, &t))
                g_ptr_array_add(found, &snapshot->profiles[i]);
        }
    }
    target_clear(&t);
    if (found->len == 1)
        account = g_ptr_array_index(found, 0);
    else if (found->len > 1)
        several_accounts(found, text, error);
    else
        g_set_error(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_ACCOUNT,
                    _("there's no account called \"%s\" on this device."), text);
    g_ptr_array_unref(found);
    return account;
}

/* ---- Running the actions ---- */

/* Turns back on the exit node tailscaled remembers, or else uses the one it recommends. */
static void use_exit_node(TsActions *self, GTask *task, const TsSnapshot *snapshot)
{
    const ts_prefs *prefs = &snapshot->prefs;
    const ts_peer *recommended = ts_suggestion_find(&snapshot->suggestion, &snapshot->status);

    if (ts_prefs_uses_exit_node(prefs))
        finish(self, task, NULL); /* on already */
    else if (ts_prefs_remembers_auto_exit_node(prefs) && recommended == NULL)
        /* tailscaled would choose none, and block internet traffic till it could */
        fail(self, task, TS_ACTIONS_ERROR_NO_EXIT_NODE,
             _("Automatic was in use, and tailscaled recommends no exit node now."));
    else if (prefs->exit_node_prior[0] != '\0')
        send_change(self, task, "POST", ts_prefs_use_exit_node_path(TRUE), NULL);
    else if (recommended != NULL)
        send_edit(self, task, ts_prefs_edit_exit_node(recommended->id));
    else
        fail(self, task, TS_ACTIONS_ERROR_NO_EXIT_NODE,
             _("tailscaled doesn't remember an exit node to turn back on, nor recommend one that's "
               "online."));
}

static void use_named_exit_node(TsActions *self, GTask *task, const TsSnapshot *snapshot)
{
    Run *run = g_task_get_task_data(task);
    GError *error = NULL;
    const ts_peer *node;

    if (ts_is_auto_exit_node(run->target)) { /* tailscaled chooses it */
        if (!ts_auto_exit_node_supported(snapshot->status.version))
            fail(self, task, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                 _("choosing the exit node automatically needs tailscaled 1.86 or newer."));
        else if (ts_prefs_advertises_exit_node(&snapshot->prefs))
            /* tailscaled would take it, then refuse every edit while it uses an exit node too */
            fail(self, task, TS_ACTIONS_ERROR_REFUSED,
                 _("this device offers to be an exit node, so it can't use one."));
        else if (ts_prefs_uses_auto_exit_node(&snapshot->prefs))
            finish(self, task, NULL); /* on already */
        else if (ts_suggestion_find(&snapshot->suggestion, &snapshot->status) == NULL)
            /* tailscaled would choose none, and block internet traffic till it could */
            fail(self, task, TS_ACTIONS_ERROR_NO_EXIT_NODE,
                 _("tailscaled recommends no exit node now, so it can't choose one automatically."));
        else
            send_edit(self, task, ts_prefs_edit_auto_exit_node());
        return;
    }
    node = find_exit_node(&snapshot->status, run->target, &error);
    if (node == NULL) {
        finish(self, task, what_and_why(run, error));
        return;
    }
    send_edit(self, task, ts_prefs_edit_exit_node(node->id));
}

static void switch_account(TsActions *self, GTask *task, const TsSnapshot *snapshot)
{
    Run *run = g_task_get_task_data(task);
    const ts_profile *profile;
    GError *error = NULL;
    char *path;

    if (snapshot->profiles_refused) {
        fail(self, task, TS_ACTIONS_ERROR_NOT_OPERATOR,
             _("only root and Tailscale's operator can switch accounts."));
        return;
    }
    if (!snapshot->have_profiles) {
        fail(self, task, TS_ACTIONS_ERROR_FAILED,
             _("tailscaled's accounts couldn't be read, or memory ran out."));
        return;
    }
    profile = find_account(snapshot, run->target, &error);
    if (profile == NULL) {
        finish(self, task, what_and_why(run, error));
        return;
    }
    if (strcmp(profile->id, snapshot->profile.id) == 0) {
        finish(self, task, NULL); /* on it already */
        return;
    }
    path = ts_profile_switch_path(profile->id);
    if (path == NULL) {
        fail(self, task, TS_ACTIONS_ERROR_FAILED, _("Out of memory."));
        return;
    }
    send_change(self, task, "POST", path, NULL);
    g_free(path);
}

/* Whether this device can reach its tailnet; else fails the action, saying why: it isn't
 * logged in, or waits for an admin of the tailnet to approve it. */
static gboolean in_tailnet(TsActions *self, GTask *task, const ts_status *status)
{
    if (status->backend_state == TS_BACKEND_NEEDS_LOGIN) {
        fail(self, task, TS_ACTIONS_ERROR_NOT_LOGGED_IN, _("this device isn't logged in to a tailnet."));
        return FALSE;
    }
    if (status->backend_state == TS_BACKEND_NEEDS_MACHINE_AUTH) {
        fail(self, task, TS_ACTIONS_ERROR_NOT_APPROVED,
             _("an admin of your tailnet has to approve this device first."));
        return FALSE;
    }
    return TRUE;
}

/* What tailscaled showed, for the actions that look first. */
static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsActions *self = TS_ACTIONS(source);
    GTask *task = data;
    Run *run = g_task_get_task_data(task);
    TsSnapshot *snapshot = ts_client_fetch_finish(result);

    if (snapshot == NULL) { /* only a cancel does that */
        fail(self, task, TS_ACTIONS_ERROR_FAILED, _("Cancelled."));
        return;
    }
    if (!snapshot->ok) {
        fail(self, task, TS_ACTIONS_ERROR_FAILED, snapshot->error);
    } else if (run->action == TS_ACTION_SWITCH_ACCOUNT) {
        switch_account(self, task, snapshot);
    } else if (in_tailnet(self, task, &snapshot->status)) {
        if (run->action == TS_ACTION_CONNECT)
            send_edit(self, task, ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, TRUE));
        else if (run->action == TS_ACTION_USE_EXIT_NODE)
            use_exit_node(self, task, snapshot);
        else
            use_named_exit_node(self, task, snapshot);
    }
    ts_snapshot_free(snapshot);
}

/* Whether the administrator's policy, read now, lets the action run; else fails it, saying why. */
static gboolean allowed(TsActions *self, GTask *task)
{
    Run *run = g_task_get_task_data(task);
    ts_policy_item item = action_info[run->action].item;
    TsPolicy *policy;
    char *why;

    if (item == NO_ITEM)
        return TRUE;
    policy = ts_policy_read(ts_policy_file_path());
    if (ts_policy_allows(&policy->policy, item)) {
        ts_policy_free(policy);
        return TRUE;
    }
    why = ts_policy_refusal(policy);
    fail(self, task, TS_ACTIONS_ERROR_LOCKED, why);
    g_free(why);
    ts_policy_free(policy);
    return FALSE;
}

/* Starts the first action asked for, unless one runs. */
static void start_next(TsActions *self)
{
    GTask *task;
    Run *run;

    if (self->running || self->starting || g_queue_is_empty(&self->runs))
        return;
    self->running = TRUE;
    /* Tailspin runs on till the action ends, though its last window closes meanwhile. */
    self->app = g_application_get_default();
    if (self->app != NULL)
        g_application_hold(g_object_ref(self->app));
    task = g_queue_peek_head(&self->runs);
    run = g_task_get_task_data(task);
    g_signal_emit(self, signals[STARTED], 0, run->action, run->platform_data);
    if (!allowed(self, task))
        return;
    switch (run->action) {
    case TS_ACTION_DISCONNECT:
        send_edit(self, task, ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, FALSE));
        break;
    case TS_ACTION_STOP_USING_EXIT_NODE:
        mark_sent(self, task);
        ts_client_stop_exit_node_async(&self->addr, TS_LOCALAPI_TIMEOUT_MS, self, NULL, on_sent,
                                       task);
        break;
    case TS_ACTION_EXIT_NODE:
    case TS_ACTION_SWITCH_ACCOUNT:
        if (run->target == NULL || run->target[0] == '\0') {
            fail(self, task,
                 run->action == TS_ACTION_EXIT_NODE ? TS_ACTIONS_ERROR_NO_EXIT_NODE
                                                    : TS_ACTIONS_ERROR_NO_ACCOUNT,
                 run->action == TS_ACTION_EXIT_NODE ? _("no device was named.")
                                                    : _("no account was named."));
            break;
        }
        ts_client_fetch_async(&self->addr, self, NULL, on_fetched, task);
        break;
    case TS_ACTION_CONNECT:
    case TS_ACTION_USE_EXIT_NODE:
        ts_client_fetch_async(&self->addr, self, NULL, on_fetched, task);
        break;
    case TS_N_ACTIONS:
    default:
        g_assert_not_reached();
    }
}

void ts_actions_run_for(TsActions *self, ts_action action, const char *target,
                        GVariant *platform_data, GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task;
    Run *run;

    g_return_if_fail(TS_IS_ACTIONS(self) && action < TS_N_ACTIONS);
    g_return_if_fail(platform_data == NULL ||
                     g_variant_is_of_type(platform_data, G_VARIANT_TYPE_VARDICT));
    task = g_task_new(self, NULL, callback, user_data);
    run = g_new0(Run, 1);
    run->action = action;
    run->target = g_strdup(target);
    run->platform_data = platform_data != NULL ? g_variant_ref_sink(platform_data) : NULL;
    g_task_set_task_data(task, run, run_free);
    g_queue_push_tail(&self->runs, task);
    start_next(self);
}

void ts_actions_run(TsActions *self, ts_action action, const char *target,
                    GAsyncReadyCallback callback, gpointer user_data)
{
    ts_actions_run_for(self, action, target, NULL, callback, user_data);
}

gboolean ts_actions_run_finish(TsActions *self, GAsyncResult *result, GError **error)
{
    g_return_val_if_fail(g_task_is_valid(result, self), FALSE);
    return g_task_propagate_boolean(G_TASK(result), error);
}

static void on_action_activated(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    ts_action which;

    if (ts_action_from_name(g_action_get_name(G_ACTION(action)), &which))
        ts_actions_run(TS_ACTIONS(data), which,
                       parameter != NULL ? g_variant_get_string(parameter, NULL) : NULL, NULL, NULL);
}

void ts_actions_add_to(TsActions *self, GActionMap *map)
{
    for (int i = 0; i < TS_N_ACTIONS; i++) {
        GSimpleAction *action = g_simple_action_new(
            action_info[i].name, action_info[i].takes_target ? G_VARIANT_TYPE_STRING : NULL);

        g_signal_connect_object(action, "activate", G_CALLBACK(on_action_activated), self, 0);
        g_action_map_add_action(map, G_ACTION(action));
        g_object_unref(action);
    }
}

TsActions *ts_actions_new(const ts_localapi_addr *addr)
{
    TsActions *self = g_object_new(TS_TYPE_ACTIONS, NULL);

    self->addr = *addr;
    return self;
}

static void ts_actions_finalize(GObject *object)
{
    TsActions *self = TS_ACTIONS(object);

    /* Each GTask queued holds the actions: none is left by now. */
    g_queue_clear(&self->runs);
    G_OBJECT_CLASS(ts_actions_parent_class)->finalize(object);
}

static void ts_actions_class_init(TsActionsClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);

    object_class->finalize = ts_actions_finalize;
    signals[STARTED] = g_signal_new("started", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                    NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_INT,
                                    G_TYPE_VARIANT | G_SIGNAL_TYPE_STATIC_SCOPE);
    signals[SENT] = g_signal_new("sent", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                 NULL, G_TYPE_NONE, 1, G_TYPE_INT);
    signals[DONE] = g_signal_new("done", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                 NULL, G_TYPE_NONE, 4, G_TYPE_INT, G_TYPE_BOOLEAN,
                                 G_TYPE_ERROR | G_SIGNAL_TYPE_STATIC_SCOPE,
                                 G_TYPE_VARIANT | G_SIGNAL_TYPE_STATIC_SCOPE);
}

static void ts_actions_init(TsActions *self)
{
    g_queue_init(&self->runs);
}
