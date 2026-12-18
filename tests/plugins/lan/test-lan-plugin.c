// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#include "config.h"

#include <time.h>

#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <gnutls/gnutls.h>
#include <gnutls/x509.h>
#include <valent.h>
#include <libvalent-test.h>

#include "valent-lan-utils.h"
#include "valent-lan-channel.h"
#include "valent-lan-channel-service.h"

#define HANDSHAKE_TIMEOUT_MS            (1100)
#define IDENTITY_BUFFER_MAX             (8192)

/* NOTE: These ports must be between 1716-1764 or they will trigger an error.
 *       Port 1716 is still avoided, since it would conflict with a running
 *       service when testing on a real system.
 */
#define ENDPOINT_ADDR                   "127.0.0.1:1717"
#define ENDPOINT_HOST                   "127.0.0.1"
#define ENDPOINT_PORT                   (1717)
#define SERVICE_ADDR                    "127.0.0.1:1718"
#define SERVICE_HOST                    "127.0.0.1"
#define SERVICE_PORT                    (1718)

#define TEST_INCOMING_IDENTITY_OVERSIZE "/plugins/lan/incoming-identity-oversize"
#define TEST_INCOMING_IDENTITY_TIMEOUT  "/plugins/lan/incoming-identity-timeout"
#define TEST_INCOMING_INVALID_ID        "/plugins/lan/incoming-invalid-id"
#define TEST_INCOMING_INVALID_NAME      "/plugins/lan/incoming-invalid-name"
#define TEST_OUTGOING_IDENTITY_OVERSIZE "/plugins/lan/outgoing-identity-oversize"
#define TEST_OUTGOING_IDENTITY_TIMEOUT  "/plugins/lan/outgoing-identity-timeout"
#define TEST_OUTGOING_INVALID_ID        "/plugins/lan/outgoing-invalid-id"
#define TEST_OUTGOING_INVALID_NAME      "/plugins/lan/outgoing-invalid-name"
#define TEST_INCOMING_TLS_CERTIFICATE   "/plugins/lan/incoming-tls-certificate"
#define TEST_OUTGOING_TLS_CERTIFICATE   "/plugins/lan/outgoing-tls-certificate"
#define TEST_INCOMING_TLS_IDENTITY      "/plugins/lan/incoming-tls-common-name"
#define TEST_OUTGOING_TLS_IDENTITY      "/plugins/lan/outgoing-tls-common-name"
#define TEST_UDP_SPOOFED_ADDRESS_1      "/plugins/lan/udp-spoofed-address-1"
#define TEST_UDP_SPOOFED_ADDRESS_2      "/plugins/lan/udp-spoofed-address-2"


typedef struct
{
  ValentChannelService *service;
  ValentChannel        *channel;
  JsonNode             *packets;

  /* Endpoint */
  ValentChannel        *endpoint;
  GTlsCertificate      *peer_certificate;
  JsonNode             *peer_identity;
  GSocket              *socket;

  gpointer              data;
} LanTestFixture;

static GSocket *
create_socket (void)
{
  GError *error = NULL;
  GSocket *socket;
  g_autoptr (GInetAddress) iaddr = NULL;
  g_autoptr (GSocketAddress) saddr = NULL;

  socket = g_socket_new (G_SOCKET_FAMILY_IPV6,
                         G_SOCKET_TYPE_DATAGRAM,
                         G_SOCKET_PROTOCOL_UDP,
                         &error);
  g_assert_no_error (error);

  iaddr = g_inet_address_new_any (G_SOCKET_FAMILY_IPV6);
  saddr = g_inet_socket_address_new (iaddr, ENDPOINT_PORT);

  if (g_socket_bind (socket, saddr, TRUE, &error))
    g_socket_set_broadcast (socket, TRUE);

  g_assert_no_error (error);
  g_assert_true (g_socket_speaks_ipv4 (socket));

  return socket;
}

static void
lan_service_fixture_set_up (LanTestFixture *fixture,
                            gconstpointer   user_data)
{
  PeasEngine *engine;
  PeasPluginInfo *plugin_info;
  g_autoptr (ValentContext) context = NULL;
  const char *peer_id = NULL;
  GError *error = NULL;

  engine = valent_get_plugin_engine ();
  plugin_info = peas_engine_get_plugin_info (engine, "lan");
  context = valent_context_new (NULL, "plugin", "lan");

  fixture->packets = valent_test_load_json ("plugin-lan.json");
  fixture->peer_identity = json_object_get_member (json_node_get_object (fixture->packets),
                                                   "peer-identity");
  fixture->socket = create_socket ();

  /* Generate peer certificate and update the identity packet.
   */
  fixture->peer_certificate = valent_certificate_new_sync (NULL, &error);
  g_assert_no_error (error);

  peer_id = valent_certificate_get_common_name (fixture->peer_certificate);
  json_object_set_string_member (valent_packet_get_body (fixture->peer_identity),
                                 "deviceId", peer_id);

  /* Prepare the local test service */
  fixture->service = g_object_new (VALENT_TYPE_LAN_CHANNEL_SERVICE,
                                   "context",           context,
                                   "plugin-info",       plugin_info,
                                   "broadcast-address", "127.0.0.255",
                                   "port",              SERVICE_PORT,
                                   NULL);
}

