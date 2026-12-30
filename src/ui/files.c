#include "ui/files.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "core/taildrop.h"

/* Sends, and saves, running at once; the rest wait their turn. */
#define MAX_RUNNING 2
/* A list, or a model, holding this many files or more is refused (ts_files_list_array,
 * ts_files_model_array): their number, and one more for the array's NULL, must fit the guint that
 * ts_files_send takes. The tests' build sets fewer. */
#ifndef TS_FILES_MAX
#define TS_FILES_MAX G_MAXUINT
#endif

typedef struct {
    TsFileTransfer info;
    TsFiles *files; /* NULL once files is freed: the callback only cleans up */
    GFile *file;    /* a send's file, or a save's folder */
    char *peer_name;
    char *self_id;        /* a send's sender, this device, as it was when asked for */
    gboolean to_windows;  /* whether a send's peer runs Windows */
    gboolean automatic; /* a save into the folder chosen beforehand */
    char *profile_id;   /* the account a save's file was listed on, or a send was asked for on,
                         * or NULL */
    GCancellable *cancellable;
    GApplication *app; /* held while it runs: quitting waits for it to clean up */
} Transfer;

/* Why a file isn't saved as it came again while it waits: what happened, for
 * its row, NULL for a cancel; and whether choosing a folder tries it again, as
 * it does one whose save failed, but not a cancelled one, nor one saved whose
 * copy tailscaled kept, which saving again would save twice. */
typedef struct {
    char *row;
    gboolean retry;
    char *profile_id; /* the account its file was listed on, or NULL: forgotten on another, or,
                       * with retry, once one is known */
} Held;

static void held_free(gpointer data)
{
    Held *h = data;

    g_free(h->row);
    g_free(h->profile_id);
    g_free(h);
}

/* Transfers that went well, told in one toast once the last of theirs ends. */
typedef struct {
    guint count;
    char *name; /* the last one's */
    char *as;   /* and the name it went, or was saved, as, if that's another; else NULL */
} Done;

struct _TsFiles {
    TsWindow *window; /* it owns files */
    ts_localapi_addr addr;
    TsSettings *settings;
    GPtrArray *transfers; /* Transfer *s */
    guint next_id;
    GHashTable *done;        /* peer ID, "" for saves -> Done */
    GHashTable *auto_failed; /* names whose save as they came failed, or was cancelled:
                              * not tried again while their file waits; -> Held */
    gboolean choosing;       /* the folder to save files into as they come */
    GPtrArray *opened;       /* GFile *s from the command line, waiting for the devices */
    gboolean asking;         /* which device to send them to */
    GCancellable *cancellable; /* requests besides the transfers: deletes */
};

static void done_free(gpointer data)
{
    Done *d = data;

    g_free(d->name);
    g_free(d->as);
    g_free(d);
}

TsFiles *ts_files_new(TsWindow *window, const ts_localapi_addr *addr, TsSettings *settings)
{
    TsFiles *files = g_new0(TsFiles, 1);

    files->window = window;
    files->addr = *addr;
    files->settings = settings;
    files->transfers = g_ptr_array_new();
    files->done = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, done_free);
    files->auto_failed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, held_free);
    files->opened = g_ptr_array_new_with_free_func(g_object_unref);
    files->cancellable = g_cancellable_new();
    return files;
}

static void transfer_free(Transfer *t)
{
    if (t->app != NULL) {
        g_application_release(t->app);
        g_object_unref(t->app);
    }
    g_free(t->info.peer_id);
    g_free(t->info.name);
    g_clear_object(&t->file);
    g_free(t->peer_name);
    g_free(t->self_id);
    g_free(t->profile_id);
    g_object_unref(t->cancellable);
    g_free(t);
}

void ts_files_free(TsFiles *files)
{
    if (files == NULL)
        return;
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.started) { /* its callback frees it */
            t->files = NULL;
            g_cancellable_cancel(t->cancellable);
        } else {
            transfer_free(t);
        }
    }
    g_ptr_array_unref(files->transfers);
    g_hash_table_unref(files->done);
    g_hash_table_unref(files->auto_failed);
    g_ptr_array_unref(files->opened);
    g_cancellable_cancel(files->cancellable);
    g_object_unref(files->cancellable);
    g_free(files);
}

const GPtrArray *ts_files_get_transfers(TsFiles *files)
{
    return files->transfers;
}

const TsFileTransfer *ts_files_find_save(TsFiles *files, const char *name)
{
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.peer_id == NULL && strcmp(t->info.name, name) == 0)
            return &t->info;
    }
    return NULL;
}

const char *ts_files_get_receive_folder(TsFiles *files)
{
    return ts_settings_get_receive_folder(files->settings);
}

gboolean ts_files_choosing_receive_folder(TsFiles *files)
{
    return files->choosing;
}

gboolean ts_files_get_auto_save(TsFiles *files)
{
    return ts_files_get_receive_folder(files) != NULL || files->choosing;
}

const char *ts_files_get_save_failure(TsFiles *files, const char *name)
{
    Held *h = g_hash_table_lookup(files->auto_failed, name);

    return h != NULL ? h->row : NULL;
}

/* Keeps the file called name, listed on the account profile_id, from being
 * saved as it came again while it waits. */
static void hold(TsFiles *files, const char *name, const char *profile_id, char *row,
                 gboolean retry)
{
    Held *h = g_new0(Held, 1);

    h->row = row;
    h->retry = retry;
    h->profile_id = g_strdup(profile_id);
    g_hash_table_replace(files->auto_failed, g_strdup(name), h);
}

