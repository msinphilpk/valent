// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#define G_LOG_DOMAIN "valent-statusnotifier-item"

#include "config.h"

#include <gio/gio.h>
#include <glib/gi18n.h>
#include <valent.h>

#include "valent-statusnotifier-item.h"

#define SNI_OBJECT_PATH        "/StatusNotifierItem"
#define SNI_INTERFACE_NAME     "org.kde.StatusNotifierItem"
#define WATCHER_BUS_NAME       "org.kde.StatusNotifierWatcher"
#define WATCHER_OBJECT_PATH    "/StatusNotifierWatcher"
#define WATCHER_INTERFACE_NAME "org.kde.StatusNotifierWatcher"

#define DBUSMENU_OBJECT_PATH    "/MenuBar"
#define DBUSMENU_INTERFACE_NAME "com.canonical.dbusmenu"

#define TRAY_ICON_NAME          "io.github.msinphilpk.ValentMS-symbolic"

static const char sni_introspection_xml[] =
  "<node>"
  "  <interface name='org.kde.StatusNotifierItem'>"
  "    <property name='Category' type='s' access='read'/>"
  "    <property name='Id' type='s' access='read'/>"
  "    <property name='Title' type='s' access='read'/>"
  "    <property name='Status' type='s' access='read'/>"
  "    <property name='WindowId' type='i' access='read'/>"
  "    <property name='IconName' type='s' access='read'/>"
  "    <property name='IconPixmap' type='a(iiay)' access='read'/>"
  "    <property name='IconThemePath' type='s' access='read'/>"
  "    <property name='OverlayIconName' type='s' access='read'/>"
  "    <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
  "    <property name='AttentionIconName' type='s' access='read'/>"
  "    <property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
  "    <property name='AttentionMovieName' type='s' access='read'/>"
  "    <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
  "    <property name='ItemIsMenu' type='b' access='read'/>"
  "    <property name='Menu' type='o' access='read'/>"
  "    <method name='ContextMenu'>"
  "      <arg name='x' type='i' direction='in'/>"
  "      <arg name='y' type='i' direction='in'/>"
  "    </method>"
  "    <method name='Activate'>"
  "      <arg name='x' type='i' direction='in'/>"
  "      <arg name='y' type='i' direction='in'/>"
  "    </method>"
  "    <method name='SecondaryActivate'>"
  "      <arg name='x' type='i' direction='in'/>"
  "      <arg name='y' type='i' direction='in'/>"
  "    </method>"
  "    <method name='Scroll'>"
  "      <arg name='delta' type='i' direction='in'/>"
  "      <arg name='orientation' type='s' direction='in'/>"
  "    </method>"
  "    <signal name='NewTitle'/>"
  "    <signal name='NewIcon'/>"
  "    <signal name='NewAttentionIcon'/>"
  "    <signal name='NewOverlayIcon'/>"
  "    <signal name='NewMenu'/>"
  "    <signal name='NewToolTip'/>"
  "    <signal name='NewStatus'>"
  "      <arg name='status' type='s'/>"
  "    </signal>"
  "  </interface>"
  "</node>";

static const char dbusmenu_introspection_xml[] =
  "<node>"
  "  <interface name='com.canonical.dbusmenu'>"
  "    <property name='Version' type='u' access='read'/>"
  "    <property name='TextDirection' type='s' access='read'/>"
  "    <property name='Status' type='s' access='read'/>"
  "    <property name='IconThemePath' type='as' access='read'/>"
  "    <method name='GetLayout'>"
  "      <arg name='parentId' type='i' direction='in'/>"
  "      <arg name='recursionDepth' type='i' direction='in'/>"
  "      <arg name='propertyNames' type='as' direction='in'/>"
  "      <arg name='revision' type='u' direction='out'/>"
  "      <arg name='layout' type='(ia{sv}av)' direction='out'/>"
  "    </method>"
  "    <method name='GetGroupProperties'>"
  "      <arg name='ids' type='ai' direction='in'/>"
  "      <arg name='propertyNames' type='as' direction='in'/>"
  "      <arg name='properties' type='a(ia{sv})' direction='out'/>"
  "    </method>"
  "    <method name='GetProperty'>"
  "      <arg name='id' type='i' direction='in'/>"
  "      <arg name='name' type='s' direction='in'/>"
  "      <arg name='value' type='v' direction='out'/>"
  "    </method>"
  "    <method name='Event'>"
  "      <arg name='id' type='i' direction='in'/>"
  "      <arg name='eventId' type='s' direction='in'/>"
  "      <arg name='data' type='v' direction='in'/>"
  "      <arg name='timestamp' type='u' direction='in'/>"
  "    </method>"
  "    <method name='EventGroup'>"
  "      <arg name='events' type='a(isvu)' direction='in'/>"
  "      <arg name='idErrors' type='ai' direction='out'/>"
  "    </method>"
  "    <method name='AboutToShow'>"
  "      <arg name='id' type='i' direction='in'/>"
  "      <arg name='needUpdate' type='b' direction='out'/>"
  "    </method>"
  "    <method name='AboutToShowGroup'>"
  "      <arg name='ids' type='ai' direction='in'/>"
  "      <arg name='updatesNeeded' type='ai' direction='out'/>"
  "      <arg name='idErrors' type='ai' direction='out'/>"
  "    </method>"
  "    <signal name='ItemsPropertiesUpdated'>"
  "      <arg name='updatedProps' type='a(ia{sv})'/>"
  "      <arg name='removedProps' type='a(ias)'/>"
  "    </signal>"
  "    <signal name='LayoutUpdated'>"
  "      <arg name='revision' type='u'/>"
  "      <arg name='parentId' type='i'/>"
  "    </signal>"
  "    <signal name='ItemActivationRequested'>"
  "      <arg name='id' type='i'/>"
  "      <arg name='timestamp' type='u'/>"
  "    </signal>"
  "  </interface>"
  "</node>";

static GDBusNodeInfo *sni_node_info = NULL;
static GDBusNodeInfo *dbusmenu_node_info = NULL;

typedef enum
{
  MENU_ACTION_NONE,
  MENU_ACTION_DEVICE,
  MENU_ACTION_APP,
} MenuActionScope;

typedef struct _MenuNode
{
  int32_t          id;
  gboolean         is_separator;
  char            *label;
  char            *icon_name;
  gboolean         enabled;
  gboolean         visible;
  MenuActionScope  scope;
  char            *device_id;
  char            *action_name;
  GVariant        *target;
  GPtrArray       *children;
} MenuNode;

struct _ValentStatusNotifierItem
{
  ValentApplicationPlugin  parent_instance;

  GDBusConnection         *connection;
  GCancellable            *cancellable;
  unsigned int             sni_export_id;
  unsigned int             menu_export_id;
  unsigned int             watcher_watch_id;

  ValentDeviceManager     *manager;
  GPtrArray               *tracked_devices;
  GPtrArray               *tracked_menus;

  char                    *status;
  char                    *tooltip_description;

  MenuNode                *root;
  GHashTable              *nodes;
  uint32_t                 revision;
  unsigned int             rebuild_idle_id;
};

