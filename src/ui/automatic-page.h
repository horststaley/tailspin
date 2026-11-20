/* The page of the Automatic choice: tailscaled chooses the exit node itself, the one it recommends. */
#ifndef TAILSPIN_AUTOMATIC_PAGE_H
#define TAILSPIN_AUTOMATIC_PAGE_H

#include <gtk/gtk.h>

#include "core/prefs.h"
#include "core/status.h"
#include "core/suggest.h"
#include "ui/window.h"

typedef struct _TsAutomaticPage TsAutomaticPage;

TsAutomaticPage *ts_automatic_page_new(TsWindow *window);
void ts_automatic_page_free(TsAutomaticPage *page);

GtkWidget *ts_automatic_page_get_widget(TsAutomaticPage *page);

/*
 * Shows whether tailscaled chooses the exit node itself, with a switch that
 * turns it on or off, and the node it recommends, whose page a click shows.
 * The switch can turn it on only while tailscaled recommends a node, as until
 * then it keeps the exit node in use, or, without one, blocks internet
 * traffic; and not while this device offers to be an exit node. While the
 * administrator's policy, or tailscaled's, locks choosing the exit node, the
 * switch can't be turned, and says why. A tailscaled before 1.86 can't choose
 * one: the page then says so instead of showing the switch.
 */
void ts_automatic_page_update(TsAutomaticPage *page, const ts_status *status, const ts_prefs *prefs,
                              const ts_suggestion *suggestion);

#endif
