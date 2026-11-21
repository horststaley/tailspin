/* The mini window's exit node picker, and what it says of the exit node in use. */
#include <glib.h>
#include <stdlib.h>

#include "check.h"
#include "core/prefs.h"
#include "core/status.h"
#include "ui/exit-node-menu.h"

#define ACTION "win.exit-node"

static const char *fixtures;

/* The fixture's status and prefs, as the window reads them from the fake: connected, through
 * exit-amsterdam; FALSE if they can't be read. */
static gboolean read_snapshot(TsSnapshot *s)
{
    char *path, *json = NULL;
    gsize len;
    gboolean ok;

    memset(s, 0, sizeof *s);
    s->ok = TRUE;
    path = g_build_filename(fixtures, "status.json", NULL);
    ok = g_file_get_contents(path, &json, &len, NULL) && ts_status_parse(json, len, &s->status);
    g_free(json);
    g_free(path);
    json = NULL;
    path = g_build_filename(fixtures, "prefs.json", NULL);
    ok = ok && g_file_get_contents(path, &json, &len, NULL) && ts_prefs_parse(json, len, &s->prefs);
    g_free(json);
    g_free(path);
    return ok;
}

static void clear_snapshot(TsSnapshot *s)
{
    ts_status_clear(&s->status);
    ts_prefs_clear(&s->prefs);
    ts_suggestion_clear(&s->suggestion);
}

/* Has tailscaled recommend the exit node with this stable ID, "" for none. */
static void recommend(TsSnapshot *s, const char *id)
{
    ts_suggestion_clear(&s->suggestion);
    s->suggestion.id = strdup(id);
    s->suggestion.name = strdup("");
}

/* The picker's shape, with the exit node tailscaled recommends as it is now. */
static char *picker_shape(const TsSnapshot *s, const ts_pins *pins)
{
    GMenu *menu = ts_exit_node_menu_new(s, pins, ACTION);
    char *shape = ts_menu_shape(G_MENU_MODEL(menu));

    g_object_unref(menu);
    return shape;
}


/* Replaces a string the prefs or the status own. */
static void set_text(char **field, const char *text)
{
    free(*field);
    *field = strdup(text);
}

static ts_peer *find_peer(ts_status *status, const char *id)
{
    for (size_t i = 0; i < status->n_peers; i++) {
        if (strcmp(status->peers[i].id, id) == 0)
            return &status->peers[i];
    }
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, id) == 0)
            return &status->mullvad[i];
    }
    return NULL;
}

/* Whether the menu's i-th item reads label and picks the exit node with this ID: ACTION, with it as
 * its string target. */
static gboolean item_picks(GMenuModel *menu, int i, const char *label, const char *id)
{
    char *got_label = NULL, *got_action = NULL;
    GVariant *target;
    gboolean is;

    if (i >= g_menu_model_get_n_items(menu))
        return FALSE;
    target = g_menu_model_get_item_attribute_value(menu, i, G_MENU_ATTRIBUTE_TARGET,
                                                   G_VARIANT_TYPE_STRING);
    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &got_label);
    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_ACTION, "s", &got_action);
    is = g_strcmp0(got_label, label) == 0 && g_strcmp0(got_action, ACTION) == 0 &&
         target != NULL && strcmp(g_variant_get_string(target, NULL), id) == 0;
    if (!is)
        fprintf(stderr, "item %d: \"%s\" %s %s; want \"%s\" %s\n", i, got_label != NULL ? got_label : "",
                got_action != NULL ? got_action : "(none)",
                target != NULL ? g_variant_get_string(target, NULL) : "(none)", label, id);
    g_free(got_label);
    g_free(got_action);
    if (target != NULL)
        g_variant_unref(target);
    return is;
}

/* The menu's i-th item's link, a section or a submenu, or NULL. */
static GMenuModel *link_of(GMenuModel *menu, int i, const char *link)
{
    return i < g_menu_model_get_n_items(menu) ? g_menu_model_get_item_link(menu, i, link) : NULL;
}

