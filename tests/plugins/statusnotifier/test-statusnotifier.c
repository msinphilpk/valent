// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#include "config.h"

#include <gio/gio.h>
#include <valent.h>
#include <libvalent-test.h>

#define SNI_OBJECT_PATH        "/StatusNotifierItem"
#define SNI_INTERFACE_NAME     "org.kde.StatusNotifierItem"
#define WATCHER_BUS_NAME       "org.kde.StatusNotifierWatcher"
#define WATCHER_OBJECT_PATH    "/StatusNotifierWatcher"
#define WATCHER_INTERFACE_NAME "org.kde.StatusNotifierWatcher"
#define DBUSMENU_OBJECT_PATH   "/MenuBar"
#define DBUSMENU_INTERFACE     "com.canonical.dbusmenu"

static const char watcher_introspection_xml[] =
  "<node>"
  "  <interface name='org.kde.StatusNotifierWatcher'>"
  "    <method name='RegisterStatusNotifierItem'>"
  "      <arg name='service' type='s' direction='in'/>"
  "    </method>"
  "    <property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
  "    <signal name='StatusNotifierItemRegistered'>"
  "      <arg name='service' type='s'/>"
  "    </signal>"
  "  </interface>"
  "</node>";

static const char notifications_introspection_xml[] =
  "<node>"
  "  <interface name='org.freedesktop.Notifications'>"
  "    <method name='Notify'>"
  "      <arg name='app_name' type='s' direction='in'/>"
  "      <arg name='replaces_id' type='u' direction='in'/>"
  "      <arg name='app_icon' type='s' direction='in'/>"
  "      <arg name='summary' type='s' direction='in'/>"
  "      <arg name='body' type='s' direction='in'/>"
  "      <arg name='actions' type='as' direction='in'/>"
  "      <arg name='hints' type='a{sv}' direction='in'/>"
  "      <arg name='expire_timeout' type='i' direction='in'/>"
  "      <arg name='id' type='u' direction='out'/>"
  "    </method>"
  "    <method name='CloseNotification'>"
  "      <arg name='id' type='u' direction='in'/>"
  "    </method>"
  "  </interface>"
  "</node>";

typedef struct
{
  GTestDBus               *dbus;
  GDBusConnection         *connection;
  GDBusNodeInfo           *watcher_info;
  unsigned int             watcher_export_id;
  unsigned int             watcher_owner_id;
  gboolean                 watcher_owned;
  GDBusNodeInfo           *notifications_info;
  unsigned int             notifications_export_id;
  unsigned int             notifications_owner_id;
  char                    *registered_service;
  unsigned int             register_count;

  GApplication            *application;
  gboolean                 activated;
  char                    *window_arg;
  gboolean                 share_dialog_opened;
  gboolean                 quit_called;

  ValentDeviceManager     *manager;
  ValentDevice            *device;
  ValentApplicationPlugin *item;
  ValentChannel           *channel;
  ValentChannel           *endpoint;
  JsonNode                *packets;

  unsigned int             sni_sub_id;
  unsigned int             menu_sub_id;
  unsigned int             layout_updated_count;
  unsigned int             new_status_count;
  char                    *last_status;
  unsigned int             new_tooltip_count;
} StatusNotifierFixture;

static void
watcher_method_call (GDBusConnection       *connection,
                     const char            *sender,
                     const char            *object_path,
                     const char            *interface_name,
                     const char            *method_name,
                     GVariant              *parameters,
                     GDBusMethodInvocation *invocation,
                     gpointer               user_data)
{
  StatusNotifierFixture *fixture = user_data;

  if (g_strcmp0 (method_name, "RegisterStatusNotifierItem") == 0)
    {
      const char *service = NULL;

      g_variant_get (parameters, "(&s)", &service);
      g_set_str (&fixture->registered_service, service);
      fixture->register_count++;
      g_dbus_method_invocation_return_value (invocation, NULL);
      return;
    }

  g_dbus_method_invocation_return_error (invocation,
                                         G_DBUS_ERROR,
                                         G_DBUS_ERROR_UNKNOWN_METHOD,
                                         "Unknown method '%s'",
                                         method_name);
}

static GVariant *
watcher_get_property (GDBusConnection  *connection,
                      const char       *sender,
                      const char       *object_path,
                      const char       *interface_name,
                      const char       *property_name,
                      GError          **error,
                      gpointer          user_data)
{
  if (g_strcmp0 (property_name, "IsStatusNotifierHostRegistered") == 0)
    return g_variant_new_boolean (TRUE);

  g_set_error (error,
               G_DBUS_ERROR,
               G_DBUS_ERROR_UNKNOWN_PROPERTY,
               "Unknown property '%s'",
               property_name);
  return NULL;
}

