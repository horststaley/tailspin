#include "ui/dbusmenu.h"

#include <string.h>

#define INTERFACE "com.canonical.dbusmenu"

/* As com.canonical.dbusmenu describes itself, the version that has the layout's revision. */
static const char introspection_xml[] =
    "<node>"
    "  <interface name='com.canonical.dbusmenu'>"
    "    <property name='Version' type='u' access='read'/>"
    "    <property name='TextDirection' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='IconThemePath' type='as' access='read'/>"
    "    <method name='GetLayout'>"
    "      <arg type='i' name='parentId' direction='in'/>"
    "      <arg type='i' name='recursionDepth' direction='in'/>"
    "      <arg type='as' name='propertyNames' direction='in'/>"
    "      <arg type='u' name='revision' direction='out'/>"
    "      <arg type='(ia{sv}av)' name='layout' direction='out'/>"
    "    </method>"
    "    <method name='GetGroupProperties'>"
    "      <arg type='ai' name='ids' direction='in'/>"
    "      <arg type='as' name='propertyNames' direction='in'/>"
    "      <arg type='a(ia{sv})' name='properties' direction='out'/>"
    "    </method>"
    "    <method name='GetProperty'>"
    "      <arg type='i' name='id' direction='in'/>"
    "      <arg type='s' name='name' direction='in'/>"
    "      <arg type='v' name='value' direction='out'/>"
    "    </method>"
    "    <method name='Event'>"
    "      <arg type='i' name='id' direction='in'/>"
    "      <arg type='s' name='eventId' direction='in'/>"
    "      <arg type='v' name='data' direction='in'/>"
    "      <arg type='u' name='timestamp' direction='in'/>"
    "    </method>"
    "    <method name='EventGroup'>"
    "      <arg type='a(isvu)' name='events' direction='in'/>"
    "      <arg type='ai' name='idErrors' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShow'>"
    "      <arg type='i' name='id' direction='in'/>"
    "      <arg type='b' name='needUpdate' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShowGroup'>"
    "      <arg type='ai' name='ids' direction='in'/>"
    "      <arg type='ai' name='updatesNeeded' direction='out'/>"
    "      <arg type='ai' name='idErrors' direction='out'/>"
    "    </method>"
    "    <signal name='ItemsPropertiesUpdated'>"
    "      <arg type='a(ia{sv})' name='updatedProps'/>"
    "      <arg type='a(ias)' name='removedProps'/>"
    "    </signal>"
    "    <signal name='LayoutUpdated'>"
    "      <arg type='u' name='revision'/>"
    "      <arg type='i' name='parent'/>"
    "    </signal>"
    "    <signal name='ItemActivationRequested'>"
    "      <arg type='i' name='id'/>"
    "      <arg type='u' name='timestamp'/>"
    "    </signal>"
    "  </interface>"
    "</node>";

/* The largest ID an item gets; the tests give a smaller one, to see IDs start
 * again from 1. */
#ifndef TS_DBUS_MENU_MAX_ID
#define TS_DBUS_MENU_MAX_ID G_MAXINT32
#endif

/* An item of the menu as dbusmenu shows it. */
typedef struct Node {
    gint32 id;
    /* a{sv}: whatever a tray may have read before, defaults included, as KDE's
     * changes only the properties it's sent, and GNOME's changes an item it
     * already shows only from ItemsPropertiesUpdated. */
    GVariant *props;
    GPtrArray *children; /* of Node: a submenu's items, or NULL */
    GActionGroup *group; /* what picking it activates, or NULL */
    char *action;        /* the action's name in group */
    GVariant *target;    /* the item's target, or NULL */
} Node;

struct _TsDbusMenu {
    GMenuModel *menu;
    GActionGroup *groups[2]; /* app's actions, then win's */
    GPtrArray *watched;      /* the models whose items it follows: the menu, its sections, submenus */
    GHashTable *ids;         /* an item's key -> its ID, so it keeps it while in the menu */
    gint32 last_id;          /* the last ID given to a new item */
    Node *root;
    GHashTable *nodes; /* ID -> Node in root's tree */
    /* IDs whose items changed since a tray last read them, with GetLayout, or
     * AboutToShow asked */
    GHashTable *changed_parents;
    /* An item with a checkbox or radio button was clicked: KDE's tray toggles
     * it at once, so their states all go out again, though unchanged. */
    gboolean resend_toggles;
    guint revision;
    gboolean stale;   /* the menu or the actions changed since the latest rebuild began reading them */
    gboolean walking; /* a rebuild is reading the menu, so it can't rebuild, nor be clicked, meanwhile */
    guint rebuild_id;
    GDBusConnection *connection;
    char *path;
    guint registration;
    void (*click_func)(gpointer data);
    gpointer click_data;
};

