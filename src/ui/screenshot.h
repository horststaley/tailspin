/* Saves the window's pages as PNG files, for --screenshot. */
#ifndef TAILSPIN_SCREENSHOT_H
#define TAILSPIN_SCREENSHOT_H

#include "ui/window.h"

/* The control server --screenshot-control-server changes to, which the screenshot run also types
 * into the dialog, and tries while a policy locks the change. */
#define CHANGED_CONTROL_URL "https://headscale.example.com"

/*
 * Once the window shows what it first reads from tailscaled, saves the pages
 * it can show as PNG files in folder, then closes the window. Connected, it
 * reads tailscaled's state again first, 61 times in all, the traffic of each
 * read sampled as a minute after the read before, so that each device's page
 * graphs an hour of the traffic the fake tailscaled makes up between reads;
 * and it saves the page of the last device listed online, scrolled to its
 * traffic, which its graph must tell screen readers; listed means, here and
 * below, as the list had the devices before it grouped them by person, by
 * name. *status becomes
 * EXIT_SUCCESS only if every page was saved. It only reads tailscaled's state,
 * but for switch_account and control_server: with switch_account and another
 * account saved, it also switches tailscaled to it, as the menu does, and
 * leaves it there. With netcheck, it
 * also checks the network from this device's page, with those options, which
 * point the probes at a test's servers, and saves that page; with NULL, it
 * checks nothing. With ping, it also pings the last device listed online
 * from its page, with the page's Ping button, and saves that page with the
 * replies. With policy, it saves instead the pages that show what the
 * administrator's policy and tailscaled's lock or hide, their names starting
 * with policy, checks each shows that, and that what Tailspin's policy locks
 * or hides is refused, asking tailscaled nothing, as is a change of WantRunning
 * through ts_window_set_flag. With control_server, while
 * this device is logged out, it saves instead one page, so named: the window
 * once it changed the control server to CHANGED_CONTROL_URL through Change…'s
 * dialog, typing it and pressing Use This Server, which leaves tailscaled on
 * that server unless a login came meanwhile; it checks the server stayed
 * changed only if none did. With sharing, while connected, it saves instead the
 * Web Sharing page, so named, checking it shows what tailscaled shares, or why it
 * can't share, and, while it can, Share a Port's dialog, named sharing and
 * "-share-port", with port 3000 typed and the internet chosen, checking it
 * refuses what isn't a port, and enables Share as the tailnet's policy lets
 * this device share with the internet. With file_sharing, while connected, it
 * saves instead the File Sharing page, so named, checking it shows the folders
 * tailscaled shares, or why it can't share them, and why other devices'
 * folders can't be opened, if they can't; with file_sharing_change too, while
 * this device can share folders and shares two, it saves instead the first
 * share's Rename dialog over it, so named, checking the dialog refuses what
 * tailscaled refuses, then, through the window, renames that share with the
 * dialog, shares the root folder and stops the second share, which changes
 * tailscaled's shares, and saves the page once it shows them, named
 * file_sharing and "-changed". With groups, while connected, it saves instead
 * the window with its devices by the person who owns each, the sidebar
 * scrolled to the groups, showing the device at the top of the second group,
 * with the tagged devices' group and, of the people's groups after the
 * second, the one with the most devices collapsed through their headings, as
 * a click does, so named, checking their devices' rows hide, show again as
 * they're expanded, and hide again, and their headings say so, to screen
 * readers too; then a search for the collapsed person's name, named groups
 * and "-search", checking it finds all that person's devices, and theirs
 * alone, each under its group's heading, that the headings can't be collapsed
 * while searching, and that Enter shows the first device it found. With
 * height, the window is that many
 * pixels high; with 0, it's 1100. With connection, which needs netcheck, while
 * connected, it saves instead one page, so named: the last device listed
 * online's, once its Connection's Check has checked the connection, the
 * network's probes going where netcheck's do.
 */
void ts_screenshot_start(TsWindow *window, const char *folder, gboolean switch_account,
                         const ts_netcheck_options *netcheck, gboolean ping, const char *connection,
                         const char *policy, const char *control_server, const char *sharing,
                         const char *file_sharing, gboolean file_sharing_change,
                         const char *groups, int height, int *status);

#endif
