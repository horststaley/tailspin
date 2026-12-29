/*
 * Taildrop in a window: sending files and folders to devices, saving the
 * files sent to this one, and how far each transfer is.
 */
#ifndef TAILSPIN_FILES_H
#define TAILSPIN_FILES_H

#include <gtk/gtk.h>

#include "core/localapi.h"
#include "ui/client.h"
#include "ui/settings.h"
#include "ui/window.h"

typedef struct _TsFiles TsFiles;

/* A send or a save, under way or waiting its turn. */
typedef struct {
    guint id;
    char *peer_id; /* a send's; NULL for a save */
    char *name;    /* the file's, for people */
    gboolean started;
    gboolean reported; /* how far it is came: done of total bytes, total 0 when unknown */
    guint64 done, total;
} TsFileTransfer;

/* For window, which owns it; settings outlive it. */
TsFiles *ts_files_new(TsWindow *window, const ts_localapi_addr *addr, TsSettings *settings);

/* Stops the transfers; their callbacks then only clean up. */
void ts_files_free(TsFiles *files);

/* Asks for files, or folders, then sends them to the peer. */
void ts_files_choose(TsFiles *files, const char *peer_id, gboolean folders);

/* The list's files, in order, in a new array ended by NULL, which holds no reference to them, and
 * their number in n; or NULL, n 0, for a list of G_MAXUINT files or more (fewer in the tests'
 * build), which is refused. */
GFile **ts_files_list_array(GSList *list, guint *n);

/* The model's files, in order, in a new array ended by NULL, which holds a reference to each, and
 * their number in n; or NULL, n 0, nothing allocated, for a model of G_MAXUINT files or more (fewer
 * in the tests' build), which is refused, as ts_files_list_array refuses a list. */
GFile **ts_files_model_array(GListModel *model, guint *n);

/* Sends each file, or folder, to the peer: a few at a time, the rest waiting their turn. */
void ts_files_send(TsFiles *files, const char *peer_id, GFile *const *list, guint n);

/* Files named on the command line: asks which device to send them to, once it knows. */
void ts_files_send_opened(TsFiles *files, GFile *const *list, guint n);

/* Asks for a folder, then saves the waiting file there; with name NULL, every waiting file. */
void ts_files_save(TsFiles *files, const char *name);

/* Asks, then deletes the waiting file without saving it. */
void ts_files_delete(TsFiles *files, const char *name);

/* The folder received files are saved into as they come, or NULL. */
const char *ts_files_get_receive_folder(TsFiles *files);

/* Whether that folder is being asked for, as turning saving them as they come on does. */
gboolean ts_files_choosing_receive_folder(TsFiles *files);

/* Whether saving them as they come is on, as its switches show it: a folder is kept for them, or
 * is being asked for, as the user turned it on. */
gboolean ts_files_get_auto_save(TsFiles *files);

/* What happened to the waiting file's save as it came, which isn't tried again
 * while it waits, for its row; NULL if nothing did, or it was cancelled. */
const char *ts_files_get_save_failure(TsFiles *files, const char *name);

/* Saves the waiting files called names, a NULL-ended list, listed on the account
 * profile_id, into folder, as Save… and Save All… do once a folder is chosen: on
 * another account by then, or with profile_id NULL, they aren't fetched, and say so. */
void ts_files_save_into(TsFiles *files, const char *const *names, GFile *folder,
                        const char *profile_id);

/* Asks for that folder and turns saving as they come on; or turns it off; either way the window
 * shows it. Nothing if it's so already, as ts_files_get_auto_save says. */
void ts_files_set_auto_save(TsFiles *files, gboolean on);

/*
 * Saves received files into the folder at path as they come, as choosing it
 * does: those waiting now too, but for one whose save was cancelled, or saved
 * but kept by tailscaled, while it waits; one whose save failed is tried
 * again. FALSE, told with a toast, if the setting couldn't be kept.
 */
gboolean ts_files_set_receive_folder(TsFiles *files, const char *path);

/* Follows what the window read: saves new files into the folder chosen, and
 * asks where to send files opened before it knew the devices. It changes
 * neither that folder nor whether one is being asked for, so what
 * ts_files_get_auto_save says stays as it was. */
void ts_files_update(TsFiles *files, const TsSnapshot *snapshot);

/* The transfers, in the order they began: TsFileTransfer *s, owned by files. */
const GPtrArray *ts_files_get_transfers(TsFiles *files);

/* The save of a waiting file, under way or waiting its turn, or NULL. */
const TsFileTransfer *ts_files_find_save(TsFiles *files, const char *name);

void ts_files_cancel(TsFiles *files, guint id);

#endif
