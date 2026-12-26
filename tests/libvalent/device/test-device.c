// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#include <math.h>

#include <gio/gio.h>
#include <valent.h>
#include <libvalent-test.h>


typedef struct
{
  ValentDevice  *device;
  ValentChannel *channel;
  ValentChannel *endpoint;
  JsonNode      *packets;
} DeviceFixture;

static JsonNode *
create_pair_packet (gboolean pair,
                    gboolean is_request)
{
  g_autoptr (JsonBuilder) builder = NULL;

  valent_packet_init (&builder, "kdeconnect.pair");
  json_builder_set_member_name (builder, "pair");
  json_builder_add_boolean_value (builder, pair);

  if (is_request)
    {
      int64_t timestamp = (int64_t)floor (valent_timestamp_ms () / 1000);

      json_builder_set_member_name (builder, "timestamp");
      json_builder_add_int_value (builder, timestamp);
    }

  return valent_packet_end (&builder);
}

static inline gboolean
valent_device_get_connected (ValentDevice *device)
{
  return (valent_device_get_state (device) & VALENT_DEVICE_STATE_CONNECTED) != 0;
}

static inline gboolean
valent_device_get_paired (ValentDevice *device)
{
  return (valent_device_get_state (device) & VALENT_DEVICE_STATE_PAIRED) != 0;
}

static void
device_fixture_set_up (DeviceFixture *fixture,
                       gconstpointer  user_data)
{
  JsonNode *identity, *peer_identity;

  fixture->packets = valent_test_load_json ("core.json");
  identity = json_object_get_member (json_node_get_object (fixture->packets),
                                     "identity");
  peer_identity = json_object_get_member (json_node_get_object (fixture->packets),
                                          "peer-identity");

  /* Init channels & device */
  valent_test_channel_pair (identity,
                            peer_identity,
                            &fixture->channel,
                            &fixture->endpoint);
  fixture->device = valent_device_new_full (NULL, peer_identity);
}

static void
device_fixture_tear_down (DeviceFixture *fixture,
                          gconstpointer  user_data)
{
  valent_channel_close (fixture->endpoint, NULL, NULL);
  v_await_finalize_object (fixture->endpoint);
  v_await_finalize_object (fixture->device);
  v_await_finalize_object (fixture->channel);

  g_clear_pointer (&fixture->packets, json_node_unref);
}

/*
 * Packet Helpers
 */
static void
endpoint_expect_packet_cb (ValentChannel  *channel,
                           GAsyncResult   *result,
                           JsonNode      **packet)
{
  g_autoptr (GError) error = NULL;

  *packet = valent_channel_read_packet_finish (channel, result, &error);
  g_assert_no_error (error);
}

static void
endpoint_expect_packet_pair (DeviceFixture *fixture,
                             gboolean       pair)
{
  g_autoptr (JsonNode) packet = NULL;

  valent_channel_read_packet (fixture->endpoint,
                              NULL,
                              (GAsyncReadyCallback)endpoint_expect_packet_cb,
                              &packet);
  valent_test_await_pointer (&packet);

  v_assert_packet_type (packet, "kdeconnect.pair");
  v_assert_packet_field (packet, "pair");

  if (pair)
    v_assert_packet_true (packet, "pair");
  else
    v_assert_packet_false (packet, "pair");
}

static void
endpoint_expect_packet_echo (DeviceFixture *fixture,
                             JsonNode      *packet)
{
  g_autoptr (JsonNode) echo = NULL;

  valent_channel_read_packet (fixture->endpoint,
                              NULL,
                              (GAsyncReadyCallback)endpoint_expect_packet_cb,
                              &echo);
  valent_test_await_pointer (&echo);

  v_assert_packet_type (echo, "kdeconnect.mock.echo");
}

static void
endpoint_send_packet (DeviceFixture *fixture,
                      JsonNode      *packet)
{
  g_assert (fixture != NULL);
  g_assert (VALENT_IS_PACKET (packet));

  valent_channel_write_packet (fixture->endpoint, packet, NULL, NULL, NULL);
  valent_test_await_signal (fixture->device, "notify::state");
}

static inline void
device_fixture_set_paired (DeviceFixture *fixture,
                           gboolean       paired)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);

  if (paired)
    {
      g_autoptr (JsonNode) accept = NULL;

      g_action_group_activate_action (actions, "pair", NULL);
      endpoint_expect_packet_pair (fixture, TRUE);

      accept = create_pair_packet (TRUE, FALSE);
      endpoint_send_packet (fixture, accept);
    }
  else
    {
      g_action_group_activate_action (actions, "unpair", NULL);
      endpoint_expect_packet_pair (fixture, FALSE);
    }
}

/*
 * First test constructing a device before using the fixture
 */
