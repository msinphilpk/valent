// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <glib-unix.h>
#include <wayland-server-core.h>
#include <valent.h>
#include <libvalent-test.h>

#include "ext-data-control-v1-server-protocol.h"
#include "wlr-data-control-unstable-v1-server-protocol.h"

typedef enum
{
  MOCK_PROTO_NONE = 0,
  MOCK_PROTO_EXT,
  MOCK_PROTO_WLR,
  MOCK_PROTO_BOTH,
} MockProtocolMode;

typedef struct
{
  MockProtocolMode    mode;
  struct wl_display  *display;
  struct wl_event_loop *wl_loop;
  char               *socket_name;

  GMainContext       *ctx;
  GMainLoop          *loop;
  GSource            *wl_source;
  GThread            *thread;

  /* Active client resources (owned by wl_display) */
  struct wl_resource *ext_device;
  struct wl_resource *wlr_device;
  struct wl_resource *client_source;
  gboolean            client_source_is_ext;
  GPtrArray          *client_mimetypes;

  /* Server-provided remote clipboard payload */
  char               *remote_mimetype;
  GBytes             *remote_bytes;

  /* Synchronization for test commands */
  GMutex              mutex;
  GCond               cond;
} MockWaylandServer;

typedef struct
{
  MockWaylandServer *server;
  ValentClipboard   *clipboard;
} WaylandClipboardFixture;

/*
 * Mock Compositor Server
 */
static void
mock_source_destroy (struct wl_resource *resource)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);

  if (server->client_source == resource)
    {
      server->client_source = NULL;
      g_clear_pointer (&server->client_mimetypes, g_ptr_array_unref);
    }
}

static void
ext_source_offer (struct wl_client   *client,
                  struct wl_resource *resource,
                  const char         *mime_type)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);

  if (server->client_source == resource && server->client_mimetypes != NULL)
    g_ptr_array_add (server->client_mimetypes, g_strdup (mime_type));
}

static void
ext_source_destroy_req (struct wl_client   *client,
                        struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct ext_data_control_source_v1_interface ext_source_impl = {
  .offer = ext_source_offer,
  .destroy = ext_source_destroy_req,
};

static const struct zwlr_data_control_source_v1_interface wlr_source_impl = {
  .offer = ext_source_offer,
  .destroy = ext_source_destroy_req,
};

static void
mock_offer_receive (MockWaylandServer  *server,
                    struct wl_resource *resource,
                    const char         *mime_type,
                    int32_t             fd)
{
  if (server->remote_bytes != NULL &&
      g_strcmp0 (server->remote_mimetype, mime_type) == 0)
    {
      size_t size = 0;
      const uint8_t *data = g_bytes_get_data (server->remote_bytes, &size);
      size_t offset = 0;

      while (offset < size)
        {
          ssize_t written = write (fd, data + offset, size - offset);
          if (written < 0)
            {
              if (errno == EINTR)
                continue;
              break;
            }
          offset += (size_t)written;
        }
    }

  close (fd);
}

static void
ext_offer_receive (struct wl_client   *client,
                   struct wl_resource *resource,
                   const char         *mime_type,
                   int32_t             fd)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  mock_offer_receive (server, resource, mime_type, fd);
}