static char *display_name(GFile *file)
{
    char *base = g_file_get_basename(file);
    char *name = g_filename_display_name(base != NULL ? base : "");

    g_free(base);
    return name;
}

static const char *peer_name(TsFiles *files, const char *peer_id)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(files->window);
    const ts_peer *peer = snapshot != NULL ? ts_status_find_peer(&snapshot->status, peer_id) : NULL;

    return peer != NULL ? peer->name : peer_id;
}

/* ---- Running them ---- */

static void start_next(TsFiles *files);

static void toastf(TsWindow *window, const char *format, ...) G_GNUC_PRINTF(2, 3);

/* Whether the administrator's policy lets Taildrop be used: read again, as the user asks for
 * something, unless what is NULL; then, as the window last read it. Else says why, after what. */
static gboolean allowed(TsFiles *files, const char *what);

static void toastf(TsWindow *window, const char *format, ...)
{
    va_list args;
    char *text;

    va_start(args, format);
    text = g_strdup_vprintf(format, args);
    va_end(args);
    ts_window_toast(window, text);
    g_free(text);
}

static gboolean allowed(TsFiles *files, const char *what)
{
    const TsPolicy *policy = what != NULL ? ts_window_read_policy(files->window)
                                          : ts_window_get_policy(files->window);
    char *why;

    if (ts_policy_allows(&policy->policy, TS_POLICY_TAILDROP))
        return TRUE;
    if (what != NULL) {
        why = ts_policy_refusal(policy);
        toastf(files->window, _("%s: %s"), what, why);
        g_free(why);
    }
    return FALSE;
}

static void on_progress(guint64 done, guint64 total, gpointer data)
{
    Transfer *t = data;

    t->info.reported = TRUE;
    t->info.done = done;
    t->info.total = total;
    if (t->files != NULL)
        ts_window_files_changed(t->files->window);
}

/* Counts one that went well, which went, or was saved, under the name as. */
static void count_done(TsFiles *files, Transfer *t, const char *as)
{
    const char *key = t->info.peer_id != NULL ? t->info.peer_id : "";
    Done *d = g_hash_table_lookup(files->done, key);

    if (d == NULL) {
        d = g_new0(Done, 1);
        g_hash_table_insert(files->done, g_strdup(key), d);
    }
    d->count++;
    g_free(d->name);
    d->name = g_strdup(t->info.name);
    g_free(d->as);
    d->as = as != NULL && strcmp(as, t->info.name) != 0 ? g_strdup(as) : NULL;
}

/* Tells what went well of the peer's transfers, NULL for saves, once the last has ended. */
static void tell_done(TsFiles *files, const char *peer_id, const char *peer_name)
{
    const char *key = peer_id != NULL ? peer_id : "";
    Done *d = g_hash_table_lookup(files->done, key);
    char *text;

    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *other = files->transfers->pdata[i];
        if (g_strcmp0(other->info.peer_id, peer_id) == 0)
            return; /* more to come */
    }
    if (d == NULL)
        return;
    if (peer_id != NULL && d->count == 1 && d->as != NULL)
        text = g_strdup_printf(_("Sent “%s” to %s as “%s”."), d->name, peer_name, d->as);
    else if (peer_id != NULL && d->count == 1)
        text = g_strdup_printf(_("Sent “%s” to %s."), d->name, peer_name);
    else if (peer_id != NULL)
        text = g_strdup_printf(ngettext("Sent %u file to %s.", "Sent %u files to %s.", d->count),
                               d->count, peer_name);
    else if (d->count == 1 && d->as != NULL)
        text = g_strdup_printf(_("Saved “%s” as “%s”."), d->name, d->as);
    else if (d->count == 1)
        text = g_strdup_printf(_("Saved “%s”."), d->name);
    else
        text = g_strdup_printf(ngettext("Saved %u file.", "Saved %u files.", d->count), d->count);
    ts_window_toast(files->window, text);
    g_free(text);
    g_hash_table_remove(files->done, key);
}

static void on_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    Transfer *t = data;
    TsTransfer *done = ts_client_transfer_finish(result);
    TsFiles *files = t->files;

    (void)source;
    if (files != NULL) {
        char *what = g_strdup_printf(_("Couldn't send “%s” to %s"), t->info.name, t->peer_name);

        g_ptr_array_remove(files->transfers, t);
        if (done == NULL) {
            /* cancelled */
        } else if (done->unanswered) {
            toastf(files->window, _("Stopped waiting for %s, which may still keep “%s”."), t->peer_name,
                   t->info.name);
        } else if (done->local_error != NULL) {
            toastf(files->window, _("%s: %s"), what, done->local_error);
        } else if (!ts_localapi_succeeded(&done->response)) {
            ts_window_report_failure(files->window, &done->response, what);
        } else {
            count_done(files, t, done->name);
        }
        g_free(what);
        tell_done(files, t->info.peer_id, t->peer_name);
        start_next(files);
        ts_window_files_changed(files->window);
    }
    ts_transfer_free(done);
    transfer_free(t);
}

