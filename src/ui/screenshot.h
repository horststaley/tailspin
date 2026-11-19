/* Saves the window's pages as PNG files, for --screenshot. */
#ifndef TAILSPIN_SCREENSHOT_H
#define TAILSPIN_SCREENSHOT_H

#include "ui/window.h"

/*
 * Once the window shows what it first reads from tailscaled, saves the pages
 * it can show as PNG files in folder, then closes the window. *status becomes
 * EXIT_SUCCESS only if every page was saved. It only reads tailscaled's state,
 * unless switch_account: then, with another account saved, it also switches
 * tailscaled to it, as the menu does, and leaves it there. With
 * check_network, it checks the network from this device's page and saves
 * that too, the window's network check options set for it.
 */
void ts_screenshot_start(TsWindow *window, const char *folder, gboolean switch_account,
                         gboolean check_network, int *status);

#endif