static const GDBusInterfaceVTable watcher_vtable = {
  watcher_method_call,
  watcher_get_property,
  NULL,
};

static void
notifications_method_call (GDBusConnection       *connection,
                           const char            *sender,
                           const char            *object_path,
                           const char            *interface_name,
                           const char            *method_name,
                           GVariant              *parameters,
                           GDBusMethodInvocation *invocation,
                           gpointer               user_data)
{
  if (g_strcmp0 (method_name, "Notify") == 0)
    g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", 1));
  else
    g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable notifications_vtable = {
  notifications_method_call,
  NULL,
  NULL,
};

static void
on_watcher_name_acquired (GDBusConnection *connection,
                          const char      *name,
                          gpointer         user_data)
{
  StatusNotifierFixture *fixture = user_data;

  fixture->watcher_owned = TRUE;
}

static void
start_mock_watcher (StatusNotifierFixture *fixture)
{
  g_autoptr (GError) error = NULL;

  fixture->watcher_owned = FALSE;
  fixture->watcher_export_id = g_dbus_connection_register_object (fixture->connection,
                                                                  WATCHER_OBJECT_PATH,
                                                                  fixture->watcher_info->interfaces[0],
                                                                  &watcher_vtable,
                                                                  fixture,
                                                                  NULL,
                                                                  &error);
  g_assert_no_error (error);
  g_assert_cmpuint (fixture->watcher_export_id, !=, 0);

  fixture->watcher_owner_id = g_bus_own_name_on_connection (fixture->connection,
                                                            WATCHER_BUS_NAME,
                                                            G_BUS_NAME_OWNER_FLAGS_NONE,
                                                            on_watcher_name_acquired,
                                                            NULL,
                                                            fixture,
                                                            NULL);
  valent_test_await_boolean (&fixture->watcher_owned);
}

static void
stop_mock_watcher (StatusNotifierFixture *fixture)
{
  if (fixture->watcher_owner_id != 0)
    {
      g_bus_unown_name (fixture->watcher_owner_id);
      fixture->watcher_owner_id = 0;
      fixture->watcher_owned = FALSE;
    }

  if (fixture->watcher_export_id != 0)
    {
      g_dbus_connection_unregister_object (fixture->connection, fixture->watcher_export_id);
      fixture->watcher_export_id = 0;
    }
}

static void
on_app_activate (GApplication          *application,
                 StatusNotifierFixture *fixture)
{
  fixture->activated = TRUE;
}

static void
app_window_action (GSimpleAction *action,
                   GVariant      *parameter,
                   gpointer       user_data)
{
  StatusNotifierFixture *fixture = user_data;

  g_set_str (&fixture->window_arg, g_variant_get_string (parameter, NULL));
}

static void
app_share_dialog_action (GSimpleAction *action,
                         GVariant      *parameter,
                         gpointer       user_data)
{
  StatusNotifierFixture *fixture = user_data;

  fixture->share_dialog_opened = TRUE;
}

static void
app_quit_action (GSimpleAction *action,
                 GVariant      *parameter,
                 gpointer       user_data)
{
  StatusNotifierFixture *fixture = user_data;

  fixture->quit_called = TRUE;
}

static const GActionEntry test_app_actions[] = {
  { "window",       app_window_action,       "s",  NULL, NULL },
  { "share-dialog", app_share_dialog_action, NULL, NULL, NULL },
  { "quit",         app_quit_action,         NULL, NULL, NULL },
};

static void
on_sni_signal (GDBusConnection *connection,
               const char      *sender_name,
               const char      *object_path,
               const char      *interface_name,
               const char      *signal_name,
               GVariant        *parameters,
               gpointer         user_data)
{
  StatusNotifierFixture *fixture = user_data;

  if (g_strcmp0 (interface_name, SNI_INTERFACE_NAME) == 0)
    {
      if (g_strcmp0 (signal_name, "NewStatus") == 0)
        {
          const char *status = NULL;

          g_variant_get (parameters, "(&s)", &status);
          g_set_str (&fixture->last_status, status);
          fixture->new_status_count++;
        }
      else if (g_strcmp0 (signal_name, "NewToolTip") == 0)
        {
          fixture->new_tooltip_count++;
        }
    }
  else if (g_strcmp0 (interface_name, DBUSMENU_INTERFACE) == 0)
    {
      if (g_strcmp0 (signal_name, "LayoutUpdated") == 0)
        fixture->layout_updated_count++;
    }
}

static void
on_devices_changed (GListModel            *list,
                    unsigned int           position,
                    unsigned int           removed,
                    unsigned int           added,
                    StatusNotifierFixture *fixture)
{
  if (added > 0)
    {
      g_autoptr (ValentDevice) device = g_list_model_get_item (list, position);

      g_set_object (&fixture->device, device);
    }

  if (removed > 0 && g_list_model_get_n_items (list) == 0)
    g_clear_object (&fixture->device);
}

static void
statusnotifier_fixture_set_up (StatusNotifierFixture *fixture,
                               gconstpointer          user_data)
{
  PeasEngine *engine;
  PeasPluginInfo *info;
  g_autoptr (ValentContext) context = NULL;
  g_autoptr (ValentContext) plugin_context = NULL;
  g_autoptr (GFile) cache = NULL;
  JsonNode *identity;
  JsonNode *peer_identity;
  const char *device_id;
  g_autoptr (JsonBuilder) state_builder = NULL;
  g_autoptr (JsonNode) state = NULL;
  g_autofree char *state_json = NULL;
  g_autofree char *state_path = NULL;
  g_autoptr (GError) error = NULL;

  fixture->dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (fixture->dbus);

  fixture->connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (fixture->connection);

  fixture->watcher_info = g_dbus_node_info_new_for_xml (watcher_introspection_xml, &error);
  g_assert_no_error (error);
  start_mock_watcher (fixture);

  fixture->notifications_info = g_dbus_node_info_new_for_xml (notifications_introspection_xml, &error);
  g_assert_no_error (error);
  fixture->notifications_export_id = g_dbus_connection_register_object (fixture->connection,
                                                                        "/org/freedesktop/Notifications",
                                                                        fixture->notifications_info->interfaces[0],
                                                                        &notifications_vtable,
                                                                        fixture,
                                                                        NULL,
                                                                        &error);
  g_assert_no_error (error);
  fixture->notifications_owner_id = g_bus_own_name_on_connection (fixture->connection,
                                                                  "org.freedesktop.Notifications",
                                                                  G_BUS_NAME_OWNER_FLAGS_NONE,
                                                                  NULL, NULL, NULL, NULL);

  /* Create channel pair first so peer_identity has the generated deviceId */
  fixture->packets = valent_test_load_json ("core.json");
  identity = json_object_get_member (json_node_get_object (fixture->packets), "identity");
  peer_identity = json_object_get_member (json_node_get_object (fixture->packets), "peer-identity");
  valent_test_channel_pair (identity, peer_identity, &fixture->channel, &fixture->endpoint);
  device_id = json_object_get_string_member (valent_packet_get_body (peer_identity), "deviceId");

  /* Write the mock device into the cache so ValentDeviceManager loads it */
  context = valent_context_new (NULL, NULL, NULL);
  cache = valent_context_get_cache_file (context, ".");
  state_builder = json_builder_new ();
  json_builder_begin_object (state_builder);
  json_builder_set_member_name (state_builder, device_id);
  json_builder_add_value (state_builder, json_node_ref (peer_identity));
  json_builder_end_object (state_builder);
  state = json_builder_get_root (state_builder);
  state_json = json_to_string (state, TRUE);
  state_path = g_build_filename (g_file_peek_path (cache), "devices.json", NULL);
  g_file_set_contents (state_path, state_json, -1, &error);
  g_assert_no_error (error);

  fixture->application = g_application_new ("io.github.msinphilpk.ValentMS.Tests",
                                            G_APPLICATION_NON_UNIQUE);
  g_signal_connect (fixture->application,
                    "activate",
                    G_CALLBACK (on_app_activate),
                    fixture);
  g_action_map_add_action_entries (G_ACTION_MAP (fixture->application),
                                   test_app_actions,
                                   G_N_ELEMENTS (test_app_actions),
                                   fixture);

  fixture->manager = valent_device_manager_get_default ();
  g_signal_connect (fixture->manager,
                    "items-changed",
                    G_CALLBACK (on_devices_changed),
                    fixture);
  valent_application_plugin_startup (VALENT_APPLICATION_PLUGIN (fixture->manager));
  valent_test_await_pointer (&fixture->device);

  fixture->sni_sub_id = g_dbus_connection_signal_subscribe (fixture->connection,
                                                          NULL,
                                                          SNI_INTERFACE_NAME,
                                                          NULL,
                                                          SNI_OBJECT_PATH,
                                                          NULL,
                                                          G_DBUS_SIGNAL_FLAGS_NONE,
                                                          on_sni_signal,
                                                          fixture,
                                                          NULL);
  fixture->menu_sub_id = g_dbus_connection_signal_subscribe (fixture->connection,
                                                           NULL,
                                                           DBUSMENU_INTERFACE,
                                                           "LayoutUpdated",
                                                           DBUSMENU_OBJECT_PATH,
                                                           NULL,
                                                           G_DBUS_SIGNAL_FLAGS_NONE,
                                                           on_sni_signal,
                                                           fixture,
                                                           NULL);

  engine = valent_get_plugin_engine ();
  info = peas_engine_get_plugin_info (engine, "statusnotifier");
  g_assert_nonnull (info);
  plugin_context = valent_context_new (NULL, "application", "statusnotifier");

  fixture->item = VALENT_APPLICATION_PLUGIN (
    peas_engine_create_extension (engine,
                                  info,
                                  VALENT_TYPE_APPLICATION_PLUGIN,
                                  "iri",     "urn:valent:application:statusnotifier",
                                  "parent",  NULL,
                                  "context", plugin_context,
                                  NULL));
  g_assert_nonnull (fixture->item);

  valent_application_plugin_dbus_register (fixture->item,
                                           fixture->connection,
                                           "/io/github/msinphilpk/ValentMS",
                                           &error);
  g_assert_no_error (error);
  g_application_register (fixture->application, NULL, &error);
  g_assert_no_error (error);
  valent_application_plugin_startup (fixture->item);
}

static void
statusnotifier_fixture_tear_down (StatusNotifierFixture *fixture,
                                  gconstpointer          user_data)
{
  if (fixture->endpoint != NULL)
    {
      valent_channel_close (fixture->endpoint, NULL, NULL);
      v_await_finalize_object (fixture->endpoint);
    }

  if (fixture->channel != NULL)
    {
      valent_channel_close (fixture->channel, NULL, NULL);
      v_await_finalize_object (fixture->channel);
    }

  g_clear_object (&fixture->device);

  valent_application_plugin_shutdown (fixture->item);
  valent_application_plugin_dbus_unregister (fixture->item,
                                             fixture->connection,
                                             "/io/github/msinphilpk/ValentMS");
  v_await_finalize_object (fixture->item);

  g_signal_handlers_disconnect_by_data (fixture->manager, fixture);
  valent_application_plugin_shutdown (VALENT_APPLICATION_PLUGIN (fixture->manager));
  v_await_finalize_object (fixture->manager);

  if (fixture->sni_sub_id != 0)
    {
      g_dbus_connection_signal_unsubscribe (fixture->connection, fixture->sni_sub_id);
      fixture->sni_sub_id = 0;
    }

  if (fixture->menu_sub_id != 0)
    {
      g_dbus_connection_signal_unsubscribe (fixture->connection, fixture->menu_sub_id);
      fixture->menu_sub_id = 0;
    }

  if (fixture->notifications_owner_id != 0)
    {
      g_bus_unown_name (fixture->notifications_owner_id);
      fixture->notifications_owner_id = 0;
    }

  if (fixture->notifications_export_id != 0)
    {
      g_dbus_connection_unregister_object (fixture->connection, fixture->notifications_export_id);
      fixture->notifications_export_id = 0;
    }

  stop_mock_watcher (fixture);
  g_clear_pointer (&fixture->notifications_info, g_dbus_node_info_unref);
  g_clear_pointer (&fixture->watcher_info, g_dbus_node_info_unref);
  g_clear_object (&fixture->application);
  valent_test_await_pending ();
  g_clear_object (&fixture->connection);
  g_test_dbus_down (fixture->dbus);
  g_clear_object (&fixture->dbus);

  g_clear_pointer (&fixture->packets, json_node_unref);
  g_clear_pointer (&fixture->registered_service, g_free);
  g_clear_pointer (&fixture->window_arg, g_free);
  g_clear_pointer (&fixture->last_status, g_free);
}

typedef struct
{
  GVariant *reply;
  gboolean  done;
} DbusCallData;

static void
call_dbus_cb (GObject      *object,
              GAsyncResult *result,
              gpointer      user_data)
{
  DbusCallData *data = user_data;
  g_autoptr (GError) error = NULL;

  data->reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (object), result, &error);
  g_assert_no_error (error);
  data->done = TRUE;
}