/* The menu's i-th item's submenu, if the item is labelled label and its submenu holds n items;
 * else NULL. */
static GMenuModel *submenu_of(GMenuModel *menu, int i, const char *label, int n)
{
    GMenuModel *submenu = link_of(menu, i, G_MENU_LINK_SUBMENU);
    char *got = NULL;

    if (submenu == NULL)
        return NULL;
    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &got);
    if (g_strcmp0(got, label) != 0 || g_menu_model_get_n_items(submenu) != n)
        g_clear_object(&submenu);
    g_free(got);
    return submenu;
}

/* A country's submenu, with these cities, each picking that node. */
static void check_country(GMenuModel *countries, int i, const char *country, int n,
                          const char *const *cities, const char *const *ids)
{
    GMenuModel *menu = submenu_of(countries, i, country, n);

    CHECK(menu != NULL);
    for (int j = 0; menu != NULL && j < n; j++)
        CHECK(item_picks(menu, j, cities[j], ids[j]));
    g_clear_object(&menu);
}

/* Off alone, in a section of its own. */
static void check_off_alone(GMenu *menu)
{
    GMenuModel *section = link_of(G_MENU_MODEL(menu), 0, G_MENU_LINK_SECTION);

    CHECK(g_menu_model_get_n_items(G_MENU_MODEL(menu)) == 1);
    CHECK(section != NULL && g_menu_model_get_n_items(section) == 1 &&
          item_picks(section, 0, "_Off", ""));
    g_clear_object(&section);
}

/* Before anything is read, and when tailscaled can't be reached: nothing to pick but Off. */
static void test_unread(void)
{
    TsSnapshot failed;
    GMenu *menu;

    memset(&failed, 0, sizeof failed);
    CHECK(!ts_exit_node_can_pick(NULL) && !ts_exit_node_can_pick(&failed));
    CHECK_STR(ts_exit_node_choice(NULL), "");
    CHECK_STR(ts_exit_node_choice(&failed), "");
    menu = ts_exit_node_menu_new(NULL, NULL, ACTION);
    check_off_alone(menu);
    g_object_unref(menu);
    menu = ts_exit_node_menu_new(&failed, NULL, ACTION);
    check_off_alone(menu);
    g_object_unref(menu);
}

/* The fixture: Off; the tailnet's two exit nodes, by name, the offline one saying so; Mullvad's, by
 * country and city, each city picking its online server with the highest priority. */
static void check_fixture_menu(GMenu *menu, const char *frankfurt)
{
    static const char *const germany[] = {"Berlin", "Frankfurt"};
    static const char *const japan[] = {"Tokyo"};
    static const char *const sweden[] = {"Gothenburg", "Stockholm"};
    static const char *const switzerland[] = {"Zurich (offline)"};
    static const char *const usa[] = {"New York", "Seattle"};
    static const char *const japan_ids[] = {"nMullvad16CNTRL"};
    /* Stockholm's server with the highest priority is offline: the other one. */
    static const char *const sweden_ids[] = {"nMullvad11CNTRL", "nMullvad9CNTRL"};
    static const char *const switzerland_ids[] = {"nMullvad15CNTRL"};
    static const char *const usa_ids[] = {"nMullvad17CNTRL", "nMullvad18CNTRL"};
    const char *germany_ids[] = {"nMullvad14CNTRL", frankfurt};
    GMenuModel *model = G_MENU_MODEL(menu);
    GMenuModel *off = link_of(model, 0, G_MENU_LINK_SECTION);
    GMenuModel *tailnet = link_of(model, 1, G_MENU_LINK_SECTION);
    GMenuModel *mullvad = link_of(model, 2, G_MENU_LINK_SECTION);
    GMenuModel *countries = mullvad != NULL ? submenu_of(mullvad, 0, "_Mullvad", 5) : NULL;

    CHECK(g_menu_model_get_n_items(model) == 3);
    CHECK(off != NULL && g_menu_model_get_n_items(off) == 1 && item_picks(off, 0, "_Off", ""));
    CHECK(tailnet != NULL && g_menu_model_get_n_items(tailnet) == 2);
    if (tailnet != NULL) {
        CHECK(item_picks(tailnet, 0, "backup-exit (offline)", "nBackup4CNTRL"));
        CHECK(item_picks(tailnet, 1, "exit-amsterdam", "nExit3CNTRL"));
    }
    CHECK(mullvad != NULL && g_menu_model_get_n_items(mullvad) == 1 && countries != NULL);
    if (countries != NULL) {
        check_country(countries, 0, "Germany", 2, germany, germany_ids);
        check_country(countries, 1, "Japan", 1, japan, japan_ids);
        check_country(countries, 2, "Sweden", 2, sweden, sweden_ids);
        check_country(countries, 3, "Switzerland", 1, switzerland, switzerland_ids);
        check_country(countries, 4, "USA", 2, usa, usa_ids);
    }
    g_clear_object(&countries);
    g_clear_object(&mullvad);
    g_clear_object(&tailnet);
    g_clear_object(&off);
}

