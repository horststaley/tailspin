#include "ui/window-changes.h"

/*
 * The counts are a gsize's, as wide as the address space: on a 64-bit system, 2^64 changes during
 * one read, or waiting at once, which none could send, would wrap them.
 */
struct _TsWindowChanges {
    gsize waiting;           /* changes sent to tailscaled and not yet answered */
    gsize count;             /* bumped as each change is sent, answered or made */
    gsize shown;             /* count as the read shown began */
    gboolean logout_pending; /* until a read after the logout's answer is shown */
    gboolean switch_pending; /* until a read after an account switch's answer is shown */
    gboolean action_running; /* one of the actions started, counted among the changes */
};

TsWindowChanges *ts_window_changes_new(void)
{
    return g_new0(TsWindowChanges, 1);
}

void ts_window_changes_free(TsWindowChanges *changes)
{
    g_free(changes);
}

void ts_window_changes_sent(TsWindowChanges *changes)
{
    changes->waiting++;
    changes->count++;
}

void ts_window_changes_answered(TsWindowChanges *changes)
{
    changes->waiting--;
    changes->count++;
}

void ts_window_changes_made(TsWindowChanges *changes)
{
    changes->count++;
}

gsize ts_window_changes_read_begun(const TsWindowChanges *changes)
{
    return changes->count;
}

gboolean ts_window_changes_read_shows(const TsWindowChanges *changes, gsize begun)
{
    return changes->waiting == 0 && begun == changes->count;
}

void ts_window_changes_read_shown(TsWindowChanges *changes, gsize begun)
{
    changes->shown = begun;
    changes->logout_pending = FALSE;
    changes->switch_pending = FALSE;
}

gboolean ts_window_changes_shows_last(const TsWindowChanges *changes)
{
    return changes->waiting == 0 && changes->shown == changes->count;
}

void ts_window_changes_logout_sent(TsWindowChanges *changes)
{
    changes->logout_pending = TRUE;
}

void ts_window_changes_switch_sent(TsWindowChanges *changes)
{
    changes->switch_pending = TRUE;
}

gboolean ts_window_changes_logout_or_switch(const TsWindowChanges *changes)
{
    return changes->logout_pending || changes->switch_pending;
}

void ts_window_changes_action_started(TsWindowChanges *changes)
{
    changes->action_running = TRUE; /* the actions run one at a time: "done" ends this one */
    ts_window_changes_sent(changes);
}

void ts_window_changes_action_sent(TsWindowChanges *changes)
{
    if (!changes->action_running) {
        changes->action_running = TRUE;
        ts_window_changes_sent(changes);
    }
}

void ts_window_changes_action_done(TsWindowChanges *changes)
{
    if (changes->action_running) {
        changes->action_running = FALSE;
        ts_window_changes_answered(changes);
    } else {
        ts_window_changes_made(changes);
    }
}