static void
ext_offer_destroy_req (struct wl_client   *client,
                       struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct ext_data_control_offer_v1_interface ext_offer_impl = {
  .receive = ext_offer_receive,
  .destroy = ext_offer_destroy_req,
};

static const struct zwlr_data_control_offer_v1_interface wlr_offer_impl = {
  .receive = ext_offer_receive,
  .destroy = ext_offer_destroy_req,
};

static void
mock_send_offer_to_device (MockWaylandServer *server,
                           gboolean           is_ext,
                           struct wl_resource *device,
                           const char * const *mimetypes,
                           gboolean           is_primary)
{
  struct wl_client *client = wl_resource_get_client (device);
  struct wl_resource *offer = NULL;
  uint32_t version = wl_resource_get_version (device);

  if (is_ext)
    {
      offer = wl_resource_create (client, &ext_data_control_offer_v1_interface, version, 0);
      wl_resource_set_implementation (offer, &ext_offer_impl, server, NULL);
      ext_data_control_device_v1_send_data_offer (device, offer);
      for (size_t i = 0; mimetypes != NULL && mimetypes[i] != NULL; i++)
        ext_data_control_offer_v1_send_offer (offer, mimetypes[i]);

      if (is_primary)
        ext_data_control_device_v1_send_primary_selection (device, offer);
      else
        ext_data_control_device_v1_send_selection (device, offer);
    }
  else
    {
      offer = wl_resource_create (client, &zwlr_data_control_offer_v1_interface, 1, 0);
      wl_resource_set_implementation (offer, &wlr_offer_impl, server, NULL);
      zwlr_data_control_device_v1_send_data_offer (device, offer);
      for (size_t i = 0; mimetypes != NULL && mimetypes[i] != NULL; i++)
        zwlr_data_control_offer_v1_send_offer (offer, mimetypes[i]);

      if (is_primary)
        zwlr_data_control_device_v1_send_primary_selection (device, offer);
      else
        zwlr_data_control_device_v1_send_selection (device, offer);
    }
}

static void
mock_device_set_selection (MockWaylandServer  *server,
                           struct wl_resource *device,
                           gboolean            is_ext,
                           struct wl_resource *source)
{
  if (server->client_source != NULL && server->client_source != source)
    {
      if (server->client_source_is_ext)
        ext_data_control_source_v1_send_cancelled (server->client_source);
      else
        zwlr_data_control_source_v1_send_cancelled (server->client_source);
    }

  server->client_source = source;
  server->client_source_is_ext = is_ext;

  if (source == NULL)
    {
      if (is_ext)
        ext_data_control_device_v1_send_selection (device, NULL);
      else
        zwlr_data_control_device_v1_send_selection (device, NULL);
      return;
    }

  g_ptr_array_add (server->client_mimetypes, NULL);
  mock_send_offer_to_device (server,
                             is_ext,
                             device,
                             (const char * const *)server->client_mimetypes->pdata,
                             FALSE);
  g_ptr_array_remove_index (server->client_mimetypes, server->client_mimetypes->len - 1);
}

static void
ext_device_set_selection (struct wl_client   *client,
                          struct wl_resource *resource,
                          struct wl_resource *source)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  mock_device_set_selection (server, resource, TRUE, source);
}

static void
ext_device_set_primary_selection (struct wl_client   *client,
                                  struct wl_resource *resource,
                                  struct wl_resource *source)
{
}

static void
ext_device_destroy_req (struct wl_client   *client,
                        struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static void
ext_device_on_destroy (struct wl_resource *resource)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);

  if (server->ext_device == resource)
    server->ext_device = NULL;
  if (server->wlr_device == resource)
    server->wlr_device = NULL;
}

static const struct ext_data_control_device_v1_interface ext_device_impl = {
  .set_selection = ext_device_set_selection,
  .destroy = ext_device_destroy_req,
  .set_primary_selection = ext_device_set_primary_selection,
};

static void
wlr_device_set_selection (struct wl_client   *client,
                          struct wl_resource *resource,
                          struct wl_resource *source)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  mock_device_set_selection (server, resource, FALSE, source);
}

static const struct zwlr_data_control_device_v1_interface wlr_device_impl = {
  .set_selection = wlr_device_set_selection,
  .destroy = ext_device_destroy_req,
  .set_primary_selection = ext_device_set_primary_selection,
};

static void
ext_manager_create_data_source (struct wl_client   *client,
                                struct wl_resource *resource,
                                uint32_t            id)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *source;

  source = wl_resource_create (client, &ext_data_control_source_v1_interface,
                               wl_resource_get_version (resource), id);
  wl_resource_set_implementation (source, &ext_source_impl, server, mock_source_destroy);

  g_clear_pointer (&server->client_mimetypes, g_ptr_array_unref);
  server->client_mimetypes = g_ptr_array_new_with_free_func (g_free);
  server->client_source = source;
  server->client_source_is_ext = TRUE;
}

static void
ext_manager_get_data_device (struct wl_client   *client,
                             struct wl_resource *resource,
                             uint32_t            id,
                             struct wl_resource *seat)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *device;

  device = wl_resource_create (client, &ext_data_control_device_v1_interface,
                               wl_resource_get_version (resource), id);
  wl_resource_set_implementation (device, &ext_device_impl, server, ext_device_on_destroy);
  server->ext_device = device;

  ext_data_control_device_v1_send_selection (device, NULL);
}