static const char *const group_prefixes[2] = {"app.", "win."};

static void node_free(gpointer data)
{
    Node *node = data;

    if (node == NULL)
        return;
    g_clear_pointer(&node->props, g_variant_unref);
    if (node->children != NULL)
        g_ptr_array_free(node->children, TRUE);
    g_free(node->action);
    g_clear_pointer(&node->target, g_variant_unref);
    g_free(node);
}

static GPtrArray *children_new(void)
{
    return g_ptr_array_new_with_free_func(node_free);
}

/* What a rebuild gathers. */
typedef struct {
    TsDbusMenu *menu;
    GHashTable *ids;   /* the new key -> ID map */
    GHashTable *seen;  /* key -> how often it came up, to tell like items apart */
    GHashTable *nodes; /* ID -> Node */
} Build;

/* Whether a key in ids, a key -> ID map, has this ID. */
static gboolean id_taken(GHashTable *ids, gint32 id)
{
    GHashTableIter iter;
    gpointer value;

    if (ids == NULL)
        return FALSE;
    g_hash_table_iter_init(&iter, ids);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        if (GPOINTER_TO_INT(value) == id)
            return TRUE;
    }
    return FALSE;
}

/*
 * An ID for a new item: the one after the last given, and after
 * TS_DBUS_MENU_MAX_ID, 1 again, past those items have, in the menu as it was,
 * which an item yet to come in this rebuild may keep, and in this rebuild. So
 * each item's ID stays its own, positive, and the same while it's in the
 * menu, however long the menu lives: a menu has far fewer items than IDs.
 */
static gint32 new_id(Build *b)
{
    TsDbusMenu *m = b->menu;

    do {
        m->last_id = m->last_id < TS_DBUS_MENU_MAX_ID ? m->last_id + 1 : 1;
    } while (id_taken(m->ids, m->last_id) || id_taken(b->ids, m->last_id));
    return m->last_id;
}

/* The ID the item with this key had, or a new one. */
static gint32 item_id(Build *b, const char *base)
{
    guint count = GPOINTER_TO_UINT(g_hash_table_lookup(b->seen, base));
    char *key = g_strdup_printf("%s#%u", base, count);
    gpointer old;
    gint32 id;

    g_hash_table_replace(b->seen, g_strdup(base), GUINT_TO_POINTER(count + 1));
    if (b->menu->ids != NULL && g_hash_table_lookup_extended(b->menu->ids, key, NULL, &old))
        id = GPOINTER_TO_INT(old);
    else
        id = new_id(b);
    g_hash_table_replace(b->ids, key, GINT_TO_POINTER(id));
    return id;
}

static Node *separator(Build *b)
{
    Node *node = g_new0(Node, 1);
    GVariantBuilder props;

    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "type", g_variant_new_string("separator"));
    g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
    node->props = g_variant_ref_sink(g_variant_builder_end(&props));
    node->id = item_id(b, "separator");
    g_hash_table_insert(b->nodes, GINT_TO_POINTER(node->id), node);
    return node;
}

/* Whether an action that takes parameters of this type, or none, can take target. */
static gboolean takes(const GVariantType *parameter_type, GVariant *target)
{
    if (parameter_type == NULL || target == NULL)
        return parameter_type == NULL && target == NULL;
    return g_variant_is_of_type(target, parameter_type);
}

/* Adds what the item's action makes of it: whether it can be picked, and its
 * checkbox or radio button, as GTK's menus decide them; none is "" and -1. */