static GVariant *
call_dbus_sync (StatusNotifierFixture *fixture,
                const char            *object_path,
                const char            *interface_name,
                const char            *method_name,
                GVariant              *parameters)
{
  DbusCallData data = { NULL, FALSE };

  g_dbus_connection_call (fixture->connection,
                          g_dbus_connection_get_unique_name (fixture->connection),
                          object_path,
                          interface_name,
                          method_name,
                          parameters,
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          NULL,
                          call_dbus_cb,
                          &data);

  while (!data.done)
    g_main_context_iteration (NULL, TRUE);

  return data.reply;
}

static gboolean
find_layout_item (GVariant   *layout,
                  const char *target_label,
                  gboolean    prefix_match,
                  int32_t    *id_out,
                  GVariant  **props_out,
                  GVariant  **children_out)
{
  int32_t id = 0;
  g_autoptr (GVariant) props = NULL;
  g_autoptr (GVariant) children = NULL;
  const char *label = NULL;
  GVariantIter iter;
  GVariant *child_wrapper = NULL;

  g_variant_get (layout, "(i@a{sv}@av)", &id, &props, &children);

  if (g_variant_lookup (props, "label", "&s", &label))
    {
      gboolean matched = prefix_match
        ? g_str_has_prefix (label, target_label)
        : (g_strcmp0 (label, target_label) == 0);

      if (matched)
        {
          if (id_out != NULL)
            *id_out = id;
          if (props_out != NULL)
            *props_out = g_steal_pointer (&props);
          if (children_out != NULL)
            *children_out = g_steal_pointer (&children);
          return TRUE;
        }
    }

  g_variant_iter_init (&iter, children);
  while (g_variant_iter_next (&iter, "v", &child_wrapper))
    {
      gboolean found = find_layout_item (child_wrapper,
                                         target_label,
                                         prefix_match,
                                         id_out,
                                         props_out,
                                         children_out);
      g_variant_unref (child_wrapper);
      if (found)
        return TRUE;
    }

  return FALSE;
}

