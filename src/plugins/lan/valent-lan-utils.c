// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-lan-utils"

#include "config.h"

#include <gio/gio.h>
#include <gio/gnetworking.h>
#include <libdex.h>
#include <valent.h>

#include "valent-lan-utils.h"


/* KDE Connect uses self-signed certificates with a trust-on-first-use policy,
 * and since GLib can not guarantee all certificate errors are set, the
 * `accept-certificate` callback always returns %TRUE.
 */
static gboolean
valent_lan_connection_accept_certificate_cb (GTlsConnection       *connection,
                                             GTlsCertificate      *peer_cert,
                                             GTlsCertificateFlags  errors,
                                             gpointer              user_data)
{
  return TRUE;
}

static GSocketConnectable *
valent_lan_create_server_identity (const char *device_id)
{
  if (device_id == NULL || *device_id == '\0')
    return NULL;

  /* GnuTLS SNI requires valid DNS hostname characters; legacy KDE Connect
   * device IDs with underscores cannot be used as DNS names.
   */
  for (size_t i = 0; device_id[i] != '\0'; i++)
    {
      if (!g_ascii_isalnum (device_id[i]) && device_id[i] != '-')
        return NULL;
    }

  return g_network_address_new (device_id, 0);
}

static gboolean
valent_lan_verify_peer_certificate (GTlsConnection   *connection,
                                    GTlsCertificate  *trusted,
                                    const char       *expected_id,
                                    GError          **error)
{
  g_autoptr (GTlsCertificate) ca_certificate = NULL;
  GTlsCertificate *peer_certificate = NULL;
  const char *peer_common_name = NULL;
  GTlsCertificateFlags errors = 0;
  gboolean pinned = FALSE;

  /* The certificate common name is validated as a device ID after the
   * handshake, to sanitize queries to the filesystem for a trusted certificate.
   */
  peer_certificate = g_tls_connection_get_peer_certificate (connection);
  peer_common_name = valent_certificate_get_common_name (peer_certificate);
  if (!valent_device_validate_id (peer_common_name))
    {
      g_set_error (error,
                   G_TLS_ERROR,
                   G_TLS_ERROR_HANDSHAKE,
                   "Certificate common name is not a valid device ID \"%s\"",
                   peer_common_name);
      return FALSE;
    }

  if (expected_id != NULL && !g_str_equal (peer_common_name, expected_id))
    {
      g_set_error (error,
                   G_TLS_ERROR,
                   G_TLS_ERROR_HANDSHAKE,
                   "Expected \"%s\" (device ID does not match certificate common name \"%s\")",
                   expected_id,
                   peer_common_name);
      return FALSE;
    }

  /* If @trusted is not provided, try to find a certificate in a device
   * config directory. If neither are found, the certificate is verified
   * as self-signed before being accepted per the trust-on-first-use policy.
   */
  if (trusted != NULL)
    {
      ca_certificate = g_object_ref (trusted);
      pinned = TRUE;
    }
  else
    {
      g_autoptr (ValentContext) context = NULL;
      g_autoptr (GFile) cert_file = NULL;

      context = valent_context_new (NULL, "device", peer_common_name);
      cert_file = valent_context_get_config_file (context, "certificate.pem");
      ca_certificate = g_tls_certificate_new_from_file (g_file_peek_path (cert_file), NULL);
      if (ca_certificate != NULL)
        pinned = TRUE;
      else
        ca_certificate = g_object_ref (peer_certificate);
    }

  errors = g_tls_certificate_verify (peer_certificate, NULL, ca_certificate);
  if (pinned)
    {
      GTlsCertificateFlags ca_errors;

      if (!g_tls_certificate_is_same (peer_certificate, ca_certificate))
        errors |= G_TLS_CERTIFICATE_UNKNOWN_CA;

      ca_errors = g_tls_certificate_verify (ca_certificate, NULL, ca_certificate);
      errors |= (ca_errors & (G_TLS_CERTIFICATE_EXPIRED | G_TLS_CERTIFICATE_NOT_ACTIVATED));
    }

  if (errors != G_TLS_CERTIFICATE_NO_FLAGS)
    {
      g_autofree char *errors_str = NULL;
      int code = G_TLS_ERROR_HANDSHAKE;

      if (pinned ||
          (errors & (G_TLS_CERTIFICATE_EXPIRED | G_TLS_CERTIFICATE_NOT_ACTIVATED)) != 0)
        code = G_TLS_ERROR_BAD_CERTIFICATE;

      errors_str = g_flags_to_string (G_TYPE_TLS_CERTIFICATE_FLAGS, errors);
      g_set_error (error,
                   G_TLS_ERROR,
                   code,
                   "Certificate for \"%s\" failed verification (%s)",
                   peer_common_name,
                   errors_str);
      return FALSE;
    }

  g_debug (!pinned
             ? "Accepting certificate \"%s\" per trust-on-first-use policy"
             : "Accepting certificate \"%s\" per successful verification",
           peer_common_name);

  return TRUE;
}

