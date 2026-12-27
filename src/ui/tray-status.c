#include "ui/tray-status.h"

#include <glib/gi18n.h>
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

/* The name of the exit node in use, or NULL if the status doesn't list it: of the device
 * ts_status_find_peer gives for its stable ID, which the rest of Tailspin shows, should the status
 * list that ID twice. */
static const char *exit_node_name(const ts_status *status)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        if (status->peers[i].exit_node) {
            const ts_peer *first = ts_status_find_peer(status, status->peers[i].id);

            return (first != NULL ? first : &status->peers[i])->name;
        }
    }
    return NULL;
}

static char *connected_text(const TsSnapshot *snapshot)
{
    const ts_status *status = &snapshot->status;
    const char *exit_node = exit_node_name(status);
    /* Translators: what "Connected through %s" says while the exit node isn't known. */
    const char *through = exit_node != NULL ? exit_node : _("an exit node");
    gboolean to = status->tailnet[0] != '\0', via = ts_prefs_uses_exit_node(&snapshot->prefs);

    if (to && via)
        /* Translators: the tailnet's name, then the exit node's. */
        return g_strdup_printf(_("Connected to %s through %s"), status->tailnet, through);
    if (to)
        return g_strdup_printf(_("Connected to %s"), status->tailnet);
    if (via)
        return g_strdup_printf(_("Connected through %s"), through);
    return g_strdup(_("Connected"));
}

const char *ts_tray_state_text(const TsSnapshot *snapshot)
{
    if (snapshot == NULL)
        /* Translators: Tailscale's state, while it starts. */
        return _("Starting");
    if (!snapshot->ok)
        return _("Can't reach Tailscale");
    switch (snapshot->status.backend_state) {
    case TS_BACKEND_RUNNING:
        return snapshot->status.have_self ? _("Connected") : _("Connecting");
    case TS_BACKEND_STARTING:
        return _("Connecting");
    case TS_BACKEND_STOPPED:
        return _("Disconnected");
    case TS_BACKEND_NEEDS_LOGIN:
        return _("Not logged in");
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
        return _("Waiting for approval");
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_UNKNOWN:
    default:
        return _("Starting");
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
        return g_strdup(_("This _Device"));
    /* Translators: this device's name, then its address. */
    text = g_strdup_printf(_("%s (%s)"), snapshot->status.self.name, address);
    label = ts_menu_escape(text);
    g_free(text);
    /* Translators: a menu item; %s is this device's name and address, as "laptop (100.64.0.1)". */
    text = g_strdup_printf(_("This _Device: %s"), label);
    g_free(label);
    return text;
}