G_DEFINE_FINAL_TYPE (ValentStatusNotifierItem, valent_statusnotifier_item, VALENT_TYPE_APPLICATION_PLUGIN)


/*
 * MenuNode Helpers
 */
static void
menu_node_free (gpointer data)
{
  MenuNode *node = data;

  if (node == NULL)
    return;

  g_clear_pointer (&node->children, g_ptr_array_unref);
  g_clear_pointer (&node->label, g_free);
  g_clear_pointer (&node->icon_name, g_free);
  g_clear_pointer (&node->device_id, g_free);
  g_clear_pointer (&node->action_name, g_free);
  g_clear_pointer (&node->target, g_variant_unref);
  g_free (node);
}

static MenuNode *
menu_node_new (int32_t id)
{
  MenuNode *node = g_new0 (MenuNode, 1);

  node->id = id;
  node->enabled = TRUE;
  node->visible = TRUE;
  node->children = g_ptr_array_new_with_free_func (menu_node_free);

  return node;
}

static char *
escape_dbusmenu_label (const char *text)
{
  GString *escaped;

  if (text == NULL)
    return g_strdup ("");

  escaped = g_string_sized_new (strlen (text) + 4);
  for (const char *p = text; *p != '\0'; p++)
    {
      if (*p == '_')
        g_string_append (escaped, "__");
      else
        g_string_append_c (escaped, *p);
    }

  return g_string_free (escaped, FALSE);
}

static MenuNode *
menu_node_add_separator (MenuNode   *parent,
                         GHashTable *nodes,
                         int32_t    *next_id)
{
  MenuNode *node;

  node = menu_node_new ((*next_id)++);
  node->is_separator = TRUE;
  g_ptr_array_add (parent->children, node);
  g_hash_table_insert (nodes, GINT_TO_POINTER (node->id), node);

  return node;
}

static MenuNode *
menu_node_add_item (MenuNode        *parent,
                    GHashTable      *nodes,
                    int32_t         *next_id,
                    const char      *label,
                    const char      *icon_name,
                    gboolean         enabled,
                    MenuActionScope  scope,
                    const char      *device_id,
                    const char      *action_name,
                    GVariant        *target)
{
  MenuNode *node;

  node = menu_node_new ((*next_id)++);
  node->label = escape_dbusmenu_label (label);
  node->icon_name = g_strdup (icon_name);
  node->enabled = enabled;
  node->scope = scope;
  node->device_id = g_strdup (device_id);
  node->action_name = g_strdup (action_name);
  node->target = target != NULL ? g_variant_ref (target) : NULL;

  g_ptr_array_add (parent->children, node);
  g_hash_table_insert (nodes, GINT_TO_POINTER (node->id), node);

  return node;
}

static char *
extract_menu_icon_name (GMenuModel *model,
                        int         index_)
{
  g_autoptr (GVariant) vicon = NULL;
  g_autoptr (GIcon) icon = NULL;

  vicon = g_menu_model_get_item_attribute_value (model, index_, "icon", NULL);
  if (vicon == NULL)
    return NULL;

  icon = g_icon_deserialize (vicon);
  if (G_IS_THEMED_ICON (icon))
    {
      const char * const *names = g_themed_icon_get_names (G_THEMED_ICON (icon));

      if (names != NULL && names[0] != NULL)
        return g_strdup (names[0]);
    }

  return NULL;
}

static void
valent_statusnotifier_item_rebuild_now (ValentStatusNotifierItem *self);

static void
on_device_menu_items_changed (GMenuModel               *model,
                              int                       position,
                              int                       removed,
                              int                       added,
                              ValentStatusNotifierItem *self);

static void
track_menu_model (ValentStatusNotifierItem *self,
                  GMenuModel               *model)
{
  if (model == NULL)
    return;

  for (unsigned int i = 0; i < self->tracked_menus->len; i++)
    {
      if (g_ptr_array_index (self->tracked_menus, i) == model)
        return;
    }

  g_ptr_array_add (self->tracked_menus, g_object_ref (model));
  g_signal_connect_object (model,
                           "items-changed",
                           G_CALLBACK (on_device_menu_items_changed),
                           self,
                           G_CONNECT_DEFAULT);
}

static void
populate_from_device_menu (ValentStatusNotifierItem *self,
                           ValentDevice             *device,
                           GMenuModel               *model,
                           MenuNode                 *parent,
                           GHashTable               *nodes,
                           int32_t                  *next_id)
{
  GActionGroup *action_group = G_ACTION_GROUP (device);
  const char *device_id = valent_device_get_id (device);
  int n_items;

  track_menu_model (self, model);
  n_items = g_menu_model_get_n_items (model);

  for (int i = 0; i < n_items; i++)
    {
      g_autoptr (GMenuModel) section = NULL;
      g_autoptr (GMenuModel) submenu = NULL;
      g_autofree char *label = NULL;
      g_autofree char *raw_action = NULL;
      g_autofree char *stripped_action = NULL;
      g_autofree char *hidden_when = NULL;
      g_autofree char *icon_name = NULL;
      g_autoptr (GVariant) target = NULL;
      gboolean enabled = TRUE;
      MenuNode *node;

      section = g_menu_model_get_item_link (model, i, G_MENU_LINK_SECTION);
      if (section != NULL)
        {
          unsigned int before = parent->children->len;

          if (before > 0)
            {
              MenuNode *last = g_ptr_array_index (parent->children, before - 1);

              if (!last->is_separator)
                menu_node_add_separator (parent, nodes, next_id);
            }

          populate_from_device_menu (self, device, section, parent, nodes, next_id);

          if (parent->children->len > before)
            {
              MenuNode *last = g_ptr_array_index (parent->children, parent->children->len - 1);

              if (last->is_separator)
                {
                  g_hash_table_remove (nodes, GINT_TO_POINTER (last->id));
                  g_ptr_array_remove_index (parent->children, parent->children->len - 1);
                }
            }

          continue;
        }

      if (!g_menu_model_get_item_attribute (model, i, "label", "s", &label))
        continue;

      if (g_menu_model_get_item_attribute (model, i, "action", "s", &raw_action))
        {
          const char *action_name = raw_action;

          target = g_menu_model_get_item_attribute_value (model, i, "target", NULL);
          if (target == NULL && strstr (raw_action, "::") != NULL)
            {
              g_autofree char *parsed_name = NULL;
              g_autoptr (GVariant) parsed_target = NULL;

              if (g_action_parse_detailed_name (raw_action, &parsed_name, &parsed_target, NULL))
                {
                  g_set_str (&raw_action, parsed_name);
                  target = g_steal_pointer (&parsed_target);
                  action_name = raw_action;
                }
            }

          if (g_str_has_prefix (action_name, "device."))
            action_name += strlen ("device.");

          stripped_action = g_strdup (action_name);
          enabled = g_action_group_get_action_enabled (action_group, stripped_action);
        }

      if (g_menu_model_get_item_attribute (model, i, "hidden-when", "s", &hidden_when) &&
          g_strcmp0 (hidden_when, "action-disabled") == 0 &&
          !enabled)
        continue;

      icon_name = extract_menu_icon_name (model, i);
      submenu = g_menu_model_get_item_link (model, i, G_MENU_LINK_SUBMENU);

      if (submenu != NULL)
        {
          node = menu_node_add_item (parent,
                                     nodes,
                                     next_id,
                                     label,
                                     icon_name,
                                     enabled,
                                     MENU_ACTION_NONE,
                                     NULL,
                                     NULL,
                                     NULL);
          populate_from_device_menu (self, device, submenu, node, nodes, next_id);

          if (node->children->len == 0)
            {
              g_hash_table_remove (nodes, GINT_TO_POINTER (node->id));
              g_ptr_array_remove_index (parent->children, parent->children->len - 1);
            }
        }
      else
        {
          menu_node_add_item (parent,
                              nodes,
                              next_id,
                              label,
                              icon_name,
                              enabled,
                              stripped_action != NULL ? MENU_ACTION_DEVICE : MENU_ACTION_NONE,
                              device_id,
                              stripped_action,
                              target);
        }
    }
}