static void
test_device_new (void)
{
  ValentDevice *device = NULL;
  g_autoptr (ValentContext) context = NULL;
  g_autofree char *device_id = NULL;
  g_autofree char *icon_name = NULL;
  g_autofree char *id = NULL;
  g_autofree char *name = NULL;
  ValentDeviceState state = VALENT_DEVICE_STATE_NONE;

  GMenuModel *menu;

  device_id = valent_device_generate_id ();
  device = g_object_new (VALENT_TYPE_DEVICE,
                         "id", device_id,
                         NULL);
  g_assert_true (VALENT_IS_DEVICE (device));

  g_object_get (device,
                "context",   &context,
                "icon-name", &icon_name,
                "id",        &id,
                "name",      &name,
                "state",     &state,
                NULL);

  /* Everything but `context` and `id` should be %FALSE or %NULL
   */
  g_assert_true (VALENT_IS_CONTEXT (context));
  g_assert_cmpstr (id, ==, device_id);
  g_assert_null (icon_name);
  g_assert_null (name);
  g_assert_cmpuint (state, ==, VALENT_DEVICE_STATE_NONE);

  menu = valent_device_get_menu (device);
  g_assert_true (G_IS_MENU (menu));

  v_await_finalize_object (device);
}

/*
 * Now test handling an identity packet with the fixture
 */
static void
test_device_basic (DeviceFixture *fixture,
                   gconstpointer  user_data)
{
  g_autoptr (ValentContext) context = NULL;
  g_autofree char *id = NULL;
  g_autofree char *name = NULL;
  g_autofree char *icon_name = NULL;
  ValentDeviceState state = VALENT_DEVICE_STATE_NONE;

  /* Test properties */
  g_object_get (fixture->device,
                "context",          &context,
                "id",               &id,
                "name",             &name,
                "icon-name",        &icon_name,
                "state",            &state,
                NULL);

  g_assert_true (VALENT_IS_CONTEXT (context));
  g_assert_true (valent_device_validate_id (id));
  g_assert_cmpstr (valent_device_get_id (fixture->device), ==, id);
  g_assert_cmpstr (name, ==, "Test Device");
  g_assert_cmpstr (valent_device_get_name (fixture->device), ==, "Test Device");
  g_assert_cmpstr (icon_name, ==, "phone-symbolic");
  g_assert_cmpstr (valent_device_get_icon_name (fixture->device), ==, "phone-symbolic");
  g_assert_cmpuint (state, ==, VALENT_DEVICE_STATE_NONE);
  g_assert_cmpuint (valent_device_get_state (fixture->device), ==, VALENT_DEVICE_STATE_NONE);
}

static void
test_device_connecting (DeviceFixture *fixture,
                        gconstpointer  user_data)
{
  GListModel *channels = NULL;
  g_autoptr (ValentChannel) channel = NULL;

  channels = valent_device_get_channels (fixture->device);
  g_assert_true (G_IS_LIST_MODEL (channels));

  /* Connect */
  valent_device_add_channel (fixture->device, fixture->channel);
  g_assert_true (valent_device_get_connected (fixture->device));
  g_assert_cmpuint (g_list_model_get_n_items (channels), ==, 1);

  channel = g_list_model_get_item (channels, 0);
  g_assert_true (VALENT_IS_CHANNEL (channel));

  /* Disconnect */
  valent_object_destroy (VALENT_OBJECT (fixture->channel));
  g_assert_false (valent_device_get_connected (fixture->device));
  g_assert_cmpuint (g_list_model_get_n_items (channels), ==, 0);
}

/*
 * Test pairing
 */