static void on_saved(GObject *source, GAsyncResult *result, gpointer data)
{
    Transfer *t = data;
    TsTransfer *done = ts_client_transfer_finish(result);
    TsFiles *files = t->files;

    (void)source;
    if (files != NULL) {
        char *what = g_strdup_printf(_("Couldn't save “%s”"), t->info.name);
        /* Not saved again as it came: failed, cancelled, or saved but kept by
         * tailscaled, which saving it again would save twice, and on. What
         * happened stays on its row, as a toast may come while the window is
         * hidden; NULL for a cancel. One that failed is tried again once a
         * folder is chosen. */
        gboolean not_again = TRUE, retry = FALSE;
        char *row = NULL;

        g_ptr_array_remove(files->transfers, t);
        if (done == NULL) {
            /* cancelled */
        } else if (done->other_account && t->automatic) {
            /* tailscaled switched before it started: it comes again with its account */
            not_again = FALSE;
        } else if (done->path != NULL &&
                   (done->local_error != NULL || !ts_localapi_succeeded(&done->response))) {
            char described[512];
            const char *reason = done->local_error;
            char *saved = g_filename_display_basename(done->path);
            if (reason == NULL) {
                ts_localapi_describe_failure(&files->addr, &done->response, described,
                                             sizeof described);
                reason = described;
            }
            if (strcmp(saved, t->info.name) != 0)
                toastf(files->window, _("Saved “%s” as “%s”, but Tailscale kept its copy: %s"),
                       t->info.name, saved, reason);
            else
                toastf(files->window, _("Saved “%s”, but Tailscale kept its copy: %s"), t->info.name,
                       reason);
            row = g_strdup_printf(_("Saved as “%s”, but Tailscale kept its copy: %s"), saved, reason);
            g_free(saved);
        } else if (done->local_error != NULL) {
            retry = TRUE;
            row = g_strdup_printf(_("Not saved: %s"), done->local_error);
            toastf(files->window, _("%s: %s"), what, done->local_error);
        } else if (done->path == NULL) {
            char reason[512];
            if (t->automatic && ts_taildrop_access_denied(done->response.status, done->response.body,
                                                          done->response.body_len))
                g_strlcpy(reason, _("Only root and Tailscale's operator can receive files."),
                          sizeof reason);
            else
                ts_localapi_describe_failure(&files->addr, &done->response, reason, sizeof reason);
            retry = TRUE;
            row = g_strdup_printf(_("Not saved: %s"), reason);
            if (t->automatic) {
                /* As it came, while the window may be hidden: told without bringing it
                 * up, a refusal too. Saved again by hand, it shows the operator's command. */
                toastf(files->window, _("%s: %s"), what, reason);
            } else {
                ts_window_report_failure(files->window, &done->response, what);
            }
        } else {
            char *saved = g_filename_display_basename(done->path);
            count_done(files, t, saved);
            g_free(saved);
            not_again = FALSE;
        }
        if (not_again && t->automatic)
            hold(files, t->info.name, t->profile_id, g_steal_pointer(&row), retry);
        g_free(row);
        g_free(what);
        tell_done(files, NULL, NULL);
        start_next(files);
        ts_window_files_changed(files->window);
        /* A read begun before tailscaled deleted its copy may list it, to save again. */
        ts_window_changed(files->window);
    }
    ts_transfer_free(done);
    transfer_free(t);
}

static void start(TsFiles *files, Transfer *t)
{
    t->info.started = TRUE;
    /* Quitting only closes the window: the transfer, cancelled, still cleans up. */
    t->app = g_application_get_default();
    if (t->app != NULL) {
        g_object_ref(t->app);
        g_application_hold(t->app);
    }
    if (t->info.peer_id != NULL) {
        ts_client_send_file_async(&files->addr, t->info.peer_id, t->self_id, t->to_windows,
                                  t->profile_id, t->file, files->window, t->cancellable,
                                  on_progress, t, on_sent, t);
    } else {
        ts_client_save_file_async(&files->addr, t->info.name, t->profile_id, t->file,
                                  files->window, t->cancellable, on_progress, t, on_saved, t);
    }
}

/* Whether a send to the peer is under way. */
static gboolean sending_to(TsFiles *files, const char *peer_id)
{
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.started && g_strcmp0(t->info.peer_id, peer_id) == 0)
            return TRUE;
    }
    return FALSE;
}

/*
 * Drops what waits its turn, and the files named on the command line that
 * wait to be asked about, as the administrator's policy has come to lock
 * Taildrop since they were asked for; what runs ends as it would. Says so
 * once.
 */
static void drop_waiting(TsFiles *files)
{
    GPtrArray *peers = g_ptr_array_new_with_free_func(g_free); /* peer ID, then name, of each */
    gboolean saves = FALSE, opened = files->opened->len > 0;
    char *why;

    for (guint i = files->transfers->len; i-- > 0;) {
        Transfer *t = files->transfers->pdata[i];

        if (t->info.started)
            continue;
        if (t->info.peer_id != NULL) {
            g_ptr_array_add(peers, g_strdup(t->info.peer_id));
            g_ptr_array_add(peers, g_strdup(t->peer_name));
        } else {
            saves = TRUE;
        }
        g_ptr_array_remove_index(files->transfers, i);
        transfer_free(t);
    }
    g_ptr_array_set_size(files->opened, 0);
    if (peers->len > 0 || saves || opened) {
        why = ts_policy_refusal(ts_window_get_policy(files->window));
        toastf(files->window, _("Didn't send or save the files still waiting: %s"), why);
        g_free(why);
        /* Of those that ended before. */
        for (guint i = 0; i < peers->len; i += 2)
            tell_done(files, peers->pdata[i], peers->pdata[i + 1]);
        if (saves)
            tell_done(files, NULL, NULL);
        ts_window_files_changed(files->window);
    }
    g_ptr_array_unref(peers);
}