static void
lan_service_fixture_tear_down (LanTestFixture *fixture,
                               gconstpointer   user_data)
{
  if (fixture->service != NULL)
    {
      valent_object_destroy (VALENT_OBJECT (fixture->service));
      v_await_finalize_object (fixture->service);
    }

  if (fixture->channel != NULL)
    {
      valent_object_destroy (VALENT_OBJECT (fixture->channel));
      v_await_finalize_object (fixture->channel);
    }

  if (fixture->endpoint != NULL)
    {
      valent_object_destroy (VALENT_OBJECT (fixture->endpoint));
      v_await_finalize_object (fixture->endpoint);
    }

  g_clear_pointer (&fixture->packets, json_node_unref);
  g_clear_object (&fixture->peer_certificate);
  g_clear_object (&fixture->socket);
}

/*
 * Test Service Callbacks
 */
static void
on_channel (ValentChannelService  *service,
            ValentChannel         *channel,
            ValentChannel        **channel_out)
{
  if (channel_out)
    g_set_object (channel_out, channel);
}

static void
valent_lan_connection_handshake_cb (GSocketConnection  *connection,
                                    GAsyncResult       *result,
                                    GIOStream         **stream)
{
  g_autoptr (GError) error = NULL;

  /* Demote errors so that tests abort on the service side
   */
  *stream = valent_lan_connection_handshake_finish (connection, result, &error);
  if (error != NULL)
    g_debug ("%s:%s(): %s", G_STRLOC, G_STRFUNC, error->message);
}

static void
valent_packet_from_stream_cb (GInputStream  *stream,
                              GAsyncResult  *result,
                              JsonNode     **packet_out)
{
  GError *error = NULL;

  *packet_out = valent_packet_from_stream_finish (stream, result, &error);
  g_assert_no_error (error);
  g_assert_true (VALENT_IS_PACKET (*packet_out));
}

static void
valent_packet_to_stream_cb (GOutputStream *stream,
                            GAsyncResult  *result,
                            gboolean      *done)
{
  GError *error = NULL;

  *done = valent_packet_to_stream_finish (stream, result, &error);
  g_assert_no_error (error);
  g_assert_true (*done);
}

/*
 * Incoming Broadcast (Outgoing Connection)
 */
static void
g_socket_listener_accept_cb (GSocketListener    *listener,
                             GAsyncResult       *result,
                             GSocketConnection **connection)
{
  GError *error = NULL;

  *connection = g_socket_listener_accept_finish (listener, result, NULL, &error);
  g_socket_listener_close (listener);
  g_assert_no_error (error);
  g_assert_true (G_IS_SOCKET_CONNECTION (*connection));
}

