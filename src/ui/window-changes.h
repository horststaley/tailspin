/*
 * The window's count of the changes it sends tailscaled, and of their answers, which decide the
 * reads it shows; and whether a logout or an account switch waits. Only these functions change
 * them.
 */
#ifndef TAILSPIN_WINDOW_CHANGES_H
#define TAILSPIN_WINDOW_CHANGES_H

#include <glib.h>

typedef struct _TsWindowChanges TsWindowChanges;

TsWindowChanges *ts_window_changes_new(void);
void ts_window_changes_free(TsWindowChanges *changes);

/* A change is sent: it waits for its answer, and reads begun before it aren't shown. */
void ts_window_changes_sent(TsWindowChanges *changes);

/* A change counted as sent is answered: reads begun before the answer aren't shown. */
void ts_window_changes_answered(TsWindowChanges *changes);

/* Something else changed tailscaled's state, as Taildrop does: reads begun before aren't shown. */
void ts_window_changes_made(TsWindowChanges *changes);

/* A read begins: what to give ts_window_changes_read_shows as it ends. */
gsize ts_window_changes_read_begun(const TsWindowChanges *changes);

/* Whether the read that began as ts_window_changes_read_begun gave begun may be shown: no change
 * waits for its answer, and none was sent, answered or made since it began. */
gboolean ts_window_changes_read_shows(const TsWindowChanges *changes, gsize begun);

/* The read that began as begun is shown: a logout and a switch that waited are over, as the read
 * shows what they did. */
void ts_window_changes_read_shown(TsWindowChanges *changes, gsize begun);

/* Whether the read shown last shows every change: none waits, and none came since it began. */
gboolean ts_window_changes_shows_last(const TsWindowChanges *changes);

/* A logout is sent, or an account switch: it waits till a read after its answer is shown. */
void ts_window_changes_logout_sent(TsWindowChanges *changes);
void ts_window_changes_switch_sent(TsWindowChanges *changes);

/* Whether a logout or an account switch waits. */
gboolean ts_window_changes_logout_or_switch(const TsWindowChanges *changes);

/*
 * One of the actions, which run one at a time, starts, or sends its change, or ends, whoever
 * asked for it: it's counted as one change from its start, or from its send if the window was made
 * after it started, until it ends. One that ends uncounted, as it was sent before the window was
 * made, counts as a change made.
 */
void ts_window_changes_action_started(TsWindowChanges *changes);
void ts_window_changes_action_sent(TsWindowChanges *changes);
void ts_window_changes_action_done(TsWindowChanges *changes);

#endif