/*
 * Starts what waits: MAX_RUNNING sends and MAX_RUNNING saves at once, so that
 * sends waiting for their devices, which may take minutes, don't hold saves
 * up; and one send to a device at a time, as two of one name at once would
 * meet in the device's unfinished copy, which it then refuses to take, or
 * resumes one over the other. While the policy locks Taildrop, nothing more
 * starts.
 */
static void start_next(TsFiles *files)
{
    guint sends = 0, saves = 0;

    if (!allowed(files, NULL)) {
        drop_waiting(files);
        return;
    }
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.started && t->info.peer_id != NULL)
            sends++;
        else if (t->info.started)
            saves++;
    }
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.started)
            continue;
        if (t->info.peer_id == NULL && saves < MAX_RUNNING) {
            start(files, t);
            saves++;
        } else if (t->info.peer_id != NULL && sends < MAX_RUNNING &&
                   !sending_to(files, t->info.peer_id)) {
            start(files, t);
            sends++;
        }
    }
}

/* The account the snapshot is of, or NULL when it doesn't say, or it's the new profile tailscaled
 * keeps until a login finishes, whose ID is "": no account to save, delete or send on. */
static const char *snapshot_account(const TsSnapshot *snapshot)
{
    return snapshot != NULL && snapshot->have_profiles && snapshot->profile.id[0] != '\0'
               ? snapshot->profile.id
               : NULL;
}

/* The account the window's snapshot is of, as snapshot_account says. */
static char *current_profile(TsFiles *files)
{
    return g_strdup(snapshot_account(ts_window_get_snapshot(files->window)));
}

static Transfer *add(TsFiles *files, const char *peer_id, char *name, GFile *file)
{
    Transfer *t = g_new0(Transfer, 1);

    t->info.id = ++files->next_id;
    t->info.peer_id = g_strdup(peer_id);
    t->info.name = name;
    t->files = files;
    t->file = g_object_ref(file);
    t->cancellable = g_cancellable_new();
    if (peer_id != NULL) {
        /* What the name it goes under suits, from the devices known when it's asked for. */
        const TsSnapshot *snapshot = ts_window_get_snapshot(files->window);
        const ts_status *status = snapshot != NULL ? &snapshot->status : NULL;
        const ts_peer *peer = status != NULL ? ts_status_find_peer(status, peer_id) : NULL;

        t->peer_name = g_strdup(peer_name(files, peer_id));
        t->self_id = g_strdup(status != NULL && status->have_self ? status->self.id : "");
        t->to_windows = peer != NULL && g_ascii_strcasecmp(peer->os, "windows") == 0;
        t->profile_id = current_profile(files); /* sent only while tailscaled is on it */
    }
    g_ptr_array_add(files->transfers, t);
    return t;
}

GFile **ts_files_list_array(GSList *list, guint *n)
{
    gsize count = 0;
    GFile **array;

    *n = 0;
    for (GSList *l = list; l != NULL; l = l->next)
        if (++count >= TS_FILES_MAX)
            return NULL;
    array = g_new(GFile *, count + 1);
    for (gsize i = 0; i < count; i++, list = list->next)
        array[i] = list->data;
    array[count] = NULL;
    *n = (guint)count;
    return array;
}

GFile **ts_files_model_array(GListModel *model, guint *n)
{
    guint count = g_list_model_get_n_items(model);
    GFile **array;

    *n = 0;
    if (count >= TS_FILES_MAX)
        return NULL;
    array = g_new(GFile *, count + 1);
    for (guint i = 0; i < count; i++)
        array[i] = g_list_model_get_item(model, i);
    array[count] = NULL;
    *n = count;
    return array;
}

void ts_files_send(TsFiles *files, const char *peer_id, GFile *const *list, guint n)
{
    if (!allowed(files, _("Couldn't send the files")))
        return;
    for (guint i = 0; i < n; i++)
        add(files, peer_id, display_name(list[i]), list[i]);
    start_next(files);
    ts_window_files_changed(files->window);
}

/* Queues the save of the file called name, listed on the account profile_id
 * (tailscaled keeps each account's files apart, under the same names). */
static void save_into(TsFiles *files, const char *name, GFile *folder, gboolean automatic,
                      const char *profile_id)
{
    Transfer *t;

    if (ts_files_find_save(files, name) != NULL)
        return;
    t = add(files, NULL, g_strdup(name), folder);
    t->automatic = automatic;
    t->profile_id = g_strdup(profile_id);
}

/*
 * Drops the saves into the folder chosen beforehand that haven't started: all
 * of them, as that folder changed, or saving as they come stopped; or, given
 * an account tailscaled switched to, those listed on another, which come again
 * with their account, and, unless it's the new profile's "", those listed
 * while no account was known, which come again with this one. Whether any were.
 */
static gboolean drop_automatic(TsFiles *files, const char *unless_profile)
{
    gboolean dropped = FALSE;

    for (guint i = files->transfers->len; i-- > 0;) {
        Transfer *t = files->transfers->pdata[i];
        if (t->automatic && !t->info.started &&
            (unless_profile == NULL ||
             (t->profile_id != NULL ? strcmp(t->profile_id, unless_profile) != 0
                                    : unless_profile[0] != '\0'))) {
            g_ptr_array_remove_index(files->transfers, i);
            transfer_free(t);
            dropped = TRUE;
        }
    }
    if (dropped)
        tell_done(files, NULL, NULL); /* of the saves that ended before */
    return dropped;
}