static void
test_device_pairing (DeviceFixture *fixture,
                     gconstpointer  user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (JsonNode) pair_accept = NULL;
  g_autoptr (JsonNode) pair_request = NULL;
  g_autoptr (JsonNode) unpair = NULL;

  pair_accept = create_pair_packet (TRUE, FALSE);
  pair_request = create_pair_packet (TRUE, TRUE);
  unpair = create_pair_packet (FALSE, FALSE);

  /* Attach channel */
  valent_device_add_channel (fixture->device, fixture->channel);
  g_assert_true (valent_device_get_connected (fixture->device));
  g_assert_false (valent_device_get_paired (fixture->device));

  VALENT_TEST_CHECK ("Device can request pairing and handle rejection");
  g_action_group_activate_action (actions, "pair", NULL);
  endpoint_expect_packet_pair (fixture, TRUE);
  endpoint_send_packet (fixture, unpair);
  g_assert_false (valent_device_get_paired (fixture->device));

  VALENT_TEST_CHECK ("Device can request pairing and handle acceptance");
  g_action_group_activate_action (actions, "pair", NULL);
  endpoint_expect_packet_pair (fixture, TRUE);
  endpoint_send_packet (fixture, pair_accept);
  g_assert_true (valent_device_get_paired (fixture->device));

  VALENT_TEST_CHECK ("Device can accept a pair request");
  device_fixture_set_paired (fixture, FALSE);
  endpoint_send_packet (fixture, pair_request);
  g_assert_false (valent_device_get_paired (fixture->device));

  g_action_group_activate_action (actions, "pair", NULL);
  endpoint_expect_packet_pair (fixture, TRUE);
  g_assert_true (valent_device_get_paired (fixture->device));

  VALENT_TEST_CHECK ("Device can reject a pair request and enforce cooldown");
  device_fixture_set_paired (fixture, FALSE);
  endpoint_send_packet (fixture, pair_request);
  g_assert_false (valent_device_get_paired (fixture->device));

  g_action_group_activate_action (actions, "unpair", NULL);
  endpoint_expect_packet_pair (fixture, FALSE);
  g_assert_false (valent_device_get_paired (fixture->device));

  /* Immediate follow-up request during rejection cooldown is ignored */
  valent_channel_write_packet (fixture->endpoint, pair_request, NULL, NULL, NULL);
  endpoint_expect_packet_pair (fixture, FALSE);
  g_assert_cmpuint (valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIR_INCOMING, ==, 0);

  if (g_test_subprocess ())
    {
      VALENT_TEST_CHECK ("Device can handle unsolicited pair accept");
      endpoint_send_packet (fixture, pair_accept);
      g_assert_false (valent_device_get_paired (fixture->device));
    }
  g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
  g_test_trap_assert_stderr ("*expected \"timestamp\" field*");
  g_test_trap_assert_failed ();

  VALENT_TEST_CHECK ("Device can unpair");
  g_action_group_activate_action (actions, "unpair", NULL);
  endpoint_expect_packet_pair (fixture, FALSE);
  g_assert_false (valent_device_get_paired (fixture->device));
}

static void
test_device_pairing_rate_limit (DeviceFixture *fixture,
                                gconstpointer  user_data)
{
  g_autoptr (JsonNode) pair_request = create_pair_packet (TRUE, TRUE);
  g_autoptr (JsonNode) pair_cancel = create_pair_packet (FALSE, FALSE);

  valent_device_add_channel (fixture->device, fixture->channel);

  /* Repeated request/cancel cycles from peer trip the per-device rate limit */
  for (unsigned int i = 0; i < 3; i++)
    {
      endpoint_send_packet (fixture, pair_request);
      g_assert_cmpuint (valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIR_INCOMING, !=, 0);

      endpoint_send_packet (fixture, pair_cancel);
      g_assert_cmpuint (valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIR_INCOMING, ==, 0);
    }

  valent_channel_write_packet (fixture->endpoint, pair_request, NULL, NULL, NULL);
  endpoint_expect_packet_pair (fixture, FALSE);
  g_assert_cmpuint (valent_device_get_state (fixture->device) & VALENT_DEVICE_STATE_PAIR_INCOMING, ==, 0);
}

static JsonNode *
deep_copy_packet (JsonNode *packet)
{
  g_autofree char *json = json_to_string (packet, FALSE);

  return json_from_string (json, NULL);
}