static gboolean
device_get_battery_info (ValentDevice *device,
                         double       *percentage,
                         gboolean     *charging)
{
  GActionGroup *action_group = G_ACTION_GROUP (device);
  g_autoptr (GVariant) state = NULL;
  gboolean is_present = FALSE;

  if (!g_action_group_get_action_enabled (action_group, "battery.state"))
    return FALSE;

  state = g_action_group_get_action_state (action_group, "battery.state");
  if (state == NULL)
    return FALSE;

  if (!g_variant_lookup (state, "is-present", "b", &is_present) || !is_present)
    return FALSE;

  if (!g_variant_lookup (state, "percentage", "d", percentage))
    return FALSE;

  if (!g_variant_lookup (state, "charging", "b", charging))
    *charging = FALSE;

  return TRUE;
}

static char *
format_device_label (ValentDevice *device)
{
  const char *name = valent_device_get_name (device);
  ValentDeviceState state = valent_device_get_state (device);
  gboolean connected = (state & VALENT_DEVICE_STATE_CONNECTED) != 0;
  gboolean paired = (state & VALENT_DEVICE_STATE_PAIRED) != 0;
  double percentage = 0.0;
  gboolean charging = FALSE;

  if ((state & VALENT_DEVICE_STATE_PAIR_INCOMING) != 0)
    return g_strdup_printf (_("%s (Pair Request)"), name);

  if (!connected)
    return g_strdup_printf (_("%s (Disconnected)"), name);

  if (!paired)
    return g_strdup_printf (_("%s (Unpaired)"), name);

  if (device_get_battery_info (device, &percentage, &charging))
    {
      if (charging)
        return g_strdup_printf (_("%s (%.0f%%, Charging)"), name, percentage);

      return g_strdup_printf (_("%s (%.0f%%)"), name, percentage);
    }

  return g_strdup (name);
}

static void
add_device_submenu (ValentStatusNotifierItem *self,
                    ValentDevice             *device,
                    MenuNode                 *root,
                    GHashTable               *nodes,
                    int32_t                  *next_id)
{
  ValentDeviceState state = valent_device_get_state (device);
  const char *device_id = valent_device_get_id (device);
  const char *icon_name = valent_device_get_icon_name (device);
  gboolean connected = (state & VALENT_DEVICE_STATE_CONNECTED) != 0;
  gboolean paired = (state & VALENT_DEVICE_STATE_PAIRED) != 0;
  gboolean pair_incoming = (state & VALENT_DEVICE_STATE_PAIR_INCOMING) != 0;
  g_autofree char *label = NULL;
  GApplication *app = g_application_get_default ();
  MenuNode *device_node;

  label = format_device_label (device);
  device_node = menu_node_add_item (root,
                                    nodes,
                                    next_id,
                                    label,
                                    icon_name,
                                    TRUE,
                                    MENU_ACTION_NONE,
                                    NULL,
                                    NULL,
                                    NULL);

  if (pair_incoming)
    {
      menu_node_add_item (device_node, nodes, next_id,
                          _("Accept"), "object-select-symbolic", TRUE,
                          MENU_ACTION_DEVICE, device_id, "pair", NULL);
      menu_node_add_item (device_node, nodes, next_id,
                          _("Reject"), "window-close-symbolic", TRUE,
                          MENU_ACTION_DEVICE, device_id, "unpair", NULL);
    }
  else if (connected && paired)
    {
      GMenuModel *device_menu = valent_device_get_menu (device);

      populate_from_device_menu (self, device, device_menu, device_node, nodes, next_id);

      if (device_node->children->len > 0)
        menu_node_add_separator (device_node, nodes, next_id);
    }
  else if (connected && !paired)
    {
      gboolean pair_outgoing = (state & VALENT_DEVICE_STATE_PAIR_OUTGOING) != 0;

      menu_node_add_item (device_node, nodes, next_id,
                          pair_outgoing ? _("Pairing…") : _("Pair"),
                          "channel-secure-symbolic",
                          !pair_outgoing,
                          MENU_ACTION_DEVICE, device_id, "pair", NULL);
    }

  if (app != NULL &&
      g_application_get_is_registered (app) &&
      g_action_group_has_action (G_ACTION_GROUP (app), "window"))
    {
      g_autoptr (GVariant) target = g_variant_ref_sink (g_variant_new_string (device_id));

      menu_node_add_item (device_node, nodes, next_id,
                          _("Open Device"), "go-next-symbolic", TRUE,
                          MENU_ACTION_APP, NULL, "window", target);
    }
}

static void
add_app_menu_items (MenuNode   *root,
                    GHashTable *nodes,
                    int32_t    *next_id)
{
  GApplication *app = g_application_get_default ();
  GActionGroup *actions;
  static const struct {
    const char *action;
    const char *label;
    const char *icon_name;
  } quick_actions[] = {
    { "share-dialog",    N_("Send Files"),     "document-send-symbolic" },
    { "messages-window", N_("Messages"),       "mail-unread-symbolic" },
    { "media-window",    N_("Media Controls"), "multimedia-player-symbolic" },
    { "input-remote",    N_("Remote Input"),   "input-mouse-symbolic" },
  };

  if (app == NULL || !g_application_get_is_registered (app))
    return;

  actions = G_ACTION_GROUP (app);

  if (g_action_group_has_action (actions, "window"))
    {
      g_autoptr (GVariant) target = g_variant_ref_sink (g_variant_new_string ("main"));

      menu_node_add_item (root, nodes, next_id,
                          _("Open Valent"), TRAY_ICON_NAME, TRUE,
                          MENU_ACTION_APP, NULL, "window", target);
    }

  for (size_t i = 0; i < G_N_ELEMENTS (quick_actions); i++)
    {
      if (g_action_group_has_action (actions, quick_actions[i].action))
        {
          menu_node_add_item (root, nodes, next_id,
                              _(quick_actions[i].label),
                              quick_actions[i].icon_name,
                              g_action_group_get_action_enabled (actions, quick_actions[i].action),
                              MENU_ACTION_APP, NULL, quick_actions[i].action, NULL);
        }
    }

  if (g_action_group_has_action (actions, "quit"))
    {
      menu_node_add_separator (root, nodes, next_id);
      menu_node_add_item (root, nodes, next_id,
                          _("Quit"), "application-exit-symbolic", TRUE,
                          MENU_ACTION_APP, NULL, "quit", NULL);
    }
}