static void add_action_props(Build *b, Node *node, const char *action, GVariantBuilder *props)
{
    const GVariantType *parameter_type = NULL;
    const char *toggle = "";
    GActionGroup *group = NULL;
    GVariant *state = NULL;
    gboolean enabled = FALSE;
    const char *name = NULL;
    gint32 on = -1;

    for (size_t i = 0; action != NULL && i < G_N_ELEMENTS(group_prefixes); i++) {
        if (g_str_has_prefix(action, group_prefixes[i])) {
            group = b->menu->groups[i];
            name = action + strlen(group_prefixes[i]);
        }
    }
    if (group != NULL &&
        g_action_group_query_action(group, name, &enabled, &parameter_type, NULL, NULL, &state)) {
        node->group = group;
        node->action = g_strdup(name);
        if (!takes(parameter_type, node->target))
            enabled = FALSE;
        if (state != NULL && node->target == NULL &&
            g_variant_is_of_type(state, G_VARIANT_TYPE_BOOLEAN)) {
            toggle = "checkmark";
            on = g_variant_get_boolean(state) ? 1 : 0;
        } else if (state != NULL && node->target != NULL &&
                   g_variant_is_of_type(state, g_variant_get_type(node->target))) {
            toggle = "radio";
            on = g_variant_equal(state, node->target) ? 1 : 0;
        }
    }
    g_variant_builder_add(props, "{sv}", "enabled", g_variant_new_boolean(enabled));
    g_variant_builder_add(props, "{sv}", "toggle-type", g_variant_new_string(toggle));
    g_variant_builder_add(props, "{sv}", "toggle-state", g_variant_new_int32(on));
    if (state != NULL)
        g_variant_unref(state);
}

static void add_children(Build *b, GMenuModel *model, GPtrArray *children);
static void on_items_changed(GMenuModel *model, int position, int removed, int added,
                             gpointer data);

static Node *item(Build *b, GMenuModel *model, int i)
{
    Node *node = g_new0(Node, 1);
    GMenuModel *submenu = g_menu_model_get_item_link(model, i, G_MENU_LINK_SUBMENU);
    char *label = NULL, *action = NULL, *key;
    GVariantBuilder props;

    g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
    g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
    node->target = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, NULL);
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "label",
                          g_variant_new_string(label != NULL ? label : ""));
    g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
    if (submenu != NULL) {
        /* A submenu keeps its ID while its label stays. */
        key = g_strconcat("submenu ", label != NULL ? label : "", NULL);
        g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&props, "{sv}", "children-display", g_variant_new_string("submenu"));
        node->children = children_new();
        add_children(b, submenu, node->children);
        g_object_unref(submenu);
    } else {
        /* An item keeps its ID while it does the same, so a click the tray
         * sends after a change still does what the user saw. */
        char *target = node->target != NULL ? g_variant_print(node->target, TRUE) : NULL;

        key = g_strconcat("action ", action != NULL ? action : "", " ", target != NULL ? target : "",
                          NULL);
        g_free(target);
        add_action_props(b, node, action, &props);
    }
    node->props = g_variant_ref_sink(g_variant_builder_end(&props));
    node->id = item_id(b, key);
    g_hash_table_insert(b->nodes, GINT_TO_POINTER(node->id), node);
    g_free(key);
    g_free(action);
    g_free(label);
    return node;
}

/* Adds a model's items: a section's in a group of their own, set apart from
 * what comes before and after by separators. */
static void add_children(Build *b, GMenuModel *model, GPtrArray *children)
{
    gboolean separate = FALSE; /* the next item begins a new group */

    /* followed from before it's read, as code a model runs as it's read may change it */
    g_ptr_array_add(b->menu->watched, g_object_ref(model));
    g_signal_connect(model, "items-changed", G_CALLBACK(on_items_changed), b->menu);
    /* counted again for each item, as code a model runs as it's read may change it; the menu is then
     * stale */
    for (int i = 0; i < g_menu_model_get_n_items(model); i++) {
        GMenuModel *section = g_menu_model_get_item_link(model, i, G_MENU_LINK_SECTION);

        if (section != NULL) {
            GPtrArray *items = g_ptr_array_new();

            add_children(b, section, items);
            if (items->len > 0) {
                if (children->len > 0)
                    g_ptr_array_add(children, separator(b));
                for (guint j = 0; j < items->len; j++)
                    g_ptr_array_add(children, items->pdata[j]);
                separate = TRUE;
            }
            g_ptr_array_free(items, TRUE); /* its items now belong to children */
            g_object_unref(section);
            continue;
        }
        if (separate && children->len > 0)
            g_ptr_array_add(children, separator(b));
        separate = FALSE;
        g_ptr_array_add(children, item(b, model, i));
    }
}