static void
ext_manager_destroy_req (struct wl_client   *client,
                         struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct ext_data_control_manager_v1_interface ext_manager_impl = {
  .create_data_source = ext_manager_create_data_source,
  .get_data_device = ext_manager_get_data_device,
  .destroy = ext_manager_destroy_req,
};

static void
wlr_manager_create_data_source (struct wl_client   *client,
                                struct wl_resource *resource,
                                uint32_t            id)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *source;

  source = wl_resource_create (client, &zwlr_data_control_source_v1_interface, 1, id);
  wl_resource_set_implementation (source, &wlr_source_impl, server, mock_source_destroy);

  g_clear_pointer (&server->client_mimetypes, g_ptr_array_unref);
  server->client_mimetypes = g_ptr_array_new_with_free_func (g_free);
  server->client_source = source;
  server->client_source_is_ext = FALSE;
}

static void
wlr_manager_get_data_device (struct wl_client   *client,
                             struct wl_resource *resource,
                             uint32_t            id,
                             struct wl_resource *seat)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *device;

  device = wl_resource_create (client, &zwlr_data_control_device_v1_interface,
                               wl_resource_get_version (resource), id);
  wl_resource_set_implementation (device, &wlr_device_impl, server, ext_device_on_destroy);
  server->wlr_device = device;

  zwlr_data_control_device_v1_send_selection (device, NULL);
}

static const struct zwlr_data_control_manager_v1_interface wlr_manager_impl = {
  .create_data_source = wlr_manager_create_data_source,
  .get_data_device = wlr_manager_get_data_device,
  .destroy = ext_manager_destroy_req,
};

static void
bind_seat (struct wl_client *client,
           void             *data,
           uint32_t          version,
           uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &wl_seat_interface, MIN (version, 1U), id);
  wl_resource_set_implementation (resource, NULL, data, NULL);
}

static void
bind_ext_manager (struct wl_client *client,
                  void             *data,
                  uint32_t          version,
                  uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &ext_data_control_manager_v1_interface,
                                 MIN (version, 1U), id);
  wl_resource_set_implementation (resource, &ext_manager_impl, data, NULL);
}

static void
bind_wlr_manager (struct wl_client *client,
                  void             *data,
                  uint32_t          version,
                  uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &zwlr_data_control_manager_v1_interface,
                                 MIN (version, 2U), id);
  wl_resource_set_implementation (resource, &wlr_manager_impl, data, NULL);
}

static gboolean
on_wl_event_loop_fd (int          fd,
                     GIOCondition condition,
                     gpointer     user_data)
{
  MockWaylandServer *server = user_data;

  wl_event_loop_dispatch (server->wl_loop, 0);
  wl_display_flush_clients (server->display);

  return G_SOURCE_CONTINUE;
}

static gpointer
mock_server_thread (gpointer data)
{
  MockWaylandServer *server = data;

  g_main_context_push_thread_default (server->ctx);
  g_main_loop_run (server->loop);
  g_main_context_pop_thread_default (server->ctx);

  return NULL;
}

static MockWaylandServer *
mock_wayland_server_new (MockProtocolMode mode)
{
  MockWaylandServer *server = g_new0 (MockWaylandServer, 1);

  server->mode = mode;
  g_mutex_init (&server->mutex);
  g_cond_init (&server->cond);

  g_mkdir_with_parents (g_get_user_runtime_dir (), 0700);
  g_setenv ("XDG_RUNTIME_DIR", g_get_user_runtime_dir (), TRUE);

  server->display = wl_display_create ();
  g_assert_nonnull (server->display);

  wl_global_create (server->display, &wl_seat_interface, 1, server, bind_seat);
  if (mode == MOCK_PROTO_EXT || mode == MOCK_PROTO_BOTH)
    wl_global_create (server->display, &ext_data_control_manager_v1_interface, 1,
                      server, bind_ext_manager);
  if (mode == MOCK_PROTO_WLR || mode == MOCK_PROTO_BOTH)
    wl_global_create (server->display, &zwlr_data_control_manager_v1_interface, 2,
                      server, bind_wlr_manager);

  server->socket_name = g_strdup (wl_display_add_socket_auto (server->display));
  g_assert_nonnull (server->socket_name);
  g_setenv ("WAYLAND_DISPLAY", server->socket_name, TRUE);

  server->wl_loop = wl_display_get_event_loop (server->display);
  server->ctx = g_main_context_new ();
  server->loop = g_main_loop_new (server->ctx, FALSE);

  server->wl_source = g_unix_fd_source_new (wl_event_loop_get_fd (server->wl_loop),
                                            G_IO_IN);
  g_source_set_callback (server->wl_source, G_SOURCE_FUNC (on_wl_event_loop_fd), server, NULL);
  g_source_attach (server->wl_source, server->ctx);

  server->thread = g_thread_new ("mock-wayland-server", mock_server_thread, server);

  return server;
}

