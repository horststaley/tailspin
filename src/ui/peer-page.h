/* The page showing this device or one peer. */
#ifndef TAILSPIN_PEER_PAGE_H
#define TAILSPIN_PEER_PAGE_H

#include <glib/gi18n.h>
#include <gtk/gtk.h>

#include "core/prefs.h"
#include "core/status.h"
#include "ui/connection-check.h"
#include "ui/ping-run.h"
#include "ui/window.h"

typedef struct _TsPeerPage TsPeerPage;

/* Another device's SSH group: the button that opens the terminal, or in a Flatpak copies ssh's
 * command, and the title of the row that gives the user ssh logs in as. */
#define TS_OPEN_TERMINAL_LABEL _("Open Terminal")
#define TS_COPY_COMMAND_LABEL _("Copy Command")
#define TS_SSH_USER_TITLE _("User Name")

TsPeerPage *ts_peer_page_new(TsWindow *window);
void ts_peer_page_free(TsPeerPage *page);

GtkWidget *ts_peer_page_get_widget(TsPeerPage *page);

/*
 * Shows a peer, or this device when is_self. Values are updated in place;
 * lists are rebuilt only when their contents change. now is the Unix time.
 */
void ts_peer_page_update(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs,
                         const ts_peer *peer, gboolean is_self, gint64 now);

/* Shows Taildrop on the page: sending files to the peer shown, or this
 * device's received files, and the transfers under way. */
void ts_peer_page_update_files(TsPeerPage *page, TsFiles *files, const TsSnapshot *snapshot);

/* Shows the network check on this device's page: the last one's result, or
 * NULL for none yet, and whether one is under way. */
void ts_peer_page_update_network(TsPeerPage *page, const TsNetcheck *check, gboolean checking);

/* Lists the network check's latencies, and scrolls the page to it once they're laid out. */
void ts_peer_page_show_network(TsPeerPage *page);

/* Scrolls the page to the files received, once laid out. */
void ts_peer_page_show_received(TsPeerPage *page);

/* Scrolls another device's page to its traffic, once laid out. */
void ts_peer_page_show_traffic(TsPeerPage *page);

/* Forgets the traffic the page shows, as the window forgets every device's: the graph's row then
 * tells screen readers the next device's at once, though it has the same ID. */
void ts_peer_page_forget_traffic(TsPeerPage *page);

/* Shows the ping of the device shown, on another device's page: the run, or NULL for none. */
void ts_peer_page_update_ping(TsPeerPage *page, const TsPingRun *run);

/* Scrolls the page to the ping's replies once they're laid out. */
void ts_peer_page_show_ping(TsPeerPage *page);

/* Shows the check of the connection to the device shown, on another device's page: the check, or
 * NULL for none. */
void ts_peer_page_update_connection(TsPeerPage *page, const TsConnectionCheck *check);

/* Scrolls the page to the connection check once it's laid out. */
void ts_peer_page_show_connection(TsPeerPage *page);

#endif
