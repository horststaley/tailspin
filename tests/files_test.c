/*
 * The window's Taildrop, src/ui/files.c, against the fake LocalAPI: run as
 * `files PYTHON FAKE_SCRIPT`. A plain GObject stands in for the window, and
 * the window's functions files.c calls record what they're told. GTK isn't
 * started: nothing tested here opens a dialog.
 */
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "check.h"
#include "core/json.h"
#include "fake.h"
#include "ui/client.h"
#include "ui/files.h"
#include "ui/policy-file.h"
#include "ui/settings.h"
#include "ui/window.h"

/* ---- The window, stood in for ---- */

static const fake_daemon *the_fake;
static TsSnapshot *snapshot; /* what the window read last */
static TsFiles *the_files;
static GPtrArray *toasts;   /* char *s */
static GPtrArray *failures; /* char *s: what, and tailscaled's status */
static int refused;         /* times the operator's command was shown for files */
static gboolean changed;    /* a change was made: the window reads again */
static gsize changes;       /* bumped as each is: a read begun before one isn't shown */
static int overlaps;        /* times more ran at once than files.c means to */
static GHashTable *shown;   /* a waiting file's name: why its row says it wasn't saved as it came */
static TsPolicy policy;     /* the administrator's, as the window read it: none but in test_policy */

GType ts_window_get_type(void)
{
    return G_TYPE_OBJECT;
}

const TsSnapshot *ts_window_get_snapshot(TsWindow *self)
{
    (void)self;
    return snapshot;
}

TsFiles *ts_window_get_files(TsWindow *self)
{
    (void)self;
    return the_files;
}

const TsPolicy *ts_window_get_policy(TsWindow *self)
{
    (void)self;
    return &policy;
}

/* What the test set is what the file says now. */
const TsPolicy *ts_window_read_policy(TsWindow *self)
{
    (void)self;
    return &policy;
}

/* Draws the waiting files' rows, as peer-page.c does, from what the window
 * read last: why a file's save as it came didn't go, while none of it runs. */
static void draw(void)
{
    g_hash_table_remove_all(shown);
    for (size_t i = 0; snapshot != NULL && snapshot->have_files && i < snapshot->n_files; i++) {
        const char *name = snapshot->files[i].name;
        const char *failure = ts_files_get_save_failure(the_files, name);
        if (failure != NULL && ts_files_find_save(the_files, name) == NULL)
            g_hash_table_insert(shown, g_strdup(name), g_strdup(failure));
    }
}

/* At most two sends and two saves run at once, and one send to each device;
 * the rows are drawn again. */
void ts_window_files_changed(TsWindow *self)
{
    const GPtrArray *transfers = ts_files_get_transfers(the_files);
    guint sends = 0, saves = 0;

    (void)self;
    for (guint i = 0; i < transfers->len; i++) {
        const TsFileTransfer *t = transfers->pdata[i];
        if (!t->started)
            continue;
        if (t->peer_id == NULL)
            saves++;
        else
            sends++;
        for (guint j = i + 1; t->peer_id != NULL && j < transfers->len; j++) {
            const TsFileTransfer *other = transfers->pdata[j];
            if (other->started && g_strcmp0(other->peer_id, t->peer_id) == 0)
                overlaps++;
        }
    }
    if (sends > 2 || saves > 2)
        overlaps++;
    draw();
}

void ts_window_toast(TsWindow *self, const char *text)
{
    (void)self;
    g_ptr_array_add(toasts, g_strdup(text));
}

void ts_window_report_failure(TsWindow *self, const ts_localapi_response *resp, const char *what)
{
    (void)self;
    g_ptr_array_add(failures, g_strdup_printf("%s: %d", what, resp->status));
}

void ts_window_report_files_refused(TsWindow *self)
{
    (void)self;
    refused++;
}

void ts_window_changed(TsWindow *self)
{
    (void)self;
    changed = TRUE;
    changes++;
}

/* The tests ask nothing a dialog asks, which needs GTK started. */
void ts_window_present_dialog(TsWindow *self, AdwDialog *dialog)
{
    (void)self;
    (void)dialog;
}

/* ---- Helpers ---- */

typedef struct {
    GMainLoop *loop;
    TsSnapshot *snapshot;
} Fetch;

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    Fetch *f = data;

    (void)source;
    f->snapshot = ts_client_fetch_finish(result);
    g_main_loop_quit(f->loop);
}

/* Whether the window's reads don't know tailscaled's account, as when its read of them failed. */
static gboolean account_unknown;

/* Reads tailscaled's state, as the window does, and shows files.c what it read: not a read a
 * change was made during, such as a save that deleted tailscaled's copy of a file the read may
 * list, which the window drops (ts_window_changes_read_shows), but the next. */
static void reread(void)
{
    Fetch f = {g_main_loop_new(NULL, FALSE), NULL};
    gsize begun;

    for (;;) {
        begun = changes;
        ts_client_fetch_async(&the_fake->addr, NULL, NULL, on_fetched, &f);
        g_main_loop_run(f.loop);
        if (begun == changes)
            break;
        if (f.snapshot != NULL)
            ts_snapshot_free(f.snapshot);
        f.snapshot = NULL;
    }
    g_main_loop_unref(f.loop);
    /* Counted only when it fails: how many reads a run takes varies. */
    if (f.snapshot == NULL || !f.snapshot->ok)
        CHECK(!"the window's read went well");
    if (snapshot != NULL)
        ts_snapshot_free(snapshot);
    snapshot = f.snapshot;
    if (account_unknown)
        snapshot->have_profiles = FALSE;
    draw(); /* the window draws its page before it gives files.c what it read */
    ts_files_update(the_files, snapshot);
}

static void scenario(const char *json)
{
    CHECK(fake_control(the_fake, "POST", "/fake/scenario", json) == 200);
}

static gboolean wake(gpointer data)
{
    (void)data;
    return G_SOURCE_CONTINUE;
}