static gboolean
server_quit_cb (gpointer data)
{
  MockWaylandServer *server = data;

  g_main_loop_quit (server->loop);
  return G_SOURCE_REMOVE;
}

static void
mock_wayland_server_free (MockWaylandServer *server)
{
  g_main_context_invoke (server->ctx, server_quit_cb, server);
  g_thread_join (server->thread);

  g_source_destroy (server->wl_source);
  g_clear_pointer (&server->wl_source, g_source_unref);
  g_clear_pointer (&server->loop, g_main_loop_unref);
  g_clear_pointer (&server->ctx, g_main_context_unref);
  g_clear_pointer (&server->display, wl_display_destroy);
  g_clear_pointer (&server->socket_name, g_free);
  g_clear_pointer (&server->remote_mimetype, g_free);
  g_clear_pointer (&server->remote_bytes, g_bytes_unref);
  g_clear_pointer (&server->client_mimetypes, g_ptr_array_unref);
  g_mutex_clear (&server->mutex);
  g_cond_clear (&server->cond);
  g_free (server);
}

typedef struct
{
  MockWaylandServer *server;
  const char        *mimetype;
  const char        *text;
  gboolean           is_primary;
  char              *out_text;
  gboolean           done;
} ServerCmd;

static gboolean
cmd_set_selection_cb (gpointer data)
{
  ServerCmd *cmd = data;
  MockWaylandServer *server = cmd->server;
  struct wl_resource *device = server->ext_device ? server->ext_device : server->wlr_device;
  gboolean is_ext = server->ext_device != NULL;

  if (cmd->text != NULL)
    {
      const char *mimetypes[] = { cmd->mimetype, NULL };

      if (!cmd->is_primary)
        {
          if (server->client_source != NULL)
            {
              if (server->client_source_is_ext)
                ext_data_control_source_v1_send_cancelled (server->client_source);
              else
                zwlr_data_control_source_v1_send_cancelled (server->client_source);
              server->client_source = NULL;
            }

          g_set_str (&server->remote_mimetype, cmd->mimetype);
          g_clear_pointer (&server->remote_bytes, g_bytes_unref);
          server->remote_bytes = g_bytes_new (cmd->text, strlen (cmd->text));
        }

      mock_send_offer_to_device (server, is_ext, device, mimetypes, cmd->is_primary);
    }

  wl_display_flush_clients (server->display);

  g_mutex_lock (&server->mutex);
  cmd->done = TRUE;
  g_cond_signal (&server->cond);
  g_mutex_unlock (&server->mutex);

  return G_SOURCE_REMOVE;
}

static void
mock_server_send_selection (MockWaylandServer *server,
                            const char        *mimetype,
                            const char        *text,
                            gboolean           is_primary)
{
  ServerCmd cmd = {
    .server = server,
    .mimetype = mimetype,
    .text = text,
    .is_primary = is_primary,
  };

  g_main_context_invoke (server->ctx, cmd_set_selection_cb, &cmd);

  g_mutex_lock (&server->mutex);
  while (!cmd.done)
    g_cond_wait (&server->cond, &server->mutex);
  g_mutex_unlock (&server->mutex);
}

static gboolean
cmd_read_client_source_cb (gpointer data)
{
  ServerCmd *cmd = data;
  MockWaylandServer *server = cmd->server;
  int fds[2] = { -1, -1 };

  g_assert_nonnull (server->client_source);
  g_assert_true (g_unix_open_pipe (fds, O_CLOEXEC, NULL));

  if (server->client_source_is_ext)
    ext_data_control_source_v1_send_send (server->client_source, cmd->mimetype, fds[1]);
  else
    zwlr_data_control_source_v1_send_send (server->client_source, cmd->mimetype, fds[1]);

  close (fds[1]);
  wl_display_flush_clients (server->display);

  g_mutex_lock (&server->mutex);
  cmd->done = fds[0];
  g_cond_signal (&server->cond);
  g_mutex_unlock (&server->mutex);

  return G_SOURCE_REMOVE;
}