/* A node's properties, only those named, or all of them. Floating. */
static GVariant *node_props(const Node *node, const char *const *names)
{
    GVariantBuilder props;
    GVariantIter iter;
    const char *name;
    GVariant *value;

    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_iter_init(&iter, node->props);
    while (g_variant_iter_next(&iter, "{&sv}", &name, &value)) {
        if (names == NULL || names[0] == NULL || g_strv_contains(names, name))
            g_variant_builder_add(&props, "{sv}", name, value);
        g_variant_unref(value);
    }
    return g_variant_builder_end(&props);
}

/* The layout of a node and its children down to depth (-1: all), with only the
 * properties named, or all of them. Floating. */
static GVariant *node_layout(const Node *node, int depth, const char *const *names)
{
    GVariantBuilder children;

    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    for (guint i = 0; depth != 0 && node->children != NULL && i < node->children->len; i++)
        g_variant_builder_add(&children, "v",
                              node_layout(node->children->pdata[i], depth > 0 ? depth - 1 : -1,
                                          names));
    return g_variant_new("(i@a{sv}av)", node->id, node_props(node, names), &children);
}

/* Stops following the models watched, without letting go of them. */
static void unwatch(TsDbusMenu *m)
{
    for (guint i = 0; m->watched != NULL && i < m->watched->len; i++)
        g_signal_handlers_disconnect_by_data(m->watched->pdata[i], m);
}

/* Whether two items list the same items in them, by ID. */
static gboolean same_children(const Node *a, const Node *b)
{
    if (a->children == NULL || b->children == NULL)
        return a->children == b->children;
    if (a->children->len != b->children->len)
        return FALSE;
    for (guint i = 0; i < a->children->len; i++) {
        if (((Node *)a->children->pdata[i])->id != ((Node *)b->children->pdata[i])->id)
            return FALSE;
    }
    return TRUE;
}

/* Whether an item has a checkbox or a radio button. */
static gboolean has_toggle(const Node *node)
{
    const char *toggle = "";

    g_variant_lookup(node->props, "toggle-type", "&s", &toggle);
    return toggle[0] != '\0';
}

/* Adds to updated the properties node has and old hadn't, or had otherwise,
 * its toggle's state too if resend_toggle, and to removed those old had and
 * node hasn't. */
static void diff_props(const Node *old, const Node *node, gboolean resend_toggle,
                       GVariantBuilder *updated, GVariantBuilder *removed, gboolean *any)
{
    GVariantBuilder changed, gone;
    gboolean has_changed = FALSE, has_gone = FALSE;
    GVariantIter iter;
    const char *name;
    GVariant *value;

    resend_toggle = resend_toggle && has_toggle(node);
    g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
    g_variant_iter_init(&iter, node->props);
    while (g_variant_iter_next(&iter, "{&sv}", &name, &value)) {
        GVariant *before = g_variant_lookup_value(old->props, name, NULL);

        if (before == NULL || !g_variant_equal(before, value) ||
            (resend_toggle && strcmp(name, "toggle-state") == 0)) {
            g_variant_builder_add(&changed, "{sv}", name, value);
            has_changed = TRUE;
        }
        if (before != NULL)
            g_variant_unref(before);
        g_variant_unref(value);
    }
    g_variant_builder_init(&gone, G_VARIANT_TYPE_STRING_ARRAY);
    g_variant_iter_init(&iter, old->props);
    while (g_variant_iter_next(&iter, "{&sv}", &name, &value)) {
        GVariant *after = g_variant_lookup_value(node->props, name, NULL);

        if (after == NULL) {
            g_variant_builder_add(&gone, "s", name);
            has_gone = TRUE;
        } else {
            g_variant_unref(after);
        }
        g_variant_unref(value);
    }
    if (has_changed)
        g_variant_builder_add(updated, "(i@a{sv})", node->id, g_variant_builder_end(&changed));
    else
        g_variant_builder_clear(&changed);
    if (has_gone)
        g_variant_builder_add(removed, "(i@as)", node->id, g_variant_builder_end(&gone));
    else
        g_variant_builder_clear(&gone);
    *any = *any || has_changed || has_gone;
}

static int compare_ids(gconstpointer a, gconstpointer b)
{
    gint32 x = *(const gint32 *)a, y = *(const gint32 *)b;

    return x < y ? -1 : x > y;
}