/* What the prefs choose, and what this device's page and the mini window call it. */
static void check_choice(const TsSnapshot *s, const char *choice, const char *label)
{
    char *got = ts_exit_node_label(&s->status, &s->prefs);

    CHECK_STR(ts_exit_node_choice(s), choice);
    CHECK_STR(got, label);
    g_free(got);
}

/* Connected through one of the tailnet's exit nodes, then through one of Mullvad's. */
static void test_connected(void)
{
    TsSnapshot s;
    GMenu *menu;
    ts_peer *amsterdam, *frankfurt;

    CHECK(read_snapshot(&s));
    amsterdam = find_peer(&s.status, "nExit3CNTRL");
    frankfurt = find_peer(&s.status, "nMullvad12CNTRL");
    CHECK(amsterdam != NULL && amsterdam->exit_node && frankfurt != NULL);
    if (amsterdam == NULL || frankfurt == NULL) {
        clear_snapshot(&s);
        return;
    }
    CHECK(ts_exit_node_can_pick(&s));
    check_choice(&s, "nExit3CNTRL", "exit-amsterdam");
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    /* Frankfurt picks its server with the highest priority. */
    check_fixture_menu(menu, "nMullvad13CNTRL");
    g_object_unref(menu);

    /* Frankfurt's other server, chosen in the prefs, before the status shows it in use, and
     * then in use: Frankfurt picks the one in use. */
    amsterdam->exit_node = false;
    set_text(&s.prefs.exit_node_id, "nMullvad12CNTRL");
    CHECK_STR(ts_exit_node_choice(&s), "nMullvad12CNTRL");
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    check_fixture_menu(menu, "nMullvad12CNTRL");
    g_object_unref(menu);
    frankfurt->exit_node = true;
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    check_fixture_menu(menu, "nMullvad12CNTRL");
    g_object_unref(menu);
    frankfurt->exit_node = false;

    /* Chosen by its address, which tailscaled turns into its ID once it lists the node; picked by
     * tailscaled; one the status doesn't list, which nothing in the menu is; none. */
    set_text(&s.prefs.exit_node_id, "");
    set_text(&s.prefs.exit_node_ip, "100.100.9.9");
    check_choice(&s, "100.100.9.9", "100.100.9.9");
    set_text(&s.prefs.exit_node_ip, "");
    set_text(&s.prefs.exit_node_id, "auto:any");
    check_choice(&s, "auto:any", "Automatic");
    set_text(&s.prefs.exit_node_id, "nGone1CNTRL");
    check_choice(&s, "nGone1CNTRL", "Not in your tailnet");
    set_text(&s.prefs.exit_node_id, "");
    check_choice(&s, "", "Off");

    /* Pinned, as the sidebar puts the pinned first, in the order pinned: a device that offers no
     * exit node, and one of Mullvad's, stay out of the tailnet's. */
    {
        static const char *const pinned[] = {"nLaptop2CNTRL", "nMullvad9CNTRL", "nExit3CNTRL"};
        ts_pins pins = {pinned, G_N_ELEMENTS(pinned)};
        GMenuModel *tailnet;

        menu = ts_exit_node_menu_new(&s, &pins, ACTION);
        tailnet = link_of(G_MENU_MODEL(menu), 1, G_MENU_LINK_SECTION);
        CHECK(tailnet != NULL && g_menu_model_get_n_items(tailnet) == 2 &&
              item_picks(tailnet, 0, "exit-amsterdam", "nExit3CNTRL") &&
              item_picks(tailnet, 1, "backup-exit (offline)", "nBackup4CNTRL"));
        g_clear_object(&tailnet);
        g_object_unref(menu);
    }

    /* A name with underscores, which the menu would take for a mnemonic. */
    set_text(&amsterdam->name, "exit_amsterdam");
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    {
        GMenuModel *tailnet = link_of(G_MENU_MODEL(menu), 1, G_MENU_LINK_SECTION);

        CHECK(tailnet != NULL && item_picks(tailnet, 1, "exit__amsterdam", "nExit3CNTRL"));
        g_clear_object(&tailnet);
    }
    g_object_unref(menu);
    clear_snapshot(&s);
}