typedef struct
{
  GByteArray *buf;
  gboolean    done;
} AsyncReadState;

static void
mock_read_chunk_cb (GInputStream *stream,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  AsyncReadState *state = user_data;
  g_autoptr (GBytes) chunk = NULL;
  g_autoptr (GError) error = NULL;
  size_t len = 0;

  chunk = g_input_stream_read_bytes_finish (stream, result, &error);
  g_assert_no_error (error);

  len = g_bytes_get_size (chunk);
  if (len == 0)
    {
      state->done = TRUE;
      return;
    }

  g_byte_array_append (state->buf, g_bytes_get_data (chunk, NULL), len);
  g_input_stream_read_bytes_async (stream,
                                   4096,
                                   G_PRIORITY_DEFAULT,
                                   NULL,
                                   (GAsyncReadyCallback)mock_read_chunk_cb,
                                   state);
}

static char *
mock_server_read_client_source (MockWaylandServer *server,
                                const char        *mimetype)
{
  ServerCmd cmd = {
    .server = server,
    .mimetype = mimetype,
    .done = -1,
  };
  g_autoptr (GInputStream) stream = NULL;
  g_autoptr (GBytes) bytes = NULL;
  AsyncReadState state = {
    .buf = g_byte_array_new (),
    .done = FALSE,
  };
  const char *data = NULL;
  size_t size = 0;

  g_main_context_invoke (server->ctx, cmd_read_client_source_cb, &cmd);

  g_mutex_lock (&server->mutex);
  while (cmd.done < 0)
    g_cond_wait (&server->cond, &server->mutex);
  g_mutex_unlock (&server->mutex);

  /* Drive main context while reading asynchronously so client's writer runs */
  stream = g_unix_input_stream_new (cmd.done, TRUE);
  g_assert_true (g_unix_set_fd_nonblocking (cmd.done, TRUE, NULL));

  g_input_stream_read_bytes_async (stream,
                                   4096,
                                   G_PRIORITY_DEFAULT,
                                   NULL,
                                   (GAsyncReadyCallback)mock_read_chunk_cb,
                                   &state);

  while (!state.done)
    g_main_context_iteration (NULL, TRUE);

  bytes = g_byte_array_free_to_bytes (state.buf);
  data = g_bytes_get_data (bytes, &size);
  return g_strndup (data, size);
}

static gboolean
cmd_send_finished_cb (gpointer data)
{
  ServerCmd *cmd = data;
  MockWaylandServer *server = cmd->server;

  if (server->ext_device != NULL)
    ext_data_control_device_v1_send_finished (server->ext_device);
  if (server->wlr_device != NULL)
    zwlr_data_control_device_v1_send_finished (server->wlr_device);

  wl_display_flush_clients (server->display);

  g_mutex_lock (&server->mutex);
  cmd->done = TRUE;
  g_cond_signal (&server->cond);
  g_mutex_unlock (&server->mutex);

  return G_SOURCE_REMOVE;
}

static void
mock_server_send_finished (MockWaylandServer *server)
{
  ServerCmd cmd = {
    .server = server,
  };

  g_main_context_invoke (server->ctx, cmd_send_finished_cb, &cmd);

  g_mutex_lock (&server->mutex);
  while (!cmd.done)
    g_cond_wait (&server->cond, &server->mutex);
  g_mutex_unlock (&server->mutex);
}

/*
 * Test Callbacks & Fixtures
 */
static void
wayland_clipboard_fixture_set_up (WaylandClipboardFixture *fixture,
                                  gconstpointer            user_data)
{
  MockProtocolMode mode = GPOINTER_TO_INT (user_data);
  g_autoptr (GSettings) settings = NULL;

  settings = valent_test_mock_settings ("clipboard");
  g_settings_set_boolean (settings, "enabled", FALSE);

  fixture->server = mock_wayland_server_new (mode);
  fixture->clipboard = valent_clipboard_get_default ();
}

static void
wayland_clipboard_fixture_tear_down (WaylandClipboardFixture *fixture,
                                     gconstpointer            user_data)
{
  v_await_finalize_object (fixture->clipboard);
  g_clear_pointer (&fixture->server, mock_wayland_server_free);
  g_unsetenv ("WAYLAND_DISPLAY");
}

static void
valent_clipboard_read_bytes_cb (ValentClipboard  *clipboard,
                                GAsyncResult     *result,
                                GBytes          **bytes)
{
  GError *error = NULL;

  *bytes = valent_clipboard_read_bytes_finish (clipboard, result, &error);
  g_assert_no_error (error);
}

