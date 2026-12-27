/* The keys the window's pages keep of what their rows show, to make the rows again only when that
 * changes, with GLib alone, so the tests can check them. Each string goes after its length, so
 * that two lists never give the same key, whatever their strings hold. */
#ifndef TAILSPIN_ROW_KEYS_H
#define TAILSPIN_ROW_KEYS_H

#include <glib.h>

#include "core/serve.h"

/* Appends text, NULL as "", after its length and a space, then a space. */
void ts_row_key_add(GString *key, const char *text);

/* A list's key: each of its n items. malloc'd with GLib. */
char *ts_row_list_key(char *const *items, size_t n);

/* The Web Sharing page's key: its problem's text, or NULL for none; this device's name, or NULL
 * before its details; whether the shares were read; and the n shares. malloc'd with GLib. */
char *ts_share_rows_key(const char *problem, const char *name, gboolean have,
                        const ts_share *shares, size_t n);

#endif