static void
test_device_certificate_pinning (DeviceFixture *fixture,
                                 gconstpointer  user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  JsonNode *identity = json_object_get_member (json_node_get_object (fixture->packets),
                                               "identity");
  JsonNode *peer_identity = json_object_get_member (json_node_get_object (fixture->packets),
                                                    "peer-identity");
  g_autoptr (JsonNode) fail_identity = deep_copy_packet (identity);
  g_autoptr (JsonNode) fail_peer_identity = deep_copy_packet (peer_identity);
  g_autoptr (ValentChannel) forged_channel = NULL;
  g_autoptr (ValentChannel) forged_endpoint = NULL;
  g_autoptr (ValentChannel) retry_channel = NULL;
  g_autoptr (ValentChannel) retry_endpoint = NULL;
  g_autoptr (ValentDevice) fail_device = NULL;
  DeviceFixture fail_fixture = { 0, };
  ValentContext *context = NULL;
  ValentContext *fail_context = NULL;
  g_autoptr (GFile) certificate_file = NULL;
  g_autoptr (GFile) fail_certificate_file = NULL;
  g_autoptr (JsonNode) pair_accept = NULL;
  g_autoptr (GError) io_error = NULL;
  const GError *error = NULL;

  valent_device_add_channel (fixture->device, fixture->channel);
  device_fixture_set_paired (fixture, TRUE);
  g_assert_true (valent_device_get_paired (fixture->device));

  valent_object_destroy (VALENT_OBJECT (fixture->channel));
  g_assert_false (valent_device_get_connected (fixture->device));

  /* A channel with a different peer certificate must be rejected when paired */
  valent_test_channel_pair (identity,
                            peer_identity,
                            &forged_channel,
                            &forged_endpoint);
  g_test_expect_message ("valent-device",
                         G_LOG_LEVEL_WARNING,
                         "*failed verification (G_TLS_CERTIFICATE_UNKNOWN_CA)*");
  valent_device_add_channel (fixture->device, forged_channel);
  g_test_assert_expected_messages ();

  g_assert_false (valent_device_get_connected (fixture->device));
  error = valent_device_get_error (fixture->device);
  g_assert_nonnull (error);
  g_assert_error (error, G_TLS_ERROR, G_TLS_ERROR_BAD_CERTIFICATE);
  valent_channel_close (forged_endpoint, NULL, NULL);

  /* A missing pinned certificate on a paired device must fail closed */
  context = valent_device_get_context (fixture->device);
  certificate_file = valent_context_get_config_file (context, "certificate.pem");
  g_assert_true (g_file_delete (certificate_file, NULL, &io_error));
  g_assert_no_error (io_error);

  valent_test_channel_pair (identity,
                            peer_identity,
                            &retry_channel,
                            &retry_endpoint);
  g_test_expect_message ("valent-device",
                         G_LOG_LEVEL_WARNING,
                         "*failed verification (G_TLS_CERTIFICATE_UNKNOWN_CA)*");
  valent_device_add_channel (fixture->device, retry_channel);
  g_test_assert_expected_messages ();
  g_assert_false (valent_device_get_connected (fixture->device));
  error = valent_device_get_error (fixture->device);
  g_assert_nonnull (error);
  g_assert_error (error, G_TLS_ERROR, G_TLS_ERROR_BAD_CERTIFICATE);
  valent_channel_close (retry_endpoint, NULL, NULL);

  /* Unpairing clears the pinned certificate and error state */
  g_action_group_activate_action (actions, "unpair", NULL);
  g_assert_false (valent_device_get_paired (fixture->device));
  g_assert_null (valent_device_get_error (fixture->device));

  /* Failure to persist certificate.pem while pairing must fail closed */
  valent_test_channel_pair (fail_identity,
                            fail_peer_identity,
                            &fail_fixture.channel,
                            &fail_fixture.endpoint);
  fail_device = valent_device_new_full (NULL, fail_peer_identity);
  fail_fixture.device = fail_device;
  valent_device_add_channel (fail_device, fail_fixture.channel);

  fail_context = valent_device_get_context (fail_device);
  fail_certificate_file = valent_context_get_config_file (fail_context, "certificate.pem");
  g_assert_true (g_file_make_directory_with_parents (fail_certificate_file, NULL, &io_error));
  g_assert_no_error (io_error);

  g_action_group_activate_action (G_ACTION_GROUP (fail_device), "pair", NULL);
  endpoint_expect_packet_pair (&fail_fixture, TRUE);

  pair_accept = create_pair_packet (TRUE, FALSE);
  g_test_expect_message ("valent-device",
                         G_LOG_LEVEL_WARNING,
                         "*failed to write*");
  endpoint_send_packet (&fail_fixture, pair_accept);
  g_test_assert_expected_messages ();
  endpoint_expect_packet_pair (&fail_fixture, FALSE);

  g_assert_false (valent_device_get_paired (fail_device));
  g_assert_nonnull (valent_device_get_error (fail_device));
  g_file_delete (fail_certificate_file, NULL, NULL);
  valent_channel_close (fail_fixture.endpoint, NULL, NULL);
  v_await_finalize_object (fail_fixture.endpoint);
  valent_object_destroy (VALENT_OBJECT (fail_device));
  g_clear_object (&fail_device);
  v_await_finalize_object (fail_fixture.channel);
}

static void
test_device_verification_key (DeviceFixture *fixture,
                              gconstpointer  user_data)
{
  g_autoptr (ValentDevice) endpoint_device = NULL;
  JsonNode *endpoint_identity = NULL;
  g_autofree char *channel_verification = NULL;
  g_autofree char *endpoint_verification = NULL;

  endpoint_identity = valent_channel_get_peer_identity (fixture->endpoint);
  endpoint_device = valent_device_new_full (NULL, endpoint_identity);

  /* Check verification key */
  channel_verification = valent_device_get_verification_key (fixture->device);
  endpoint_verification = valent_device_get_verification_key (endpoint_device);
  g_assert_null (channel_verification);
  g_assert_null (endpoint_verification);

  /* Attach channel */
  valent_device_add_channel (fixture->device, fixture->channel);
  g_assert_true (valent_device_get_connected (fixture->device));
  g_assert_false (valent_device_get_paired (fixture->device));

  valent_device_add_channel (endpoint_device, fixture->endpoint);
  g_assert_true (valent_device_get_connected (endpoint_device));
  g_assert_false (valent_device_get_paired (endpoint_device));

  /* Check verification key */
  channel_verification = valent_device_get_verification_key (fixture->device);
  endpoint_verification = valent_device_get_verification_key (endpoint_device);
  g_assert_nonnull (channel_verification);
  g_assert_nonnull (endpoint_verification);
  g_assert_cmpstr (channel_verification, ==, endpoint_verification);

  /* Detach channel */
  valent_object_destroy (VALENT_OBJECT (fixture->channel));
  g_assert_false (valent_device_get_connected (fixture->device));
  valent_object_destroy (VALENT_OBJECT (fixture->endpoint));
  g_assert_false (valent_device_get_connected (endpoint_device));

  // TODO: this shouldn't be necessary
  valent_object_destroy (VALENT_OBJECT (endpoint_device));
}

