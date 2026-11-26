/* The Web Sharing page: what this device shares, with the tailnet through Tailscale Serve, and with
 * the internet through Funnel, and Share a Port…, which opens the dialog that shares one. */
#ifndef TAILSPIN_SHARING_PAGE_H
#define TAILSPIN_SHARING_PAGE_H

#include <gtk/gtk.h>

#include "ui/client.h"
#include "ui/window.h"

typedef struct _TsSharingPage TsSharingPage;

TsSharingPage *ts_sharing_page_new(TsWindow *window);
void ts_sharing_page_free(TsSharingPage *page);

GtkWidget *ts_sharing_page_get_widget(TsSharingPage *page);

/*
 * Lists what this device shares, as snapshot read it: each share's link, with a button that copies
 * it, whom it's shared with and what it serves, and a button that stops it, but for one a
 * terminal's tailscale command holds, which says so. Says why it can't share, when it can't (see
 * ts_sharing_unavailable): then Share a Port… can't be pressed; nor can the stop buttons while
 * this user isn't the operator, whose command the page gives, as stopping needs neither HTTPS
 * certificates nor a MagicDNS name. The administrator's policy locks Share a Port… and the stop
 * buttons, saying why, or hides them, the internet's alone for Funnel.
 */
void ts_sharing_page_update(TsSharingPage *page, const TsSnapshot *snapshot);

/* Why this device can't share a port, whatever the port and whoever with. */
typedef enum {
    TS_SHARING_AVAILABLE,
    TS_SHARING_UNSUPPORTED,  /* tailscaled has no serve configuration */
    TS_SHARING_NOT_OPERATOR, /* this user isn't root or Tailscale's operator */
    TS_SHARING_UNREAD,       /* what's shared couldn't be read */
    TS_SHARING_NO_NAME,      /* this device has no MagicDNS name */
    TS_SHARING_NO_HTTPS,     /* the tailnet hasn't HTTPS certificates on */
} ts_sharing_problem;

/*
 * Why this device can't share a port, as snapshot has it, the first of: tailscaled has no serve
 * configuration; what's shared couldn't be read, as tailscaled before 1.36 refuses to all but
 * root and its operator, which makes it TS_SHARING_NOT_OPERATOR, or otherwise; this user isn't
 * root or Tailscale's operator; this device has no MagicDNS name; the tailnet hasn't HTTPS
 * certificates on. The administrator's policy says the rest.
 */
ts_sharing_problem ts_sharing_unavailable(const TsSnapshot *snapshot);

/* What the page says for problem; NULL for TS_SHARING_AVAILABLE. TS_SHARING_NOT_OPERATOR's is a
 * heading, without a full stop: the page puts the command that makes this user the operator under
 * it. */
const char *ts_sharing_problem_text(ts_sharing_problem problem);

#endif
