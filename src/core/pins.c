#include "pins.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "strbuf.h"

/* How tailscaled's names of services start. */
#define SERVICE_PREFIX "svc:"

size_t ts_pins_rank(const char *const *pinned, size_t n, const char *name)
{
    for (size_t i = 0; pinned != NULL && name != NULL && i < n; i++) {
        if (pinned[i] != NULL && strcmp(pinned[i], name) == 0)
            return i;
    }
    return TS_PINS_NONE;
}

/* Appends text[0, len), with each space and % as %20 and %25, so that the parts the account's key
 * joins with spaces can't run into each other. */
static void append_escaped(ts_strbuf *b, const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (text[i] == ' ')
            ts_strbuf_append(b, "%20", 3);
        else if (text[i] == '%')
            ts_strbuf_append(b, "%25", 3);
        else
            ts_strbuf_append(b, &text[i], 1);
    }
}

char *ts_pins_account(const ts_status *status, const ts_prefs *prefs)
{
    char user[24];
    ts_strbuf b;
    bool tailnet;

    if (!status->have_self || status->self.id[0] == '\0' || status->self.user_id == 0)
        return NULL;
    snprintf(user, sizeof user, "%" PRId64, status->self.user_id);
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, user);
    tailnet = status->tailnet != NULL && status->tailnet[0] != '\0';
    if (tailnet) {
        ts_strbuf_append(&b, " ", 1);
        append_escaped(&b, status->tailnet, strlen(status->tailnet));
    }
    if (prefs->control_url != NULL && !ts_prefs_tailscale_control(prefs)) {
        size_t len = strlen(prefs->control_url);

        /* The same server with a slash after its address, or without. */
        if (len > 0 && prefs->control_url[len - 1] == '/')
            len--;
        if (len > 0) {
            /* Without a tailnet's name, its part is left empty, so that the URL isn't read as one. */
            if (!tailnet)
                ts_strbuf_append(&b, " ", 1);
            ts_strbuf_append(&b, " ", 1);
            append_escaped(&b, prefs->control_url, len);
        }
    }
    return ts_strbuf_finish(&b, NULL);
}

bool ts_pins_listed(const ts_status *status, const ts_services *services, const char *id)
{
    if (id == NULL)
        return false;
    /* This device, pinned on another that shares the settings, on the same account. */
    if (status->have_self && strcmp(status->self.id, id) == 0)
        return true;
    if (ts_status_find_peer(status, id) != NULL)
        return true;
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, id) == 0)
            return true;
    }
    if (services != NULL)
        return ts_services_find(services, id) != NULL;
    /* A service's name, which no device's stable ID is. */
    return strncmp(id, SERVICE_PREFIX, strlen(SERVICE_PREFIX)) == 0;
}