/*
 * Device Actions
 */
static void
test_device_actions (DeviceFixture *fixture,
                     gconstpointer  user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_auto (GStrv) action_names = NULL;
  gboolean has_action = FALSE;
  gboolean enabled = FALSE;
  const GVariantType *parameter_type = NULL;
  const GVariantType *state_type = NULL;
  GVariant *state_hint = NULL;
  GVariant *state = NULL;
  gboolean watch = FALSE;
  PeasPluginInfo *plugin_info;
  g_autoptr (JsonNode) packet = NULL;

  /* Attach channel */
  valent_device_add_channel (fixture->device, fixture->channel);
  device_fixture_set_paired (fixture, TRUE);

  action_names = g_action_group_list_actions (actions);
  g_assert_cmpuint (g_strv_length (action_names), ==, 5);
  g_assert_false (g_action_group_get_action_enabled (actions, "remove"));

  valent_test_watch_signal (actions, "action-added", &watch);
  valent_test_watch_signal (actions, "action-enabled-changed", &watch);
  valent_test_watch_signal (actions, "action-removed", &watch);
  valent_test_watch_signal (actions, "action-state-changed", &watch);

  /* Query */
  has_action = g_action_group_query_action (actions,
                                            "mock.state",
                                            &enabled,
                                            &parameter_type,
                                            &state_type,
                                            &state_hint,
                                            &state);
  g_assert_true (has_action);
  g_assert_true (enabled);
  g_assert_null (parameter_type);
  g_assert_true (g_variant_type_equal (state_type, G_VARIANT_TYPE_BOOLEAN));
  g_assert_null (state_hint);
  g_assert_true (g_variant_get_boolean (state));
  g_clear_pointer (&state, g_variant_unref);

  /* Change State */
  g_action_group_change_action_state (actions,
                                      "mock.state",
                                      g_variant_new_boolean (FALSE));
  valent_test_await_boolean (&watch);

  state = g_action_group_get_action_state (actions, "mock.state");
  g_assert_false (g_variant_get_boolean (state));
  g_clear_pointer (&state, g_variant_unref);

  /* Enable/Disable */
  device_fixture_set_paired (fixture, FALSE);
  valent_test_await_boolean (&watch);

  device_fixture_set_paired (fixture, TRUE);
  valent_test_await_boolean (&watch);

  /* Activate */
  g_action_group_activate_action (actions, "mock.echo", NULL);
  valent_channel_read_packet (fixture->endpoint,
                              NULL,
                              (GAsyncReadyCallback)endpoint_expect_packet_cb,
                              &packet);
  valent_test_await_pointer (&packet);

  v_assert_packet_type (packet, "kdeconnect.mock.echo");

  /* Add/Remove */
  plugin_info = peas_engine_get_plugin_info (valent_get_plugin_engine (),
                                             "mock");

  peas_engine_unload_plugin (valent_get_plugin_engine (), plugin_info);
  g_assert_false (g_action_group_has_action (actions, "mock.echo"));
  valent_test_await_boolean (&watch);

  peas_engine_load_plugin (valent_get_plugin_engine (), plugin_info);
  g_assert_true (g_action_group_has_action (actions, "mock.echo"));
  valent_test_await_boolean (&watch);

  valent_test_watch_clear (actions, &watch);
}

static inline void
_valent_device_toggle_plugin (ValentDevice   *device,
                              PeasPluginInfo *plugin_info)
{
  g_autofree char *path = NULL;
  g_autoptr (GSettings) settings = NULL;
  gboolean enabled;

  g_assert_true (VALENT_IS_DEVICE (device));
  g_assert_true (PEAS_IS_PLUGIN_INFO (plugin_info));

  path = g_strdup_printf ("/io/github/msinphilpk/valentms/device/%s/plugin/%s/",
                          valent_device_get_id (device),
                          peas_plugin_info_get_module_name (plugin_info));
  settings = g_settings_new_with_path ("io.github.msinphilpk.ValentMS.Plugin", path);

  enabled = g_settings_get_boolean (settings, "enabled");
  g_settings_set_boolean (settings, "enabled", !enabled);
}

