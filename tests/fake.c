#include "fake.h"

#include <arpa/inet.h>

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "core/fields.h"
#include "core/json.h"

/* Waits up to five seconds for the fake to exit, then kills it. */
static void reap(pid_t pid)
{
    struct timespec pause = {0, 100 * 1000 * 1000};

    for (int i = 0; i < 50; i++) {
        if (waitpid(pid, NULL, WNOHANG) == pid)
            return;
        nanosleep(&pause, NULL);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

int fake_start(fake_daemon *fake, const char *python, const char *script, const char *listen)
{
    int to_child[2], from_child[2];
    char line[512];
    size_t len = 0;
    int result;

    memset(fake, 0, sizeof *fake);
    fake->pid = -1;
    fake->stdin_fd = -1;
    if (pipe(to_child) != 0)
        return -1;
    if (pipe(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return -1;
    }
    fake->pid = fork();
    if (fake->pid == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        execlp(python, python, script, "--listen", listen, (char *)NULL);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    if (fake->pid < 0) {
        close(to_child[1]);
        close(from_child[0]);
        return -1;
    }
    fake->stdin_fd = to_child[1];

    while (len < sizeof line - 1) {
        struct pollfd pfd = {.fd = from_child[0], .events = POLLIN, .revents = 0};
        if (poll(&pfd, 1, 10000) <= 0 || read(from_child[0], line + len, 1) != 1 ||
            line[len] == '\n')
            break;
        len++;
    }
    line[len] = '\0';
    close(from_child[0]);

    if (strncmp(line, "LISTENING ", 10) == 0 && ts_localapi_addr_parse(line + 10, &fake->addr))
        return 1;
    result = strncmp(line, "UNAVAILABLE ", 12) == 0 ? 0 : -1;
    if (result < 0)
        fprintf(stderr, "the fake tailscaled didn't start: \"%s\"\n", line);
    fake_stop(fake);
    return result;
}

void fake_stop(fake_daemon *fake)
{
    if (fake->stdin_fd >= 0) {
        close(fake->stdin_fd);
        fake->stdin_fd = -1;
    }
    if (fake->pid > 0) {
        reap(fake->pid);
        fake->pid = -1;
    }
}

int fake_control_body(const fake_daemon *fake, const char *method, const char *path,
                      const char *body, char **out)
{
    ts_localapi_response resp;
    int status = -1;

    if (out != NULL)
        *out = NULL;
    ts_localapi_request(&fake->addr, method, path, body, body != NULL ? strlen(body) : 0, 10000,
                        TS_LOCALAPI_MAX_RESPONSE, &resp);
    if (resp.error == TS_LOCALAPI_OK) {
        status = resp.status;
        if (out != NULL) {
            *out = resp.body;
            resp.body = NULL;
        }
    }
    ts_localapi_response_free(&resp);
    return status;
}

int fake_control(const fake_daemon *fake, const char *method, const char *path, const char *body)
{
    return fake_control_body(fake, method, path, body, NULL);
}

bool fake_netcheck_options(const fake_daemon *fake, ts_netcheck_options *o)
{
    char *body = NULL;
    ts_json_doc doc;

    memset(o, 0, sizeof *o);
    o->gateway.s_addr = o->upnp_group.s_addr = htonl(INADDR_LOOPBACK);
    if (fake_control_body(fake, "GET", "/fake/netcheck", NULL, &body) == 200 && body != NULL &&
        ts_json_parse(&doc, body, strlen(body)) == TS_JSON_OK) {
        o->pxp_port = (uint16_t)ts_field_int64(&doc, 0, "pxp_port");
        o->upnp_port = (uint16_t)ts_field_int64(&doc, 0, "upnp_port");
        o->http_port = (uint16_t)ts_field_int64(&doc, 0, "http_port");
        ts_json_free(&doc);
    }
    free(body);
    return o->pxp_port != 0 && o->upnp_port != 0 && o->http_port != 0;
}
