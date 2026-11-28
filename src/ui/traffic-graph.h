/* The traffic received from a device and sent to it over the last hour, as a small graph that
 * screen readers read as a summary, with a legend that says how fast each goes now. */
#ifndef TAILSPIN_TRAFFIC_GRAPH_H
#define TAILSPIN_TRAFFIC_GRAPH_H

#include <adwaita.h>

#include "core/traffic.h"

typedef struct _TsTrafficGraph TsTrafficGraph;

/* Adds the graph's row and the legend's to group, which owns them. */
TsTrafficGraph *ts_traffic_graph_new(AdwPreferencesGroup *group);
void ts_traffic_graph_free(TsTrafficGraph *graph);

/* Shows the device's hour from traffic: none yet for a device it has no samples of, or with
 * traffic NULL. The graph's row, while the keyboard's focus is on it, tells screen readers the
 * summary it had till the focus leaves, but for another device's, which it tells at once. */
void ts_traffic_graph_update(TsTrafficGraph *graph, const ts_traffic *traffic, const char *id);

#endif