static void
test_device_plugins (DeviceFixture *fixture,
                     gconstpointer  user_data)
{
  PeasEngine *engine;
  unsigned int n_plugins = 0;

  engine = valent_get_plugin_engine ();
  n_plugins = g_list_model_get_n_items (G_LIST_MODEL (engine));

  VALENT_TEST_CHECK ("Device can unload plugins");
  for (unsigned int i = 0; i < n_plugins; i++)
    {
      g_autoptr (PeasPluginInfo) plugin_info = NULL;

      plugin_info = g_list_model_get_item (G_LIST_MODEL (engine), i);
      if (peas_engine_provides_extension (engine, plugin_info, VALENT_TYPE_DEVICE_PLUGIN))
        peas_engine_unload_plugin (engine, plugin_info);
    }

  VALENT_TEST_CHECK ("Device can load plugins");
  for (unsigned int i = 0; i < n_plugins; i++)
    {
      g_autoptr (PeasPluginInfo) plugin_info = NULL;

      plugin_info = g_list_model_get_item (G_LIST_MODEL (engine), i);
      peas_engine_load_plugin (engine, plugin_info);
    }

  VALENT_TEST_CHECK ("Device can disable plugins");
  for (unsigned int i = 0; i < n_plugins; i++)
    {
      g_autoptr (PeasPluginInfo) plugin_info = NULL;

      plugin_info = g_list_model_get_item (G_LIST_MODEL (engine), i);
      if (peas_engine_provides_extension (engine, plugin_info, VALENT_TYPE_DEVICE_PLUGIN))
        _valent_device_toggle_plugin (fixture->device, plugin_info);
    }

  VALENT_TEST_CHECK ("Device can enable plugins");
  for (unsigned int i = 0; i < n_plugins; i++)
    {
      g_autoptr (PeasPluginInfo) plugin_info = NULL;

      plugin_info = g_list_model_get_item (G_LIST_MODEL (engine), i);
      if (peas_engine_provides_extension (engine, plugin_info, VALENT_TYPE_DEVICE_PLUGIN))
        _valent_device_toggle_plugin (fixture->device, plugin_info);
    }
}

/*
 * Packet Handling
 */
static void
test_handle_packet (DeviceFixture *fixture,
                    gconstpointer  user_data)
{
  g_autoptr (JsonNode) packet = NULL;

  packet = valent_packet_new ("kdeconnect.mock.echo");

  valent_device_add_channel (fixture->device, fixture->channel);
  g_assert_true (valent_device_get_connected (fixture->device));

  /* Local device is paired, we expect to receive the echo */
  device_fixture_set_paired (fixture, TRUE);
  g_assert_true (valent_device_get_paired (fixture->device));

  valent_channel_write_packet (fixture->endpoint, packet, NULL, NULL, NULL);
  endpoint_expect_packet_echo (fixture, packet);

  /* Local device is unpaired, we expect to receive a pair packet informing us
   * that the device is unpaired. */
  device_fixture_set_paired (fixture, FALSE);
  g_assert_false (valent_device_get_paired (fixture->device));

  valent_channel_write_packet (fixture->endpoint, packet, NULL, NULL, NULL);
  endpoint_expect_packet_pair (fixture, FALSE);
}

static void
send_available_cb (ValentDevice *device,
                   GAsyncResult *result,
                   gboolean     *done)
{
  g_autoptr (GError) error = NULL;

  valent_device_send_packet_finish (device, result, &error);
  g_assert_no_error (error);

  if (done != NULL)
    *done = TRUE;
}

static void
send_disconnected_cb (ValentDevice *device,
                      GAsyncResult *result,
                      gboolean     *done)
{
  g_autoptr (GError) error = NULL;

  valent_device_send_packet_finish (device, result, &error);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED);

  if (done != NULL)
    *done = TRUE;
}

static void
send_unpaired_cb (ValentDevice *device,
                  GAsyncResult *result,
                  gboolean     *done)
{
  g_autoptr (GError) error = NULL;

  valent_device_send_packet_finish (device, result, &error);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);

  if (done != NULL)
    *done = TRUE;
}