static void
disconnect_tracked_menus (ValentStatusNotifierItem *self)
{
  for (unsigned int i = 0; i < self->tracked_menus->len; i++)
    {
      GMenuModel *model = g_ptr_array_index (self->tracked_menus, i);

      g_signal_handlers_disconnect_by_data (model, self);
    }

  g_ptr_array_set_size (self->tracked_menus, 0);
}

static void
update_status_and_tooltip (ValentStatusNotifierItem *self)
{
  const char *new_status = "Active";
  g_autofree char *new_tooltip = NULL;
  unsigned int n_devices = 0;
  unsigned int n_connected = 0;
  unsigned int n_pair_incoming = 0;
  ValentDevice *single_connected = NULL;
  ValentDevice *single_pair_request = NULL;

  if (self->manager != NULL)
    n_devices = g_list_model_get_n_items (G_LIST_MODEL (self->manager));

  for (unsigned int i = 0; i < n_devices; i++)
    {
      g_autoptr (ValentDevice) device = g_list_model_get_item (G_LIST_MODEL (self->manager), i);
      ValentDeviceState state = valent_device_get_state (device);

      if ((state & VALENT_DEVICE_STATE_PAIR_INCOMING) != 0)
        {
          n_pair_incoming++;
          single_pair_request = device;
        }
      else if ((state & (VALENT_DEVICE_STATE_CONNECTED | VALENT_DEVICE_STATE_PAIRED)) ==
               (VALENT_DEVICE_STATE_CONNECTED | VALENT_DEVICE_STATE_PAIRED))
        {
          n_connected++;
          single_connected = device;
        }
    }

  if (n_pair_incoming > 0)
    {
      new_status = "NeedsAttention";
      if (n_pair_incoming == 1)
        new_tooltip = g_strdup_printf (_("Pair request from %s"),
                                       valent_device_get_name (single_pair_request));
      else
        new_tooltip = g_strdup_printf (g_dngettext (GETTEXT_PACKAGE,
                                                    "%u pair request",
                                                    "%u pair requests",
                                                    n_pair_incoming),
                                       n_pair_incoming);
    }
  else if (n_connected == 0)
    {
      new_tooltip = g_strdup (_("No devices connected"));
    }
  else if (n_connected == 1)
    {
      double percentage = 0.0;
      gboolean charging = FALSE;

      if (device_get_battery_info (single_connected, &percentage, &charging))
        {
          if (charging)
            new_tooltip = g_strdup_printf (_("%s (%.0f%%, Charging)"),
                                           valent_device_get_name (single_connected),
                                           percentage);
          else
            new_tooltip = g_strdup_printf (_("%s (%.0f%%)"),
                                           valent_device_get_name (single_connected),
                                           percentage);
        }
      else
        {
          new_tooltip = g_strdup (valent_device_get_name (single_connected));
        }
    }
  else
    {
      new_tooltip = g_strdup_printf (g_dngettext (GETTEXT_PACKAGE,
                                                  "%u device connected",
                                                  "%u devices connected",
                                                  n_connected),
                                     n_connected);
    }

  if (g_set_str (&self->status, new_status) &&
      self->connection != NULL && self->sni_export_id != 0)
    {
      g_dbus_connection_emit_signal (self->connection,
                                     NULL,
                                     SNI_OBJECT_PATH,
                                     SNI_INTERFACE_NAME,
                                     "NewStatus",
                                     g_variant_new ("(s)", self->status),
                                     NULL);
    }

  if (g_set_str (&self->tooltip_description, new_tooltip) &&
      self->connection != NULL && self->sni_export_id != 0)
    {
      g_dbus_connection_emit_signal (self->connection,
                                     NULL,
                                     SNI_OBJECT_PATH,
                                     SNI_INTERFACE_NAME,
                                     "NewToolTip",
                                     NULL,
                                     NULL);
    }
}

static void
valent_statusnotifier_item_rebuild_now (ValentStatusNotifierItem *self)
{
  MenuNode *new_root;
  GHashTable *new_nodes;
  int32_t next_id = 1;
  unsigned int n_devices = 0;

  g_clear_handle_id (&self->rebuild_idle_id, g_source_remove);

  disconnect_tracked_menus (self);

  new_root = menu_node_new (0);
  new_nodes = g_hash_table_new (NULL, NULL);
  g_hash_table_insert (new_nodes, GINT_TO_POINTER (0), new_root);

  if (self->manager != NULL)
    n_devices = g_list_model_get_n_items (G_LIST_MODEL (self->manager));

  if (n_devices == 0)
    {
      menu_node_add_item (new_root, new_nodes, &next_id,
                          _("No Devices"), NULL, FALSE,
                          MENU_ACTION_NONE, NULL, NULL, NULL);
    }
  else
    {
      for (unsigned int i = 0; i < n_devices; i++)
        {
          g_autoptr (ValentDevice) device = g_list_model_get_item (G_LIST_MODEL (self->manager), i);

          add_device_submenu (self, device, new_root, new_nodes, &next_id);
        }
    }

  menu_node_add_separator (new_root, new_nodes, &next_id);
  add_app_menu_items (new_root, new_nodes, &next_id);

  g_clear_pointer (&self->nodes, g_hash_table_unref);
  g_clear_pointer (&self->root, menu_node_free);
  self->nodes = new_nodes;
  self->root = new_root;
  self->revision++;

  update_status_and_tooltip (self);

  if (self->connection != NULL && self->menu_export_id != 0)
    {
      g_dbus_connection_emit_signal (self->connection,
                                     NULL,
                                     DBUSMENU_OBJECT_PATH,
                                     DBUSMENU_INTERFACE_NAME,
                                     "LayoutUpdated",
                                     g_variant_new ("(ui)", self->revision, 0),
                                     NULL);
    }
}

static void
rebuild_idle_cb (gpointer user_data)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (user_data);

  self->rebuild_idle_id = 0;
  valent_statusnotifier_item_rebuild_now (self);
}

static void
schedule_rebuild (ValentStatusNotifierItem *self)
{
  if (self->rebuild_idle_id == 0)
    self->rebuild_idle_id = g_idle_add_once (rebuild_idle_cb, self);
}

/*
 * Device Manager Tracking
 */
static void
on_device_changed (ValentDevice             *device,
                   GParamSpec               *pspec,
                   ValentStatusNotifierItem *self)
{
  schedule_rebuild (self);
}

static void
on_device_action_changed (GActionGroup             *action_group,
                          const char               *action_name,
                          gpointer                  arg1,
                          ValentStatusNotifierItem *self)
{
  schedule_rebuild (self);
}

static void
on_device_action_enabled_changed (GActionGroup             *action_group,
                                  const char               *action_name,
                                  gboolean                  enabled,
                                  ValentStatusNotifierItem *self)
{
  schedule_rebuild (self);
}