/*
 * Announces how the new tree, nodes, differs from the one before: the
 * properties of items the tray already has with ItemsPropertiesUpdated, and
 * each item whose items changed with LayoutUpdated, naming it, as KDE's tray
 * reads again only the level a LayoutUpdated names.
 */
static void announce(TsDbusMenu *m, GHashTable *nodes)
{
    GArray *parents = g_array_new(FALSE, FALSE, sizeof(gint32));
    GVariantBuilder updated, removed;
    gboolean props_changed = FALSE;
    GHashTableIter iter;
    gpointer key, value;

    g_variant_builder_init(&updated, G_VARIANT_TYPE("a(ia{sv})"));
    g_variant_builder_init(&removed, G_VARIANT_TYPE("a(ias)"));
    g_hash_table_iter_init(&iter, nodes);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        Node *node = value, *old = g_hash_table_lookup(m->nodes, key);

        if (old == NULL) /* new: its parent's items changed */
            continue;
        diff_props(old, node, m->resend_toggles, &updated, &removed, &props_changed);
        if (!same_children(old, node)) {
            g_array_append_val(parents, node->id);
            g_hash_table_add(m->changed_parents, GINT_TO_POINTER(node->id));
        }
    }
    if (props_changed || parents->len > 0)
        m->revision++;
    if (m->registration != 0 && props_changed) {
        g_dbus_connection_emit_signal(m->connection, NULL, m->path, INTERFACE,
                                      "ItemsPropertiesUpdated",
                                      g_variant_new("(a(ia{sv})a(ias))", &updated, &removed),
                                      NULL);
    } else {
        g_variant_builder_clear(&updated);
        g_variant_builder_clear(&removed);
    }
    g_array_sort(parents, compare_ids);
    for (guint i = 0; m->registration != 0 && i < parents->len; i++)
        g_dbus_connection_emit_signal(
            m->connection, NULL, m->path, INTERFACE, "LayoutUpdated",
            g_variant_new("(ui)", m->revision, g_array_index(parents, gint32, i)), NULL);
    g_array_free(parents, TRUE);
    m->resend_toggles = FALSE;
}

/*
 * Builds the layout from the menu and the actions as they are now, and
 * announces it if it changed. It counts as current from before it reads the
 * menu, so that a change made meanwhile, even by code a model runs as it's
 * read, leaves it stale, for another rebuild; and it lets go of the old tree
 * and the models it no longer shows last, once it follows the new ones, as
 * letting go of an item's target or a model's last reference may run code
 * that changes the menu or an action.
 */
static void rebuild(TsDbusMenu *m)
{
    Build b = {
        .menu = m,
        .ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
        .seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
        .nodes = g_hash_table_new(NULL, NULL),
    };
    Node *root = g_new0(Node, 1), *old_root;
    GPtrArray *old;
    GVariantBuilder props;

    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "children-display", g_variant_new_string("submenu"));
    root->props = g_variant_ref_sink(g_variant_builder_end(&props));
    root->children = children_new();
    g_hash_table_insert(b.nodes, GINT_TO_POINTER(0), root);
    m->stale = FALSE;
    unwatch(m); /* the walk follows the models it meets, in a list of their own */
    old = g_steal_pointer(&m->watched);
    m->watched = g_ptr_array_new_with_free_func(g_object_unref);
    m->walking = TRUE;
    add_children(&b, m->menu, root->children);
    m->walking = FALSE;

    if (m->root == NULL)
        m->revision = 1;
    else
        announce(m, b.nodes);
    old_root = m->root;
    m->root = root;
    g_clear_pointer(&m->nodes, g_hash_table_unref);
    m->nodes = b.nodes;
    g_clear_pointer(&m->ids, g_hash_table_unref);
    m->ids = b.ids;
    g_hash_table_unref(b.seen);
    node_free(old_root);
    g_clear_pointer(&old, g_ptr_array_unref);
}

/*
 * Rebuilds until the layout is current: what a rebuild reads or lets go of may
 * change the menu or an action again, as may the end of another model that
 * change lets go of. A menu whose models change it whenever they're read, or
 * whose items' targets do as they go, keeps it rebuilding. Not while a
 * rebuild reads the menu: a read then, by code a model runs, gets the layout
 * from before. True once the layout is current, false while a rebuild reads.
 */
static gboolean ensure_current(TsDbusMenu *m)
{
    while (m->stale && !m->walking)
        rebuild(m);
    return !m->walking; /* current, as the loop has ended */
}

