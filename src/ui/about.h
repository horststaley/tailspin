/* The About window: what Tailspin is, its license and links, and what to copy into a bug report. */
#ifndef TAILSPIN_ABOUT_H
#define TAILSPIN_ABOUT_H

#include <adwaita.h>

#include "ui/client.h"

/* The name the About window gives Tailspin, which a test finds it by. */
#define TS_ABOUT_NAME "Tailspin"

/* An About window for a window to present, its troubleshooting text from snapshot, what the
 * window read last, or NULL, and error, why its last read failed, or NULL. */
AdwDialog *ts_about_dialog_new(const TsSnapshot *snapshot, const char *error);

#endif