void ts_files_cancel(TsFiles *files, guint id)
{
    for (guint i = 0; i < files->transfers->len; i++) {
        Transfer *t = files->transfers->pdata[i];
        if (t->info.id != id)
            continue;
        if (t->info.started) { /* its callback takes it out */
            g_cancellable_cancel(t->cancellable);
        } else {
            g_ptr_array_remove_index(files->transfers, i);
            if (t->automatic)
                hold(files, t->info.name, t->profile_id, NULL, FALSE);
            tell_done(files, t->info.peer_id, t->peer_name);
            transfer_free(t);
            ts_window_files_changed(files->window);
        }
        return;
    }
}

/* ---- Asking ---- */

typedef struct {
    TsWindow *window; /* a reference, as the window may go meanwhile */
    char *peer_id;
    char *name;
    char *profile_id; /* a save's or a delete's: the account it was asked on, or NULL */
    char **names;     /* Save All's: the files listed when it was asked */
} Ask;

static Ask *ask_new(TsFiles *files, const char *peer_id, const char *name)
{
    Ask *ask = g_new0(Ask, 1);

    ask->window = g_object_ref(files->window);
    ask->peer_id = g_strdup(peer_id);
    ask->name = g_strdup(name);
    return ask;
}

static void ask_free(Ask *ask)
{
    g_object_unref(ask->window);
    g_free(ask->peer_id);
    g_free(ask->name);
    g_free(ask->profile_id);
    g_strfreev(ask->names);
    g_free(ask);
}

static void ask_closure_free(gpointer data, GClosure *closure)
{
    (void)closure;
    ask_free(data);
}

static GFile *start_folder(TsFiles *files)
{
    const char *folder = ts_settings_get_receive_folder(files->settings);
    const char *downloads = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);

    return g_file_new_for_path(folder != NULL ? folder : downloads != NULL ? downloads : g_get_home_dir());
}

static void on_chosen_to_send(GObject *source, GAsyncResult *result, gpointer data)
{
    Ask *ask = data;
    TsFiles *files = ts_window_get_files(ask->window);
    GListModel *chosen = NULL;

    if (g_object_get_data(source, "folders") != NULL)
        chosen = gtk_file_dialog_select_multiple_folders_finish(GTK_FILE_DIALOG(source), result, NULL);
    else
        chosen = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (chosen != NULL && files != NULL) {
        guint n;
        GFile **list = ts_files_model_array(chosen, &n);

        if (list != NULL) /* NULL for too many to count: refused, nothing sent, as on_drop does */
            ts_files_send(files, ask->peer_id, list, n);
        for (guint i = 0; i < n; i++)
            g_object_unref(list[i]);
        g_free(list);
    }
    g_clear_object(&chosen);
    ask_free(ask);
}

void ts_files_choose(TsFiles *files, const char *peer_id, gboolean folders)
{
    GtkFileDialog *dialog;
    char *title;

    if (!allowed(files, _("Couldn't send files")))
        return;
    dialog = gtk_file_dialog_new();
    title = g_strdup_printf(folders ? _("Send Folders to %s") : _("Send Files to %s"),
                            peer_name(files, peer_id));

    gtk_file_dialog_set_title(dialog, title);
    gtk_file_dialog_set_accept_label(dialog, _("_Send"));
    gtk_file_dialog_set_modal(dialog, TRUE);
    if (folders) {
        g_object_set_data(G_OBJECT(dialog), "folders", GINT_TO_POINTER(1));
        gtk_file_dialog_select_multiple_folders(dialog, GTK_WINDOW(files->window), NULL,
                                                on_chosen_to_send, ask_new(files, peer_id, NULL));
    } else {
        gtk_file_dialog_open_multiple(dialog, GTK_WINDOW(files->window), NULL, on_chosen_to_send,
                                      ask_new(files, peer_id, NULL));
    }
    g_object_unref(dialog);
    g_free(title);
}

/* Saves the files the snapshot lists, as they came, into folder. */
static void save_waiting(TsFiles *files, const TsSnapshot *snapshot, GFile *folder)
{
    const char *profile_id = snapshot_account(snapshot);

    for (size_t i = 0; snapshot != NULL && i < snapshot->n_files; i++) {
        const char *name = snapshot->files[i].name;
        if (g_hash_table_contains(files->auto_failed, name))
            continue;
        if (name[0] == '.') {
            /* Hidden, as a home folder's settings files are, which a sender
             * shouldn't put there unasked: saved with Save… alone. */
            hold(files, name, profile_id, g_strdup(_("Not saved as it came, as its name starts with a dot")),
                 FALSE);
            toastf(files->window, _("Didn't save “%s” as it came, as its name starts with a dot."), name);
            continue;
        }
        save_into(files, name, folder, TRUE, profile_id);
    }
    start_next(files);
    ts_window_files_changed(files->window);
}

void ts_files_save_into(TsFiles *files, const char *const *names, GFile *folder,
                        const char *profile_id)
{
    if (!allowed(files, _("Couldn't save the files")))
        return;
    for (size_t i = 0; names != NULL && names[i] != NULL; i++)
        save_into(files, names[i], folder, FALSE, profile_id);
    start_next(files);
    ts_window_files_changed(files->window);
}

