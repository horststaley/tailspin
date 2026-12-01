/* Finding devices and services by what the user types in the sidebar's search entry. */
#ifndef TAILSPIN_SEARCH_H
#define TAILSPIN_SEARCH_H

#include <glib.h>

#include "core/services.h"
#include "core/sidebar.h"
#include "core/status.h"

/*
 * Text folded for matching without regard to case or to how characters are
 * composed: decomposed for compatibility (NFKD), then case folded, as GTK's
 * own string filter does. Decomposing first also folds the capitals that
 * some characters decompose to, such as the TM of ™. Bytes that aren't UTF-8
 * are replaced first.
 */
char *ts_search_fold(const char *text);

/* What a search finds a device by, folded: its name, host name, DNS name,
 * Tailscale addresses, and its owner's display name and login name, one to a
 * line. */
char *ts_search_text(const ts_peer *peer);

/* What a search finds a service by, folded: what people call it, its name,
 * its DNS name (NULL for none), addresses and ports, one to a line. */
char *ts_search_service_text(const ts_service *service, const char *dns_name);

/* Whether a device's or a service's search text has each word of a folded
 * query in it. A query without words matches everything. */
gboolean ts_search_matches(const char *text, const char *query);

/* Whether a query has a word in it, so that it doesn't match everything. */
gboolean ts_search_has_words(const char *query);

/* The icon a device's row shows, by its name in the icon theme, in the sidebar and in the
 * desktop's search: this device, an exit node, online or not, or another device, online or not. */
const char *ts_search_device_icon(const ts_peer *peer, gboolean is_self);

/* A service's row's. */
#define TS_SEARCH_SERVICE_ICON "network-server-symbolic"

/* The device a device's row shows, as ts_sidebar_build wrote it: this device, one of Mullvad's exit
 * nodes the status lists apart, or a peer. */
const ts_peer *ts_search_row_device(const ts_status *status, const ts_sidebar_entry *row);

/* The name a group of the sidebar's devices goes by, as ts_sidebar_groups wrote it for status: a
 * person's name, Tagged Devices, or Unknown Owner. Newly allocated. */
char *ts_search_group_name(const ts_status *status, const ts_group *group);

/* The login name that tells a person's group apart from another person's going by the same name,
 * or NULL for none. */
const char *ts_search_group_login(const ts_status *status, const ts_group *group);

/* A group's whole title: its name, and its login name in brackets, if any. Newly allocated. */
char *ts_search_group_title(const ts_status *status, const ts_group *group);

#endif
