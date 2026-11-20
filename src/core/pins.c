#include "pins.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "strbuf.h"

size_t ts_pins_rank(const char *const *pinned, size_t n, const char *name)
{
    for (size_t i = 0; pinned != NULL && name != NULL && i < n; i++) {
        if (pinned[i] != NULL && strcmp(pinned[i], name) == 0)
            return i;
    }
    return TS_PINS_NONE;
}

char *ts_pins_account(const ts_status *status, const ts_prefs *prefs)
{
    char user[24];
    ts_strbuf b;

    if (!status->have_self || status->self.id[0] == '\0' || status->self.user_id == 0)
        return NULL;
    snprintf(user, sizeof user, "%" PRId64, status->self.user_id);
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, user);
    if (status->tailnet != NULL && status->tailnet[0] != '\0') {
        ts_strbuf_append(&b, " ", 1);
        ts_strbuf_append_str(&b, status->tailnet);
    }
    if (prefs->control_url != NULL && !ts_prefs_tailscale_control(prefs)) {
        ts_strbuf_append(&b, " ", 1);
        ts_strbuf_append_str(&b, prefs->control_url);
    }
    return ts_strbuf_finish(&b, NULL);
}

bool ts_pins_device_listed(const ts_status *status, const char *id)
{
    if (ts_status_find_peer(status, id) != NULL)
        return true;
    for (size_t i = 0; id != NULL && i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, id) == 0)
            return true;
    }
    return false;
}