static void on_chosen_to_save(GObject *source, GAsyncResult *result, gpointer data)
{
    Ask *ask = data;
    TsFiles *files = ts_window_get_files(ask->window);
    GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL);

    if (folder != NULL && files != NULL)
        ts_files_save_into(files, (const char *const *)ask->names, folder, ask->profile_id);
    g_clear_object(&folder);
    ask_free(ask);
}

void ts_files_save(TsFiles *files, const char *name)
{
    Ask *ask;
    GtkFileDialog *dialog;
    GFile *folder;
    char *title;

    if (!allowed(files, name != NULL ? _("Couldn't save the file") : _("Couldn't save the files")))
        return;
    dialog = gtk_file_dialog_new();
    folder = start_folder(files);
    title = name != NULL ? g_strdup_printf(_("Save “%s” To"), name) : g_strdup(_("Save Files To"));

    gtk_file_dialog_set_title(dialog, title);
    gtk_file_dialog_set_accept_label(dialog, _("_Save"));
    gtk_file_dialog_set_modal(dialog, TRUE);
    gtk_file_dialog_set_initial_folder(dialog, folder);
    /* The files, and the account, it was asked for, as the account may switch meanwhile. */
    ask = ask_new(files, NULL, name);
    ask->profile_id = current_profile(files);
    if (name != NULL) {
        ask->names = g_new0(char *, 2);
        ask->names[0] = g_strdup(name);
    } else {
        const TsSnapshot *snapshot = ts_window_get_snapshot(files->window);
        size_t n = snapshot != NULL ? snapshot->n_files : 0;

        ask->names = g_new0(char *, n + 1);
        for (size_t i = 0; i < n; i++)
            ask->names[i] = g_strdup(snapshot->files[i].name);
    }
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(files->window), NULL, on_chosen_to_save, ask);
    g_object_unref(folder);
    g_object_unref(dialog);
    g_free(title);
}

static void on_deleted(GObject *source, GAsyncResult *result, gpointer data)
{
    char *name = data;
    TsTransfer *done = ts_client_transfer_finish(result);
    TsWindow *window = TS_WINDOW(source);

    if (done != NULL) { /* else cancelled: the window is closing */
        char *what = g_strdup_printf(_("Couldn't delete “%s”"), name);
        if (done->local_error != NULL)
            toastf(window, _("%s: %s"), what, done->local_error);
        else if (!ts_localapi_succeeded(&done->response))
            ts_window_report_failure(window, &done->response, what);
        g_free(what);
        ts_transfer_free(done);
        ts_window_changed(window);
    }
    g_free(name);
}

static void on_delete_response(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    Ask *ask = data;
    TsFiles *files = ts_window_get_files(ask->window);

    (void)dialog;
    /* Locked meanwhile, it isn't deleted. */
    if (files != NULL && strcmp(response, "delete") == 0 && allowed(files, _("Didn't delete the file")))
        ts_client_delete_file_async(&files->addr, ask->name, ask->profile_id, files->window,
                                    files->cancellable, on_deleted, g_strdup(ask->name));
}

void ts_files_delete(TsFiles *files, const char *name)
{
    char *heading;
    AdwDialog *dialog;
    Ask *ask;

    if (!allowed(files, _("Couldn't delete the file")))
        return;
    heading = g_strdup_printf(_("Delete “%s”?"), name);
    dialog = adw_alert_dialog_new(heading, _("It's deleted without being saved."));

    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "delete",
                                   _("_Delete"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "delete",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    ask = ask_new(files, NULL, name);
    ask->profile_id = current_profile(files); /* deleted only on that account */
    g_signal_connect_data(dialog, "response", G_CALLBACK(on_delete_response), ask,
                          ask_closure_free, 0);
    ts_window_present_dialog(files->window, dialog);
    g_free(heading);
}

static void on_chosen_receive_folder(GObject *source, GAsyncResult *result, gpointer data)
{
    Ask *ask = data;
    TsFiles *files = ts_window_get_files(ask->window);
    GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL);
    char *path = folder != NULL ? g_file_get_path(folder) : NULL;

    if (files != NULL) {
        files->choosing = FALSE;
        if (folder != NULL && path == NULL)
            ts_window_toast(files->window, _("Received files can be saved only on this computer's disks."));
        else if (path != NULL)
            ts_files_set_receive_folder(files, path);
        ts_window_files_changed(files->window); /* the switch, back off if no folder came */
    }
    g_free(path);
    g_clear_object(&folder);
    ask_free(ask);
}

/* Keeps the folder to save files into as they come, NULL for none, saying so if it can't. */
static gboolean keep_receive_folder(TsFiles *files, const char *path)
{
    GError *error = NULL;

    if (ts_settings_set_receive_folder(files->settings, path, &error))
        return TRUE;
    toastf(files->window, _("Couldn't keep the setting: %s"), error->message);
    g_error_free(error);
    return FALSE;
}

gboolean ts_files_set_receive_folder(TsFiles *files, const char *path)
{
    GHashTableIter iter;
    gpointer value;
    GFile *folder;

    if (!allowed(files, _("Couldn't keep the setting")) || !keep_receive_folder(files, path))
        return FALSE;
    drop_automatic(files, NULL);
    g_hash_table_iter_init(&iter, files->auto_failed);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        if (((Held *)value)->retry)
            g_hash_table_iter_remove(&iter);
    }
    folder = g_file_new_for_path(path);
    save_waiting(files, ts_window_get_snapshot(files->window), folder);
    g_object_unref(folder);
    return TRUE;
}