static void
test_send_packet (DeviceFixture *fixture,
                  gconstpointer  user_data)
{
  g_autoptr (JsonNode) pair_request = create_pair_packet (TRUE, TRUE);
  g_autoptr (JsonNode) packet = valent_packet_new ("kdeconnect.mock.echo");
  gboolean done = FALSE;

  VALENT_TEST_CHECK ("Device refuses to send packets when disconnected");
  g_assert_false (valent_device_get_connected (fixture->device));
  g_assert_false (valent_device_get_paired (fixture->device));

  valent_device_send_packet (fixture->device,
                             pair_request,
                             NULL,
                             (GAsyncReadyCallback)send_disconnected_cb,
                             &done);
  valent_test_await_boolean (&done);

  VALENT_TEST_CHECK ("Device refuses to send packets when unpaired");
  valent_device_add_channel (fixture->device, fixture->channel);
  g_assert_true (valent_device_get_connected (fixture->device));
  g_assert_false (valent_device_get_paired (fixture->device));

  valent_device_send_packet (fixture->device,
                             packet,
                             NULL,
                             (GAsyncReadyCallback)send_unpaired_cb,
                             &done);
  valent_test_await_boolean (&done);

  VALENT_TEST_CHECK ("Device allows sending packets when connected and paired");
  device_fixture_set_paired (fixture, TRUE);
  g_assert_true (valent_device_get_connected (fixture->device));
  g_assert_true (valent_device_get_paired (fixture->device));

  valent_device_send_packet (fixture->device,
                             pair_request,
                             NULL,
                             (GAsyncReadyCallback)send_available_cb,
                             &done);
  valent_test_await_boolean (&done);
}

static void
test_device_validate_id (void)
{
  /* See: https://invent.kde.org/network/kdeconnect-android/-/blob/master/tests/org/kde/kdeconnect/DeviceTest.kt
   */
  static struct
  {
    const char *id;
    gboolean    valid;
  } ids[] = {
    // Ideal (hexadecimal; 32 bytes)
    {
      .id = "27456e3cfe5c420896a7c0caeec5e5a0",
      .valid = TRUE,
    },
    {
      .id = "27456E3CfE5C420896A7C0CAEEC5E5A0",
      .valid = TRUE,
    },

    // Compliant (alphanumeric; 32, 38 bytes)
    {
      .id = "abcdefghijklmnopqrstuvwxyz012345",
      .valid = TRUE,
    },
    {
      .id = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ab",
      .valid = TRUE,
    },

    // Backwards compatible (UUIDv4; 36, 36, 38 bytes)
    {
      .id = "27456e3c-fe5c-4208-96a7-c0caeec5e5a0",
      .valid = TRUE,
    },
    {
      .id = "27456e3c_fe5c_4208_96a7_c0caeec5e5a0",
      .valid = TRUE,
    },
    {
      .id = "_27456e3c_fe5c_4208_96a7_c0caeec5e5a0_",
      .valid = TRUE,
    },

    // Invalid length (numeric; 39, 31, 0 bytes)
    {
      .id = "123456789012345678901234567890123456789",
      .valid = FALSE,
    },
    {
      .id = "1234567890123456789012345678901",
      .valid = FALSE,
    },
    {
      .id = "",
      .valid = FALSE,
    },

    // Invalid characters (32, 34 bytes)
    {
      .id = "!@#$%^&*()!@#$%^&*()!@#$%^&*()!@",
      .valid = FALSE,
    },
    {
      .id = "من بی تو خودم نیستم",
      .valid = FALSE,
    },
  };

  for (size_t i = 0; i < G_N_ELEMENTS (ids); i++)
    {
      if (ids[i].valid)
        g_assert_true (valent_device_validate_id (ids[i].id));
      else
        g_assert_false (valent_device_validate_id (ids[i].id));
    }
}

static void
test_device_sanitize_name (DeviceFixture *fixture,
                           gconstpointer  user_data)
{
  JsonNode *peer_identity = json_object_get_member (json_node_get_object (fixture->packets),
                                                    "peer-identity");
  g_autoptr (JsonNode) slash_identity = deep_copy_packet (peer_identity);
  g_autoptr (JsonNode) only_slashes_identity = deep_copy_packet (peer_identity);
  g_autoptr (ValentDevice) device = NULL;
  const char *device_id = NULL;

  valent_packet_get_string (peer_identity, "deviceId", &device_id);

  json_object_set_string_member (valent_packet_get_body (slash_identity),
                                 "deviceName",
                                 "Work/Phone\\1");
  device = valent_device_new_full (NULL, slash_identity);
  g_assert_cmpstr (valent_device_get_name (device), ==, "WorkPhone1");
  valent_object_destroy (VALENT_OBJECT (device));
  g_clear_object (&device);

  json_object_set_string_member (valent_packet_get_body (only_slashes_identity),
                                 "deviceName",
                                 "//\\\\");
  g_test_expect_message ("valent-device",
                         G_LOG_LEVEL_WARNING,
                         "*could not be sanitized*");
  device = valent_device_new_full (NULL, only_slashes_identity);
  g_test_assert_expected_messages ();
  g_assert_cmpstr (valent_device_get_name (device), ==, device_id);
  valent_object_destroy (VALENT_OBJECT (device));
}

