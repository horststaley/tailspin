/* Finding devices and services by what the user types in the sidebar's search entry. */
#ifndef TAILSPIN_SEARCH_H
#define TAILSPIN_SEARCH_H

#include <glib.h>

#include "core/services.h"
#include "core/status.h"

/*
 * Text folded for matching without regard to case or to how characters are
 * composed: decomposed for compatibility (NFKD), then case folded, as GTK's
 * own string filter does. Decomposing first also folds the capitals that
 * some characters decompose to, such as the TM of ™. Bytes that aren't UTF-8
 * are replaced first.
 */
char *ts_search_fold(const char *text);

/* What a search finds a device by, folded: its name, host name, DNS name and
 * Tailscale addresses, one to a line. */
char *ts_search_text(const ts_peer *peer);

/* What a search finds a service by, folded: what people call it, its name,
 * its DNS name (NULL for none), addresses and ports, one to a line. */
char *ts_search_service_text(const ts_service *service, const char *dns_name);

/* Whether a device's or a service's search text has each word of a folded
 * query in it. A query without words matches everything. */
gboolean ts_search_matches(const char *text, const char *query);

/* Whether a query has a word in it, so that it doesn't match everything. */
gboolean ts_search_has_words(const char *query);

#endif