static void
test_lan_service_incoming_broadcast (LanTestFixture *fixture,
                                     gconstpointer   user_data)
{
  const char *test_name = g_test_get_path ();
  g_autoptr (GSocketListener) listener = NULL;
  g_autoptr (GSocketAddress) address = NULL;
  g_autofree char *identity_json = NULL;
  size_t identity_len;
  g_autoptr (GSocketConnection) connection = NULL;
  GTlsCertificate *peer_certificate = NULL;
  g_autoptr (JsonNode) peer_identity = NULL;
  const char *device_id = NULL;
  g_autoptr (GIOStream) tls_stream = NULL;
  int64_t protocol_version = VALENT_NETWORK_PROTOCOL_MAX;
  GError *error = NULL;

  VALENT_TEST_CHECK ("The service can be initialized");
  g_initable_init (G_INITABLE (fixture->service), NULL, &error);
  g_assert_no_error (error);

  /* Listen for an incoming TCP connection
   */
  listener = g_socket_listener_new ();
  if (!g_socket_listener_add_inet_port (listener, ENDPOINT_PORT, NULL, &error))
    g_assert_no_error (error);

  g_socket_listener_accept_async (listener,
                                  NULL,
                                  (GAsyncReadyCallback)g_socket_listener_accept_cb,
                                  &connection);

  VALENT_TEST_CHECK ("The service accepts UDP broadcasts from the network");
  address = g_inet_socket_address_new_from_string (SERVICE_HOST, SERVICE_PORT);
  identity_json = valent_packet_serialize (fixture->peer_identity, &identity_len);
  g_socket_send_to (fixture->socket,
                    address,
                    identity_json,
                    identity_len,
                    NULL,
                    &error);
  g_assert_no_error (error);

  VALENT_TEST_CHECK ("The service opens outgoing connections");
  valent_test_await_pointer (&connection);

  /* In this test case we are neglecting to read the peer's identity packet, so
   * we expect the test service to close the connection after 1000ms.
   */
  if (g_strcmp0 (test_name, TEST_OUTGOING_IDENTITY_TIMEOUT) == 0)
    {
      VALENT_TEST_CHECK ("The service rejects connections that take too long "
                         "sending their identity");
      valent_test_await_timeout (HANDSHAKE_TIMEOUT_MS);
    }

  /* The incoming TCP connection is in response to the mock UDP packet we sent,
   * so we now expect the test service to write its identity packet.
   */
  VALENT_TEST_CHECK ("The service writes its identity after connecting");
  valent_packet_from_stream (g_io_stream_get_input_stream (G_IO_STREAM (connection)),
                             IDENTITY_BUFFER_MAX,
                             NULL,
                             (GAsyncReadyCallback)valent_packet_from_stream_cb,
                             &peer_identity);
  valent_test_await_pointer (&peer_identity);

  VALENT_TEST_CHECK ("The service uses a valid device ID");
  valent_packet_get_string (peer_identity, "deviceId", &device_id);
  g_assert_true (valent_device_validate_id (device_id));

  VALENT_TEST_CHECK ("The service negotiates TLS connections as the server");
  valent_lan_connection_handshake_async (connection,
                                         fixture->peer_certificate,
                                         NULL, /* trusted certificate */
                                         device_id,
                                         TRUE, /* is_client */
                                         NULL,
                                         (GAsyncReadyCallback)valent_lan_connection_handshake_cb,
                                         &tls_stream);
  valent_test_await_pointer (&tls_stream);

  /* The service emits ::channel as soon as the handshake completes, which may
   * be while the identity exchange below is still being awaited.
   */
  g_signal_connect (fixture->service,
                    "channel",
                    G_CALLBACK (on_channel),
                    &fixture->channel);

  valent_packet_get_int (peer_identity, "protocolVersion", &protocol_version);
  if (protocol_version >= VALENT_NETWORK_PROTOCOL_V8)
    {
      g_autoptr (JsonNode) secure_identity = NULL;
      gboolean identity_sent = FALSE;

      /* Both operations must complete before the stream is handed to the
       * endpoint channel, otherwise its first read may fail with
       * G_IO_ERROR_PENDING while the identity read is still outstanding.
       */
      VALENT_TEST_CHECK ("The service exchanges identity packets over TLS");
      valent_packet_to_stream (g_io_stream_get_output_stream (tls_stream),
                               fixture->peer_identity,
                               NULL,
                               (GAsyncReadyCallback)valent_packet_to_stream_cb,
                               &identity_sent);
      valent_packet_from_stream (g_io_stream_get_input_stream (tls_stream),
                                 IDENTITY_BUFFER_MAX,
                                 NULL,
                                 (GAsyncReadyCallback)valent_packet_from_stream_cb,
                                 &secure_identity);
      valent_test_await_boolean (&identity_sent);
      valent_test_await_pointer (&secure_identity);
    }

  peer_certificate = g_tls_connection_get_peer_certificate (G_TLS_CONNECTION (tls_stream));
  fixture->endpoint = g_object_new (VALENT_TYPE_LAN_CHANNEL,
                                    "base-stream",      tls_stream,
                                    "certificate",      fixture->peer_certificate,
                                    "identity",         fixture->peer_identity,
                                    "peer-certificate", peer_certificate,
                                    "peer-identity",    peer_identity,
                                    "host",             SERVICE_HOST,
                                    "port",             SERVICE_PORT,
                                    NULL);

  VALENT_TEST_CHECK ("The service creates channels for successful connections");
  valent_test_await_pointer (&fixture->channel);

  g_signal_handlers_disconnect_by_data (fixture->service, &fixture->channel);
}

/*
 * Outgoing Broadcast (Incoming Connection)
 */
static void
g_socket_client_connect_to_host_cb (GSocketClient      *client,
                                    GAsyncResult       *result,
                                    GSocketConnection **connection)
{
  GError *error = NULL;

  *connection = g_socket_client_connect_to_host_finish (client, result, &error);
  g_assert_no_error (error);
  g_assert_nonnull (*connection);
}

static void
on_outgoing_broadcast (GDataInputStream  *stream,
                       GAsyncResult      *result,
                       JsonNode         **peer_identity)
{
  g_autofree char *line = NULL;
  GError *error = NULL;

  line = g_data_input_stream_read_line_finish_utf8 (stream,
                                                    result,
                                                    NULL,
                                                    &error);
  g_assert_no_error (error);
  g_assert_nonnull (line);

  *peer_identity = valent_packet_deserialize (line, &error);
  g_assert_no_error (error);
  g_assert_nonnull (*peer_identity);
}