/* Runs the main loop till no transfer is left, reading again when a change was made. */
static void run_transfers(void)
{
    gint64 end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    guint ticker = g_timeout_add(50, wake, NULL);

    for (;;) {
        if (changed) {
            changed = FALSE;
            reread();
            continue;
        }
        if (ts_files_get_transfers(the_files)->len == 0)
            break;
        if (g_get_monotonic_time() > end) {
            CHECK(!"the transfers ended in time");
            break;
        }
        g_main_context_iteration(NULL, TRUE);
    }
    g_source_remove(ticker);
}

static gboolean toasted(const char *text)
{
    for (guint i = 0; i < toasts->len; i++) {
        if (strcmp(toasts->pdata[i], text) == 0)
            return TRUE;
    }
    return FALSE;
}

static gboolean toasted_prefix(const char *prefix)
{
    for (guint i = 0; i < toasts->len; i++) {
        if (g_str_has_prefix(toasts->pdata[i], prefix))
            return TRUE;
    }
    return FALSE;
}

static const TsFileTransfer *transfer(guint i)
{
    const GPtrArray *transfers = ts_files_get_transfers(the_files);

    return i < transfers->len ? transfers->pdata[i] : NULL;
}

/* Where the fake's list of what it was sent has name, or -1. */
static int sent_at(const char *name)
{
    char *body = NULL;
    ts_json_doc doc;
    int at = -1;

    if (fake_control_body(the_fake, "GET", "/fake/sent", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        size_t item = ts_json_first(&doc, 0);
        for (int i = 0; item != TS_JSON_NONE && i < (int)ts_json_count(&doc, 0); i++) {
            char *s = ts_json_get_string(&doc, ts_json_object_get(&doc, item, "name"));
            if (at < 0 && g_strcmp0(s, name) == 0)
                at = i;
            free(s);
            item = ts_json_skip(&doc, item);
        }
        ts_json_free(&doc);
    }
    free(body);
    return at;
}

/* Whether the fake still keeps a waiting file called name. */
static gboolean waiting(const char *name)
{
    char *body = NULL;
    char *quoted = g_strdup_printf("\"%s\"", name);
    gboolean found;

    found = fake_control_body(the_fake, "GET", "/fake/waiting", NULL, &body) == 200 &&
            body != NULL && strstr(body, quoted) != NULL;
    free(body);
    g_free(quoted);
    return found;
}

/* What the row of the waiting file called name says of why it wasn't saved as it came, or "". */
static const char *row_says(const char *name)
{
    const char *text = g_hash_table_lookup(shown, name);

    return text != NULL ? text : "";
}

static char *contents(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    char *text = NULL;

    if (!g_file_get_contents(path, &text, NULL, NULL))
        text = NULL;
    g_free(path);
    return text;
}

static GFile *new_file(const char *dir, const char *name, const char *text)
{
    char *path = g_build_filename(dir, name, NULL);
    GFile *file = g_file_new_for_path(path);

    CHECK(g_file_set_contents(path, text, -1, NULL));
    g_free(path);
    return file;
}

/* Waits, a few seconds at most, till the transfer at i has gone whole. */
static gboolean wait_whole(guint i)
{
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

    for (;;) {
        const TsFileTransfer *t = transfer(i);
        if (t != NULL && t->total > 0 && t->done >= t->total)
            return TRUE;
        if (g_get_monotonic_time() > end)
            return FALSE;
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(5000);
    }
}

/* Waits, a few seconds at most, till the transfer at i has reported some of it. */
static gboolean wait_reported(guint i)
{
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

    for (;;) {
        const TsFileTransfer *t = transfer(i);
        if (t != NULL && t->reported && t->done > 0)
            return TRUE;
        if (g_get_monotonic_time() > end)
            return FALSE;
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(5000);
    }
}

/* ---- Tests ---- */

/* A device gets one file at a time, and two run at once, the rest waiting their turn. */
static void test_sends(const char *dir)
{
    GFile *a = new_file(dir, "a.txt", "aaa"), *b = new_file(dir, "b.txt", "bbb");
    GFile *c = new_file(dir, "c.txt", "ccc"), *d = new_file(dir, "d.txt", "ddd");
    GFile *ab[] = {a, b};

    scenario("{\"put_delay\":0.2,\"extra_peers\":3}");
    reread();
    g_ptr_array_set_size(toasts, 0);
    ts_files_send(the_files, "nLaptop2CNTRL", ab, 2);
    ts_files_send(the_files, "nExit3CNTRL", &c, 1);
    ts_files_send(the_files, "nSynth1CNTRL", &d, 1);
    CHECK(ts_files_get_transfers(the_files)->len == 4);
    CHECK(transfer(0) != NULL && transfer(0)->started);  /* a, to laptop */
    CHECK(transfer(1) != NULL && !transfer(1)->started); /* b, after a */
    CHECK(transfer(2) != NULL && transfer(2)->started);  /* c, to exit-amsterdam */
    CHECK(transfer(3) != NULL && !transfer(3)->started); /* d: two run already */
    run_transfers();
    CHECK(overlaps == 0);
    CHECK(sent_at("a.txt") >= 0 && sent_at("b.txt") > sent_at("a.txt"));
    CHECK(sent_at("c.txt") >= 0 && sent_at("d.txt") >= 0);
    CHECK(toasted("Sent 2 files to laptop."));
    CHECK(toasted("Sent “c.txt” to exit-amsterdam."));
    CHECK(toasted("Sent “d.txt” to host-0001."));

    /* A send waiting its turn goes as it was asked for, though the window's read failed since. */
    {
        char long_name[241];
        GFile *l;
        GFile *al[2];
        TsSnapshot *kept = snapshot;
        char *want;

        memset(long_name, 'l', 240);
        long_name[240] = '\0';
        l = new_file(dir, long_name, "long");
        al[0] = a;
        al[1] = l;
        ts_files_send(the_files, "nLaptop2CNTRL", al, 2);
        snapshot = NULL;
        run_transfers();
        snapshot = kept;
        want = g_strndup(long_name, 235); /* 255 - strlen(".nSelf1CNTRL.partial") */
        CHECK(sent_at(want) >= 0);
        CHECK(toasted("Sent 2 files to laptop."));
        g_free(want);
        g_object_unref(l);
    }

    /* A folder goes as an archive, which the toast names. */
    {
        char *album = g_build_filename(dir, "album", NULL);
        GFile *folder = g_file_new_for_path(album), *song;

        CHECK(g_mkdir(album, 0755) == 0);
        song = new_file(album, "song.txt", "la");
        g_ptr_array_set_size(toasts, 0);
        ts_files_send(the_files, "nLaptop2CNTRL", &folder, 1);
        run_transfers();
        CHECK(sent_at("album.tar") >= 0);
        CHECK(toasted("Sent “album” to laptop as “album.tar”."));
        g_object_unref(song);
        g_object_unref(folder);
        g_free(album);
    }

    /* A send cancelled once all of it went, while the device's answer is awaited,
     * is told so: the device may still take it. */
    scenario("{\"answer_delay\":2.0}");
    reread();
    g_ptr_array_set_size(toasts, 0);
    ts_files_send(the_files, "nLaptop2CNTRL", &a, 1);
    CHECK(wait_whole(0));
    if (transfer(0) != NULL)
        ts_files_cancel(the_files, transfer(0)->id);
    run_transfers();
    CHECK(toasted("Stopped waiting for laptop, which may still keep “a.txt”."));
    for (int i = 0; i < 400 && sent_at("a.txt") < 0; i++)
        g_usleep(10000);
    CHECK(sent_at("a.txt") >= 0); /* the device took it all the same */

    /* tailscaled refusing to say which account it's on: the send doesn't go, and says who can. */
    scenario("{\"deny_writes\":true}");
    g_ptr_array_set_size(failures, 0);
    g_ptr_array_set_size(toasts, 0);
    ts_files_send(the_files, "nLaptop2CNTRL", &a, 1);
    run_transfers();
    CHECK(failures->len == 0 &&
          toasted("Couldn't send “a.txt” to laptop: Only root and Tailscale's operator can send and "
                  "receive files."));

    g_object_unref(a);
    g_object_unref(b);
    g_object_unref(c);
    g_object_unref(d);
}

/* Saving as they come: a failure isn't tried again while its file waits, but is
 * once it's gone and another comes under its name. */
static void test_auto_save(TsSettings *settings, const char *dir)
{
    char *inbox = g_build_filename(dir, "inbox", NULL), *text;
    guint waited;

    CHECK(ts_settings_set_receive_folder(settings, inbox, NULL));
    g_ptr_array_set_size(toasts, 0);
    scenario("{\"waiting\":[{\"name\":\"x.txt\",\"data\":\"one\"}]}");
    reread(); /* no inbox yet */
    run_transfers();
    CHECK(toasted_prefix("Couldn't save “x.txt”: The file couldn't be written in "));
    CHECK(g_str_has_prefix(ts_files_get_save_failure(the_files, "x.txt"),
                           "Not saved: The file couldn't be written in "));
    CHECK(waiting("x.txt"));
    CHECK(g_mkdir(inbox, 0755) == 0);
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    scenario("{}");
    reread();
    scenario("{\"waiting\":[{\"name\":\"x.txt\",\"data\":\"two\"}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 1);
    CHECK(ts_files_get_save_failure(the_files, "x.txt") == NULL);
    run_transfers();
    text = contents(inbox, "x.txt");
    CHECK_STR(text, "two");
    g_free(text);
    CHECK(!waiting("x.txt"));
    CHECK(toasted("Saved “x.txt”."));

    /* A name taken in the folder: saved under a number, which the toast names. */
    {
        char *old = g_build_filename(inbox, "y.txt", NULL);

        CHECK(g_file_set_contents(old, "old", -1, NULL));
        g_ptr_array_set_size(toasts, 0);
        scenario("{\"waiting\":[{\"name\":\"y.txt\",\"data\":\"new\"}]}");
        reread();
        run_transfers();
        CHECK(toasted("Saved “y.txt” as “y (2).txt”."));
        text = contents(inbox, "y (2).txt");
        CHECK_STR(text, "new");
        g_free(text);
        g_free(old);
    }

    /* Turning it off drops the saves that haven't started. */
    scenario("{\"waiting\":[{\"name\":\"p.txt\",\"data\":\"p\"},{\"name\":\"q.txt\",\"data\":\"q\"},"
             "{\"name\":\"r.txt\",\"data\":\"r\"}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3);
    ts_files_set_auto_save(the_files, FALSE);
    CHECK(ts_settings_get_receive_folder(settings) == NULL);
    CHECK(ts_files_get_transfers(the_files)->len == 2);
    run_transfers();
    CHECK(waiting("r.txt") && !waiting("p.txt") && !waiting("q.txt"));
    text = contents(inbox, "r.txt");
    CHECK(text == NULL);
    g_free(text);

    /* A save cancelled while it waits its turn isn't saved as it came again. */
    CHECK(ts_settings_set_receive_folder(settings, inbox, NULL));
    scenario("{\"waiting\":[{\"name\":\"s1.txt\",\"data\":\"1\"},{\"name\":\"s2.txt\",\"data\":\"2\"},"
             "{\"name\":\"s3.txt\",\"data\":\"3\"}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL && !transfer(2)->started);
    if (transfer(2) != NULL)
        ts_files_cancel(the_files, transfer(2)->id);
    CHECK(ts_files_get_transfers(the_files)->len == 2);
    run_transfers();
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    CHECK(waiting("s3.txt") && !waiting("s1.txt") && !waiting("s2.txt"));

    /* Saved, but tailscaled kept its copy: its row says so, and it isn't saved again. */
    g_ptr_array_set_size(toasts, 0);
    scenario("{\"fail_deletes\":true,\"waiting\":[{\"name\":\"k.txt\",\"data\":\"k\"}]}");
    reread();
    run_transfers();
    text = contents(inbox, "k.txt");
    CHECK_STR(text, "k");
    g_free(text);
    CHECK(waiting("k.txt"));
    CHECK(toasted_prefix("Saved “k.txt”, but Tailscale kept its copy: tailscaled answered with status 500"));
    CHECK(g_str_has_prefix(ts_files_get_save_failure(the_files, "k.txt"),
                           "Saved as “k.txt”, but Tailscale kept its copy: "));
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0);

    /* tailscaled failing a save as it came is told without bringing the window up. */
    g_ptr_array_set_size(toasts, 0);
    g_ptr_array_set_size(failures, 0);
    scenario("{\"fail_gets\":true,\"waiting\":[{\"name\":\"g.txt\",\"data\":\"g\"}]}");
    reread();
    run_transfers();
    CHECK(failures->len == 0);
    CHECK(toasted_prefix("Couldn't save “g.txt”: tailscaled answered with status 500"));
    CHECK(g_str_has_prefix(ts_files_get_save_failure(the_files, "g.txt"),
                           "Not saved: tailscaled answered with status 500"));

    /* Choosing the folder again tries again a save that failed, but not one
     * cancelled, nor one saved whose copy tailscaled kept. */
    scenario("{\"fail_deletes\":true,\"waiting\":[{\"name\":\"g.txt\",\"data\":\"g\"},"
             "{\"name\":\"kept.txt\",\"data\":\"k\"}]}");
    reread();
    run_transfers();
    CHECK(waiting("kept.txt") && ts_files_get_save_failure(the_files, "kept.txt") != NULL);
    scenario("{\"waiting\":[{\"name\":\"g.txt\",\"data\":\"g\"},{\"name\":\"kept.txt\",\"data\":\"k\"},"
             "{\"name\":\"c1.txt\",\"data\":\"1\"},{\"name\":\"c2.txt\",\"data\":\"2\"},"
             "{\"name\":\"c3.txt\",\"data\":\"3\"}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL && !transfer(2)->started &&
          strcmp(transfer(2)->name, "c3.txt") == 0);
    if (transfer(2) != NULL)
        ts_files_cancel(the_files, transfer(2)->id);
    run_transfers();
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    CHECK(ts_files_set_receive_folder(the_files, inbox));
    CHECK(ts_files_get_transfers(the_files)->len == 1 && transfer(0) != NULL &&
          strcmp(transfer(0)->name, "g.txt") == 0);
    run_transfers();
    CHECK(!waiting("g.txt") && waiting("kept.txt") && waiting("c3.txt"));
    text = contents(inbox, "g.txt");
    CHECK_STR(text, "g");
    g_free(text);
    text = contents(inbox, "kept (2).txt");
    CHECK(text == NULL);
    g_free(text);
    text = contents(inbox, "c3.txt");
    CHECK(text == NULL);
    g_free(text);

    /* So is tailscaled refusing a save as it came, once the user is no longer
     * its operator: the window isn't brought up, and the row says why. */
    g_ptr_array_set_size(toasts, 0);
    g_ptr_array_set_size(failures, 0);
    refused = 0;
    scenario("{\"deny_gets\":true,\"waiting\":[{\"name\":\"d.txt\",\"data\":\"d\"}]}");
    reread();
    run_transfers();
    CHECK(failures->len == 0 && refused == 0);
    CHECK(toasted("Couldn't save “d.txt”: Only root and Tailscale's operator can receive files."));
    CHECK_STR(ts_files_get_save_failure(the_files, "d.txt"),
              "Not saved: Only root and Tailscale's operator can receive files.");
    CHECK(waiting("d.txt"));
    scenario("{}");
    reread();
    CHECK(ts_files_get_save_failure(the_files, "d.txt") == NULL);

    /* A save as it came cancelled while it runs isn't saved as it came again
     * while its file waits, and leaves nothing. */
    scenario("{\"get_delay\":0.05,\"waiting\":[{\"name\":\"slow.bin\",\"size\":3000000}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 1 && transfer(0) != NULL && transfer(0)->started);
    CHECK(wait_reported(0));
    if (transfer(0) != NULL)
        ts_files_cancel(the_files, transfer(0)->id);
    run_transfers();
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    CHECK(waiting("slow.bin") && ts_files_get_save_failure(the_files, "slow.bin") == NULL);
    text = contents(inbox, "slow.bin");
    CHECK(text == NULL);
    g_free(text);

    /* tailscaled switching to another account while files are saved as they
     * came, their copies, which are now the other account's files of those
     * names, aren't deleted, as their toasts say; the save waiting its turn,
     * the first account's, is dropped, to come again for the second's file of
     * its name; and what isn't saved again of the first account's files is
     * forgotten on the second, whose files of those names are saved, here the
     * same files, as the fake lists the same for both, taken for the ones there. */
    g_ptr_array_set_size(toasts, 0);
    scenario("{\"get_delay\":0.02,\"waiting\":[{\"name\":\"acct.bin\",\"size\":1000000},"
             "{\"name\":\"acct2.bin\",\"size\":1000000},{\"name\":\"acct3.bin\",\"size\":1000000}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL && !transfer(2)->started);
    waited = transfer(2) != NULL ? transfer(2)->id : 0;
    CHECK(wait_reported(0));
    CHECK(fake_control(the_fake, "POST", "/localapi/v0/profiles/c3d4", NULL) == 204);
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL &&
          transfer(2)->id != waited && strcmp(transfer(2)->name, "acct3.bin") == 0);
    run_transfers();
    CHECK(toasted("Saved “acct.bin”, but Tailscale kept its copy: Tailscale is on another "
                  "account now."));
    CHECK(ts_files_get_save_failure(the_files, "acct.bin") == NULL);
    CHECK(!waiting("acct.bin") && !waiting("acct2.bin") && !waiting("acct3.bin"));
    text = contents(inbox, "acct (2).bin");
    CHECK(text == NULL);
    g_free(text);

    /* tailscaled switching between two snapshots, a save as it came that starts
     * before the next one, for the first account, isn't fetched, and comes
     * again with its account, neither told as a failure nor held. */
    scenario("{\"get_delay\":0.02,\"waiting\":[{\"name\":\"late1.bin\",\"size\":1000000},"
             "{\"name\":\"late2.bin\",\"size\":1000000},{\"name\":\"late3.bin\",\"size\":1000000}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL && !transfer(2)->started);
    CHECK(wait_reported(0));
    g_ptr_array_set_size(toasts, 0);
    CHECK(fake_control(the_fake, "POST", "/localapi/v0/profiles/c3d4", NULL) == 204);
    run_transfers(); /* the first to end starts late3, for the first account */
    CHECK(!toasted_prefix("Couldn't save “late3.bin”"));
    CHECK(ts_files_get_save_failure(the_files, "late3.bin") == NULL && !waiting("late3.bin"));
    scenario("{}");
    reread();

    /* A save as it came while the account isn't known isn't fetched, and is held; it comes again
     * once the account is, rather than staying held while its file waits. */
    g_ptr_array_set_size(toasts, 0);
    scenario("{\"waiting\":[{\"name\":\"known.txt\",\"data\":\"k\"}]}");
    account_unknown = TRUE;
    reread();
    run_transfers();
    CHECK(waiting("known.txt") && g_strcmp0(ts_files_get_save_failure(the_files, "known.txt"),
                                            "Not saved: Tailscale's account couldn't be read.") == 0);
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 0); /* not again while it isn't known */
    account_unknown = FALSE;
    reread();
    run_transfers();
    CHECK(!waiting("known.txt") && ts_files_get_save_failure(the_files, "known.txt") == NULL);
    text = contents(inbox, "known.txt");
    CHECK_STR(text, "k");
    g_free(text);

    /* So with saves as they came queued while the account wasn't known, which haven't started
     * when it is: they're dropped and queued again with it, not tried without one. */
    scenario("{\"waiting\":[{\"name\":\"queued1.txt\",\"data\":\"1\"},"
             "{\"name\":\"queued2.txt\",\"data\":\"2\"},{\"name\":\"queued3.txt\",\"data\":\"3\"}]}");
    account_unknown = TRUE;
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL && !transfer(2)->started);
    account_unknown = FALSE;
    g_ptr_array_set_size(toasts, 0);
    snapshot->have_profiles = TRUE; /* the same reading, its account known, before any save ends */
    draw();
    ts_files_update(the_files, snapshot);
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL &&
          !transfer(2)->started && strcmp(transfer(2)->name, "queued3.txt") == 0);
    run_transfers();
    CHECK(!toasted("Couldn't save “queued3.txt”: Tailscale's account couldn't be read."));
    CHECK(!waiting("queued1.txt") && !waiting("queued2.txt") && !waiting("queued3.txt"));

    /* A name that starts with a dot, as a home folder's settings files' do, isn't
     * saved as it came, nor once the folder is chosen again; its row says why. */
    g_ptr_array_set_size(toasts, 0);
    scenario("{\"waiting\":[{\"name\":\".bash_profile\",\"data\":\"x\"},"
             "{\"name\":\"fine.txt\",\"data\":\"f\"}]}");
    reread();
    CHECK(ts_files_get_transfers(the_files)->len == 1 && transfer(0) != NULL &&
          strcmp(transfer(0)->name, "fine.txt") == 0);
    run_transfers();
    CHECK(waiting(".bash_profile") && !waiting("fine.txt"));
    CHECK(toasted("Didn't save “.bash_profile” as it came, as its name starts with a dot."));
    CHECK(g_strcmp0(ts_files_get_save_failure(the_files, ".bash_profile"),
                    "Not saved as it came, as its name starts with a dot") == 0);
    CHECK(ts_files_set_receive_folder(the_files, inbox));
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    text = contents(inbox, ".bash_profile");
    CHECK(text == NULL);
    g_free(text);

    /* Saving as they come turned off, a file saved whose copy tailscaled kept
     * still says so on its row; a snapshot of another account forgets that,
     * and the rows, drawn before files.c heard of it, show so at once, so the
     * other account's file of that name, never saved, doesn't say it was. */
    scenario("{\"fail_deletes\":true,\"waiting\":[{\"name\":\"mine.txt\",\"data\":\"m\"}]}");
    reread();
    run_transfers();
    CHECK(waiting("mine.txt"));
    ts_files_set_auto_save(the_files, FALSE);
    reread();
    CHECK(g_str_has_prefix(row_says("mine.txt"), "Saved as “mine.txt”, but Tailscale kept its copy: "));
    CHECK(fake_control(the_fake, "POST", "/localapi/v0/profiles/c3d4", NULL) == 204);
    reread();
    CHECK(ts_files_get_save_failure(the_files, "mine.txt") == NULL);
    CHECK(snapshot != NULL && snapshot->n_files == 1 && strcmp(row_says("mine.txt"), "") == 0);

    CHECK(ts_settings_set_receive_folder(settings, NULL, NULL));
    g_free(inbox);
}

/* Saving as they come turned off, when that can't be written, stays on, with a toast. GLib then
 * runs the switch's handler again, the switch set back on, and no folder is asked for: GTK isn't
 * started, so one asked for would fail here. Turned off when it's off, nothing is written to fail. */
static void test_auto_save_unchanged(TsWindow *window, const char *dir)
{
    char *path = g_build_filename(dir, "settings.ini", NULL);
    char *inbox = g_build_filename(dir, "kept", NULL);
    TsSettings *settings = ts_settings_new(path);
    TsFiles *files = ts_files_new(window, &the_fake->addr, settings);

    CHECK(ts_settings_set_receive_folder(settings, inbox, NULL));
    CHECK(g_file_set_contents(path, "not a key file\n", -1, NULL));
    g_ptr_array_set_size(toasts, 0);
    ts_files_set_auto_save(files, FALSE);
    CHECK(toasts->len == 1 && g_str_has_prefix(toasts->pdata[0], "Couldn't keep the setting: ") &&
          strstr(toasts->pdata[0], " couldn't be read, so it's left as it is: ") != NULL);
    CHECK(g_strcmp0(ts_settings_get_receive_folder(settings), inbox) == 0);
    ts_files_set_auto_save(files, TRUE);
    CHECK(!ts_files_choosing_receive_folder(files));
    CHECK(toasts->len == 1);

    CHECK(g_file_set_contents(path, "", -1, NULL));
    CHECK(ts_settings_set_receive_folder(settings, NULL, NULL));
    CHECK(g_file_set_contents(path, "not a key file\n", -1, NULL));
    ts_files_set_auto_save(files, FALSE);
    CHECK(toasts->len == 1);

    ts_files_free(files);
    ts_settings_free(settings);
    g_free(inbox);
    g_free(path);
}

/* Sends waiting for their devices don't hold saves up: two sends and two saves run at once. */
static void test_slots(TsSettings *settings, const char *dir)
{
    char *inbox = g_build_filename(dir, "slots", NULL), *text;
    GFile *a = new_file(dir, "slot1.txt", "1"), *b = new_file(dir, "slot2.txt", "2");

    CHECK(g_mkdir(inbox, 0755) == 0);
    scenario("{\"answer_delay\":1.0,\"waiting\":[{\"name\":\"w.txt\",\"data\":\"w\"}]}");
    reread();
    ts_files_send(the_files, "nLaptop2CNTRL", &a, 1);
    ts_files_send(the_files, "nExit3CNTRL", &b, 1);
    CHECK(transfer(0) != NULL && transfer(0)->started && transfer(1) != NULL && transfer(1)->started);
    CHECK(ts_files_set_receive_folder(the_files, inbox));
    CHECK(ts_files_get_transfers(the_files)->len == 3 && transfer(2) != NULL &&
          transfer(2)->peer_id == NULL && transfer(2)->started);
    run_transfers();
    CHECK(overlaps == 0);
    text = contents(inbox, "w.txt");
    CHECK_STR(text, "w");
    g_free(text);
    CHECK(ts_settings_set_receive_folder(settings, NULL, NULL));
    g_object_unref(a);
    g_object_unref(b);
    g_free(inbox);
}

/* Save… and Save All… save the files of the account they were asked on: on
 * another by the time the folder is chosen, they aren't fetched, and say so. */
static void test_save_into(const char *dir)
{
    char *out = g_build_filename(dir, "manual", NULL), *text;
    const char *names[] = {"m.txt", NULL};
    GFile *folder;

    CHECK(g_mkdir(out, 0755) == 0);
    folder = g_file_new_for_path(out);
    scenario("{\"waiting\":[{\"name\":\"m.txt\",\"data\":\"m\"}]}");
    reread();
    g_ptr_array_set_size(toasts, 0);
    ts_files_save_into(the_files, names, folder, "c3d4");
    run_transfers();
    CHECK(toasted("Couldn't save “m.txt”: Tailscale is on another account now."));
    CHECK(waiting("m.txt"));
    text = contents(out, "m.txt");
    CHECK(text == NULL);
    g_free(text);
    ts_files_save_into(the_files, names, folder, "a1b2");
    run_transfers();
    CHECK(!waiting("m.txt"));
    text = contents(out, "m.txt");
    CHECK_STR(text, "m");
    g_free(text);
    g_object_unref(folder);
    g_free(out);
}

/* Saved as it came in a folder it then can't sync, as one it may write in but not read:
 * tailscaled keeps its copy, and the toast and the row give the whole reason, which names the
 * folder, past 512 bytes of it and not cut inside a character. Not as root, who reads any
 * folder. */
static void test_kept_long_reason(TsSettings *settings, const char *dir)
{
    GString *name = g_string_new(NULL);
    char *outer, *out, *reason, *toast, *row;
    int fd;

    for (int i = 0; i < 120; i++)
        g_string_append(name, "é");
    outer = g_build_filename(dir, name->str, NULL);
    out = g_build_filename(outer, name->str, NULL);
    CHECK(g_mkdir(outer, 0755) == 0);
    CHECK(g_mkdir(out, 0300) == 0);
    fd = open(out, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        close(fd);
        printf("files: %s can be read, as by root: its sync can't fail\n", out);
    } else {
        reason = g_strdup_printf("The folder %s couldn't be written: %s.", out, g_strerror(EACCES));
        toast = g_strdup_printf("Saved “long.txt”, but Tailscale kept its copy: %s", reason);
        row = g_strdup_printf("Saved as “long.txt”, but Tailscale kept its copy: %s", reason);
        CHECK(strlen(reason) > 512);
        CHECK(ts_settings_set_receive_folder(settings, out, NULL));
        g_ptr_array_set_size(toasts, 0);
        scenario("{\"waiting\":[{\"name\":\"long.txt\",\"data\":\"l\"}]}");
        reread();
        run_transfers();
        CHECK(waiting("long.txt"));
        CHECK(toasted(toast));
        CHECK_STR(ts_files_get_save_failure(the_files, "long.txt"), row);
        ts_files_set_auto_save(the_files, FALSE);
        g_free(row);
        g_free(toast);
        g_free(reason);
    }
    CHECK(g_chmod(out, 0755) == 0);
    g_free(out);
    g_free(outer);
    g_string_free(name, TRUE);
}

/*
 * The administrator's policy locks, or hides, Taildrop: nothing is sent,
 * saved or deleted, each refusal saying why, and files wait to be saved as
 * they come till it's lifted. A dialog would open only past the refusal.
 */
static void test_policy(TsSettings *settings, const char *dir)
{
    char *inbox = g_build_filename(dir, "locked-inbox", NULL), *text;
    const char *names[] = {"held.txt", NULL};
    GFile *a = new_file(dir, "locked.txt", "l");
    GFile *folder;

    CHECK(g_mkdir(inbox, 0755) == 0);
    folder = g_file_new_for_path(inbox);
    CHECK(ts_settings_set_receive_folder(settings, inbox, NULL));
    policy.policy.state = TS_POLICY_READ;
    policy.policy.values[TS_POLICY_TAILDROP] = TS_POLICY_LOCK;
    scenario("{\"waiting\":[{\"name\":\"held.txt\",\"data\":\"h\"}]}");
    g_ptr_array_set_size(toasts, 0);
    reread(); /* not saved as it came */
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    ts_files_send(the_files, "nLaptop2CNTRL", &a, 1);
    ts_files_send_opened(the_files, &a, 1);
    ts_files_choose(the_files, "nLaptop2CNTRL", FALSE);
    ts_files_save(the_files, "held.txt");
    ts_files_save(the_files, NULL);
    ts_files_save_into(the_files, names, folder, NULL);
    ts_files_delete(the_files, "held.txt");
    CHECK(!ts_files_set_receive_folder(the_files, inbox));
    ts_files_set_auto_save(the_files, FALSE);
    CHECK(ts_files_get_transfers(the_files)->len == 0);
    run_transfers();
    CHECK(toasts->len == 9);
    CHECK(toasted("Couldn't send the files: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't send files: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't save the file: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't save the files: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't delete the file: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't keep the setting: this computer's administrator doesn't allow it."));
    CHECK(toasted("Couldn't change the setting: this computer's administrator doesn't allow it."));
    CHECK(sent_at("locked.txt") < 0 && waiting("held.txt"));
    CHECK(ts_settings_get_receive_folder(settings) != NULL); /* turning it off was refused too */
    text = contents(inbox, "held.txt");
    CHECK(text == NULL);
    g_free(text);

    /* Hidden, the same; and a policy that couldn't be read says why. */
    policy.policy.values[TS_POLICY_TAILDROP] = TS_POLICY_HIDE;
    g_ptr_array_set_size(toasts, 0);
    reread();
    ts_files_send(the_files, "nLaptop2CNTRL", &a, 1);
    CHECK(toasted("Couldn't send the files: this computer's administrator doesn't allow it."));
    policy.policy.state = TS_POLICY_FAILED;
    policy.error = g_strdup("/etc/tailspin/policy.ini isn't a valid policy: “Taildrop” is set twice");
    g_ptr_array_set_size(toasts, 0);
    reread();
    ts_files_send_opened(the_files, &a, 1);
    CHECK(toasted("Couldn't send the files: Tailspin locks what its policy can, as "
                  "/etc/tailspin/policy.ini isn't a valid policy: “Taildrop” is set twice."));
    CHECK(ts_files_get_transfers(the_files)->len == 0 && sent_at("locked.txt") < 0);
    g_clear_pointer(&policy.error, g_free);

    /* Lifted, the file waiting is saved as it came. */
    memset(&policy, 0, sizeof policy);
    reread();
    run_transfers();
    text = contents(inbox, "held.txt");
    CHECK_STR(text, "h");
    g_free(text);
    CHECK(!waiting("held.txt"));
    CHECK(ts_settings_set_receive_folder(settings, NULL, NULL));

    /* Locked while files wait their turn: the one under way ends, as it was allowed to start,
     * and the rest don't start. */
    {
        GFile *w[3] = {new_file(dir, "w1.txt", "1"), new_file(dir, "w2.txt", "2"),
                       new_file(dir, "w3.txt", "3")};

        scenario("{\"put_delay\":0.2}");
        reread();
        g_ptr_array_set_size(toasts, 0);
        ts_files_send(the_files, "nLaptop2CNTRL", w, 3);
        CHECK(transfer(0) != NULL && transfer(0)->started && transfer(2) != NULL &&
              !transfer(2)->started);
        policy.policy.state = TS_POLICY_READ;
        policy.policy.values[TS_POLICY_TAILDROP] = TS_POLICY_LOCK;
        run_transfers();
        CHECK(sent_at("w1.txt") >= 0 && sent_at("w2.txt") < 0 && sent_at("w3.txt") < 0);
        CHECK(toasted("Didn't send or save the files still waiting: this computer's "
                      "administrator doesn't allow it."));
        CHECK(toasted("Sent “w1.txt” to laptop."));
        CHECK(toasts->len == 2);
        memset(&policy, 0, sizeof policy);
        for (int i = 0; i < 3; i++)
            g_object_unref(w[i]);
    }

    /* Files named on the command line, waiting for tailscaled to start up, then locked before
     * it has: they're dropped, with the same toast, and never asked about. */
    scenario("{\"state\":\"starting\"}");
    reread();
    g_ptr_array_set_size(toasts, 0);
    ts_files_send_opened(the_files, &a, 1); /* allowed: it waits for the devices */
    CHECK(toasts->len == 0);
    policy.policy.state = TS_POLICY_READ;
    policy.policy.values[TS_POLICY_TAILDROP] = TS_POLICY_HIDE;
    reread();
    CHECK(toasted("Didn't send or save the files still waiting: this computer's administrator "
                  "doesn't allow it."));
    CHECK(toasts->len == 1);
    reread(); /* nothing left to drop */
    CHECK(toasts->len == 1);
    memset(&policy, 0, sizeof policy);
    g_object_unref(folder);
    g_object_unref(a);
    g_free(inbox);
}

/* Files named on the command line, without the operator's rights, aren't asked about. */
static void test_opened_refused(const char *dir)
{
    GFile *a = new_file(dir, "opened.txt", "o");

    scenario("{\"deny_writes\":true}");
    reread();
    refused = 0;
    ts_files_send_opened(the_files, &a, 1);
    CHECK(refused == 1);
    reread();
    CHECK(refused == 1); /* they're forgotten */
    g_object_unref(a);
}

/* A drop's list becomes the array ts_files_send takes, in order, ended by NULL; one of
 * TS_FILES_MAX files or more (4 here, for 2^32 - 1) is refused, as on_drop then refuses the drop. */
static void test_list_array(void)
{
    GFile *f[TS_FILES_MAX + 1];
    GSList *list = NULL;
    GFile **array;
    guint n = 99;

    array = ts_files_list_array(NULL, &n);
    CHECK(array != NULL && n == 0 && array[0] == NULL);
    g_free(array);
    for (int i = TS_FILES_MAX; i >= 0; i--) {
        char *path = g_strdup_printf("/dropped/%d", i);
        f[i] = g_file_new_for_path(path);
        g_free(path);
    }
    for (int i = TS_FILES_MAX - 2; i >= 0; i--)
        list = g_slist_prepend(list, f[i]);
    array = ts_files_list_array(list, &n); /* the most it takes */
    CHECK(array != NULL && n == TS_FILES_MAX - 1);
    for (guint i = 0; array != NULL && i < n; i++)
        CHECK(array[i] == f[i]);
    CHECK(array != NULL && array[n] == NULL);
    g_free(array);
    list = g_slist_append(list, f[TS_FILES_MAX - 1]);
    n = 99;
    CHECK(ts_files_list_array(list, &n) == NULL && n == 0);
    list = g_slist_append(list, f[TS_FILES_MAX]);
    n = 99;
    CHECK(ts_files_list_array(list, &n) == NULL && n == 0);
    g_slist_free(list);
    for (int i = 0; i <= TS_FILES_MAX; i++)
        g_object_unref(f[i]);
}

/* The files chosen in the dialog become the same array, holding a reference to each; a choice of
 * TS_FILES_MAX files or more (4 here) is refused before anything is allocated, so that
 * on_chosen_to_send sends nothing, as on_drop does for such a drop. */
static void test_model_array(void)
{
    GListStore *store = g_list_store_new(G_TYPE_FILE);
    GFile *f[TS_FILES_MAX + 1];
    GFile **array;
    guint n = 99;

    array = ts_files_model_array(G_LIST_MODEL(store), &n);
    CHECK(array != NULL && n == 0 && array[0] == NULL);
    g_free(array);
    for (int i = 0; i <= TS_FILES_MAX; i++) {
        char *path = g_strdup_printf("/chosen/%d", i);
        f[i] = g_file_new_for_path(path);
        g_free(path);
    }
    for (int i = 0; i < TS_FILES_MAX - 1; i++)
        g_list_store_append(store, f[i]);
    array = ts_files_model_array(G_LIST_MODEL(store), &n); /* the most it takes */
    CHECK(array != NULL && n == TS_FILES_MAX - 1);
    for (guint i = 0; array != NULL && i < n; i++) {
        CHECK(array[i] == f[i]);
        CHECK(G_OBJECT(f[i])->ref_count == 3); /* ours, the store's and the array's */
        g_object_unref(array[i]);
    }
    CHECK(array != NULL && array[n] == NULL);
    g_free(array);
    g_list_store_append(store, f[TS_FILES_MAX - 1]);
    n = 99;
    CHECK(ts_files_model_array(G_LIST_MODEL(store), &n) == NULL && n == 0);
    g_list_store_append(store, f[TS_FILES_MAX]);
    n = 99;
    CHECK(ts_files_model_array(G_LIST_MODEL(store), &n) == NULL && n == 0);
    for (int i = 0; i <= TS_FILES_MAX; i++)
        CHECK(G_OBJECT(f[i])->ref_count == 2); /* none taken by a refused choice */
    g_object_unref(store);
    for (int i = 0; i <= TS_FILES_MAX; i++)
        g_object_unref(f[i]);
}

static void remove_tree(const char *path)
{
    GDir *d = g_dir_open(path, 0, NULL);

    if (d != NULL) {
        const char *name;
        while ((name = g_dir_read_name(d)) != NULL) {
            char *child = g_build_filename(path, name, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR) && !g_file_test(child, G_FILE_TEST_IS_SYMLINK))
                remove_tree(child);
            else
                CHECK(g_unlink(child) == 0);
            g_free(child);
        }
        g_dir_close(d);
    }
    CHECK(g_rmdir(path) == 0);
}

int main(int argc, char **argv)
{
    fake_daemon fake;
    GObject *window;
    TsSettings *settings;
    char *dir;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 3) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT\n", argv[0]);
        return 2;
    }
    if (fake_start(&fake, argv[1], argv[2], "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, "files: couldn't start the fake tailscaled\n");
        return 1;
    }
    the_fake = &fake;
    toasts = g_ptr_array_new_with_free_func(g_free);
    failures = g_ptr_array_new_with_free_func(g_free);
    shown = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    window = g_object_new(G_TYPE_OBJECT, NULL);
    settings = ts_settings_new(NULL);
    the_files = ts_files_new((TsWindow *)window, &fake.addr, settings);
    dir = g_dir_make_tmp("tailspin-files-XXXXXX", NULL);
    CHECK(dir != NULL);
    if (dir != NULL) {
        test_sends(dir);
        test_auto_save(settings, dir);
        test_auto_save_unchanged((TsWindow *)window, dir);
        test_slots(settings, dir);
        test_save_into(dir);
        test_kept_long_reason(settings, dir);
        test_opened_refused(dir);
        test_policy(settings, dir);
        test_list_array();
        test_model_array();
        remove_tree(dir);
        g_free(dir);
    }
    ts_files_free(the_files);
    the_files = NULL;
    ts_settings_free(settings);
    g_object_unref(window);
    if (snapshot != NULL)
        ts_snapshot_free(snapshot);
    g_ptr_array_unref(toasts);
    g_ptr_array_unref(failures);
    g_hash_table_unref(shown);
    fake_stop(&fake);
    return check_report("files");
}