static void
on_device_action_state_changed (GActionGroup             *action_group,
                                const char               *action_name,
                                GVariant                 *value,
                                ValentStatusNotifierItem *self)
{
  if (g_strcmp0 (action_name, "battery.state") == 0)
    schedule_rebuild (self);
}

static void
on_device_menu_items_changed (GMenuModel               *model,
                              int                       position,
                              int                       removed,
                              int                       added,
                              ValentStatusNotifierItem *self)
{
  schedule_rebuild (self);
}

static void
track_device (ValentStatusNotifierItem *self,
              ValentDevice             *device)
{
  g_ptr_array_add (self->tracked_devices, g_object_ref (device));

  g_signal_connect_object (device,
                           "notify::state",
                           G_CALLBACK (on_device_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "notify::name",
                           G_CALLBACK (on_device_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "notify::icon-name",
                           G_CALLBACK (on_device_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "action-added",
                           G_CALLBACK (on_device_action_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "action-removed",
                           G_CALLBACK (on_device_action_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "action-enabled-changed",
                           G_CALLBACK (on_device_action_enabled_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device,
                           "action-state-changed",
                           G_CALLBACK (on_device_action_state_changed),
                           self,
                           G_CONNECT_DEFAULT);
}

static void
untrack_device (ValentStatusNotifierItem *self,
                ValentDevice             *device)
{
  g_signal_handlers_disconnect_by_data (device, self);
  g_ptr_array_remove (self->tracked_devices, device);
}

static void
on_devices_changed (GListModel               *list,
                    unsigned int              position,
                    unsigned int              removed,
                    unsigned int              added,
                    ValentStatusNotifierItem *self)
{
  g_autoptr (GPtrArray) current = g_ptr_array_new_with_free_func (g_object_unref);
  unsigned int n_items = g_list_model_get_n_items (list);

  for (unsigned int i = 0; i < n_items; i++)
    g_ptr_array_add (current, g_list_model_get_item (list, i));

  for (unsigned int i = self->tracked_devices->len; i > 0; i--)
    {
      ValentDevice *device = g_ptr_array_index (self->tracked_devices, i - 1);

      if (!g_ptr_array_find (current, device, NULL))
        untrack_device (self, device);
    }

  for (unsigned int i = 0; i < current->len; i++)
    {
      ValentDevice *device = g_ptr_array_index (current, i);

      if (!g_ptr_array_find (self->tracked_devices, device, NULL))
        track_device (self, device);
    }

  schedule_rebuild (self);
}

static void
attach_manager (ValentStatusNotifierItem *self,
                ValentDeviceManager      *manager)
{
  unsigned int n_devices;

  if (self->manager == manager)
    return;

  if (self->manager != NULL)
    {
      g_signal_handlers_disconnect_by_data (self->manager, self);
      for (unsigned int i = self->tracked_devices->len; i > 0; i--)
        untrack_device (self, g_ptr_array_index (self->tracked_devices, i - 1));
      g_clear_object (&self->manager);
    }

  if (manager == NULL)
    return;

  self->manager = g_object_ref (manager);
  g_signal_connect_object (self->manager,
                           "items-changed",
                           G_CALLBACK (on_devices_changed),
                           self,
                           G_CONNECT_DEFAULT);

  n_devices = g_list_model_get_n_items (G_LIST_MODEL (self->manager));
  for (unsigned int i = 0; i < n_devices; i++)
    {
      g_autoptr (ValentDevice) device = g_list_model_get_item (G_LIST_MODEL (self->manager), i);

      track_device (self, device);
    }

  valent_statusnotifier_item_rebuild_now (self);
}

static void
detach_manager (ValentStatusNotifierItem *self)
{
  disconnect_tracked_menus (self);
  g_clear_handle_id (&self->rebuild_idle_id, g_source_remove);

  for (unsigned int i = self->tracked_devices->len; i > 0; i--)
    untrack_device (self, g_ptr_array_index (self->tracked_devices, i - 1));

  if (self->manager != NULL)
    {
      g_signal_handlers_disconnect_by_data (self->manager, self);
      g_clear_object (&self->manager);
    }
}

/*
 * com.canonical.dbusmenu D-Bus Interface
 */
static gboolean
want_menu_property (const char * const *property_names,
                    const char         *name)
{
  if (property_names == NULL || property_names[0] == NULL)
    return TRUE;

  return g_strv_contains (property_names, name);
}

static GVariant *
menu_node_properties_variant (MenuNode           *node,
                              const char * const *property_names)
{
  GVariantBuilder props;

  g_variant_builder_init (&props, G_VARIANT_TYPE ("a{sv}"));

  if (node->id == 0)
    {
      if (node->children->len > 0 && want_menu_property (property_names, "children-display"))
        g_variant_builder_add (&props, "{sv}", "children-display", g_variant_new_string ("submenu"));
    }
  else if (node->is_separator)
    {
      if (want_menu_property (property_names, "type"))
        g_variant_builder_add (&props, "{sv}", "type", g_variant_new_string ("separator"));
      if (want_menu_property (property_names, "visible"))
        g_variant_builder_add (&props, "{sv}", "visible", g_variant_new_boolean (TRUE));
    }
  else
    {
      if (want_menu_property (property_names, "label"))
        g_variant_builder_add (&props, "{sv}", "label", g_variant_new_string (node->label));
      if (want_menu_property (property_names, "enabled"))
        g_variant_builder_add (&props, "{sv}", "enabled", g_variant_new_boolean (node->enabled));
      if (want_menu_property (property_names, "visible"))
        g_variant_builder_add (&props, "{sv}", "visible", g_variant_new_boolean (node->visible));
      if (node->icon_name != NULL && want_menu_property (property_names, "icon-name"))
        g_variant_builder_add (&props, "{sv}", "icon-name", g_variant_new_string (node->icon_name));
      if (node->children->len > 0 && want_menu_property (property_names, "children-display"))
        g_variant_builder_add (&props, "{sv}", "children-display", g_variant_new_string ("submenu"));
    }

  return g_variant_builder_end (&props);
}

static GVariant *
menu_node_to_layout_variant (MenuNode           *node,
                             int32_t             recursion_depth,
                             const char * const *property_names)
{
  GVariantBuilder children;

  g_variant_builder_init (&children, G_VARIANT_TYPE ("av"));

  if (recursion_depth != 0)
    {
      int32_t next_depth = recursion_depth < 0 ? -1 : (recursion_depth - 1);

      for (unsigned int i = 0; i < node->children->len; i++)
        {
          MenuNode *child = g_ptr_array_index (node->children, i);

          g_variant_builder_add (&children, "v",
                                 menu_node_to_layout_variant (child, next_depth, property_names));
        }
    }

  return g_variant_new ("(i@a{sv}@av)",
                        node->id,
                        menu_node_properties_variant (node, property_names),
                        g_variant_builder_end (&children));
}

static GVariant *
menu_node_single_property_variant (MenuNode   *node,
                                   const char *name)
{
  if (node->id == 0)
    {
      if (g_strcmp0 (name, "children-display") == 0 && node->children->len > 0)
        return g_variant_new_string ("submenu");
      return NULL;
    }

  if (node->is_separator)
    {
      if (g_strcmp0 (name, "type") == 0)
        return g_variant_new_string ("separator");
      if (g_strcmp0 (name, "visible") == 0)
        return g_variant_new_boolean (TRUE);
      return NULL;
    }

  if (g_strcmp0 (name, "label") == 0)
    return g_variant_new_string (node->label);
  if (g_strcmp0 (name, "enabled") == 0)
    return g_variant_new_boolean (node->enabled);
  if (g_strcmp0 (name, "visible") == 0)
    return g_variant_new_boolean (node->visible);
  if (g_strcmp0 (name, "icon-name") == 0 && node->icon_name != NULL)
    return g_variant_new_string (node->icon_name);
  if (g_strcmp0 (name, "children-display") == 0 && node->children->len > 0)
    return g_variant_new_string ("submenu");

  return NULL;
}

static ValentDevice *
find_device_by_id (ValentStatusNotifierItem *self,
                   const char               *device_id)
{
  if (self->manager == NULL || device_id == NULL)
    return NULL;

  for (unsigned int i = 0; i < self->tracked_devices->len; i++)
    {
      ValentDevice *device = g_ptr_array_index (self->tracked_devices, i);

      if (g_strcmp0 (valent_device_get_id (device), device_id) == 0)
        return device;
    }

  return NULL;
}

static gboolean
activate_menu_node (ValentStatusNotifierItem *self,
                    MenuNode                 *node)
{
  if (node == NULL || node->is_separator || !node->enabled)
    return FALSE;

  if (node->scope == MENU_ACTION_DEVICE && node->action_name != NULL)
    {
      ValentDevice *device = find_device_by_id (self, node->device_id);

      if (device == NULL)
        return FALSE;

      g_action_group_activate_action (G_ACTION_GROUP (device),
                                      node->action_name,
                                      node->target);
      return TRUE;
    }

  if (node->scope == MENU_ACTION_APP && node->action_name != NULL)
    {
      GApplication *app = g_application_get_default ();

      if (app == NULL || !g_application_get_is_registered (app))
        return FALSE;

      g_action_group_activate_action (G_ACTION_GROUP (app),
                                      node->action_name,
                                      node->target);
      return TRUE;
    }

  return FALSE;
}

static void
dbusmenu_method_call (GDBusConnection       *connection,
                      const char            *sender,
                      const char            *object_path,
                      const char            *interface_name,
                      const char            *method_name,
                      GVariant              *parameters,
                      GDBusMethodInvocation *invocation,
                      gpointer               user_data)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (user_data);

  if (self->rebuild_idle_id != 0)
    valent_statusnotifier_item_rebuild_now (self);

  if (g_strcmp0 (method_name, "GetLayout") == 0)
    {
      int32_t parent_id = 0;
      int32_t recursion_depth = -1;
      g_autofree const char **property_names = NULL;
      MenuNode *node;

      g_variant_get (parameters, "(ii^a&s)", &parent_id, &recursion_depth, &property_names);
      node = g_hash_table_lookup (self->nodes, GINT_TO_POINTER (parent_id));
      if (node == NULL)
        {
          g_dbus_method_invocation_return_error (invocation,
                                                 G_DBUS_ERROR,
                                                 G_DBUS_ERROR_INVALID_ARGS,
                                                 "Unknown menu item %d",
                                                 parent_id);
          return;
        }

      g_dbus_method_invocation_return_value (invocation,
                                             g_variant_new ("(u@(ia{sv}av))",
                                                            self->revision,
                                                            menu_node_to_layout_variant (node, recursion_depth, property_names)));
      return;
    }

  if (g_strcmp0 (method_name, "GetGroupProperties") == 0)
    {
      g_autoptr (GVariant) ids_variant = NULL;
      g_autofree const char **property_names = NULL;
      GVariantBuilder builder;
      GVariantIter iter;
      int32_t id = 0;

      g_variant_get (parameters, "(@ai^a&s)", &ids_variant, &property_names);
      g_variant_builder_init (&builder, G_VARIANT_TYPE ("a(ia{sv})"));
      g_variant_iter_init (&iter, ids_variant);

      while (g_variant_iter_next (&iter, "i", &id))
        {
          MenuNode *node = g_hash_table_lookup (self->nodes, GINT_TO_POINTER (id));

          if (node != NULL)
            {
              g_variant_builder_add (&builder, "(i@a{sv})",
                                     id,
                                     menu_node_properties_variant (node, property_names));
            }
        }

      g_dbus_method_invocation_return_value (invocation,
                                             g_variant_new ("(@a(ia{sv}))",
                                                            g_variant_builder_end (&builder)));
      return;
    }

  if (g_strcmp0 (method_name, "GetProperty") == 0)
    {
      int32_t id = 0;
      const char *name = NULL;
      MenuNode *node;
      GVariant *value;

      g_variant_get (parameters, "(i&s)", &id, &name);
      node = g_hash_table_lookup (self->nodes, GINT_TO_POINTER (id));
      if (node == NULL)
        {
          g_dbus_method_invocation_return_error (invocation,
                                                 G_DBUS_ERROR,
                                                 G_DBUS_ERROR_INVALID_ARGS,
                                                 "Unknown menu item %d",
                                                 id);
          return;
        }

      value = menu_node_single_property_variant (node, name);
      if (value == NULL)
        {
          g_dbus_method_invocation_return_error (invocation,
                                                 G_DBUS_ERROR,
                                                 G_DBUS_ERROR_INVALID_ARGS,
                                                 "Property '%s' not set on item %d",
                                                 name, id);
          return;
        }

      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(v)", value));
      return;
    }

  if (g_strcmp0 (method_name, "Event") == 0)
    {
      int32_t id = 0;
      const char *event_id = NULL;
      g_autoptr (GVariant) data = NULL;
      uint32_t timestamp = 0;

      g_variant_get (parameters, "(i&svu)", &id, &event_id, &data, &timestamp);
      if (g_strcmp0 (event_id, "clicked") == 0)
        {
          MenuNode *node = g_hash_table_lookup (self->nodes, GINT_TO_POINTER (id));

          activate_menu_node (self, node);
        }

      g_dbus_method_invocation_return_value (invocation, NULL);
      return;
    }

  if (g_strcmp0 (method_name, "EventGroup") == 0)
    {
      g_autoptr (GVariant) events = NULL;
      GVariantBuilder id_errors;
      GVariantIter iter;
      int32_t id = 0;
      const char *event_id = NULL;
      GVariant *data = NULL;
      uint32_t timestamp = 0;

      g_variant_get (parameters, "(@a(isvu))", &events);
      g_variant_builder_init (&id_errors, G_VARIANT_TYPE ("ai"));
      g_variant_iter_init (&iter, events);

      while (g_variant_iter_next (&iter, "(i&svu)", &id, &event_id, &data, &timestamp))
        {
          g_clear_pointer (&data, g_variant_unref);

          if (g_strcmp0 (event_id, "clicked") == 0)
            {
              MenuNode *node = g_hash_table_lookup (self->nodes, GINT_TO_POINTER (id));

              if (node == NULL)
                g_variant_builder_add (&id_errors, "i", id);
              else
                activate_menu_node (self, node);
            }
        }

      g_dbus_method_invocation_return_value (invocation,
                                             g_variant_new ("(@ai)",
                                                            g_variant_builder_end (&id_errors)));
      return;
    }

  if (g_strcmp0 (method_name, "AboutToShow") == 0)
    {
      g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", FALSE));
      return;
    }

  if (g_strcmp0 (method_name, "AboutToShowGroup") == 0)
    {
      g_autoptr (GVariant) ids_variant = NULL;
      GVariantBuilder updates_needed;
      GVariantBuilder id_errors;
      GVariantIter iter;
      int32_t id = 0;

      g_variant_get (parameters, "(@ai)", &ids_variant);
      g_variant_builder_init (&updates_needed, G_VARIANT_TYPE ("ai"));
      g_variant_builder_init (&id_errors, G_VARIANT_TYPE ("ai"));
      g_variant_iter_init (&iter, ids_variant);

      while (g_variant_iter_next (&iter, "i", &id))
        {
          if (!g_hash_table_contains (self->nodes, GINT_TO_POINTER (id)))
            g_variant_builder_add (&id_errors, "i", id);
        }

      g_dbus_method_invocation_return_value (invocation,
                                             g_variant_new ("(@ai@ai)",
                                                            g_variant_builder_end (&updates_needed),
                                                            g_variant_builder_end (&id_errors)));
      return;
    }
}

static GVariant *
dbusmenu_get_property (GDBusConnection  *connection,
                       const char       *sender,
                       const char       *object_path,
                       const char       *interface_name,
                       const char       *property_name,
                       GError          **error,
                       gpointer          user_data)
{
  if (g_strcmp0 (property_name, "Version") == 0)
    return g_variant_new_uint32 (3);

  if (g_strcmp0 (property_name, "TextDirection") == 0)
    return g_variant_new_string ("ltr");

  if (g_strcmp0 (property_name, "Status") == 0)
    return g_variant_new_string ("normal");

  if (g_strcmp0 (property_name, "IconThemePath") == 0)
    return g_variant_new_strv (NULL, 0);

  g_set_error (error,
               G_DBUS_ERROR,
               G_DBUS_ERROR_UNKNOWN_PROPERTY,
               "Unknown property '%s'",
               property_name);
  return NULL;
}

static const GDBusInterfaceVTable dbusmenu_vtable = {
  dbusmenu_method_call,
  dbusmenu_get_property,
  NULL,
};


/*
 * org.kde.StatusNotifierItem D-Bus Interface
 */
static void
sni_method_call (GDBusConnection       *connection,
                 const char            *sender,
                 const char            *object_path,
                 const char            *interface_name,
                 const char            *method_name,
                 GVariant              *parameters,
                 GDBusMethodInvocation *invocation,
                 gpointer               user_data)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (user_data);

  if (g_strcmp0 (method_name, "Activate") == 0)
    {
      GApplication *app = g_application_get_default ();

      if (app != NULL && g_application_get_is_registered (app))
        g_application_activate (app);

      g_dbus_method_invocation_return_value (invocation, NULL);
      return;
    }

  if (g_strcmp0 (method_name, "SecondaryActivate") == 0)
    {
      if (self->manager != NULL)
        valent_device_manager_refresh (self->manager);

      g_dbus_method_invocation_return_value (invocation, NULL);
      return;
    }

  if (g_strcmp0 (method_name, "ContextMenu") == 0 ||
      g_strcmp0 (method_name, "Scroll") == 0)
    {
      g_dbus_method_invocation_return_value (invocation, NULL);
      return;
    }
}

static GVariant *
sni_get_property (GDBusConnection  *connection,
                  const char       *sender,
                  const char       *object_path,
                  const char       *interface_name,
                  const char       *property_name,
                  GError          **error,
                  gpointer          user_data)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (user_data);

  if (g_strcmp0 (property_name, "Category") == 0)
    return g_variant_new_string ("Communications");

  if (g_strcmp0 (property_name, "Id") == 0)
    return g_variant_new_string (APPLICATION_ID);

  if (g_strcmp0 (property_name, "Title") == 0)
    return g_variant_new_string (_("Valent"));

  if (g_strcmp0 (property_name, "Status") == 0)
    return g_variant_new_string (self->status != NULL ? self->status : "Active");

  if (g_strcmp0 (property_name, "WindowId") == 0)
    return g_variant_new_int32 (0);

  if (g_strcmp0 (property_name, "IconName") == 0 ||
      g_strcmp0 (property_name, "AttentionIconName") == 0)
    return g_variant_new_string (TRAY_ICON_NAME);

  if (g_strcmp0 (property_name, "IconThemePath") == 0 ||
      g_strcmp0 (property_name, "OverlayIconName") == 0 ||
      g_strcmp0 (property_name, "AttentionMovieName") == 0)
    return g_variant_new_string ("");

  if (g_strcmp0 (property_name, "IconPixmap") == 0 ||
      g_strcmp0 (property_name, "OverlayIconPixmap") == 0 ||
      g_strcmp0 (property_name, "AttentionIconPixmap") == 0)
    return g_variant_new_array (G_VARIANT_TYPE ("(iiay)"), NULL, 0);

  if (g_strcmp0 (property_name, "ToolTip") == 0)
    {
      GVariantBuilder pixmap;

      g_variant_builder_init (&pixmap, G_VARIANT_TYPE ("a(iiay)"));
      return g_variant_new ("(s@a(iiay)ss)",
                            TRAY_ICON_NAME,
                            g_variant_builder_end (&pixmap),
                            _("Valent"),
                            self->tooltip_description != NULL ? self->tooltip_description : "");
    }

  if (g_strcmp0 (property_name, "ItemIsMenu") == 0)
    return g_variant_new_boolean (FALSE);

  if (g_strcmp0 (property_name, "Menu") == 0)
    return g_variant_new_object_path (DBUSMENU_OBJECT_PATH);

  g_set_error (error,
               G_DBUS_ERROR,
               G_DBUS_ERROR_UNKNOWN_PROPERTY,
               "Unknown property '%s'",
               property_name);
  return NULL;
}

static const GDBusInterfaceVTable sni_vtable = {
  sni_method_call,
  sni_get_property,
  NULL,
};


/*
 * StatusNotifierWatcher Registration
 */
static void
register_item_cb (GObject      *object,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  GDBusConnection *connection = G_DBUS_CONNECTION (object);
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GError) error = NULL;

  reply = g_dbus_connection_call_finish (connection, result, &error);
  if (reply == NULL && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_debug ("%s: %s", G_STRFUNC, error->message);
}

static void
on_watcher_appeared (GDBusConnection *connection,
                     const char      *name,
                     const char      *name_owner,
                     gpointer         user_data)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (user_data);

  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));

  g_dbus_connection_call (connection,
                          WATCHER_BUS_NAME,
                          WATCHER_OBJECT_PATH,
                          WATCHER_INTERFACE_NAME,
                          "RegisterStatusNotifierItem",
                          g_variant_new ("(s)", SNI_OBJECT_PATH),
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          self->cancellable,
                          register_item_cb,
                          NULL);
}