/* Disconnected, the status listing no devices, and states where none can be picked. */
static void test_other_states(void)
{
    TsSnapshot s;
    GMenu *menu;
    size_t n_peers, n_mullvad;

    CHECK(read_snapshot(&s));
    s.status.backend_state = TS_BACKEND_STOPPED;
    CHECK(ts_exit_node_can_pick(&s));
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    check_fixture_menu(menu, "nMullvad13CNTRL");
    g_object_unref(menu);
    /* Listing no devices: the exit node the prefs choose can't be named, and Off is all there is
     * to pick. */
    n_peers = s.status.n_peers;
    n_mullvad = s.status.n_mullvad;
    s.status.n_peers = 0;
    s.status.n_mullvad = 0;
    check_choice(&s, "nExit3CNTRL", "Not in your tailnet");
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    check_off_alone(menu);
    g_object_unref(menu);
    s.status.n_peers = n_peers;
    s.status.n_mullvad = n_mullvad;

    s.status.backend_state = TS_BACKEND_STARTING;
    CHECK(ts_exit_node_can_pick(&s));
    s.status.backend_state = TS_BACKEND_NEEDS_LOGIN;
    CHECK(!ts_exit_node_can_pick(&s));
    s.status.backend_state = TS_BACKEND_NEEDS_MACHINE_AUTH;
    CHECK(!ts_exit_node_can_pick(&s));
    s.status.backend_state = TS_BACKEND_NO_STATE;
    CHECK(!ts_exit_node_can_pick(&s));
    clear_snapshot(&s);
}

/* Two menus read the same only if they show the same. */
static void test_shape(void)
{
    TsSnapshot s;
    GMenu *a, *b;
    char *shape_a, *shape_b;
    ts_peer *zurich, *backup;

    CHECK(read_snapshot(&s));
    zurich = find_peer(&s.status, "nMullvad15CNTRL");
    backup = find_peer(&s.status, "nBackup4CNTRL");
    CHECK(zurich != NULL && backup != NULL);
    if (zurich == NULL || backup == NULL) {
        clear_snapshot(&s);
        return;
    }
    a = ts_exit_node_menu_new(&s, NULL, ACTION);
    b = ts_exit_node_menu_new(&s, NULL, ACTION);
    shape_a = ts_menu_shape(G_MENU_MODEL(a));
    shape_b = ts_menu_shape(G_MENU_MODEL(b));
    CHECK_STR(shape_a, shape_b);
    g_free(shape_b);
    g_object_unref(b);
    /* A city deep in a submenu coming online, an exit node coming online, another action. */
    zurich->online = true;
    b = ts_exit_node_menu_new(&s, NULL, ACTION);
    shape_b = ts_menu_shape(G_MENU_MODEL(b));
    CHECK(strcmp(shape_a, shape_b) != 0);
    g_free(shape_b);
    g_object_unref(b);
    zurich->online = false;
    backup->online = true;
    b = ts_exit_node_menu_new(&s, NULL, ACTION);
    shape_b = ts_menu_shape(G_MENU_MODEL(b));
    CHECK(strcmp(shape_a, shape_b) != 0);
    g_free(shape_b);
    g_object_unref(b);
    backup->online = false;
    b = ts_exit_node_menu_new(&s, NULL, "win.other");
    shape_b = ts_menu_shape(G_MENU_MODEL(b));
    CHECK(strcmp(shape_a, shape_b) != 0);
    g_free(shape_b);
    g_object_unref(b);
    /* Back as it was. */
    b = ts_exit_node_menu_new(&s, NULL, ACTION);
    shape_b = ts_menu_shape(G_MENU_MODEL(b));
    CHECK_STR(shape_b, shape_a);
    g_free(shape_b);
    g_object_unref(b);
    g_free(shape_a);
    g_object_unref(a);
    clear_snapshot(&s);
}