static void
test_lan_service_outgoing_broadcast (LanTestFixture *fixture,
                                     gconstpointer   user_data)
{
  const char *test_name = g_test_get_path ();
  g_autoptr (GInputStream) unix_stream = NULL;
  g_autoptr (GDataInputStream) data_stream = NULL;
  g_autoptr (JsonNode) peer_identity = NULL;
  GTlsCertificate *peer_certificate = NULL;
  g_autoptr (GSocketClient) client = NULL;
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GIOStream) tls_stream = NULL;
  int64_t protocol_version = VALENT_NETWORK_PROTOCOL_MAX;
  gboolean done = FALSE;
  GError *error = NULL;

  VALENT_TEST_CHECK ("The service can be initialized");
  g_initable_init (G_INITABLE (fixture->service), NULL, &error);
  g_assert_no_error (error);

  VALENT_TEST_CHECK ("The service announces itself to the network");
  valent_channel_service_identify (fixture->service, ENDPOINT_ADDR);
  unix_stream = g_unix_input_stream_new (g_socket_get_fd (fixture->socket), TRUE);
  data_stream = g_data_input_stream_new (unix_stream);
  g_data_input_stream_read_line_async (data_stream,
                                       G_PRIORITY_DEFAULT,
                                       NULL,
                                       (GAsyncReadyCallback)on_outgoing_broadcast,
                                       &peer_identity);
  valent_test_await_pointer (&peer_identity);
  VALENT_JSON (peer_identity, g_get_host_name ());

  VALENT_TEST_CHECK ("The service accepts incoming connections");
  client = g_object_new (G_TYPE_SOCKET_CLIENT,
                         "enable-proxy", FALSE,
                         NULL);
  g_socket_client_connect_to_host_async (client,
                                         SERVICE_ADDR,
                                         SERVICE_PORT,
                                         NULL,
                                         (GAsyncReadyCallback)g_socket_client_connect_to_host_cb,
                                         &connection);
  valent_test_await_pointer (&connection);

  /* In this test case we are neglecting to send our identity packet, so
   * we expect the test service to close the connection after 1000ms
   */
  if (g_strcmp0 (test_name, TEST_INCOMING_IDENTITY_TIMEOUT) == 0)
    {
      VALENT_TEST_CHECK ("The service rejects connections that take too long "
                         "sending their identity");
      valent_test_await_timeout (HANDSHAKE_TIMEOUT_MS);
    }

  valent_packet_to_stream (g_io_stream_get_output_stream (G_IO_STREAM (connection)),
                           fixture->peer_identity,
                           NULL,
                           (GAsyncReadyCallback)valent_packet_to_stream_cb,
                           &done);
  valent_test_await_boolean (&done);

  VALENT_TEST_CHECK ("The service negotiates TLS connections as the client");
  {
    const char *device_id = NULL;

    valent_packet_get_string (peer_identity, "deviceId", &device_id);
    valent_lan_connection_handshake_async (connection,
                                           fixture->peer_certificate,
                                           NULL,  /* trusted certificate */
                                           device_id,
                                           FALSE, /* is_client */
                                           NULL,
                                           (GAsyncReadyCallback)valent_lan_connection_handshake_cb,
                                           &tls_stream);
  }
  valent_test_await_pointer (&tls_stream);

  /* The service emits ::channel as soon as the handshake completes, which may
   * be while the identity exchange below is still being awaited.
   */
  g_signal_connect (fixture->service,
                    "channel",
                    G_CALLBACK (on_channel),
                    &fixture->channel);

  valent_packet_get_int (peer_identity, "protocolVersion", &protocol_version);
  if (protocol_version >= VALENT_NETWORK_PROTOCOL_V8)
    {
      g_autoptr (JsonNode) secure_identity = NULL;
      gboolean identity_sent = FALSE;

      /* Both operations must complete before the stream is handed to the
       * endpoint channel, otherwise its first read may fail with
       * G_IO_ERROR_PENDING while the identity read is still outstanding.
       */
      VALENT_TEST_CHECK ("The service exchanges identity packets over TLS");
      valent_packet_to_stream (g_io_stream_get_output_stream (tls_stream),
                               fixture->peer_identity,
                               NULL,
                               (GAsyncReadyCallback)valent_packet_to_stream_cb,
                               &identity_sent);
      valent_packet_from_stream (g_io_stream_get_input_stream (tls_stream),
                                 IDENTITY_BUFFER_MAX,
                                 NULL,
                                 (GAsyncReadyCallback)valent_packet_from_stream_cb,
                                 &secure_identity);
      valent_test_await_boolean (&identity_sent);
      valent_test_await_pointer (&secure_identity);
    }

  peer_certificate = g_tls_connection_get_peer_certificate (G_TLS_CONNECTION (tls_stream));
  fixture->endpoint = g_object_new (VALENT_TYPE_LAN_CHANNEL,
                                    "base-stream",      tls_stream,
                                    "certificate",      fixture->peer_certificate,
                                    "identity",         fixture->peer_identity,
                                    "peer-certificate", peer_certificate,
                                    "peer-identity",    peer_identity,
                                    "host",             SERVICE_HOST,
                                    "port",             SERVICE_PORT,
                                    NULL);

  VALENT_TEST_CHECK ("The service creates channels for successful connections");
  valent_test_await_pointer (&fixture->channel);

  g_signal_handlers_disconnect_by_data (fixture->service, &fixture->channel);
}

/*
 * Channel
 */
static void
valent_channel_read_packet_cb (ValentChannel *channel,
                               GAsyncResult  *result,
                               gpointer       user_data)
{
  g_autoptr (JsonNode) packet = NULL;
  GError *error = NULL;

  packet = valent_channel_read_packet_finish (channel, result, &error);
  g_assert_no_error (error);
  g_assert_true (VALENT_IS_PACKET (packet));

  v_assert_packet_type (packet, "kdeconnect.mock.echo");
  valent_test_quit_loop ();
}

static void
valent_channel_write_packet_cb (ValentChannel *channel,
                                GAsyncResult  *result,
                                gpointer       user_data)
{
  gboolean ret;
  GError *error = NULL;

  ret = valent_channel_write_packet_finish (channel, result, &error);
  g_assert_no_error (error);
  g_assert_true (ret);

  valent_test_quit_loop ();
}

