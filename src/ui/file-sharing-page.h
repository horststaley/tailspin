/* The File Sharing page: the folders this device shares with the tailnet through Taildrive, with
 * Add Folder…, which shares another, and Open in Files, which opens the folders other devices
 * share with this one in the desktop's file manager. */
#ifndef TAILSPIN_FILE_SHARING_PAGE_H
#define TAILSPIN_FILE_SHARING_PAGE_H

#include <gtk/gtk.h>

#include "ui/client.h"
#include "ui/window.h"

typedef struct _TsFileSharingPage TsFileSharingPage;

/* What a share's Rename and Stop Sharing buttons keep on them: the share's name, a string. */
#define TS_FILE_SHARING_SHARE "drive-share"

TsFileSharingPage *ts_file_sharing_page_new(TsWindow *window);
void ts_file_sharing_page_free(TsFileSharingPage *page);

GtkWidget *ts_file_sharing_page_get_widget(TsFileSharingPage *page);

/*
 * Lists the folders this device shares, as snapshot read them: each share's name, its folder, and
 * the user tailscaled reads and writes it as, when that's another than this one, with a button
 * that renames it and one that stops sharing it. Says why it can't share, when it can't (see
 * ts_file_sharing_unavailable): then Add Folder…, Rename and Stop Sharing can't be pressed. Below,
 * Open in Files, or why other devices' shares can't be opened (ts_drive_access_problem). The
 * administrator's policy locks Add Folder…, Rename and Stop Sharing, saying why.
 */
void ts_file_sharing_page_update(TsFileSharingPage *page, const TsSnapshot *snapshot);

/* Why this device can't share folders through Taildrive. */
typedef enum {
    TS_FILE_SHARING_AVAILABLE,
    TS_FILE_SHARING_UNSUPPORTED,  /* tailscaled has no Taildrive */
    TS_FILE_SHARING_DISCONNECTED, /* tailscaled refuses them while it isn't connected */
    TS_FILE_SHARING_NOT_ALLOWED,  /* the tailnet's policy doesn't give this device drive:share */
    TS_FILE_SHARING_UNREAD,       /* the folders shared couldn't be read */
} ts_file_sharing_problem;

/*
 * Why this device can't share folders, as snapshot has it, the first of: tailscaled has no
 * Taildrive, as before 1.64; it refuses to list the shares, as it does without a network map, as
 * one disconnected may be, or else while the tailnet's policy doesn't give this device the
 * drive:share attribute; the shares couldn't be read.
 */
ts_file_sharing_problem ts_file_sharing_unavailable(const TsSnapshot *snapshot);

/* What the page says for problem; NULL for TS_FILE_SHARING_AVAILABLE. */
const char *ts_file_sharing_problem_text(ts_file_sharing_problem problem);

/* Why tailscaled refused a change to the folders shared with 403, as snapshot has it, for
 * ts_file_sharing_problem_text: not connected, or else the tailnet's policy; snapshot may be NULL. */
ts_file_sharing_problem ts_file_sharing_refusal(const TsSnapshot *snapshot);

/*
 * Why the folders other devices share with this one can't be opened now, for people, or NULL if
 * they can: tailscaled has no Taildrive; the tailnet's policy doesn't give this device the
 * drive:access attribute; Tailscale isn't connected, as Taildrive's address is reached only then.
 */
const char *ts_drive_access_problem(const TsSnapshot *snapshot);

#endif