void ts_files_set_auto_save(TsFiles *files, gboolean on)
{
    GtkFileDialog *dialog;
    GFile *folder;

    /* So already, as when GLib runs a switch's handler again, the switch set back as turning it off
     * couldn't be kept: a folder kept isn't asked for again. */
    if (!on == !ts_files_get_auto_save(files))
        return;
    if (!allowed(files, _("Couldn't change the setting"))) {
        ts_window_files_changed(files->window); /* the switches, back as they were */
        return;
    }
    if (!on) {
        keep_receive_folder(files, NULL);
        drop_automatic(files, NULL);
        ts_window_files_changed(files->window);
        return;
    }
    dialog = gtk_file_dialog_new();
    folder = start_folder(files);
    files->choosing = TRUE;
    gtk_file_dialog_set_title(dialog, _("Save Received Files To"));
    gtk_file_dialog_set_accept_label(dialog, _("_Select"));
    gtk_file_dialog_set_modal(dialog, TRUE);
    gtk_file_dialog_set_initial_folder(dialog, folder);
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(files->window), NULL, on_chosen_receive_folder,
                                  ask_new(files, NULL, NULL));
    g_object_unref(folder);
    g_object_unref(dialog);
    ts_window_files_changed(files->window); /* the switches, on while it's asked for */
}

/* ---- Files named on the command line ---- */

static void ask_where(TsFiles *files, const TsSnapshot *snapshot);

static void on_chooser_closed(AdwDialog *dialog, gpointer data)
{
    TsFiles *files = ts_window_get_files(TS_WINDOW(data));

    (void)dialog;
    if (files != NULL) {
        files->asking = FALSE;
        /* Files opened while it asked get a question of their own. */
        ask_where(files, ts_window_get_snapshot(files->window));
    }
}

/*
 * The device chosen, by a click or Enter on its row, gets the check mark, and
 * Send, and the focus, so that Enter again sends: in a dialog within the
 * window, Enter activates what has the focus. The rows aren't selectable, as
 * a list box selects the row that has the focus, so the first would be chosen
 * without being picked.
 */
static void on_chooser_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    GtkWidget *send;

    for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(box)); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *mark = g_object_get_data(G_OBJECT(child), "mark");
        gboolean chosen = child == GTK_WIDGET(row);
        if (mark == NULL)
            continue;
        gtk_widget_set_visible(mark, chosen);
        gtk_accessible_update_state(GTK_ACCESSIBLE(child), GTK_ACCESSIBLE_STATE_SELECTED, chosen,
                                    -1);
    }
    g_object_set_data_full(G_OBJECT(data), "chosen",
                           g_strdup(g_object_get_data(G_OBJECT(row), "peer-id")), g_free);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(data), "send", TRUE);
    send = adw_dialog_get_default_widget(ADW_DIALOG(data));
    if (send != NULL)
        gtk_widget_grab_focus(send);
}

/* Sends the files the dialog asked about, which it keeps, to the device chosen. */
static void on_chooser_response(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    TsFiles *files = ts_window_get_files(TS_WINDOW(data));
    const char *chosen = g_object_get_data(G_OBJECT(dialog), "chosen");
    GPtrArray *asked = g_object_get_data(G_OBJECT(dialog), "files");

    if (files != NULL && strcmp(response, "send") == 0 && chosen != NULL && asked != NULL)
        ts_files_send(files, chosen, (GFile *const *)asked->pdata, asked->len);
}

static int compare_names(const void *a, const void *b)
{
    const ts_peer *const *x = a, *const *y = b;

    return g_utf8_collate((*x)->name, (*y)->name);
}

