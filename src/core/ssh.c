#include "ssh.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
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
        return _("Type the user name to log in as.");
    if (n > TS_SSH_USER_MAX)
        return _("That user name is too long.");
    if (user[0] == '-')
        return _("A user name can't start with a hyphen.");
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)user[i];

        if (c < 0x20 || c == 0x7f)
            return _("A user name can't hold control characters.");
        if (strchr("'\"`$\\;&|<>(){}", c) != NULL)
            /* Translators: keep the characters as they are, each between spaces. */
            return _("A user name can't hold any of ' \" ` $ \\ ; & | < > ( ) { }.");
        if (c == ' ' && user[i + 1] == '-')
            return _("A user name can't have a hyphen after a space.");
    }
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
    /* Translators: a terminal's command, then a list of terminals' names, then the last one. */
    const char *format = _("No terminal found: install %s, or one of %s or %s.");
    const char *first = ts_terminals[0].name, *last = ts_terminals[ts_n_terminals - 1].name;
    ts_strbuf b;
    char *others, *text;
    int n;

    /* The names between the first and the last, of which the table has more than one. */
    ts_strbuf_init(&b);
    for (size_t i = 1; i + 1 < ts_n_terminals; i++) {
        if (i > 1)
            /* Translators: between two terminals' names in a list, as "GNOME Console, Ptyxis". */
            ts_strbuf_append_str(&b, _(", "));
        ts_strbuf_append_str(&b, ts_terminals[i].name);
    }
    others = ts_strbuf_finish(&b, NULL);
    if (others == NULL)
        return NULL;
    n = snprintf(NULL, 0, format, first, others, last);
    text = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (text != NULL)
        snprintf(text, (size_t)n + 1, format, first, others, last);
    free(others);
    return text;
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

/* Whether a shell reads arg as it is: letters, digits and @ % + : , . / _ - alone, none of which a
 * shell splits, quotes or expands anywhere in a word, as it does a space, ~ * ? [ # ! = or a byte
 * past ASCII, which a locale may not take for a letter. */
static bool shell_plain(const char *arg)
{
    for (const char *p = arg; *p != '\0'; p++) {
        char c = *p;

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              strchr("@%+:,./_-", c) != NULL))
            return false;
    }
    return arg[0] != '\0';
}

/* Appends arg as a shell reads it: as it is, or in single quotes, which it never holds. */
static void append_shell_word(ts_strbuf *b, const char *arg)
{
    bool plain = shell_plain(arg);

    if (!plain)
        ts_strbuf_append_str(b, "'");
    ts_strbuf_append_str(b, arg);
    if (!plain)
        ts_strbuf_append_str(b, "'");
}

char *ts_ssh_command_text(const char *user, const char *host)
{
    ts_strbuf b;

    /* As ts_ssh_command: a user name ssh takes holds no single quote, nor does a host. */
    if (ts_ssh_user_problem(user) != NULL || !host_ok(host))
        return NULL;
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "ssh -l ");
    append_shell_word(&b, user);
    ts_strbuf_append_str(&b, " -- ");
    append_shell_word(&b, host);
    return ts_strbuf_finish(&b, NULL);
}