/**
 * valent_lan_connection_handshake:
 * @connection: a `GSocketConnection`
 * @certificate: a `GTlsCertificate`
 * @trusted: (nullable): a `GTlsCertificate`
 * @is_client: %TRUE for client connection, or %FALSE for a server connection
 * @cancellable: (nullable): a `GCancellable`
 * @error: (nullable): a `GError`
 *
 * Wrap @connection in a [class@Gio.TlsConnection] and perform the handshake.
 *
 * If @trusted is not %NULL, the remote device will be expected to handshake
 * use the same certificate, otherwise trusted devices will be searched for
 * a certificate. If the device is unknown, the certificate will be verified
 * as self-signed and accepted on a trust-on-first-use basis.
 *
 * If @is_client is %TRUE, this will create a [class@Gio.TlsClientConnection],
 * otherwise a [class@Gio.TlsServerConnection].
 *
 * Returns: (transfer full) (nullable): a TLS encrypted `GIOStream`
 */
GIOStream *
valent_lan_connection_handshake (GSocketConnection  *connection,
                                 GTlsCertificate    *certificate,
                                 GTlsCertificate    *trusted,
                                 const char         *device_id,
                                 gboolean            is_client,
                                 GCancellable       *cancellable,
                                 GError            **error)
{
  GTlsBackend *backend;
  g_autoptr (GIOStream) ret = NULL;

  g_assert (G_IS_SOCKET_CONNECTION (connection));
  g_assert (G_IS_TLS_CERTIFICATE (certificate));
  g_assert (trusted == NULL || G_IS_TLS_CERTIFICATE (trusted));
  g_assert (cancellable == NULL || G_IS_CANCELLABLE (cancellable));
  g_assert (error == NULL || *error == NULL);

  g_socket_set_keepalive (g_socket_connection_get_socket (connection), TRUE);

  /* NOTE: When negotiating the primary connection, a KDE Connect device
   *       acts as the TLS server when opening TCP connections,
   *       and the TLS client when accepting TCP connections.
   *
   *       When negotiating an auxiliary connection, a KDE Connect device
   *       acts as the TLS server when accepting TCP connections,
   *       and the TLS client when opening TCP connections.
   */
  backend = g_tls_backend_get_default ();
  if (is_client)
    {
      g_autoptr (GSocketConnectable) server_identity = NULL;

      server_identity = valent_lan_create_server_identity (device_id);
      ret = g_initable_new (g_tls_backend_get_client_connection_type (backend),
                            cancellable,
                            error,
                            "base-io-stream",  connection,
                            "certificate",     certificate,
                            "server-identity", server_identity,
                            NULL);
    }
  else
    {
      ret = g_initable_new (g_tls_backend_get_server_connection_type (backend),
                            cancellable,
                            error,
                            "authentication-mode", G_TLS_AUTHENTICATION_REQUIRED,
                            "base-io-stream",      connection,
                            "certificate",         certificate,
                            NULL);
    }

  if (ret == NULL)
    return NULL;

  /* Perform TLS handshake to get the peer certificate, which should only
   * fail on cancellation.
   */
  g_signal_connect (G_TLS_CONNECTION (ret),
                    "accept-certificate",
                    G_CALLBACK (valent_lan_connection_accept_certificate_cb),
                    NULL);

  if (!g_tls_connection_handshake (G_TLS_CONNECTION (ret), cancellable, error))
    return NULL;

  if (!valent_lan_verify_peer_certificate (G_TLS_CONNECTION (ret), trusted, device_id, error))
    return NULL;

  return g_steal_pointer (&ret);
}

typedef struct
{
  GTlsCertificate *trusted;
  char            *device_id;
} HandshakeTaskData;

static void
handshake_task_data_free (gpointer data)
{
  HandshakeTaskData *task_data = data;

  g_clear_object (&task_data->trusted);
  g_clear_pointer (&task_data->device_id, g_free);
  g_free (task_data);
}

