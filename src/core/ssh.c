#include "ssh.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

#include "strbuf.h"

/* The longest DNS name, without the dot at its end. */
#define DNS_NAME_MAX 253

const ts_terminal ts_terminals[] = {
    {"xdg-terminal-exec", "xdg-terminal-exec", NULL, true},
    {"kgx", "GNOME Console", "--", true},
    {"ptyxis", "Ptyxis", "--", true},
    {"gnome-terminal", "GNOME Terminal", "--", true},
    {"mate-terminal", "MATE Terminal", "-x", true},
    {"xfce4-terminal", "Xfce Terminal", "-x", true},
    {"konsole", "Konsole", "-e", true},
    {"xterm", "xterm", "-e", false},
};
const size_t ts_n_terminals = sizeof ts_terminals / sizeof ts_terminals[0];

/* Whether name is made of a DNS name's letters, digits, hyphens and dots, and starts with neither. */
static bool dns_name_ok(const char *name)
{
    size_t n = strlen(name);

    if (n == 0 || n > DNS_NAME_MAX || name[0] == '-' || name[0] == '.')
        return false;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '.'))
            return false;
    }
    return true;
}

/* Whether text is an address of the family, as inet_pton reads one. */
static bool address_ok(const char *text, int family)
{
    unsigned char addr[16];

    return inet_pton(family, text, addr) == 1;
}

static bool host_ok(const char *host)
{
    return dns_name_ok(host) || address_ok(host, AF_INET) || address_ok(host, AF_INET6);
}

const char *ts_ssh_host(const ts_status *status, const ts_prefs *prefs, const ts_peer *peer)
{
    static const int families[] = {AF_INET, AF_INET6};

    if (!peer->runs_ssh)
        return NULL;
    if (status->magic_dns && prefs->corp_dns && dns_name_ok(peer->dns_name))
        return peer->dns_name;
    for (size_t f = 0; f < sizeof families / sizeof families[0]; f++) {
        for (size_t i = 0; i < peer->n_ips; i++) {
            if (address_ok(peer->ips[i], families[f]))
                return peer->ips[i];
        }
    }
    return NULL;
}

const char *ts_ssh_user_problem(const char *user)
{
    size_t n = strlen(user);

    if (n == 0)
        return "Type the user name to log in as.";
    if (n > TS_SSH_USER_MAX)
        return "That user name is too long.";
    if (user[0] == '-')
        return "A user name can't start with a hyphen.";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)user[i];

        if (c < 0x20 || c == 0x7f)
            return "A user name can't hold control characters.";
        if (strchr("'\"`;&|<>(){}", c) != NULL)
            return "A user name can't hold any of ' \" ` ; & | < > ( ) { }.";
        if (c == ' ' && user[i + 1] == '-')
            return "A user name can't have a hyphen after a space.";
    }
    if (user[n - 1] == '\\')
        return "A user name can't end with a backslash.";
    return NULL;
}

const ts_terminal *ts_terminal_find(ts_find_program find, void *data, char **path)
{
    for (size_t i = 0; i < ts_n_terminals; i++) {
        *path = find(ts_terminals[i].program, data);
        if (*path != NULL)
            return &ts_terminals[i];
    }
    return NULL;
}

char *ts_terminals_missing(void)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "No terminal found: install ");
    ts_strbuf_append_str(&b, ts_terminals[0].name);
    ts_strbuf_append_str(&b, ", or one of ");
    for (size_t i = 1; i < ts_n_terminals; i++) {
        ts_strbuf_append_str(&b, i == 1 ? "" : i + 1 < ts_n_terminals ? ", " : " or ");
        ts_strbuf_append_str(&b, ts_terminals[i].name);
    }
    ts_strbuf_append_str(&b, ".");
    return ts_strbuf_finish(&b, NULL);
}

char **ts_ssh_command(const ts_terminal *terminal, const char *terminal_path, const char *ssh_path,
                      const char *user, const char *host)
{
    const char *args[7];
    size_t n = 0;
    char **argv;

    if (terminal_path[0] != '/' || ssh_path[0] != '/' || ts_ssh_user_problem(user) != NULL ||
        !host_ok(host))
        return NULL;
    args[n++] = terminal_path;
    if (terminal->exec != NULL)
        args[n++] = terminal->exec;
    args[n++] = ssh_path;
    args[n++] = "-l";
    args[n++] = user;
    args[n++] = "--";
    args[n++] = host;
    argv = calloc(n + 1, sizeof *argv);
    if (argv == NULL)
        return NULL;
    for (size_t i = 0; i < n; i++) {
        argv[i] = strdup(args[i]);
        if (argv[i] == NULL) {
            ts_ssh_command_free(argv);
            return NULL;
        }
    }
    return argv;
}

void ts_ssh_command_free(char **argv)
{
    if (argv == NULL)
        return;
    for (char **arg = argv; *arg != NULL; arg++)
        free(*arg);
    free(argv);
}