static void
valent_test_upload_cb (ValentChannel *channel,
                       GAsyncResult  *result,
                       gboolean      *done)
{
  GError *error = NULL;

  *done = valent_test_upload_finish (channel, result, &error);
  g_assert_no_error (error);
}

static void
valent_test_download_cb (ValentChannel *channel,
                         GAsyncResult  *result,
                         gboolean      *done)
{
  GError *error = NULL;

  *done = valent_test_download_finish (channel, result, &error);
  g_assert_no_error (error);
}

static void
valent_channel_read_download_cb (ValentChannel *endpoint,
                                 GAsyncResult  *result,
                                 gboolean      *done)
{
  g_autoptr (JsonNode) packet = NULL;
  GError *error = NULL;

  packet = valent_channel_read_packet_finish (endpoint, result, &error);
  g_assert_no_error (error);
  g_assert_true (VALENT_IS_PACKET (packet));
  g_assert_true (valent_packet_has_payload (packet));

  valent_test_download (endpoint,
                        packet,
                        NULL,
                        (GAsyncReadyCallback)valent_test_download_cb,
                        done);
}

static void
valent_channel_close_cb (ValentChannel *channel,
                         GAsyncResult  *result,
                         gpointer       user_data)
{
  gboolean ret;
  GError *error = NULL;

  ret = valent_channel_close_finish (channel, result, &error);
  g_assert_no_error (error);
  g_assert_true (ret);

  valent_test_quit_loop ();
}

static void
test_lan_service_channel (LanTestFixture *fixture,
                          gconstpointer   user_data)
{
  g_autoptr (JsonNode) packet = NULL;
  g_autoptr (GFile) file = NULL;
  g_autofree char *host = NULL;
  unsigned int port;
  gboolean download_done = FALSE;
  gboolean upload_done = FALSE;

  test_lan_service_incoming_broadcast (fixture, user_data);

  VALENT_TEST_CHECK ("GObject properties function correctly");
  g_object_get (fixture->channel,
                "host", &host,
                "port", &port,
                NULL);

  g_assert_cmpstr (host, ==, ENDPOINT_HOST);
  g_assert_cmpuint (port, ==, ENDPOINT_PORT);

  VALENT_TEST_CHECK ("Channel can send and receive packets");
  packet = valent_packet_new ("kdeconnect.mock.echo");
  valent_channel_write_packet (fixture->channel,
                               packet,
                               NULL, // cancellable
                               (GAsyncReadyCallback)valent_channel_write_packet_cb,
                               NULL);
  valent_test_run_loop ();

  valent_channel_read_packet (fixture->endpoint,
                              NULL, // cancellable
                              (GAsyncReadyCallback)valent_channel_read_packet_cb,
                              NULL);
  valent_test_run_loop ();
  g_clear_pointer (&packet, json_node_unref);

  VALENT_TEST_CHECK ("Channel can transfer payloads");
  packet = valent_packet_new ("kdeconnect.mock.transfer");
  json_object_set_string_member (valent_packet_get_body (packet),
                                 "filename",
                                 "image.png");
  file = g_file_new_for_uri ("resource:///tests/image.png");

  valent_test_upload (fixture->channel,
                      packet,
                      file,
                      NULL, // cancellable
                      (GAsyncReadyCallback)valent_test_upload_cb,
                      &upload_done);
  valent_channel_read_packet (fixture->endpoint,
                              NULL, // cancellable
                              (GAsyncReadyCallback)valent_channel_read_download_cb,
                              &download_done);
  valent_test_await_boolean (&upload_done);
  valent_test_await_boolean (&download_done);

  VALENT_TEST_CHECK ("Channel can be closed");
  valent_channel_close_async (fixture->channel,
                              NULL, // cancellable
                              (GAsyncReadyCallback)valent_channel_close_cb,
                              NULL);
  valent_test_run_loop ();
  valent_channel_close (fixture->endpoint, NULL, NULL);

  g_signal_handlers_disconnect_by_data (fixture->service, fixture);
}

/*
 * Compliance Tests
 */
typedef void (*LanFixtureFunc) (LanTestFixture *fixture,
                                gconstpointer      user_data);

typedef struct
{
  const char     *name;
  const char     *errmsg;
  LanFixtureFunc  func;
} LanTestCase;

