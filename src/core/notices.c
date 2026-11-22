#include "notices.h"

#include <string.h>

/* Whether tailscaled holds a login and is connected or may connect: Stopped, Starting or Running,
 * or NoState with a login held, as tailscaled shows after a connect through its Start till the
 * first network map comes (before 1.82); and not logged out in its prefs, as a logout leaves them
 * before it ends. */
static bool connectable(const ts_reading *r)
{
    if (r->prefs->logged_out)
        return false;
    switch (r->status->backend_state) {
    case TS_BACKEND_NO_STATE:
        return ts_logged_in(r->status->backend_state, r->prefs);
    case TS_BACKEND_STOPPED:
    case TS_BACKEND_STARTING:
    case TS_BACKEND_RUNNING:
        return true;
    default:
        return false;
    }
}

/* Where r lists the file name, or r->n_files if it doesn't. */
static size_t index_of(const ts_reading *r, const char *name)
{
    size_t i = 0;

    while (i < r->n_files && strcmp(r->files[i].name, name) != 0)
        i++;
    return i;
}

static bool listed(const ts_reading *r, const char *name)
{
    return index_of(r, name) < r->n_files;
}

static bool chosen(const size_t *out, size_t n, size_t i)
{
    for (size_t k = 0; k < n; k++) {
        if (out[k] == i)
            return true;
    }
    return false;
}

size_t ts_notices_told(const char *const *told, size_t n_told, const ts_reading *before,
                       const ts_reading *after, size_t *out)
{
    size_t n = 0;

    if (!after->have_files)
        return 0;
    for (size_t k = 0; k < n_told; k++) {
        size_t i = index_of(after, told[k]);

        if (i < after->n_files && !chosen(out, n, i))
            out[n++] = i;
    }
    if (!before->have_files)
        return n;
    for (size_t i = 0; i < after->n_files; i++) {
        if (!listed(before, after->files[i].name) && !chosen(out, n, i))
            out[n++] = i;
    }
    return n;
}

const char *ts_notices_account(const char *profile_id, const ts_prefs *prefs)
{
    if (profile_id != NULL)
        return profile_id;
    return prefs->node_id != NULL ? prefs->node_id : "";
}

void ts_notices_find(const ts_reading *before, const ts_reading *after, bool tailspin_changed,
                     ts_notices *out)
{
    memset(out, 0, sizeof *out);
    if (strcmp(before->account, after->account) != 0)
        return;
    if (!tailspin_changed && connectable(before) && connectable(after) &&
        before->prefs->want_running != after->prefs->want_running) {
        out->connected = after->prefs->want_running;
        out->disconnected = !after->prefs->want_running;
    }
    /* Not for a logout, which leaves the prefs logged out, the account the same, while it waits for
     * the control server, as long as it can't reach it. */
    out->login_needed = before->status->backend_state != TS_BACKEND_NEEDS_LOGIN &&
                        !before->prefs->logged_out && !after->prefs->logged_out &&
                        ts_logged_in(before->status->backend_state, before->prefs) &&
                        after->status->backend_state == TS_BACKEND_NEEDS_LOGIN;
    if (!before->have_files || !after->have_files)
        return;
    for (size_t i = 0; i < after->n_files; i++) {
        if (!listed(before, after->files[i].name))
            out->n_received++;
    }
}