static gboolean on_rebuild(gpointer data)
{
    TsDbusMenu *m = data;

    m->rebuild_id = 0;
    ensure_current(m);
    return G_SOURCE_REMOVE;
}

/* The menu or an action changed: rebuilds once the changes are over. */
static void changed(TsDbusMenu *m)
{
    m->stale = TRUE;
    if (m->rebuild_id == 0)
        m->rebuild_id = g_idle_add(on_rebuild, m);
}

static void on_items_changed(GMenuModel *model, int position, int removed, int added,
                             gpointer data)
{
    (void)model;
    (void)position;
    (void)removed;
    (void)added;
    changed(data);
}

static void on_action_added_or_removed(GActionGroup *group, const char *name, gpointer data)
{
    (void)group;
    (void)name;
    changed(data);
}

static void on_action_enabled_changed(GActionGroup *group, const char *name, gboolean enabled,
                                      gpointer data)
{
    (void)group;
    (void)name;
    (void)enabled;
    changed(data);
}

static void on_action_state_changed(GActionGroup *group, const char *name, GVariant *state,
                                    gpointer data)
{
    (void)group;
    (void)name;
    (void)state;
    changed(data);
}

TsDbusMenu *ts_dbus_menu_new(GMenuModel *menu, GActionGroup *app, GActionGroup *win)
{
    TsDbusMenu *m = g_new0(TsDbusMenu, 1);

    m->menu = g_object_ref(menu);
    m->changed_parents = g_hash_table_new(NULL, NULL);
    m->groups[0] = app != NULL ? g_object_ref(app) : NULL;
    m->groups[1] = win != NULL ? g_object_ref(win) : NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(m->groups); i++) {
        if (m->groups[i] == NULL)
            continue;
        g_signal_connect(m->groups[i], "action-added", G_CALLBACK(on_action_added_or_removed), m);
        g_signal_connect(m->groups[i], "action-removed", G_CALLBACK(on_action_added_or_removed),
                         m);
        g_signal_connect(m->groups[i], "action-enabled-changed",
                         G_CALLBACK(on_action_enabled_changed), m);
        g_signal_connect(m->groups[i], "action-state-changed", G_CALLBACK(on_action_state_changed),
                         m);
    }
    rebuild(m);
    return m;
}

void ts_dbus_menu_free(TsDbusMenu *m)
{
    if (m == NULL)
        return;
    /* It stops following everything before it lets go of anything, as letting
     * go of an action group or a model may run code that changes another,
     * which would have it rebuild itself once freed. */
    for (size_t i = 0; i < G_N_ELEMENTS(m->groups); i++) {
        if (m->groups[i] != NULL)
            g_signal_handlers_disconnect_by_data(m->groups[i], m);
    }
    unwatch(m);
    g_clear_handle_id(&m->rebuild_id, g_source_remove);
    if (m->registration != 0)
        g_dbus_connection_unregister_object(m->connection, m->registration);
    g_clear_object(&m->connection);
    g_free(m->path);
    for (size_t i = 0; i < G_N_ELEMENTS(m->groups); i++)
        g_clear_object(&m->groups[i]);
    g_clear_pointer(&m->watched, g_ptr_array_unref);
    node_free(m->root);
    g_clear_pointer(&m->nodes, g_hash_table_unref);
    g_clear_pointer(&m->ids, g_hash_table_unref);
    g_hash_table_unref(m->changed_parents);
    g_object_unref(m->menu);
    g_free(m);
}

GVariant *ts_dbus_menu_get_layout(TsDbusMenu *m, guint *revision)
{
    ensure_current(m);
    if (revision != NULL)
        *revision = m->revision;
    return g_variant_ref_sink(node_layout(m->root, -1, NULL));
}

static Node *find(TsDbusMenu *m, gint32 id)
{
    return g_hash_table_lookup(m->nodes, GINT_TO_POINTER(id));
}