static LanTestCase compliance_tests[] = {
  {
    .name = TEST_OUTGOING_IDENTITY_OVERSIZE,
    .errmsg = "*unterminated string constant*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_INCOMING_IDENTITY_OVERSIZE,
    .errmsg = "*Packet too large*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
#if !(VALENT_SANITIZE_ADDRESS || VALENT_SANITIZE_THREAD)
  {
    .name = TEST_OUTGOING_IDENTITY_TIMEOUT,
    .errmsg = "*timed out waiting for peer*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_INCOMING_IDENTITY_TIMEOUT,
    .errmsg = "*timed out waiting for peer*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
#endif /* !VALENT_SANITIZE_ADDRESS */
  {
    .name = TEST_INCOMING_INVALID_ID,
    .errmsg = "*invalid device ID*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_OUTGOING_INVALID_ID,
    .errmsg = "*Invalid device ID*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
  {
    .name = TEST_INCOMING_INVALID_NAME,
    .errmsg = "*invalid device name*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_OUTGOING_INVALID_NAME,
    .errmsg = "*invalid device name*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
  {
    .name = TEST_INCOMING_TLS_CERTIFICATE,
    .errmsg = "*failed verification (*G_TLS_CERTIFICATE_UNKNOWN_CA*)*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_OUTGOING_TLS_CERTIFICATE,
    .errmsg = "*failed verification (*G_TLS_CERTIFICATE_UNKNOWN_CA*)*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
  {
    .name = TEST_INCOMING_TLS_IDENTITY,
    .errmsg = "*device ID does not match certificate common name*",
    .func = (LanFixtureFunc)test_lan_service_incoming_broadcast,
  },
  {
    .name = TEST_OUTGOING_TLS_IDENTITY,
    .errmsg = "*device ID does not match certificate common name*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
  {
    .name = TEST_UDP_SPOOFED_ADDRESS_1,
    .errmsg = "*expected \"targetDeviceId\" field holding*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
  {
    .name = TEST_UDP_SPOOFED_ADDRESS_2,
    .errmsg = "*expected \"targetProtocolVersion\" field holding*",
    .func = (LanFixtureFunc)test_lan_service_outgoing_broadcast,
  },
};

static GTlsCertificate *
create_test_certificate (const char *common_name,
                         time_t      not_before_offset,
                         time_t      not_after_offset)
{
  gnutls_x509_crt_t crt = NULL;
  gnutls_x509_privkey_t privkey = NULL;
  gnutls_datum_t crt_out = { 0, };
  gnutls_datum_t privkey_out = { 0, };
  g_autofree char *dn = NULL;
  g_autofree char *combined = NULL;
  unsigned char serial[20] = { 1, };
  time_t now = time (NULL);
  GTlsCertificate *ret = NULL;
  g_autoptr (GError) error = NULL;
  int rc;

  rc = gnutls_x509_privkey_init (&privkey);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_privkey_generate (privkey,
                                     GNUTLS_PK_ECDSA,
                                     GNUTLS_CURVE_TO_BITS (GNUTLS_ECC_CURVE_SECP256R1),
                                     0);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_privkey_export2 (privkey, GNUTLS_X509_FMT_PEM, &privkey_out);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  rc = gnutls_x509_crt_init (&crt);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_key (crt, privkey);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_version (crt, 3);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_activation_time (crt, now + not_before_offset);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_expiration_time (crt, now + not_after_offset);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_serial (crt, serial, sizeof (serial));
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  dn = g_strdup_printf ("O=Valent,OU=Valent,CN=%s", common_name);
  rc = gnutls_x509_crt_set_dn (crt, dn, NULL);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_sign2 (crt, crt, privkey, GNUTLS_DIG_SHA512, 0);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_export2 (crt, GNUTLS_X509_FMT_PEM, &crt_out);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  combined = g_strdup_printf ("%.*s%.*s",
                              (int)privkey_out.size, (const char *)privkey_out.data,
                              (int)crt_out.size, (const char *)crt_out.data);
  ret = g_tls_certificate_new_from_pem (combined, -1, &error);
  g_assert_no_error (error);

  gnutls_x509_crt_deinit (crt);
  gnutls_x509_privkey_deinit (privkey);
  gnutls_free (crt_out.data);
  gnutls_free (privkey_out.data);

  return ret;
}

static void
test_lan_service_compliance_test (gconstpointer user_data)
{
  LanTestCase *test_case = (LanTestCase *)user_data;
  const char *test_name = g_test_get_path ();

  if (g_test_subprocess ())
    {
      g_autofree LanTestFixture *fixture = NULL;
      JsonObject *body = NULL;

      fixture = g_new0 (LanTestFixture, 1);
      lan_service_fixture_set_up (fixture, test_case);

      body = valent_packet_get_body (fixture->peer_identity);
      if (g_strcmp0 (test_name, TEST_INCOMING_IDENTITY_OVERSIZE) == 0 ||
          g_strcmp0 (test_name, TEST_OUTGOING_IDENTITY_OVERSIZE) == 0)
        {
          g_autofree char *oversize = NULL;

          oversize = g_strnfill (IDENTITY_BUFFER_MAX + 1, '0');
          json_object_set_string_member (body, "oversize", oversize);
        }
      else if (g_strcmp0 (test_name, TEST_INCOMING_INVALID_ID) == 0 ||
               g_strcmp0 (test_name, TEST_OUTGOING_INVALID_ID) == 0)
        {
          json_object_set_string_member (body, "deviceId", "!@#$%^&*()");
        }
      else if (g_strcmp0 (test_name, TEST_INCOMING_INVALID_NAME) == 0 ||
               g_strcmp0 (test_name, TEST_OUTGOING_INVALID_NAME) == 0)
        {
          json_object_set_string_member (body, "deviceName", "!@#$%^&*()");
        }
      else if (g_strcmp0 (test_name, TEST_INCOMING_TLS_CERTIFICATE) == 0 ||
               g_strcmp0 (test_name, TEST_OUTGOING_TLS_CERTIFICATE) == 0)
        {
          g_autofree char *peer_dir = NULL;
          g_autofree char *cert_path = NULL;
          g_autofree char *peer_pem = NULL;
          g_autofree char *peer_id = NULL;

          /* Pin a certificate for `peer_id` on disk, then connect with a
           * different certificate that shares the same `CN = peer_id`.
           */
          peer_id = g_strdup (valent_certificate_get_common_name (fixture->peer_certificate));
          peer_dir = g_build_filename (g_get_user_config_dir(), PACKAGE_NAME,
                                       "device", peer_id,
                                       NULL);
          g_mkdir_with_parents (peer_dir, 0700);
          cert_path = g_build_filename (peer_dir, "certificate.pem", NULL);
          g_object_get (fixture->peer_certificate,
                        "certificate-pem", &peer_pem,
                        NULL);
          g_assert_true (g_file_set_contents (cert_path, peer_pem, -1, NULL));

          g_clear_object (&fixture->peer_certificate);
          fixture->peer_certificate = create_test_certificate (peer_id, -3600, 86400);
        }
      else if (g_strcmp0 (test_name, TEST_INCOMING_TLS_IDENTITY) == 0 ||
               g_strcmp0 (test_name, TEST_OUTGOING_TLS_IDENTITY) == 0)
        {
          /* Connect using a certificate with a common name that won't match
           * the `deviceId` field in the identity packet.
           */
          g_clear_object (&fixture->peer_certificate);
          fixture->peer_certificate = valent_certificate_new_sync (NULL, NULL);
        }
      else if (g_strcmp0 (test_name, TEST_UDP_SPOOFED_ADDRESS_1) == 0)
        {
          json_object_set_string_member (body, "targetDeviceId", "27456e3cfe5c420896a7c0caeec5e5a0");
        }
      else if (g_strcmp0 (test_name, TEST_UDP_SPOOFED_ADDRESS_2) == 0)
        {
          json_object_set_int_member (body, "targetProtocolVersion", 7);
        }

      test_case->func (fixture, test_case);
      lan_service_fixture_tear_down (fixture, test_case);
    }
  g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
  g_test_trap_assert_stderr (test_case->errmsg);
  g_test_trap_assert_failed ();
}

typedef struct
{
  JsonNode *identity;
  GError   *error;
} ChannelErrorData;

static void
on_channel_error (ValentChannelService *service,
                  JsonNode             *identity,
                  const GError         *error,
                  ChannelErrorData     *data)
{
  data->identity = json_node_ref (identity);
  data->error = g_error_copy (error);
}

static void
test_lan_service_expired_certificate (LanTestFixture *fixture,
                                      gconstpointer   user_data)
{
  g_autofree char *peer_id = NULL;
  g_autoptr (GSocketClient) client = NULL;
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GIOStream) tls_stream = NULL;
  ChannelErrorData err_data = { 0, };
  gboolean identity_sent = FALSE;
  GError *error = NULL;

  g_initable_init (G_INITABLE (fixture->service), NULL, &error);
  g_assert_no_error (error);

  peer_id = g_strdup (valent_certificate_get_common_name (fixture->peer_certificate));
  g_clear_object (&fixture->peer_certificate);
  fixture->peer_certificate = create_test_certificate (peer_id, -7200, -3600);

  g_signal_connect (fixture->service,
                    "channel-error",
                    G_CALLBACK (on_channel_error),
                    &err_data);

  g_test_expect_message ("valent-lan-channel-service",
                         G_LOG_LEVEL_WARNING,
                         "*failed verification (*G_TLS_CERTIFICATE_EXPIRED*)*");

  client = g_object_new (G_TYPE_SOCKET_CLIENT,
                         "enable-proxy", FALSE,
                         NULL);
  g_socket_client_connect_to_host_async (client,
                                         SERVICE_ADDR,
                                         SERVICE_PORT,
                                         NULL,
                                         (GAsyncReadyCallback)g_socket_client_connect_to_host_cb,
                                         &connection);
  valent_test_await_pointer (&connection);

  valent_packet_to_stream (g_io_stream_get_output_stream (G_IO_STREAM (connection)),
                           fixture->peer_identity,
                           NULL,
                           (GAsyncReadyCallback)valent_packet_to_stream_cb,
                           &identity_sent);
  valent_test_await_boolean (&identity_sent);

  valent_lan_connection_handshake_async (connection,
                                         fixture->peer_certificate,
                                         NULL,
                                         NULL,
                                         FALSE,
                                         NULL,
                                         (GAsyncReadyCallback)valent_lan_connection_handshake_cb,
                                         &tls_stream);
  valent_test_await_pointer (&tls_stream);
  valent_test_await_pointer (&err_data.error);

  g_test_assert_expected_messages ();

  g_assert_nonnull (err_data.identity);
  g_assert_error (err_data.error, G_TLS_ERROR, G_TLS_ERROR_BAD_CERTIFICATE);

  {
    const char *reported_id = NULL;

    g_assert_true (valent_packet_get_string (err_data.identity, "deviceId", &reported_id));
    g_assert_cmpstr (reported_id, ==, peer_id);
  }

  g_signal_handlers_disconnect_by_data (fixture->service, &err_data);
  g_clear_pointer (&err_data.identity, json_node_unref);
  g_clear_error (&err_data.error);
}

static void
fuzz_lan_tcp_payload (const char *payload,
                      gssize      len)
{
  g_autoptr (GSocketClient) client = NULL;
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GError) error = NULL;

  client = g_object_new (G_TYPE_SOCKET_CLIENT,
                         "enable-proxy", FALSE,
                         NULL);
  connection = g_socket_client_connect_to_host (client,
                                                SERVICE_ADDR,
                                                SERVICE_PORT,
                                                NULL,
                                                &error);
  if (connection == NULL)
    return;

  if (payload != NULL)
    {
      GOutputStream *out = g_io_stream_get_output_stream (G_IO_STREAM (connection));
      size_t size = len < 0 ? strlen (payload) : (size_t)len;

      g_output_stream_write_all (out, payload, size, NULL, NULL, NULL);
      g_output_stream_close (out, NULL, NULL);
    }

  g_io_stream_close (G_IO_STREAM (connection), NULL, NULL);
}

static void
test_lan_service_fuzz (LanTestFixture *fixture,
                       gconstpointer   user_data)
{
  static const char * const malformed_identities[] = {
    "",
    "\n",
    "not json\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{}}\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"../bad\",\"tcpPort\":1717}}\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"27456e3cfe5c420896a7c0caeec5e5a0\",\"tcpPort\":80}}\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"27456e3cfe5c420896a7c0caeec5e5a0\",\"tcpPort\":70000}}\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"27456e3cfe5c420896a7c0caeec5e5a0\",\"tcpPort\":\"1717\"}}\n",
    "{\"id\":0,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"27456e3cfe5c420896a7c0caeec5e5a0\",\"targetDeviceId\":\"wrong\",\"targetProtocolVersion\":99}}\n",
  };
  g_autoptr (GSocketAddress) address = NULL;
  g_auto (GStrv) instances = NULL;
  g_autofree char *oversize = NULL;
  GLogLevelFlags old_fatal;
  GError *error = NULL;

  g_initable_init (G_INITABLE (fixture->service), NULL, &error);
  g_assert_no_error (error);

  old_fatal = valent_test_fuzz_begin ();
  address = g_inet_socket_address_new_from_string (SERVICE_HOST, SERVICE_PORT);

  /* Fuzz UDP broadcast and TCP handshake parsing with malformed packets */
  for (size_t i = 0; i < G_N_ELEMENTS (malformed_identities); i++)
    {
      g_socket_send_to (fixture->socket,
                        address,
                        malformed_identities[i],
                        strlen (malformed_identities[i]),
                        NULL,
                        NULL);
      fuzz_lan_tcp_payload (malformed_identities[i], -1);
      valent_test_await_pending ();
    }

  oversize = g_strnfill (IDENTITY_BUFFER_MAX + 64, 'x');
  g_socket_send_to (fixture->socket, address, oversize, IDENTITY_BUFFER_MAX, NULL, NULL);
  fuzz_lan_tcp_payload (oversize, IDENTITY_BUFFER_MAX + 64);
  valent_test_await_pending ();

  /* Fuzz UDP and TCP identity handling with Walbottle-generated schemas */
  instances = valent_test_schema_generate ("/tests/kdeconnect.identity.json");
  if (instances != NULL)
    {
      for (size_t i = 0; instances[i] != NULL; i++)
        {
          g_autofree char *line = g_strconcat (instances[i], "\n", NULL);

          /* Avoid opening outbound TCP connections to random valid ports from
           * UDP during fuzzing; test UDP rejection and TCP handshake parsing. */
          fuzz_lan_tcp_payload (line, -1);
          g_socket_send_to (fixture->socket,
                            address,
                            instances[i],
                            strlen (instances[i]),
                            NULL,
                            NULL);
          valent_test_await_pending ();
        }
    }

  valent_test_await_timeout (50);
  valent_test_fuzz_end (old_fatal);
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_type_ensure (VALENT_TYPE_LAN_CHANNEL);
  g_type_ensure (VALENT_TYPE_LAN_CHANNEL_SERVICE);

  g_test_add ("/plugins/lan/incoming-broadcast",
              LanTestFixture, NULL,
              lan_service_fixture_set_up,
              test_lan_service_incoming_broadcast,
              lan_service_fixture_tear_down);

  g_test_add ("/plugins/lan/outgoing-broadcast",
              LanTestFixture, NULL,
              lan_service_fixture_set_up,
              test_lan_service_outgoing_broadcast,
              lan_service_fixture_tear_down);

  g_test_add ("/plugins/lan/channel",
              LanTestFixture, NULL,
              lan_service_fixture_set_up,
              test_lan_service_channel,
              lan_service_fixture_tear_down);

  g_test_add ("/plugins/lan/expired-certificate",
              LanTestFixture, NULL,
              lan_service_fixture_set_up,
              test_lan_service_expired_certificate,
              lan_service_fixture_tear_down);

  g_test_add ("/plugins/lan/fuzz",
              LanTestFixture, NULL,
              lan_service_fixture_set_up,
              test_lan_service_fuzz,
              lan_service_fixture_tear_down);

  for (size_t i = 0; i < G_N_ELEMENTS (compliance_tests); i++)
    {
      g_test_add_data_func (compliance_tests[i].name,
                            &compliance_tests[i],
                            test_lan_service_compliance_test);
    }

  return g_test_run ();
}