/* Whether the menu's section at i holds n items, the first reading label and picking id. */
static gboolean section_starts(GMenu *menu, int i, int n, const char *label, const char *id)
{
    GMenuModel *section = link_of(G_MENU_MODEL(menu), i, G_MENU_LINK_SECTION);
    gboolean starts = section != NULL && g_menu_model_get_n_items(section) == n &&
                      item_picks(section, 0, label, id);

    g_clear_object(&section);
    return starts;
}

/*
 * The exit node tailscaled recommends, if it's online (card 119), in a section of its own under Off,
 * and nowhere else, as the sidebar lists it first, pinned or not (card 85); one of Mullvad's too,
 * though the status lists it apart. And what this device's page and the mini window call the exit
 * node tailscaled chose itself.
 */
static void test_recommended(void)
{
    static const char *const pinned[] = {"nBackup4CNTRL"};
    ts_pins pins = {pinned, G_N_ELEMENTS(pinned)};
    TsSnapshot s;
    GMenu *menu;
    ts_peer *backup;
    char *none, *shape;

    CHECK(read_snapshot(&s));
    backup = find_peer(&s.status, "nBackup4CNTRL");
    CHECK(backup != NULL && !backup->online && backup->exit_node_option);
    if (backup == NULL) {
        clear_snapshot(&s);
        return;
    }

    /* Offline, as tailscaled before 1.86 may recommend: as if none were. */
    none = picker_shape(&s, NULL);
    recommend(&s, "nBackup4CNTRL");
    shape = picker_shape(&s, NULL);
    CHECK_STR(shape, none);
    g_free(shape);
    g_free(none);

    /* Online: under Off, alone, saying so, and no more in the tailnet's section; pinned too. */
    backup->online = true;
    recommend(&s, "");
    none = picker_shape(&s, NULL);
    recommend(&s, "nBackup4CNTRL");
    shape = picker_shape(&s, NULL);
    CHECK(strcmp(shape, none) != 0); /* so the window shows it as it comes */
    g_free(shape);
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    CHECK(section_starts(menu, 0, 1, "_Off", ""));
    CHECK(section_starts(menu, 1, 1, "backup-exit (recommended)", "nBackup4CNTRL"));
    CHECK(section_starts(menu, 2, 1, "exit-amsterdam", "nExit3CNTRL"));
    g_object_unref(menu);
    menu = ts_exit_node_menu_new(&s, &pins, ACTION);
    CHECK(section_starts(menu, 1, 1, "backup-exit (recommended)", "nBackup4CNTRL"));
    CHECK(section_starts(menu, 2, 1, "exit-amsterdam", "nExit3CNTRL"));
    g_object_unref(menu);

    /* One of Mullvad's, which the status lists apart: under Off as well, while its city stays in
     * Mullvad's submenu. */
    recommend(&s, "nMullvad14CNTRL");
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    CHECK(g_menu_model_get_n_items(G_MENU_MODEL(menu)) == 4);
    CHECK(section_starts(menu, 1, 1, "de-ber-wg-001 (recommended)", "nMullvad14CNTRL"));
    CHECK(section_starts(menu, 2, 2, "backup-exit", "nBackup4CNTRL")); /* by name, now it's online */
    {
        GMenuModel *mullvad = link_of(G_MENU_MODEL(menu), 3, G_MENU_LINK_SECTION);
        GMenuModel *countries = mullvad != NULL ? submenu_of(mullvad, 0, "_Mullvad", 5) : NULL;
        static const char *const germany[] = {"Berlin", "Frankfurt"};
        static const char *const germany_ids[] = {"nMullvad14CNTRL", "nMullvad13CNTRL"};

        CHECK(countries != NULL);
        if (countries != NULL)
            check_country(countries, 0, "Germany", 2, germany, germany_ids);
        g_clear_object(&countries);
        g_clear_object(&mullvad);
    }
    g_object_unref(menu);

    /* Offline, or not listed: none. */
    recommend(&s, "nMullvad15CNTRL");
    shape = picker_shape(&s, NULL);
    CHECK_STR(shape, none);
    g_free(shape);
    recommend(&s, "nGone1CNTRL");
    shape = picker_shape(&s, NULL);
    CHECK_STR(shape, none);
    g_free(shape);
    g_free(none);

    /* tailscaled chose the exit node itself, as its prefs say: its name, after Automatic; before
     * it has, Automatic alone. */
    set_text(&s.prefs.auto_exit_node, "any");
    check_choice(&s, "nExit3CNTRL", "Automatic: exit-amsterdam");
    set_text(&s.prefs.exit_node_id, "auto:any");
    check_choice(&s, "auto:any", "Automatic");
    clear_snapshot(&s);
}

