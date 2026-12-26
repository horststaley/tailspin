/* The page of Mullvad's exit nodes, by country and city. */
#ifndef TAILSPIN_MULLVAD_PAGE_H
#define TAILSPIN_MULLVAD_PAGE_H

#include <gtk/gtk.h>

#include "core/prefs.h"
#include "core/status.h"
#include "ui/window.h"

typedef struct _TsMullvadPage TsMullvadPage;

TsMullvadPage *ts_mullvad_page_new(TsWindow *window);
void ts_mullvad_page_free(TsMullvadPage *page);

GtkWidget *ts_mullvad_page_get_widget(TsMullvadPage *page);

/*
 * Shows the status's Mullvad exit nodes: a row for each country, which opens
 * to a switch for each of its cities, on for the city of the exit node in
 * use. Turning a city on uses its node (see ts_mullvad_build); turning it off
 * stops using an exit node. Rows are updated in place, and made again only
 * when the countries or cities change; a country stays open while it's
 * listed, and the one holding the exit node in use opens when the rows are
 * first made. When the list can't be built, as when memory runs out, each
 * city's switch shows off, can't be turned on, and has no node, until an
 * update that builds it.
 */
void ts_mullvad_page_update(TsMullvadPage *page, const ts_status *status, const ts_prefs *prefs);

#endif
