#include "ui/window-notify.h"

#include <glib/gi18n.h>

#include "core/format.h"
#include "ui/flatpak.h"

struct _TsWindowNotify {
    TsNotifierActivated clicked;
    gpointer data;
    TsNotifier *notifier;  /* once one is to be shown, while the application has a bus */
    GPtrArray *files_told; /* the names the notification of files tells of */
    gboolean login_told;   /* the connection's notification shown last tells of a login needed */
};

TsWindowNotify *ts_window_notify_new(TsNotifierActivated clicked, gpointer data)
{
    TsWindowNotify *notify = g_new0(TsWindowNotify, 1);

    notify->clicked = clicked;
    notify->data = data;
    notify->files_told = g_ptr_array_new_with_free_func(g_free);
    return notify;
}

void ts_window_notify_free(TsWindowNotify *notify)
{
    g_clear_pointer(&notify->notifier, ts_notifier_free);
    g_ptr_array_unref(notify->files_told);
    g_free(notify);
}

TsNotifier *ts_window_notify_make(TsWindowNotify *notify, GDBusConnection *bus)
{
    if (notify->notifier == NULL)
        notify->notifier = ts_notifier_new(bus, TS_APP_ID, ts_flatpak_sandboxed(), notify->clicked,
                                           notify->data);
    return notify->notifier;
}

TsNotifier *ts_window_notify_get(const TsWindowNotify *notify)
{
    return notify->notifier;
}

void ts_window_notify_stop(TsWindowNotify *notify)
{
    g_clear_pointer(&notify->notifier, ts_notifier_free);
}

gboolean ts_window_notify_login_told(const TsWindowNotify *notify)
{
    return notify->login_told;
}

static void reading_of(const TsSnapshot *snapshot, ts_reading *r)
{
    r->account =
        ts_notices_account(snapshot->have_profiles ? snapshot->profile.id : NULL, &snapshot->prefs);
    r->status = &snapshot->status;
    r->prefs = &snapshot->prefs;
    r->have_files = snapshot->have_files;
    r->files = snapshot->files;
    r->n_files = snapshot->n_files;
}

gboolean ts_window_connection_notice(const ts_notices *notices, const char **summary,
                                     const char **body)
{
    if (notices->connected) {
        *summary = _("Tailscale Connected");
        *body = _("Another app, or tailscaled itself, connected this device to its tailnet.");
    } else if (notices->disconnected) {
        *summary = _("Tailscale Disconnected");
        *body = _("Another app, or tailscaled itself, disconnected this device from its tailnet.");
    } else if (notices->login_needed) {
        *summary = _("Tailscale Needs a Login");
        *body = _("This device needs to log in to its tailnet again.");
    } else {
        return FALSE;
    }
    return TRUE;
}

void ts_window_files_notice(const ts_waiting_file *first, size_t n, char **summary, char **body)
{
    if (n == 1) {
        char size[TS_FORMAT_SIZE];

        ts_format_bytes(first->size, size, sizeof size); /* as this device's page has it */
        *summary = g_strdup(_("File Received"));
        *body = g_strdup_printf(_("“%s” (%s) waits on this device's page."), first->name, size);
    } else {
        *summary = g_strdup_printf(ngettext("%zu File Received", "%zu Files Received", n), n);
        /* Translators: a file's name, then how many more came with it. */
        *body = g_strdup_printf(ngettext("“%s” and %zu more wait on this device's page.",
                                         "“%s” and %zu more wait on this device's page.", n - 1),
                                first->name, n - 1);
    }
}

void ts_window_notify_changes(TsWindowNotify *notify, GDBusConnection *bus,
                              const TsSnapshot *before, const TsSnapshot *after,
                              gboolean tailspin_changed, gboolean active, gboolean files)
{
    ts_reading b, a;
    ts_notices n;
    const char *connection_summary, *connection_body;

    reading_of(before, &b);
    reading_of(after, &a);
    ts_notices_find(&b, &a, tailspin_changed, &n);
    if (active)
        n.connected = n.disconnected = n.login_needed = false;
    if (!files)
        n.n_received = 0;
    if (!n.connected && !n.disconnected && !n.login_needed && n.n_received == 0)
        return;
    ts_window_notify_make(notify, bus);
    if (n.connected || n.disconnected || n.login_needed)
        notify->login_told = !n.connected && !n.disconnected;
    if (ts_window_connection_notice(&n, &connection_summary, &connection_body))
        ts_notifier_show(notify->notifier, "connection", connection_summary, connection_body);
    if (n.n_received > 0) {
        size_t *told = g_new(size_t, a.n_files);
        size_t n_told;
        char *summary, *body;

        /* While one shows already, it tells of these too, with those it told of that still wait. */
        if (!ts_notifier_is_shown(notify->notifier, "files"))
            g_ptr_array_set_size(notify->files_told, 0);
        n_told = ts_notices_told((const char *const *)notify->files_told->pdata,
                                 notify->files_told->len, &b, &a, told);
        g_ptr_array_set_size(notify->files_told, 0);
        for (size_t i = 0; i < n_told; i++)
            g_ptr_array_add(notify->files_told, g_strdup(a.files[told[i]].name));
        ts_window_files_notice(&a.files[told[0]], n_told, &summary, &body);
        ts_notifier_show(notify->notifier, "files", summary, body);
        g_free(told);
        g_free(body);
        g_free(summary);
    }
}