/* Asks which device to send the opened files to, once tailscaled's devices are known. */
static void ask_where(TsFiles *files, const TsSnapshot *snapshot)
{
    const ts_status *status;
    GPtrArray *targets, *asked;
    GtkWidget *box;
    AdwDialog *dialog;
    char *heading;

    if (files->opened->len == 0 || files->asking || snapshot == NULL)
        return;
    if (!allowed(files, NULL)) { /* locked since they were named */
        drop_waiting(files);
        return;
    }
    status = &snapshot->status;
    /* tailscaled starting up, as at the session's start, or connecting: the devices
     * come once it's connected. One never logged in starts up till it is. */
    if (snapshot->ok && (status->backend_state == TS_BACKEND_NO_STATE ||
                         status->backend_state == TS_BACKEND_STARTING))
        return;
    if (snapshot->ok && snapshot->files_refused) {
        ts_window_report_files_refused(files->window);
        g_ptr_array_set_size(files->opened, 0);
        return;
    }
    targets = g_ptr_array_new();
    for (size_t i = 0; snapshot->ok && status->backend_state == TS_BACKEND_RUNNING &&
                       i < status->n_peers;
         i++) {
        /* Files go by the stable ID, so to the first device listed with it, the one shown. */
        if (ts_taildrop_can_send(status->peers[i].taildrop_target) &&
            ts_status_lists_first(status, &status->peers[i]))
            g_ptr_array_add(targets, &status->peers[i]);
    }
    if (targets->len == 0) {
        dialog = adw_alert_dialog_new(
            _("No Device Can Take Files"),
            !snapshot->ok                                ? _("Tailspin can't reach Tailscale.")
            : status->backend_state != TS_BACKEND_RUNNING ? _("Tailscale isn't connected.")
                                                          : _("None of the devices in your tailnet can be sent files now."));
        adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", _("_Close"));
        ts_window_present_dialog(files->window, dialog);
        g_ptr_array_set_size(files->opened, 0);
        g_ptr_array_unref(targets);
        return;
    }
    qsort(targets->pdata, targets->len, sizeof(gpointer), compare_names);
    if (files->opened->len == 1) {
        char *name = display_name(files->opened->pdata[0]);
        heading = g_strdup_printf(_("Send “%s”"), name);
        g_free(name);
    } else {
        heading = g_strdup_printf(ngettext("Send %u File", "Send %u Files", files->opened->len),
                                  files->opened->len);
    }
    dialog = adw_alert_dialog_new(heading, _("Choose the device to send to."));
    /* The dialog keeps the files it asks about; ones opened meanwhile wait. */
    asked = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < files->opened->len; i++)
        g_ptr_array_add(asked, g_object_ref(files->opened->pdata[i]));
    g_ptr_array_set_size(files->opened, 0);
    g_object_set_data_full(G_OBJECT(dialog), "files", asked, (GDestroyNotify)g_ptr_array_unref);
    box = gtk_list_box_new();
    gtk_widget_add_css_class(box, "boxed-list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(box), GTK_SELECTION_NONE);
    for (guint i = 0; i < targets->len; i++) {
        const ts_peer *peer = targets->pdata[i];
        GtkWidget *row = adw_action_row_new();
        GtkWidget *mark = gtk_image_new_from_icon_name("object-select-symbolic");

        /* Names and systems from tailscaled, not markup. */
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), peer->name);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), peer->os);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
        gtk_widget_set_visible(mark, FALSE);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), mark);
        g_object_set_data(G_OBJECT(row), "mark", mark);
        g_object_set_data_full(G_OBJECT(row), "peer-id", g_strdup(peer->id), g_free);
        gtk_list_box_append(GTK_LIST_BOX(box), row);
    }
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), box);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "send", _("_Send"),
                                   NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "send",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(dialog), "send", FALSE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "send");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    g_signal_connect(box, "row-activated", G_CALLBACK(on_chooser_activated), dialog);
    g_signal_connect(dialog, "response", G_CALLBACK(on_chooser_response), files->window);
    g_signal_connect(dialog, "closed", G_CALLBACK(on_chooser_closed), files->window);
    files->asking = TRUE;
    ts_window_present_dialog(files->window, dialog);
    g_ptr_array_unref(targets);
    g_free(heading);
}

void ts_files_send_opened(TsFiles *files, GFile *const *list, guint n)
{
    if (!allowed(files, _("Couldn't send the files")))
        return;
    for (guint i = 0; i < n; i++)
        g_ptr_array_add(files->opened, g_object_ref(list[i]));
    ask_where(files, ts_window_get_snapshot(files->window));
}

/* Whether the snapshot lists a waiting file of this name. */
static gboolean lists(const TsSnapshot *snapshot, const char *name)
{
    for (size_t i = 0; i < snapshot->n_files; i++) {
        if (strcmp(snapshot->files[i].name, name) == 0)
            return TRUE;
    }
    return FALSE;
}

void ts_files_update(TsFiles *files, const TsSnapshot *snapshot)
{
    const char *folder = ts_settings_get_receive_folder(files->settings);
    const char *profile_id = snapshot != NULL && snapshot->have_profiles ? snapshot->profile.id : NULL;
    const char *account = snapshot_account(snapshot);
    gboolean forgot = FALSE;
    GHashTableIter iter;
    gpointer name, value;

    /* What isn't saved as it came again is forgotten once its file is gone,
     * saved or deleted, and another may come under its name; and, as are
     * saves as they came waiting their turn, which come again with their
     * account, once tailscaled switched from the account it was listed on.
     * One that failed without an account, which isn't fetched, is once one is
     * known, to come again with it, unless it's held as cancelled or hidden. */
    g_hash_table_iter_init(&iter, files->auto_failed);
    while (snapshot != NULL && g_hash_table_iter_next(&iter, &name, &value)) {
        const Held *h = value;
        if ((profile_id != NULL && h->profile_id != NULL && strcmp(h->profile_id, profile_id) != 0) ||
            (h->profile_id == NULL && h->retry && account != NULL) ||
            (snapshot->have_files && !lists(snapshot, name))) {
            g_hash_table_iter_remove(&iter);
            forgot = TRUE;
        }
    }
    if (profile_id != NULL && drop_automatic(files, profile_id))
        forgot = TRUE;
    /* The window drew this snapshot's rows before it came here, so they'd
     * tell of what's forgotten till the next. */
    if (forgot)
        ts_window_files_changed(files->window);
    /* Locked, files wait to be saved till Taildrop isn't, and nothing more starts. */
    if (!allowed(files, NULL)) {
        drop_waiting(files);
    } else if (folder != NULL && snapshot != NULL && snapshot->have_files && snapshot->n_files > 0) {
        GFile *dir = g_file_new_for_path(folder);
        save_waiting(files, snapshot, dir);
        g_object_unref(dir);
    }
    ask_where(files, snapshot);
}