static void
valent_clipboard_write_bytes_cb (ValentClipboard *clipboard,
                                 GAsyncResult    *result,
                                 gboolean        *done)
{
  GError *error = NULL;

  *done = valent_clipboard_write_bytes_finish (clipboard, result, &error);
  g_assert_no_error (error);
}

static void
valent_clipboard_read_text_cb (ValentClipboard  *clipboard,
                               GAsyncResult     *result,
                               char            **text)
{
  GError *error = NULL;

  *text = valent_clipboard_read_text_finish (clipboard, result, &error);
  g_assert_no_error (error);
}

static void
valent_clipboard_write_text_cb (ValentClipboard *clipboard,
                                GAsyncResult    *result,
                                gboolean        *done)
{
  GError *error = NULL;

  *done = valent_clipboard_write_text_finish (clipboard, result, &error);
  g_assert_no_error (error);
}

static void
on_clipboard_changed (ValentClipboard *clipboard,
                      unsigned int    *changed_count)
{
  (*changed_count)++;
}

static void
await_write_and_changed (unsigned int *changed_count,
                         unsigned int  expected_changed,
                         gboolean     *done)
{
  while (!*done || *changed_count < expected_changed)
    g_main_context_iteration (NULL, TRUE);
}

static void
await_changed (unsigned int *changed_count,
               unsigned int  expected_changed)
{
  while (*changed_count < expected_changed)
    g_main_context_iteration (NULL, TRUE);
}

static void
run_clipboard_roundtrips (WaylandClipboardFixture *fixture)
{
  g_autoptr (GBytes) bytes = NULL;
  g_autoptr (GBytes) bytes_read = NULL;
  g_autofree char *text = NULL;
  g_autofree char *text_read = NULL;
  g_autofree char *served_text = NULL;
  g_auto (GStrv) mimetypes = NULL;
  int64_t timestamp = 0;
  unsigned int changed_count = 0;
  unsigned long changed_id = 0;
  gboolean done = FALSE;

  changed_id = g_signal_connect (fixture->clipboard,
                                 "changed",
                                 G_CALLBACK (on_clipboard_changed),
                                 &changed_count);

  VALENT_TEST_CHECK ("Adapter handles bytes written to the clipboard");
  text = g_uuid_string_random ();
  bytes = g_bytes_new (text, strlen (text) + 1);
  valent_clipboard_write_bytes (fixture->clipboard,
                                "text/plain;charset=utf-8",
                                bytes,
                                NULL,
                                (GAsyncReadyCallback)valent_clipboard_write_bytes_cb,
                                &done);
  await_write_and_changed (&changed_count, 1, &done);
  done = FALSE;

  VALENT_TEST_CHECK ("Adapter handles bytes read back while owner");
  valent_clipboard_read_bytes (fixture->clipboard,
                               "text/plain;charset=utf-8",
                               NULL,
                               (GAsyncReadyCallback)valent_clipboard_read_bytes_cb,
                               &bytes_read);
  valent_test_await_pointer (&bytes_read);
  g_assert_cmpmem (g_bytes_get_data (bytes, NULL),
                   g_bytes_get_size (bytes),
                   g_bytes_get_data (bytes_read, NULL),
                   g_bytes_get_size (bytes_read));
  g_clear_pointer (&bytes_read, g_bytes_unref);
  g_clear_pointer (&bytes, g_bytes_unref);

  VALENT_TEST_CHECK ("Adapter updates timestamp and mime-types");
  timestamp = valent_clipboard_get_timestamp (fixture->clipboard);
  g_assert_cmpint (timestamp, !=, 0);
  mimetypes = valent_clipboard_get_mimetypes (fixture->clipboard);
  g_assert_nonnull (mimetypes);
  g_assert_true (g_strv_contains ((const char * const *)mimetypes,
                                  "text/plain;charset=utf-8"));
  g_assert_true (g_strv_contains ((const char * const *)mimetypes,
                                  "text/plain"));
  g_clear_pointer (&mimetypes, g_strfreev);

  VALENT_TEST_CHECK ("Adapter serves written text to other Wayland clients without NUL");
  served_text = mock_server_read_client_source (fixture->server, "text/plain;charset=utf-8");
  g_assert_cmpstr (served_text, ==, text);
  g_assert_cmpuint (strlen (served_text), ==, strlen (text));
  g_clear_pointer (&served_text, g_free);
  g_clear_pointer (&text, g_free);

  VALENT_TEST_CHECK ("Adapter handles text written and read");
  text = g_uuid_string_random ();
  valent_clipboard_write_text (fixture->clipboard,
                               text,
                               NULL,
                               (GAsyncReadyCallback)valent_clipboard_write_text_cb,
                               &done);
  await_write_and_changed (&changed_count, 2, &done);
  done = FALSE;

  served_text = mock_server_read_client_source (fixture->server, "text/plain");
  g_assert_cmpstr (served_text, ==, text);
  g_clear_pointer (&served_text, g_free);

  valent_clipboard_read_text (fixture->clipboard,
                              NULL,
                              (GAsyncReadyCallback)valent_clipboard_read_text_cb,
                              &text_read);
  valent_test_await_pointer (&text_read);
  g_assert_cmpstr (text_read, ==, text);
  g_clear_pointer (&text_read, g_free);
  g_clear_pointer (&text, g_free);

  VALENT_TEST_CHECK ("Adapter ignores primary selection changes");
  mock_server_send_selection (fixture->server, "text/plain;charset=utf-8", "primary-ignored", TRUE);
  valent_test_await_pending ();
  g_assert_cmpuint (changed_count, ==, 2);

  VALENT_TEST_CHECK ("Adapter receives selection changes from other Wayland clients");
  text = g_uuid_string_random ();
  mock_server_send_selection (fixture->server, "text/plain;charset=utf-8", text, FALSE);
  await_changed (&changed_count, 3);

  valent_clipboard_read_text (fixture->clipboard,
                              NULL,
                              (GAsyncReadyCallback)valent_clipboard_read_text_cb,
                              &text_read);
  valent_test_await_pointer (&text_read);
  g_assert_cmpstr (text_read, ==, text);
  g_clear_pointer (&text_read, g_free);
  g_clear_pointer (&text, g_free);

  VALENT_TEST_CHECK ("Adapter clears selection when written with NULL bytes");
  valent_clipboard_write_bytes (fixture->clipboard,
                                NULL,
                                NULL,
                                NULL,
                                (GAsyncReadyCallback)valent_clipboard_write_bytes_cb,
                                &done);
  await_write_and_changed (&changed_count, 4, &done);
  done = FALSE;

  mimetypes = valent_clipboard_get_mimetypes (fixture->clipboard);
  g_assert_null (mimetypes);

  g_clear_signal_handler (&changed_id, fixture->clipboard);
}