static void
test_device_validate_name (void)
{
  /* See: https://invent.kde.org/network/kdeconnect-android/-/blob/master/tests/org/kde/kdeconnect/DeviceTest.kt
   */
  static struct
  {
    const char *name;
    gboolean    valid;
  } names[] = {
    {
      .name = "MyDevice",
      .valid = TRUE,
    },
    {
      .name = "    ",
      .valid = FALSE,
    },
    {
      .name = "<><><><><><><><><>",
      .valid = FALSE,
    },
  };

  for (size_t i = 0; i < G_N_ELEMENTS (names); i++)
    {
      if (names[i].valid)
        g_assert_true (valent_device_validate_name (names[i].name));
      else
        g_assert_false (valent_device_validate_name (names[i].name));
    }
}

static void
fuzz_device_send_json (DeviceFixture *fixture,
                       const char    *json)
{
  g_autoptr (JsonParser) parser = NULL;
  JsonNode *packet;

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, -1, NULL))
    return;

  packet = json_parser_get_root (parser);
  if (!VALENT_IS_PACKET (packet))
    return;

  valent_channel_write_packet (fixture->endpoint, packet, NULL, NULL, NULL);
  valent_test_await_pending ();
}

static void
test_device_fuzz (DeviceFixture *fixture,
                  gconstpointer  user_data)
{
  static const char * const schemas[] = {
    "/tests/kdeconnect.pair.json",
    "/tests/kdeconnect.json",
  };
  g_auto (GStrv) identity_instances = NULL;
  GLogLevelFlags old_fatal;

  old_fatal = valent_test_fuzz_begin ();

  /* Fuzz identity packet construction */
  identity_instances = valent_test_schema_generate ("/tests/kdeconnect.identity.json");
  if (identity_instances != NULL)
    {
      g_autoptr (JsonParser) parser = json_parser_new ();

      for (size_t i = 0; identity_instances[i] != NULL; i++)
        {
          g_autoptr (ValentDevice) device = NULL;
          JsonNode *packet;
          const char *device_id = NULL;
          const char *device_name = NULL;

          if (!json_parser_load_from_data (parser, identity_instances[i], -1, NULL))
            continue;

          packet = json_parser_get_root (parser);
          if (!VALENT_IS_PACKET (packet))
            continue;

          if (valent_packet_get_string (packet, "deviceId", &device_id))
            valent_device_validate_id (device_id);

          if (valent_packet_get_string (packet, "deviceName", &device_name))
            valent_device_validate_name (device_name);

          device = valent_device_new_full (NULL, packet);
          if (device != NULL)
            {
              valent_object_destroy (VALENT_OBJECT (device));
              g_clear_object (&device);
            }
        }
    }

  /* Fuzz packet handling while paired and unpaired */
  valent_device_add_channel (fixture->device, fixture->channel);
  device_fixture_set_paired (fixture, TRUE);
  for (size_t s = 0; s < G_N_ELEMENTS (schemas); s++)
    {
      g_auto (GStrv) instances = NULL;

      instances = valent_test_schema_generate (schemas[s]);
      if (instances == NULL)
        continue;

      for (size_t i = 0; instances[i] != NULL; i++)
        fuzz_device_send_json (fixture, instances[i]);
    }

  device_fixture_set_paired (fixture, FALSE);
  for (size_t s = 0; s < G_N_ELEMENTS (schemas); s++)
    {
      g_auto (GStrv) instances = NULL;

      instances = valent_test_schema_generate (schemas[s]);
      if (instances == NULL)
        continue;

      for (size_t i = 0; instances[i] != NULL; i++)
        fuzz_device_send_json (fixture, instances[i]);
    }

  valent_test_fuzz_end (old_fatal);
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_test_add_func ("/libvalent/device/device/new",
                   test_device_new);

  g_test_add ("/libvalent/device/device/basic",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_basic,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/connecting",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_connecting,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/pairing",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_pairing,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/pairing-rate-limit",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_pairing_rate_limit,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/certificate-pinning",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_certificate_pinning,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/verification-key",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_verification_key,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/actions",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_actions,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/plugins",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_plugins,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/handle-packet",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_handle_packet,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/send-packet",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_send_packet,
              device_fixture_tear_down);

  g_test_add ("/libvalent/device/device/fuzz",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_fuzz,
              device_fixture_tear_down);

  g_test_add_func ("/libvalent/device/device-validate-id",
                   test_device_validate_id);

  g_test_add ("/libvalent/device/device-sanitize-name",
              DeviceFixture, NULL,
              device_fixture_set_up,
              test_device_sanitize_name,
              device_fixture_tear_down);

  g_test_add_func ("/libvalent/device/device-validate-name",
                   test_device_validate_name);

  return g_test_run ();
}