static void
on_watcher_vanished (GDBusConnection *connection,
                     const char      *name,
                     gpointer         user_data)
{
  g_debug ("%s: %s vanished", G_STRFUNC, name);
}

static gboolean
export_dbus (ValentStatusNotifierItem  *self,
             GDBusConnection           *connection,
             GError                   **error)
{
  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));
  g_assert (G_IS_DBUS_CONNECTION (connection));

  if (self->connection != NULL)
    return TRUE;

  self->cancellable = g_cancellable_new ();
  self->connection = g_object_ref (connection);

  self->menu_export_id = g_dbus_connection_register_object (connection,
                                                            DBUSMENU_OBJECT_PATH,
                                                            dbusmenu_node_info->interfaces[0],
                                                            &dbusmenu_vtable,
                                                            self,
                                                            NULL,
                                                            error);
  if (self->menu_export_id == 0)
    {
      g_clear_object (&self->connection);
      g_clear_object (&self->cancellable);
      return FALSE;
    }

  self->sni_export_id = g_dbus_connection_register_object (connection,
                                                           SNI_OBJECT_PATH,
                                                           sni_node_info->interfaces[0],
                                                           &sni_vtable,
                                                           self,
                                                           NULL,
                                                           error);
  if (self->sni_export_id == 0)
    {
      g_dbus_connection_unregister_object (connection, self->menu_export_id);
      self->menu_export_id = 0;
      g_clear_object (&self->connection);
      g_clear_object (&self->cancellable);
      return FALSE;
    }

  self->watcher_watch_id = g_bus_watch_name_on_connection (connection,
                                                           WATCHER_BUS_NAME,
                                                           G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                           on_watcher_appeared,
                                                           on_watcher_vanished,
                                                           self,
                                                           NULL);

  return TRUE;
}