static GVariant *
get_root_layout (StatusNotifierFixture *fixture,
                 uint32_t              *revision_out)
{
  g_autoptr (GVariant) reply = NULL;
  GVariant *layout = NULL;
  uint32_t revision = 0;

  reply = call_dbus_sync (fixture,
                          DBUSMENU_OBJECT_PATH,
                          DBUSMENU_INTERFACE,
                          "GetLayout",
                          g_variant_new ("(iias)", 0, -1, NULL));
  g_variant_get (reply, "(u@(ia{sv}av))", &revision, &layout);
  if (revision_out != NULL)
    *revision_out = revision;

  return layout;
}

static void
test_statusnotifier_registration_and_properties (StatusNotifierFixture *fixture,
                                                 gconstpointer          user_data)
{
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GVariant) props = NULL;
  g_autoptr (GVariant) tooltip = NULL;
  const char *str_val = NULL;
  const char *tt_icon = NULL;
  const char *tt_title = NULL;
  const char *tt_desc = NULL;
  gboolean item_is_menu = TRUE;

  VALENT_TEST_CHECK ("Registers with StatusNotifierWatcher on startup");
  while (fixture->register_count == 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpstr (fixture->registered_service, ==, SNI_OBJECT_PATH);

  VALENT_TEST_CHECK ("Re-registers when StatusNotifierWatcher restarts");
  stop_mock_watcher (fixture);
  valent_test_await_pending ();
  start_mock_watcher (fixture);
  while (fixture->register_count < 2)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (fixture->register_count, ==, 2);

  VALENT_TEST_CHECK ("Exposes expected StatusNotifierItem properties");
  reply = call_dbus_sync (fixture,
                          SNI_OBJECT_PATH,
                          "org.freedesktop.DBus.Properties",
                          "GetAll",
                          g_variant_new ("(s)", SNI_INTERFACE_NAME));
  g_variant_get (reply, "(@a{sv})", &props);

  g_assert_true (g_variant_lookup (props, "Category", "&s", &str_val));
  g_assert_cmpstr (str_val, ==, "Communications");
  g_assert_true (g_variant_lookup (props, "Id", "&s", &str_val));
  g_assert_cmpstr (str_val, ==, APPLICATION_ID);
  g_assert_true (g_variant_lookup (props, "Status", "&s", &str_val));
  g_assert_cmpstr (str_val, ==, "Active");
  g_assert_true (g_variant_lookup (props, "IconName", "&s", &str_val));
  g_assert_cmpstr (str_val, ==, "io.github.msinphilpk.ValentMS-symbolic");
  g_assert_true (g_variant_lookup (props, "ItemIsMenu", "b", &item_is_menu));
  g_assert_false (item_is_menu);
  g_assert_true (g_variant_lookup (props, "Menu", "&o", &str_val));
  g_assert_cmpstr (str_val, ==, DBUSMENU_OBJECT_PATH);

  tooltip = g_variant_lookup_value (props, "ToolTip", G_VARIANT_TYPE ("(sa(iiay)ss)"));
  g_assert_nonnull (tooltip);
  g_variant_get (tooltip, "(&s@a(iiay)&s&s)", &tt_icon, NULL, &tt_title, &tt_desc);
  g_assert_cmpstr (tt_title, ==, "Valent");
  g_assert_cmpstr (tt_desc, ==, "No devices connected");

  VALENT_TEST_CHECK ("Activate triggers GApplication::activate");
  g_clear_pointer (&reply, g_variant_unref);
  reply = call_dbus_sync (fixture,
                          SNI_OBJECT_PATH,
                          SNI_INTERFACE_NAME,
                          "Activate",
                          g_variant_new ("(ii)", 10, 20));
  g_assert_true (fixture->activated);

  g_clear_pointer (&reply, g_variant_unref);
  reply = call_dbus_sync (fixture,
                          SNI_OBJECT_PATH,
                          SNI_INTERFACE_NAME,
                          "SecondaryActivate",
                          g_variant_new ("(ii)", 10, 20));
}