gboolean ts_dbus_menu_click(TsDbusMenu *m, gint32 id)
{
    const GVariantType *parameter_type = NULL;
    gboolean enabled = FALSE;
    Node *node;

    /* Not when clicked by code a model runs as a rebuild reads it: the menu can't be current then. */
    if (!ensure_current(m))
        return FALSE;
    node = find(m, id);
    if (node == NULL)
        return FALSE;
    if (m->click_func != NULL)
        m->click_func(m->click_data);
    if (has_toggle(node)) {
        /* Its state goes out again, whatever the action makes of the click. */
        m->resend_toggles = TRUE;
        changed(m);
    }
    /* As the action may have changed since the tray showed the item. */
    if (node->group != NULL &&
        g_action_group_query_action(node->group, node->action, &enabled, &parameter_type, NULL,
                                    NULL, NULL) &&
        enabled && takes(parameter_type, node->target))
        g_action_group_activate_action(node->group, node->action, node->target);
    return TRUE;
}

void ts_dbus_menu_set_click_func(TsDbusMenu *m, void (*func)(gpointer data), gpointer data)
{
    m->click_func = func;
    m->click_data = data;
}

/* A tray read node's items, down to depth (-1: all): AboutToShow needn't say
 * they changed. GNOME's tray reads the whole menu again when it does, and puts
 * a new, closed submenu in place of each, so the one opening would close. */
static void forget_changes_read(TsDbusMenu *m, const Node *node, int depth)
{
    if (depth == 0)
        return;
    g_hash_table_remove(m->changed_parents, GINT_TO_POINTER(node->id));
    for (guint i = 0; node->children != NULL && i < node->children->len; i++)
        forget_changes_read(m, node->children->pdata[i], depth > 0 ? depth - 1 : -1);
}

static void return_unknown_item(GDBusMethodInvocation *invocation, gint32 id)
{
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                          "There's no menu item %d", (int)id);
}

/* A group call naming items none of which exist fails, as the specification asks. */
static void return_unknown_items(GDBusMethodInvocation *invocation)
{
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                          "None of these menu items exist");
}

static void get_group_properties(TsDbusMenu *m, GVariant *parameters,
                                 GDBusMethodInvocation *invocation)
{
    GVariantBuilder result;
    GVariantIter *ids;
    const char **names;
    gint32 id;

    g_variant_get(parameters, "(ai^a&s)", &ids, &names);
    g_variant_builder_init(&result, G_VARIANT_TYPE("a(ia{sv})"));
    if (g_variant_iter_n_children(ids) == 0) {
        /* None named: all of them. */
        GHashTableIter all;
        gpointer value;

        g_hash_table_iter_init(&all, m->nodes);
        while (g_hash_table_iter_next(&all, NULL, &value))
            g_variant_builder_add(&result, "(i@a{sv})", ((Node *)value)->id,
                                  node_props(value, names));
    }
    while (g_variant_iter_next(ids, "i", &id)) {
        Node *node = find(m, id);

        if (node != NULL)
            g_variant_builder_add(&result, "(i@a{sv})", id, node_props(node, names));
    }
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(a(ia{sv}))", &result));
    g_variant_iter_free(ids);
    g_free(names);
}