/* While a policy locks picking an exit node: the picker lists them as before, then, last, why, in a
 * line of its own, whose action is never enabled, so that it shows greyed. */
static void test_why_locked(void)
{
    TsSnapshot s;
    GMenu *menu;
    GMenuModel *first, *last;
    char *label = NULL, *action = NULL, *before, *after;
    int n;

    CHECK(read_snapshot(&s));
    menu = ts_exit_node_menu_new(&s, NULL, ACTION);
    n = g_menu_model_get_n_items(G_MENU_MODEL(menu));
    before = ts_menu_shape(G_MENU_MODEL(menu));
    ts_exit_node_menu_add_why_locked(menu, "Locked by the_policy", "win.why-locked");
    after = ts_menu_shape(G_MENU_MODEL(menu));
    CHECK(g_menu_model_get_n_items(G_MENU_MODEL(menu)) == n + 1);
    CHECK(strcmp(before, after) != 0); /* so the window shows the line as it comes */
    first = link_of(G_MENU_MODEL(menu), 0, G_MENU_LINK_SECTION);
    CHECK(first != NULL && item_picks(first, 0, "_Off", ""));
    last = link_of(G_MENU_MODEL(menu), n, G_MENU_LINK_SECTION);
    CHECK(last != NULL && g_menu_model_get_n_items(last) == 1);
    if (last != NULL) {
        g_menu_model_get_item_attribute(last, 0, G_MENU_ATTRIBUTE_LABEL, "s", &label);
        g_menu_model_get_item_attribute(last, 0, G_MENU_ATTRIBUTE_ACTION, "s", &action);
    }
    /* Escaped, as the names are, so that no underscore becomes a mnemonic. */
    CHECK(label != NULL && strcmp(label, "Locked by the__policy") == 0);
    CHECK(action != NULL && strcmp(action, "win.why-locked") == 0);
    g_free(label);
    g_free(action);
    g_free(before);
    g_free(after);
    g_clear_object(&first);
    g_clear_object(&last);
    g_object_unref(menu);
    clear_snapshot(&s);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s FIXTURES\n", argv[0]);
        return 2;
    }
    fixtures = argv[1];
    test_unread();
    test_connected();
    test_other_states();
    test_shape();
    test_recommended();
    test_why_locked();
    return check_report("exit-node-menu");
}