static void
endpoint_read_packet_cb (ValentChannel  *channel,
                         GAsyncResult   *result,
                         JsonNode      **packet_out)
{
  g_autoptr (GError) error = NULL;

  *packet_out = valent_channel_read_packet_finish (channel, result, &error);
  g_assert_no_error (error);
}

static JsonNode *
read_endpoint_packet (ValentChannel *endpoint)
{
  JsonNode *packet = NULL;

  valent_channel_read_packet (endpoint,
                              NULL,
                              (GAsyncReadyCallback)endpoint_read_packet_cb,
                              &packet);
  valent_test_await_pointer (&packet);
  return packet;
}

static void
click_menu_item (StatusNotifierFixture *fixture,
                 int32_t                item_id)
{
  g_autoptr (GVariant) reply = NULL;

  reply = call_dbus_sync (fixture,
                          DBUSMENU_OBJECT_PATH,
                          DBUSMENU_INTERFACE,
                          "Event",
                          g_variant_new ("(isvu)",
                                         item_id,
                                         "clicked",
                                         g_variant_new_string (""),
                                         0));
}

static void
test_statusnotifier_menu_and_devices (StatusNotifierFixture *fixture,
                                      gconstpointer          user_data)
{
  g_autoptr (GVariant) layout = NULL;
  g_autoptr (GVariant) props = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GMenu) submenu = NULL;
  g_autoptr (GMenuItem) sub_item = NULL;
  g_autoptr (GIcon) icon = NULL;
  g_autoptr (JsonNode) pair_packet = NULL;
  g_autoptr (JsonNode) echo_packet = NULL;
  int32_t item_id = 0;
  const char *children_display = NULL;
  gboolean need_update = FALSE;

  VALENT_TEST_CHECK ("Shows disconnected cached device and app quick actions");
  layout = get_root_layout (fixture, NULL);
  g_assert_true (find_layout_item (layout, "Test Device (Disconnected)", FALSE,
                                   &item_id, &props, NULL));
  g_assert_true (g_variant_lookup (props, "children-display", "&s", &children_display));
  g_assert_cmpstr (children_display, ==, "submenu");
  g_clear_pointer (&props, g_variant_unref);

  g_assert_true (find_layout_item (layout, "Open Device", FALSE, &item_id, NULL, NULL));
  click_menu_item (fixture, item_id);
  g_assert_cmpstr (fixture->window_arg, ==, valent_device_get_id (fixture->device));

  g_assert_true (find_layout_item (layout, "Open Valent", FALSE, &item_id, NULL, NULL));
  click_menu_item (fixture, item_id);
  g_assert_cmpstr (fixture->window_arg, ==, "main");

  g_assert_true (find_layout_item (layout, "Send Files", FALSE, &item_id, NULL, NULL));
  click_menu_item (fixture, item_id);
  g_assert_true (fixture->share_dialog_opened);

  g_assert_true (find_layout_item (layout, "Quit", FALSE, &item_id, NULL, NULL));
  click_menu_item (fixture, item_id);
  g_assert_true (fixture->quit_called);

  VALENT_TEST_CHECK ("Incoming pair request updates Status to NeedsAttention and exposes Accept/Reject");
  valent_device_add_channel (fixture->device, fixture->channel);

  pair_packet = valent_packet_new ("kdeconnect.pair");
  json_object_set_boolean_member (valent_packet_get_body (pair_packet), "pair", TRUE);
  json_object_set_int_member (valent_packet_get_body (pair_packet),
                              "timestamp",
                              g_get_real_time () / G_USEC_PER_SEC);
  valent_channel_write_packet (fixture->endpoint, pair_packet, NULL, NULL, NULL);

  while ((valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIR_INCOMING) == 0)
    g_main_context_iteration (NULL, TRUE);
  while (g_strcmp0 (fixture->last_status, "NeedsAttention") != 0)
    g_main_context_iteration (NULL, TRUE);

  g_clear_pointer (&layout, g_variant_unref);
  layout = get_root_layout (fixture, NULL);
  g_assert_true (find_layout_item (layout, "Test Device (Pair Request)", FALSE, NULL, NULL, NULL));
  g_assert_true (find_layout_item (layout, "Accept", FALSE, &item_id, NULL, NULL));

  VALENT_TEST_CHECK ("Clicking Accept pairs the device and restores Active status");
  click_menu_item (fixture, item_id);

  while ((valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIRED) == 0)
    g_main_context_iteration (NULL, TRUE);
  while (g_strcmp0 (fixture->last_status, "Active") != 0)
    g_main_context_iteration (NULL, TRUE);

  /* Drain the pair response packet from endpoint */
  g_clear_pointer (&pair_packet, json_node_unref);
  pair_packet = read_endpoint_packet (fixture->endpoint);
  g_assert_cmpstr (valent_packet_get_type (pair_packet), ==, "kdeconnect.pair");

  VALENT_TEST_CHECK ("Exposes device menu items and submenus, filtering hidden disabled actions");
  /* mock plugin exposes disabled "Packet Action" with hidden-when=action-disabled */
  g_clear_pointer (&layout, g_variant_unref);
  layout = get_root_layout (fixture, NULL);
  g_assert_false (find_layout_item (layout, "Packet Action", FALSE, NULL, NULL, NULL));

  submenu = g_menu_new ();
  icon = g_themed_icon_new ("system-run-symbolic");
  sub_item = g_menu_item_new ("Mock Echo", "device.mock.echo");
  g_menu_item_set_icon (sub_item, icon);
  g_menu_append_item (submenu, sub_item);
  g_menu_append_submenu (G_MENU (valent_device_get_menu (fixture->device)),
                         "Mock Actions",
                         G_MENU_MODEL (submenu));

  fixture->layout_updated_count = 0;
  while (fixture->layout_updated_count == 0)
    g_main_context_iteration (NULL, TRUE);

  g_clear_pointer (&layout, g_variant_unref);
  layout = get_root_layout (fixture, NULL);
  g_assert_true (find_layout_item (layout, "Mock Actions", FALSE, &item_id, &props, NULL));
  g_assert_true (g_variant_lookup (props, "children-display", "&s", &children_display));
  g_assert_cmpstr (children_display, ==, "submenu");
  g_clear_pointer (&props, g_variant_unref);

  g_assert_true (find_layout_item (layout, "Mock Echo", FALSE, &item_id, &props, NULL));
  g_clear_pointer (&props, g_variant_unref);

  reply = call_dbus_sync (fixture,
                          DBUSMENU_OBJECT_PATH,
                          DBUSMENU_INTERFACE,
                          "GetProperty",
                          g_variant_new ("(is)", item_id, "icon-name"));
  {
    g_autoptr (GVariant) inner = NULL;

    g_variant_get (reply, "(v)", &inner);
    g_assert_cmpstr (g_variant_get_string (inner, NULL), ==, "system-run-symbolic");
  }
  g_clear_pointer (&reply, g_variant_unref);

  reply = call_dbus_sync (fixture,
                          DBUSMENU_OBJECT_PATH,
                          DBUSMENU_INTERFACE,
                          "AboutToShow",
                          g_variant_new ("(i)", 0));
  g_variant_get (reply, "(b)", &need_update);
  g_assert_false (need_update);
  g_clear_pointer (&reply, g_variant_unref);

  VALENT_TEST_CHECK ("Clicking a device menu item invokes the device action");
  click_menu_item (fixture, item_id);

  echo_packet = read_endpoint_packet (fixture->endpoint);
  g_assert_cmpstr (valent_packet_get_type (echo_packet), ==, "kdeconnect.mock.echo");

  VALENT_TEST_CHECK ("Handles GetGroupProperties, AboutToShowGroup, EventGroup, and underscore escaping");
  {
    g_autoptr (GVariant) group_props = NULL;
    g_autoptr (GVariant) updates = NULL;
    g_autoptr (GVariant) errors = NULL;
    GVariantBuilder ids_builder;
    GVariantBuilder events_builder;
    GVariantIter iter;
    int32_t resp_id = 0;
    GVariant *item_props = NULL;

    /* Escapes underscores in dynamic labels */
    g_menu_append (G_MENU (valent_device_get_menu (fixture->device)),
                   "Mock_Echo_Item",
                   "device.mock.echo");
    fixture->layout_updated_count = 0;
    while (fixture->layout_updated_count == 0)
      g_main_context_iteration (NULL, TRUE);

    g_clear_pointer (&layout, g_variant_unref);
    layout = get_root_layout (fixture, NULL);
    g_assert_true (find_layout_item (layout, "Mock__Echo__Item", FALSE, &item_id, NULL, NULL));

    g_variant_builder_init (&ids_builder, G_VARIANT_TYPE ("ai"));
    g_variant_builder_add (&ids_builder, "i", item_id);
    reply = call_dbus_sync (fixture,
                            DBUSMENU_OBJECT_PATH,
                            DBUSMENU_INTERFACE,
                            "GetGroupProperties",
                            g_variant_new ("(@ai@as)",
                                           g_variant_builder_end (&ids_builder),
                                           g_variant_new_strv (NULL, 0)));
    g_variant_get (reply, "(@a(ia{sv}))", &group_props);
    g_variant_iter_init (&iter, group_props);
    g_assert_true (g_variant_iter_next (&iter, "(i@a{sv})", &resp_id, &item_props));
    g_assert_cmpint (resp_id, ==, item_id);
    g_variant_unref (item_props);
    g_clear_pointer (&reply, g_variant_unref);

    g_variant_builder_init (&ids_builder, G_VARIANT_TYPE ("ai"));
    g_variant_builder_add (&ids_builder, "i", item_id);
    g_variant_builder_add (&ids_builder, "i", 999999);
    reply = call_dbus_sync (fixture,
                            DBUSMENU_OBJECT_PATH,
                            DBUSMENU_INTERFACE,
                            "AboutToShowGroup",
                            g_variant_new ("(@ai)", g_variant_builder_end (&ids_builder)));
    g_variant_get (reply, "(@ai@ai)", &updates, &errors);
    g_assert_cmpuint (g_variant_n_children (updates), ==, 0);
    g_assert_cmpuint (g_variant_n_children (errors), ==, 1);
    g_clear_pointer (&reply, g_variant_unref);

    g_variant_builder_init (&events_builder, G_VARIANT_TYPE ("a(isvu)"));
    g_variant_builder_add (&events_builder, "(isvu)",
                           item_id, "clicked", g_variant_new_string (""), 0);
    reply = call_dbus_sync (fixture,
                            DBUSMENU_OBJECT_PATH,
                            DBUSMENU_INTERFACE,
                            "EventGroup",
                            g_variant_new ("(@a(isvu))", g_variant_builder_end (&events_builder)));
    g_clear_pointer (&reply, g_variant_unref);

    g_clear_pointer (&echo_packet, json_node_unref);
    echo_packet = read_endpoint_packet (fixture->endpoint);
    g_assert_cmpstr (valent_packet_get_type (echo_packet), ==, "kdeconnect.mock.echo");
  }
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_set_application_name ("Valent");

  g_test_add ("/plugins/statusnotifier/registration",
              StatusNotifierFixture, NULL,
              statusnotifier_fixture_set_up,
              test_statusnotifier_registration_and_properties,
              statusnotifier_fixture_tear_down);

  g_test_add ("/plugins/statusnotifier/menu",
              StatusNotifierFixture, NULL,
              statusnotifier_fixture_set_up,
              test_statusnotifier_menu_and_devices,
              statusnotifier_fixture_tear_down);

  return g_test_run ();
}
