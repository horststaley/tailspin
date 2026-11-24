/*
 * Stands in for NetworkManager on a test's own bus, as the window's test needs,
 * through tests/networkmanager.c: it saves connections for the Wi-Fi networks
 * Home and Cafe, owns NetworkManager's name, and writes "ready". Each line the
 * test writes to its stdin names the connection to make the active and primary
 * one, or none, for any other line; it writes "joined" once it has said so. It
 * ends once stdin does. Run as `networkmanager BUS_ADDRESS`.
 */
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "networkmanager.h"

static FakeNM *nm;
static guint home, cafe;
static GString *line;

static void join(const char *name)
{
    if (strcmp(name, "Home") == 0)
        fake_nm_set_active(nm, &home, NULL, 1);
    else if (strcmp(name, "Cafe") == 0)
        fake_nm_set_active(nm, &cafe, NULL, 1);
    else
        fake_nm_set_active(nm, NULL, NULL, 0);
    fake_nm_flush(nm);
    printf("joined\n");
    fflush(stdout);
}

static gboolean on_stdin(int fd, GIOCondition condition, gpointer loop)
{
    char buffer[256];
    ssize_t n;

    (void)condition;
    n = read(fd, buffer, sizeof buffer);
    if (n <= 0) {
        g_main_loop_quit(loop);
        return G_SOURCE_REMOVE;
    }
    for (ssize_t i = 0; i < n; i++) {
        if (buffer[i] != '\n') {
            g_string_append_c(line, buffer[i]);
            continue;
        }
        join(line->str);
        g_string_truncate(line, 0);
    }
    return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv)
{
    GMainLoop *loop;

    if (argc != 2) {
        fprintf(stderr, "usage: %s BUS_ADDRESS\n", argv[0]);
        return 2;
    }
    nm = fake_nm_new(argv[1]);
    if (nm == NULL)
        return 1;
    home = fake_nm_add_wifi(nm, "Home", "Home", 4, NULL);
    cafe = fake_nm_add_wifi(nm, "Cafe", "Cafe", 4, NULL);
    fake_nm_flush(nm);
    line = g_string_new(NULL);
    printf("ready\n");
    fflush(stdout);
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_fd_add(STDIN_FILENO, G_IO_IN | G_IO_HUP | G_IO_ERR, on_stdin, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    fake_nm_free(nm);
    g_string_free(line, TRUE);
    return 0;
}
