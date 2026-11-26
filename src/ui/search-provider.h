/*
 * The desktop's search: Tailspin's search provider for GNOME Shell,
 * org.gnome.Shell.SearchProvider2, through which Activities' search finds the devices and services
 * Tailspin's own search finds (see ui/search.h), each with its addresses and a second result that
 * copies its address; choosing one shows its page in Tailspin. GLib alone, so the tests can drive it
 * on a bus of their own.
 */
#ifndef TAILSPIN_SEARCH_PROVIDER_H
#define TAILSPIN_SEARCH_PROVIDER_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "core/pins.h"
#include "ui/client.h"
#include "ui/settings.h"

/* Where the provider goes, below the application's object path, as its .ini file says. */
#define TS_SEARCH_PROVIDER_PATH "/SearchProvider"

typedef struct _TsSearchProvider TsSearchProvider;

/* What a search searches: what the window shows, as it last read tailscaled's state. */
typedef struct {
    const TsSnapshot *snapshot; /* NULL, or one that failed, finds nothing */
    ts_pins pins;               /* listed first, in the order pinned, as the sidebar lists them */
    gboolean show_offline;      /* devices offline are found, as the sidebar lists them */
} TsSearchState;

typedef struct {
    /* Fills state in with what the window shows, all zeros before, and returns TRUE; FALSE without
     * a window, as when a search started Tailspin. It's read before the next call. */
    gboolean (*state)(TsSearchState *state, gpointer data);
    /* A call came, and was answered: Tailspin runs on meanwhile. */
    void (*hold)(gpointer data);
    void (*release)(gpointer data);
    /* A device's result was chosen: shows its page, by its stable ID, "" for this device. */
    void (*show_device)(const char *id, gpointer data);
    /* A service's: shows its page, by its name, as tailscaled gives it ("svc:web"). */
    void (*show_service)(const char *name, gpointer data);
    /* The desktop asked to search in Tailspin itself, for text, the words typed. */
    void (*search)(const char *text, gpointer data);
} TsSearchProviderCallbacks;

/*
 * Puts the provider on connection at path, which searches what callbacks say, and shows what's
 * chosen through them, with data. Without a window, it reads tailscaled's state at addr itself
 * for each new search, which a search that narrows it searches too, unless that read lists no
 * devices, as when it failed or tailscaled wasn't connected; it finds the devices pinned on its
 * account, and those offline, as settings say, all if settings is NULL. NULL, with error set, if it
 * can't go there.
 */
TsSearchProvider *ts_search_provider_new(GDBusConnection *connection, const char *path,
                                         const ts_localapi_addr *addr, TsSettings *settings,
                                         const TsSearchProviderCallbacks *callbacks,
                                         gpointer data, GError **error);

/* Takes the provider off its connection: the searches that wait for its read are answered with
 * an error, each released, and nothing is called back after. */
void ts_search_provider_free(TsSearchProvider *provider);

#endif
