/* Finding devices by what the user types in the sidebar's search entry. */
#ifndef TAILSPIN_SEARCH_H
#define TAILSPIN_SEARCH_H

#include <glib.h>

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

/* Whether a device's search text has each word of a folded query in it.
 * A query without words matches every device. */
gboolean ts_search_matches(const char *text, const char *query);

#endif
