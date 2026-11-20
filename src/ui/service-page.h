/* The page showing one of the Tailscale Services this device can reach. */
#ifndef TAILSPIN_SERVICE_PAGE_H
#define TAILSPIN_SERVICE_PAGE_H

#include <gtk/gtk.h>

#include "core/services.h"
#include "core/status.h"
#include "ui/window.h"

typedef struct _TsServicePage TsServicePage;

TsServicePage *ts_service_page_new(TsWindow *window);
void ts_service_page_free(TsServicePage *page);

GtkWidget *ts_service_page_get_widget(TsServicePage *page);

/*
 * Shows a service: what people call it, its DNS name, else its name, and its
 * addresses, with buttons to copy them, its ports, and the devices that host
 * it for this device (ts_service_hosts), whose rows show their pages. Values
 * are updated in place; lists are rebuilt only when their contents change.
 */
void ts_service_page_update(TsServicePage *page, const ts_status *status,
                            const ts_service *service);

#endif
