/* Saves the window's pages as PNG files, for --screenshot. */
#ifndef TAILSPIN_SCREENSHOT_H
#define TAILSPIN_SCREENSHOT_H

#include "ui/window.h"

/*
 * Once the window shows what it first reads from tailscaled, saves the pages
 * it can show as PNG files in folder, then quits the application. *status
 * becomes EXIT_SUCCESS only if every page was saved.
 */
void ts_screenshot_start(TsWindow *window, const char *folder, int *status);

#endif