static void
g_tls_connection_handshake_cb (GTlsConnection *connection,
                               GAsyncResult   *result,
                               gpointer        user_data)
{
  g_autoptr (GTask) task = G_TASK (g_steal_pointer (&user_data));
  HandshakeTaskData *task_data = g_task_get_task_data (task);
  GError *error = NULL;

  if (!g_tls_connection_handshake_finish (connection, result, &error) ||
      !valent_lan_verify_peer_certificate (connection,
                                           task_data->trusted,
                                           task_data->device_id,
                                           &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_pointer (task, g_object_ref (connection), g_object_unref);
}

/**
 * valent_lan_connection_handshake_async:
 * @connection: a `GSocketConnection`
 * @certificate: a `GTlsCertificate`
 * @trusted: (nullable): a `GTlsCertificate`
 * @is_client: %TRUE for client connection, or %FALSE for a server connection
 * @cancellable: (nullable): a `GCancellable`
 * @callback: (scope async): a `GAsyncReadyCallback`
 * @user_data: user supplied data
 *
 * Wrap @connection in a [class@Gio.TlsConnection] and perform the handshake.
 *
 * If @trusted is not %NULL, the remote device will be expected to handshake
 * use the same certificate, otherwise trusted devices will be searched for
 * a certificate. If the device is unknown, the certificate will be verified
 * as self-signed and accepted on a trust-on-first-use basis.
 *
 * If @is_client is %TRUE, this will create a [class@Gio.TlsClientConnection],
 * otherwise a [class@Gio.TlsServerConnection].
 *
 * Call [func@Valent.lan_connection_handshake_finish] to get the result.
 */
void
valent_lan_connection_handshake_async (GSocketConnection   *connection,
                                       GTlsCertificate     *certificate,
                                       GTlsCertificate     *trusted,
                                       const char          *device_id,
                                       gboolean             is_client,
                                       GCancellable        *cancellable,
                                       GAsyncReadyCallback  callback,
                                       gpointer             user_data)
{
  GTlsBackend *backend;
  g_autoptr (GTask) task = NULL;
  g_autoptr (GTlsConnection) ret = NULL;
  HandshakeTaskData *task_data = NULL;
  GError *error = NULL;

  g_assert (G_IS_SOCKET_CONNECTION (connection));
  g_assert (G_IS_TLS_CERTIFICATE (certificate));
  g_assert (trusted == NULL || G_IS_TLS_CERTIFICATE (trusted));
  g_assert (cancellable == NULL || G_IS_CANCELLABLE (cancellable));

  task_data = g_new0 (HandshakeTaskData, 1);
  if (trusted != NULL)
    task_data->trusted = g_object_ref (trusted);
  task_data->device_id = g_strdup (device_id);

  task = g_task_new (connection, cancellable, callback, user_data);
  g_task_set_source_tag (task, valent_lan_connection_handshake_async);
  g_task_set_task_data (task, task_data, handshake_task_data_free);

  g_socket_set_keepalive (g_socket_connection_get_socket (connection), TRUE);

  /* NOTE: When negotiating the primary connection, a KDE Connect device
   *       acts as the TLS server when opening TCP connections,
   *       and the TLS client when accepting TCP connections.
   *
   *       When negotiating an auxiliary connection, a KDE Connect device
   *       acts as the TLS server when accepting TCP connections,
   *       and the TLS client when opening TCP connections.
   */
  backend = g_tls_backend_get_default ();
  if (is_client)
    {
      g_autoptr (GSocketConnectable) server_identity = NULL;

      server_identity = valent_lan_create_server_identity (device_id);
      ret = g_initable_new (g_tls_backend_get_client_connection_type (backend),
                            cancellable,
                            &error,
                            "base-io-stream",  connection,
                            "certificate",     certificate,
                            "server-identity", server_identity,
                            NULL);
    }
  else
    {
      ret = g_initable_new (g_tls_backend_get_server_connection_type (backend),
                            cancellable,
                            &error,
                            "authentication-mode", G_TLS_AUTHENTICATION_REQUIRED,
                            "base-io-stream",      connection,
                            "certificate",         certificate,
                            NULL);
    }

  if (ret == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_signal_connect (G_TLS_CONNECTION (ret),
                    "accept-certificate",
                    G_CALLBACK (valent_lan_connection_accept_certificate_cb),
                    NULL);
  g_tls_connection_handshake_async (G_TLS_CONNECTION (ret),
                                    G_PRIORITY_DEFAULT,
                                    cancellable,
                                    (GAsyncReadyCallback)g_tls_connection_handshake_cb,
                                    g_object_ref (task));
}

/**
 * valent_lan_connection_handshake_finish:
 * @connection: a `GSocketConnection`
 * @result: a `GAsyncResult`
 * @error: (nullable): a `GError`
 *
 * Finish an operation started by [func@Valent.lan_connection_handshake_async].
 *
 * Returns: (transfer full) (nullable): a `GTlsConnection`,
 *   or %NULL with @error set.
 */
GIOStream *
valent_lan_connection_handshake_finish (GSocketConnection  *connection,
                                        GAsyncResult       *result,
                                        GError            **error)
{
  g_assert (G_IS_SOCKET_CONNECTION (connection));
  g_assert (g_task_is_valid (result, connection));
  g_assert (error == NULL || *error == NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
valent_lan_connection_handshake_cb (GSocketConnection *connection,
                                    GAsyncResult      *result,
                                    gpointer           user_data)
{
  g_autoptr (DexPromise) promise = DEX_PROMISE (g_steal_pointer (&user_data));
  g_autoptr (GIOStream) ret = NULL;
  g_autoptr (GError) error = NULL;

  ret = valent_lan_connection_handshake_finish (connection, result, &error);
  if (ret == NULL)
    dex_promise_reject (promise, g_steal_pointer (&error));
  else
    dex_promise_resolve_object (promise, g_steal_pointer (&ret));
}

DexFuture *
valent_lan_connection_handshake_future (GSocketConnection *connection,
                                        GTlsCertificate   *certificate,
                                        GTlsCertificate   *trusted,
                                        const char        *device_id,
                                        gboolean           is_client,
                                        GCancellable      *cancellable)
{
  DexPromise *promise = dex_promise_new_cancellable ();

  g_assert (G_IS_SOCKET_CONNECTION (connection));
  g_assert (G_IS_TLS_CERTIFICATE (certificate));
  g_assert (trusted == NULL || G_IS_TLS_CERTIFICATE (trusted));
  g_assert (cancellable == NULL || G_IS_CANCELLABLE (cancellable));

  valent_lan_connection_handshake_async (connection,
                                         certificate,
                                         trusted,
                                         device_id,
                                         is_client,
                                         cancellable,
                                         (GAsyncReadyCallback)valent_lan_connection_handshake_cb,
                                         dex_ref (promise));
  return DEX_FUTURE (g_steal_pointer (&promise));
}

static void
valent_packet_from_stream_cb (GInputStream *stream,
                              GAsyncResult *result,
                              gpointer      user_data)
{
  g_autoptr (DexPromise) promise = DEX_PROMISE (g_steal_pointer (&user_data));
  g_autoptr (GError) error = NULL;
  JsonNode *node = NULL;

  node = valent_packet_from_stream_finish (stream, result, &error);
  if (node == NULL)
    dex_promise_reject (promise, g_steal_pointer (&error));
  else
    dex_promise_resolve_boxed (promise, JSON_TYPE_NODE, node);
}

/**
 * valent_packet_from_stream_future:
 * @stream: a `GInputStream`
 * @max_len: the maximum number bytes to read, or `-1` for no limit
 * @cancellable: (nullable): a `GCancellable`
 *
 * A convenience function for writing a KDE Connect packet to an output stream.
 *
 * Returns: (transfer full): a `DexFuture` for the operation
 */
DexFuture *
valent_packet_from_stream_future (GInputStream *stream,
                                  gssize        max_len,
                                  GCancellable *cancellable)
{
  DexPromise *promise = dex_promise_new_cancellable ();

  g_return_val_if_fail (G_IS_INPUT_STREAM (stream), NULL);
  g_return_val_if_fail (cancellable == NULL || G_IS_CANCELLABLE (cancellable), NULL);

  valent_packet_from_stream (stream,
                             max_len,
                             cancellable,
                             (GAsyncReadyCallback)valent_packet_from_stream_cb,
                             dex_ref (promise));
  return DEX_FUTURE (g_steal_pointer (&promise));
}

static void
valent_packet_to_stream_cb (GOutputStream *stream,
                            GAsyncResult  *result,
                            gpointer       user_data)
{
  g_autoptr (DexPromise) promise = DEX_PROMISE (g_steal_pointer (&user_data));
  g_autoptr (GError) error = NULL;

  if (!valent_packet_to_stream_finish (stream, result, &error))
    dex_promise_reject (promise, g_steal_pointer (&error));
  else
    dex_promise_resolve_boolean (promise, TRUE);
}

/**
 * valent_packet_to_stream_future:
 * @stream: a `GOutputStream`
 * @packet: a KDE Connect packet
 * @cancellable: (nullable): a `GCancellable`
 *
 * A convenience function for writing a KDE Connect packet to an output stream.
 *
 * Returns: (transfer full): a `DexFuture` for the operation
 */
DexFuture *
valent_packet_to_stream_future (GOutputStream *stream,
                                JsonNode      *packet,
                                GCancellable  *cancellable)
{
  DexPromise *promise = dex_promise_new_cancellable ();

  g_return_val_if_fail (G_IS_OUTPUT_STREAM (stream), NULL);
  g_return_val_if_fail (packet != NULL, NULL);
  g_return_val_if_fail (cancellable == NULL || G_IS_CANCELLABLE (cancellable), NULL);

  valent_packet_to_stream (stream,
                           packet,
                           cancellable,
                           (GAsyncReadyCallback)valent_packet_to_stream_cb,
                           dex_ref (promise));
  return DEX_FUTURE (g_steal_pointer (&promise));
}

