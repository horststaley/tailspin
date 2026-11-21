#include "ui/tray-status.h"

#include <string.h>

#include "core/prefs.h"
#include "ui/accounts.h"

static gboolean running(const TsSnapshot *snapshot)
{
    return snapshot != NULL && snapshot->ok &&
           snapshot->status.backend_state == TS_BACKEND_RUNNING;
}

ts_tray_icon ts_tray_status_icon(const TsSnapshot *snapshot)
{
    if (!running(snapshot))
        return TS_TRAY_ICON_OFF;
    return ts_prefs_uses_exit_node(&snapshot->prefs) ? TS_TRAY_ICON_EXIT_NODE : TS_TRAY_ICON_ON;
}

/* The name of the exit node in use, or NULL if the status doesn't list it. */
static const char *exit_node_name(const ts_status *status)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        if (status->peers[i].exit_node)
            return status->peers[i].name;
    }
    return NULL;
}

static char *connected_text(const TsSnapshot *snapshot)
{
    const ts_status *status = &snapshot->status;
    const char *exit_node = exit_node_name(status);
    GString *text = g_string_new("Connected");

    if (status->tailnet[0] != '\0')
        g_string_append_printf(text, " to %s", status->tailnet);
    if (ts_prefs_uses_exit_node(&snapshot->prefs))
        g_string_append_printf(text, " through %s", exit_node != NULL ? exit_node : "an exit node");
    return g_string_free(text, FALSE);
}

const char *ts_tray_state_text(const TsSnapshot *snapshot)
{
    if (snapshot == NULL)
        return "Starting";
    if (!snapshot->ok)
        return "Can't reach Tailscale";
    switch (snapshot->status.backend_state) {
    case TS_BACKEND_RUNNING:
        return snapshot->status.have_self ? "Connected" : "Connecting";
    case TS_BACKEND_STARTING:
        return "Connecting";
    case TS_BACKEND_STOPPED:
        return "Disconnected";
    case TS_BACKEND_NEEDS_LOGIN:
        return "Not logged in";
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
        return "Waiting for approval";
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_UNKNOWN:
    default:
        return "Starting";
    }
}

char *ts_tray_status_text(const TsSnapshot *snapshot)
{
    if (running(snapshot) && snapshot->status.have_self)
        return connected_text(snapshot);
    return g_strdup(ts_tray_state_text(snapshot));
}

const char *ts_tray_device_address(const TsSnapshot *snapshot)
{
    const ts_peer *self;

    if (snapshot == NULL || !snapshot->ok || !snapshot->status.have_self)
        return NULL;
    self = &snapshot->status.self;
    for (size_t i = 0; i < self->n_ips; i++) {
        if (strchr(self->ips[i], '.') != NULL)
            return self->ips[i];
    }
    return self->n_ips > 0 ? self->ips[0] : NULL;
}

char *ts_tray_device_label(const TsSnapshot *snapshot)
{
    const char *address = ts_tray_device_address(snapshot);
    char *text, *label;

    if (address == NULL)
        return g_strdup("This _Device");
    text = g_strdup_printf("%s (%s)", snapshot->status.self.name, address);
    label = ts_menu_escape(text);
    g_free(text);
    text = g_strconcat("This _Device: ", label, NULL);
    g_free(label);
    return text;
}
