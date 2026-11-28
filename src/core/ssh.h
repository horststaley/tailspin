/*
 * A terminal with ssh to another device that runs Tailscale SSH: which devices offer it, where ssh
 * goes, the user names it takes, and the command line that opens the desktop's terminal with it.
 * Tailspin runs the terminal and ssh alone, each argument an argument of its own, never through a
 * shell.
 */
#ifndef TAILSPIN_SSH_H
#define TAILSPIN_SSH_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"
#include "status.h"

/*
 * Where ssh reaches peer, a device that runs Tailscale SSH (ts_peer's runs_ssh), else NULL: its
 * MagicDNS name, while this device can look it up, as it can while it uses the tailnet's DNS
 * settings (Use Tailscale DNS) and the tailnet has MagicDNS on; else its first Tailscale IPv4
 * address, or else its first IPv6 one, as `tailscale ssh` goes to while Tailscale DNS is off. A name
 * of anything but letters, digits, hyphens and dots, or one that starts with a hyphen or a dot, or
 * is longer than a DNS name, is passed over, and so is an address that isn't one, so that nothing
 * the control server sends can be taken for one of ssh's options, nor make a command of the
 * configuration ssh reads. NULL if none is left. Points into peer.
 */
const char *ts_ssh_host(const ts_status *status, const ts_prefs *prefs, const ts_peer *peer);

/* The longest user name Tailspin gives ssh, in bytes, as long as Linux lets a login name be. */
#define TS_SSH_USER_MAX 255

/*
 * Why ssh wouldn't take user as the user to log in as, for people, or NULL if it would: one that's
 * empty, or longer than TS_SSH_USER_MAX bytes, or starts with a hyphen, or holds a control
 * character, a hyphen after a space, or any of ' " ` $ \ ; & | < > ( ) { }, as OpenSSH 10.6, the
 * newest, refuses a user name from its command line, so that every OpenSSH takes what it lets
 * through: 10.1 to 10.5 refuse a backslash only at the end, and take $, 9.6 to 10.0 take control
 * characters too, and older ones take anything, where their configuration could make it part of a
 * command.
 */
const char *ts_ssh_user_problem(const char *user);

/* A terminal Tailspin can open ssh in. */
typedef struct {
    const char *program; /* its command, as PATH finds it: "gnome-terminal" */
    const char *name;    /* for people: "GNOME Terminal" */
    const char *exec;    /* the argument after which it takes the command to run, an argument of
                          * its own each, or NULL to take it without one */
    bool startup_notify; /* it ends a startup notification, as its desktop file's StartupNotify
                          * says; xdg-terminal-exec hands one on to the terminal it opens */
} ts_terminal;

/*
 * The terminals Tailspin looks for, in order: xdg-terminal-exec, which opens the terminal the
 * desktop prefers, then common terminals, those GLib looks for to run an app in a terminal, with
 * Ptyxis.
 */
extern const ts_terminal ts_terminals[];
extern const size_t ts_n_terminals;

/* Looks program up as PATH would: its path, malloc'd, or NULL if it isn't there. */
typedef char *(*ts_find_program)(const char *program, void *data);

/* The first of ts_terminals that find finds, with its path in *path, malloc'd; NULL, and *path NULL,
 * if it finds none. */
const ts_terminal *ts_terminal_find(ts_find_program find, void *data, char **path);

/* What Tailspin says when it finds no terminal, naming those it looks for: malloc'd, NULL if memory
 * ran out. */
char *ts_terminals_missing(void);

/*
 * The command line that opens terminal, at terminal_path, running ssh, at ssh_path, both absolute
 * paths, to log in to host as user: the terminal, its exec argument if it has one, then ssh, "-l",
 * user, "--" and host, so that ssh can't take user or host for one of its options, nor the terminal
 * ssh's arguments for its own. NULL-terminated, malloc'd, each string too (ts_ssh_command_free);
 * NULL if memory runs out, or if a path isn't absolute, or host is neither a name nor an address
 * ts_ssh_host would give, or user isn't one ssh takes (ts_ssh_user_problem).
 */
char **ts_ssh_command(const ts_terminal *terminal, const char *terminal_path, const char *ssh_path,
                      const char *user, const char *host);

void ts_ssh_command_free(char **argv);

/*
 * The command that logs in to host as user, as a shell reads it, for people to paste into a
 * terminal, as a Flatpak's Copy Command copies it: "ssh -l USER -- HOST", the arguments
 * ts_ssh_command gives ssh, each in single quotes where a shell would read it otherwise, as a user
 * name with a space, none of which can hold a single quote. Malloc'd; NULL if memory runs out, or
 * user or host is one ts_ssh_command refuses.
 */
char *ts_ssh_command_text(const char *user, const char *host);

#endif