static void
unexport_dbus (ValentStatusNotifierItem *self)
{
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);

  if (self->watcher_watch_id != 0)
    {
      g_bus_unwatch_name (self->watcher_watch_id);
      self->watcher_watch_id = 0;
    }

  if (self->connection != NULL)
    {
      if (self->sni_export_id != 0)
        {
          g_dbus_connection_unregister_object (self->connection, self->sni_export_id);
          self->sni_export_id = 0;
        }

      if (self->menu_export_id != 0)
        {
          g_dbus_connection_unregister_object (self->connection, self->menu_export_id);
          self->menu_export_id = 0;
        }

      g_clear_object (&self->connection);
    }
}


/*
 * ValentApplicationPlugin
 */
static gboolean
valent_statusnotifier_item_dbus_register (ValentApplicationPlugin  *plugin,
                                          GDBusConnection          *connection,
                                          const char               *object_path,
                                          GError                  **error)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (plugin);

  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));

  return export_dbus (self, connection, error);
}

static void
valent_statusnotifier_item_dbus_unregister (ValentApplicationPlugin *plugin,
                                            GDBusConnection         *connection,
                                            const char              *object_path)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (plugin);

  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));

  unexport_dbus (self);
}

static void
valent_statusnotifier_item_startup (ValentApplicationPlugin *plugin)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (plugin);

  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));

  attach_manager (self, valent_device_manager_get_default ());
}