static void on_method_call(GDBusConnection *connection, const char *sender,
                           const char *object_path, const char *interface_name,
                           const char *method_name, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer data)
{
    TsDbusMenu *m = data;
    const char *event, *name;
    gint32 id, depth;

    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    ensure_current(m);
    if (strcmp(method_name, "GetLayout") == 0) {
        const char **names;
        Node *node;

        g_variant_get(parameters, "(ii^a&s)", &id, &depth, &names);
        node = find(m, id);
        if (node != NULL) {
            g_dbus_method_invocation_return_value(
                invocation, g_variant_new("(u@(ia{sv}av))", m->revision,
                                          node_layout(node, depth, names)));
            forget_changes_read(m, node, depth);
        } else {
            return_unknown_item(invocation, id);
        }
        g_free(names);
    } else if (strcmp(method_name, "GetGroupProperties") == 0) {
        get_group_properties(m, parameters, invocation);
    } else if (strcmp(method_name, "GetProperty") == 0) {
        Node *node;
        GVariant *value = NULL;

        g_variant_get(parameters, "(i&s)", &id, &name);
        node = find(m, id);
        if (node != NULL)
            value = g_variant_lookup_value(node->props, name, NULL);
        if (value != NULL)
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(v)", value));
        else if (node != NULL)
            g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR,
                                                  G_DBUS_ERROR_INVALID_ARGS,
                                                  "Menu item %d has no property %s", (int)id,
                                                  name);
        else
            return_unknown_item(invocation, id);
        if (value != NULL)
            g_variant_unref(value);
    } else if (strcmp(method_name, "Event") == 0) {
        g_variant_get(parameters, "(i&svu)", &id, &event, NULL, NULL);
        if (find(m, id) == NULL) {
            return_unknown_item(invocation, id);
            return;
        }
        if (strcmp(event, "clicked") == 0)
            ts_dbus_menu_click(m, id);
        g_dbus_method_invocation_return_value(invocation, NULL);
    } else if (strcmp(method_name, "EventGroup") == 0) {
        GVariantBuilder errors;
        GVariantIter *events;
        gsize n, unknown = 0;

        g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
        g_variant_get(parameters, "(a(isvu))", &events);
        n = g_variant_iter_n_children(events);
        while (g_variant_iter_next(events, "(i&svu)", &id, &event, NULL, NULL)) {
            if (find(m, id) == NULL) {
                g_variant_builder_add(&errors, "i", id);
                unknown++;
            } else if (strcmp(event, "clicked") == 0) {
                ts_dbus_menu_click(m, id);
            }
        }
        g_variant_iter_free(events);
        if (n > 0 && unknown == n) {
            g_variant_builder_clear(&errors);
            return_unknown_items(invocation);
        } else {
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(ai)", &errors));
        }
    } else if (strcmp(method_name, "AboutToShow") == 0) {
        /* Whether the item's items changed since a tray last read them, or it
         * was last asked, as KDE's reads a submenu again as it opens only then. */
        g_variant_get(parameters, "(i)", &id);
        if (find(m, id) != NULL)
            g_dbus_method_invocation_return_value(
                invocation,
                g_variant_new("(b)", g_hash_table_remove(m->changed_parents, GINT_TO_POINTER(id))));
        else
            return_unknown_item(invocation, id);
    } else if (strcmp(method_name, "AboutToShowGroup") == 0) {
        GVariantBuilder updates, errors;
        GVariantIter *ids;
        gsize n, unknown = 0;

        g_variant_builder_init(&updates, G_VARIANT_TYPE("ai"));
        g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
        g_variant_get(parameters, "(ai)", &ids);
        n = g_variant_iter_n_children(ids);
        while (g_variant_iter_next(ids, "i", &id)) {
            if (find(m, id) == NULL) {
                g_variant_builder_add(&errors, "i", id);
                unknown++;
            } else if (g_hash_table_remove(m->changed_parents, GINT_TO_POINTER(id))) {
                g_variant_builder_add(&updates, "i", id);
            }
        }
        g_variant_iter_free(ids);
        if (n > 0 && unknown == n) {
            g_variant_builder_clear(&updates);
            g_variant_builder_clear(&errors);
            return_unknown_items(invocation);
        } else {
            g_dbus_method_invocation_return_value(invocation,
                                                  g_variant_new("(aiai)", &updates, &errors));
        }
    } else {
        g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR,
                                              G_DBUS_ERROR_UNKNOWN_METHOD, "No method %s",
                                              method_name);
    }
}

static GVariant *on_get_property(GDBusConnection *connection, const char *sender,
                                 const char *object_path, const char *interface_name,
                                 const char *property_name, GError **error, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    (void)data;
    if (strcmp(property_name, "Version") == 0)
        return g_variant_new_uint32(3);
    if (strcmp(property_name, "TextDirection") == 0)
        return g_variant_new_string("ltr");
    if (strcmp(property_name, "Status") == 0)
        return g_variant_new_string("normal");
    if (strcmp(property_name, "IconThemePath") == 0)
        return g_variant_new_strv(NULL, 0);
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "No property %s",
                property_name);
    return NULL;
}

gboolean ts_dbus_menu_export(TsDbusMenu *m, GDBusConnection *connection, const char *path,
                             GError **error)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, on_get_property, NULL, {0}};
    GDBusNodeInfo *info;

    if (m->registration != 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The menu is already exported at %s",
                    m->path);
        return FALSE;
    }
    info = g_dbus_node_info_new_for_xml(introspection_xml, error);
    if (info == NULL)
        return FALSE;
    m->registration = g_dbus_connection_register_object(connection, path, info->interfaces[0],
                                                        &vtable, m, NULL, error);
    g_dbus_node_info_unref(info);
    if (m->registration == 0)
        return FALSE;
    m->connection = g_object_ref(connection);
    m->path = g_strdup(path);
    return TRUE;
}