static void
test_ext_data_control (WaylandClipboardFixture *fixture,
                       gconstpointer            user_data)
{
  run_clipboard_roundtrips (fixture);
}

static void
test_wlr_data_control (WaylandClipboardFixture *fixture,
                       gconstpointer            user_data)
{
  g_autoptr (ValentObject) adapter = NULL;

  run_clipboard_roundtrips (fixture);

  VALENT_TEST_CHECK ("Adapter becomes inactive when data device finishes");
  mock_server_send_finished (fixture->server);
  valent_test_await_pending ();

  g_object_get (fixture->clipboard, "primary-adapter", &adapter, NULL);
  g_assert_null (adapter);
}

static void
test_unavailable (WaylandClipboardFixture *fixture,
                  gconstpointer            user_data)
{
  g_autoptr (ValentObject) adapter = NULL;

  g_object_get (fixture->clipboard, "primary-adapter", &adapter, NULL);
  g_assert_null (adapter);
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_test_add ("/plugins/wayland/ext-data-control",
              WaylandClipboardFixture, GINT_TO_POINTER (MOCK_PROTO_BOTH),
              wayland_clipboard_fixture_set_up,
              test_ext_data_control,
              wayland_clipboard_fixture_tear_down);

  g_test_add ("/plugins/wayland/wlr-data-control",
              WaylandClipboardFixture, GINT_TO_POINTER (MOCK_PROTO_WLR),
              wayland_clipboard_fixture_set_up,
              test_wlr_data_control,
              wayland_clipboard_fixture_tear_down);

  g_test_add ("/plugins/wayland/unavailable",
              WaylandClipboardFixture, GINT_TO_POINTER (MOCK_PROTO_NONE),
              wayland_clipboard_fixture_set_up,
              test_unavailable,
              wayland_clipboard_fixture_tear_down);

  return g_test_run ();
}