static void
valent_statusnotifier_item_shutdown (ValentApplicationPlugin *plugin)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (plugin);

  g_assert (VALENT_IS_STATUS_NOTIFIER_ITEM (self));

  detach_manager (self);
}


/*
 * ValentObject
 */
static void
valent_statusnotifier_item_destroy (ValentObject *object)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (object);

  detach_manager (self);
  unexport_dbus (self);

  VALENT_OBJECT_CLASS (valent_statusnotifier_item_parent_class)->destroy (object);
}


/*
 * GObject
 */
static void
valent_statusnotifier_item_constructed (GObject *object)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (object);
  GApplication *app = g_application_get_default ();

  G_OBJECT_CLASS (valent_statusnotifier_item_parent_class)->constructed (object);

  /* Handle being enabled at runtime after application startup */
  if (app != NULL && g_application_get_is_registered (app))
    {
      GDBusConnection *connection = g_application_get_dbus_connection (app);

      if (connection != NULL)
        {
          g_autoptr (GError) error = NULL;

          if (!export_dbus (self, connection, &error))
            g_warning ("%s: %s", G_STRFUNC, error->message);
        }

      attach_manager (self, valent_device_manager_get_default ());
    }
}

static void
valent_statusnotifier_item_finalize (GObject *object)
{
  ValentStatusNotifierItem *self = VALENT_STATUS_NOTIFIER_ITEM (object);

  g_clear_pointer (&self->nodes, g_hash_table_unref);
  g_clear_pointer (&self->root, menu_node_free);
  g_clear_pointer (&self->tracked_menus, g_ptr_array_unref);
  g_clear_pointer (&self->tracked_devices, g_ptr_array_unref);
  g_clear_pointer (&self->status, g_free);
  g_clear_pointer (&self->tooltip_description, g_free);

  G_OBJECT_CLASS (valent_statusnotifier_item_parent_class)->finalize (object);
}

static void
valent_statusnotifier_item_class_init (ValentStatusNotifierItemClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentApplicationPluginClass *plugin_class = VALENT_APPLICATION_PLUGIN_CLASS (klass);
  g_autoptr (GError) error = NULL;

  object_class->constructed = valent_statusnotifier_item_constructed;
  object_class->finalize = valent_statusnotifier_item_finalize;

  vobject_class->destroy = valent_statusnotifier_item_destroy;

  plugin_class->dbus_register = valent_statusnotifier_item_dbus_register;
  plugin_class->dbus_unregister = valent_statusnotifier_item_dbus_unregister;
  plugin_class->startup = valent_statusnotifier_item_startup;
  plugin_class->shutdown = valent_statusnotifier_item_shutdown;

  if (sni_node_info == NULL)
    {
      sni_node_info = g_dbus_node_info_new_for_xml (sni_introspection_xml, &error);
      g_assert_no_error (error);
    }

  if (dbusmenu_node_info == NULL)
    {
      dbusmenu_node_info = g_dbus_node_info_new_for_xml (dbusmenu_introspection_xml, &error);
      g_assert_no_error (error);
    }
}

static void
valent_statusnotifier_item_init (ValentStatusNotifierItem *self)
{
  self->tracked_devices = g_ptr_array_new_with_free_func (g_object_unref);
  self->tracked_menus = g_ptr_array_new_with_free_func (g_object_unref);
  self->status = g_strdup ("Active");
  self->tooltip_description = g_strdup (_("No devices connected"));
  self->revision = 1;
  self->root = menu_node_new (0);
  self->nodes = g_hash_table_new (NULL, NULL);
  g_hash_table_insert (self->nodes, GINT_TO_POINTER (0), self->root);
}
