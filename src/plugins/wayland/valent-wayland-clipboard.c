// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#define G_LOG_DOMAIN "valent-wayland-clipboard"

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>
#include <glib-unix.h>
#include <wayland-client.h>
#include <valent.h>

#include "ext-data-control-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"

#include "valent-wayland-clipboard.h"

#define CLIPBOARD_MAXSIZE (16 * 1024)
#define READ_CHUNK_SIZE   4096

typedef enum
{
  VALENT_DATA_CONTROL_NONE = 0,
  VALENT_DATA_CONTROL_EXT,
  VALENT_DATA_CONTROL_WLR,
} ValentDataControlProtocol;

typedef struct
{
  ValentDataControlProtocol  protocol;
  void                      *proxy;
  GPtrArray                 *mimetypes;
} PendingOffer;

typedef struct
{
  GInputStream *stream;
  GByteArray   *buffer;
} ReadData;

typedef struct
{
  GSource                 parent;
  ValentWaylandClipboard *clipboard;
  struct wl_display      *display;
  gpointer                fd_tag;
  gboolean                read_prepared;
} ValentWaylandSource;

struct _ValentWaylandClipboard
{
  ValentClipboardAdapter     parent_instance;

  struct wl_display         *display;
  struct wl_registry        *registry;
  struct wl_seat            *seat;
  uint32_t                   seat_name;

  ValentDataControlProtocol  protocol;
  void                      *manager;
  uint32_t                   manager_name;
  uint32_t                   ext_manager_name;
  uint32_t                   ext_manager_version;
  uint32_t                   wlr_manager_name;
  uint32_t                   wlr_manager_version;
  void                      *device;
  void                      *wl_source;
  void                      *selection_offer;
  GHashTable                *pending_offers;

  GSource                   *source;

  GBytes                    *content;
  GStrv                      mimetypes;
  int64_t                    timestamp;
  unsigned int               pending_set_selections;
  gboolean                   is_owner;
};

G_DEFINE_FINAL_TYPE (ValentWaylandClipboard, valent_wayland_clipboard, VALENT_TYPE_CLIPBOARD_ADAPTER)

static const char * const text_mimetypes[] = {
  "text/plain;charset=utf-8",
  "text/plain",
  "UTF8_STRING",
  "STRING",
  "TEXT",
  "COMPOUND_TEXT",
  NULL,
};

static void valent_wayland_clipboard_teardown (ValentWaylandClipboard *self);


/*
 * Protocol Dispatch Helpers
 */
static void
offer_destroy_proxy (ValentDataControlProtocol  protocol,
                     void                      *offer)
{
  if (offer == NULL)
    return;

  if (protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_offer_v1_destroy (offer);
  else if (protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_offer_v1_destroy (offer);
}

static void
source_destroy_proxy (ValentDataControlProtocol  protocol,
                      void                      *source)
{
  if (source == NULL)
    return;

  if (protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_source_v1_destroy (source);
  else if (protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_source_v1_destroy (source);
}

static void
device_destroy_proxy (ValentDataControlProtocol  protocol,
                      void                      *device)
{
  if (device == NULL)
    return;

  if (protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_device_v1_destroy (device);
  else if (protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_device_v1_destroy (device);
}

static void
manager_destroy_proxy (ValentDataControlProtocol  protocol,
                       void                      *manager)
{
  if (manager == NULL)
    return;

  if (protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_manager_v1_destroy (manager);
  else if (protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_manager_v1_destroy (manager);
}

static void *
manager_create_data_source (ValentWaylandClipboard *self)
{
  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    return ext_data_control_manager_v1_create_data_source (self->manager);

  if (self->protocol == VALENT_DATA_CONTROL_WLR)
    return zwlr_data_control_manager_v1_create_data_source (self->manager);

  return NULL;
}

static void *
manager_get_data_device (ValentWaylandClipboard *self)
{
  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    return ext_data_control_manager_v1_get_data_device (self->manager, self->seat);

  if (self->protocol == VALENT_DATA_CONTROL_WLR)
    return zwlr_data_control_manager_v1_get_data_device (self->manager, self->seat);

  return NULL;
}

static void
device_set_selection (ValentWaylandClipboard *self,
                      void                   *source)
{
  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_device_v1_set_selection (self->device, source);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_device_v1_set_selection (self->device, source);
}

static void
source_offer_mimetype (ValentWaylandClipboard *self,
                       void                   *source,
                       const char             *mimetype)
{
  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_source_v1_offer (source, mimetype);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_source_v1_offer (source, mimetype);
}

static void
offer_receive (ValentWaylandClipboard *self,
               void                   *offer,
               const char             *mimetype,
               int                     fd)
{
  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_offer_v1_receive (offer, mimetype, fd);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_offer_v1_receive (offer, mimetype, fd);
}

static void
pending_offer_free (gpointer data)
{
  PendingOffer *pending = (PendingOffer *)data;

  offer_destroy_proxy (pending->protocol, pending->proxy);
  g_clear_pointer (&pending->mimetypes, g_ptr_array_unref);
  g_free (pending);
}

static void
read_data_free (gpointer data)
{
  ReadData *read_data = (ReadData *)data;

  g_clear_object (&read_data->stream);
  g_clear_pointer (&read_data->buffer, g_byte_array_unref);
  g_free (read_data);
}

/*
 * Wayland GSource
 */
static gboolean
wayland_source_prepare (GSource *base,
                        int     *timeout)
{
  ValentWaylandSource *source = (ValentWaylandSource *)base;
  GIOCondition events = G_IO_IN | G_IO_ERR | G_IO_HUP;

  *timeout = -1;

  if (source->display == NULL)
    return FALSE;

  if (wl_display_prepare_read (source->display) == 0)
    {
      int ret;

      source->read_prepared = TRUE;
      while ((ret = wl_display_flush (source->display)) == -1 && errno == EAGAIN)
        {
          g_source_modify_unix_fd (base, source->fd_tag, events | G_IO_OUT);
          return FALSE;
        }

      g_source_modify_unix_fd (base, source->fd_tag, events);
      return FALSE;
    }

  source->read_prepared = FALSE;
  return TRUE;
}

static gboolean
wayland_source_check (GSource *base)
{
  ValentWaylandSource *source = (ValentWaylandSource *)base;
  GIOCondition revents = 0;
  gboolean read_error = FALSE;

  if (source->display == NULL)
    return FALSE;

  revents = g_source_query_unix_fd (base, source->fd_tag);

  if (source->read_prepared)
    {
      source->read_prepared = FALSE;

      if ((revents & G_IO_IN) != 0)
        {
          if (wl_display_read_events (source->display) < 0)
            read_error = TRUE;
        }
      else
        {
          wl_display_cancel_read (source->display);
        }
    }

  return read_error || (revents & (G_IO_IN | G_IO_OUT | G_IO_ERR | G_IO_HUP)) != 0;
}

static gboolean
wayland_source_dispatch (GSource     *base,
                         GSourceFunc  callback,
                         gpointer     user_data)
{
  ValentWaylandSource *source = (ValentWaylandSource *)base;
  ValentWaylandClipboard *self = source->clipboard;
  GIOCondition revents = 0;

  if (source->display == NULL)
    return G_SOURCE_REMOVE;

  revents = g_source_query_unix_fd (base, source->fd_tag);

  if ((revents & G_IO_OUT) != 0)
    wl_display_flush (source->display);

  if (wl_display_dispatch_pending (source->display) < 0 ||
      wl_display_get_error (source->display) != 0 ||
      (revents & (G_IO_ERR | G_IO_HUP)) != 0)
    {
      if (self != NULL)
        {
          valent_wayland_clipboard_teardown (self);
          valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                                 VALENT_PLUGIN_STATE_INACTIVE,
                                                 NULL);
        }

      return G_SOURCE_REMOVE;
    }

  return G_SOURCE_CONTINUE;
}

static void
wayland_source_finalize (GSource *base)
{
  ValentWaylandSource *source = (ValentWaylandSource *)base;

  if (source->read_prepared && source->display != NULL)
    {
      wl_display_cancel_read (source->display);
      source->read_prepared = FALSE;
    }

  source->display = NULL;
  source->clipboard = NULL;
}

static GSourceFuncs wayland_source_funcs = {
  .prepare = wayland_source_prepare,
  .check = wayland_source_check,
  .dispatch = wayland_source_dispatch,
  .finalize = wayland_source_finalize,
};

/*
 * Wayland Offer / Source / Device Handlers
 */
static void
handle_offer_mimetype (ValentWaylandClipboard *self,
                       void                   *offer,
                       const char             *mimetype)
{
  PendingOffer *pending = NULL;

  if (self->pending_offers == NULL || mimetype == NULL || *mimetype == '\0')
    return;

  pending = g_hash_table_lookup (self->pending_offers, offer);
  if (pending == NULL)
    return;

  for (unsigned int i = 0; i < pending->mimetypes->len; i++)
    {
      if (g_str_equal (g_ptr_array_index (pending->mimetypes, i), mimetype))
        return;
    }

  g_ptr_array_add (pending->mimetypes, g_strdup (mimetype));
}

static void
on_ext_offer_offer (void                           *data,
                    struct ext_data_control_offer_v1 *offer,
                    const char                     *mime_type)
{
  handle_offer_mimetype (VALENT_WAYLAND_CLIPBOARD (data), offer, mime_type);
}

static const struct ext_data_control_offer_v1_listener ext_offer_listener = {
  .offer = on_ext_offer_offer,
};

static void
on_wlr_offer_offer (void                            *data,
                    struct zwlr_data_control_offer_v1 *offer,
                    const char                      *mime_type)
{
  handle_offer_mimetype (VALENT_WAYLAND_CLIPBOARD (data), offer, mime_type);
}

static const struct zwlr_data_control_offer_v1_listener wlr_offer_listener = {
  .offer = on_wlr_offer_offer,
};

static void
handle_data_offer (ValentWaylandClipboard *self,
                   void                   *offer)
{
  PendingOffer *pending = NULL;

  if (offer == NULL)
    return;

  pending = g_new0 (PendingOffer, 1);
  pending->protocol = self->protocol;
  pending->proxy = offer;
  pending->mimetypes = g_ptr_array_new_with_free_func (g_free);

  g_hash_table_replace (self->pending_offers, offer, pending);

  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_offer_v1_add_listener (offer, &ext_offer_listener, self);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_offer_v1_add_listener (offer, &wlr_offer_listener, self);
}

static void
handle_selection (ValentWaylandClipboard *self,
                  void                   *offer)
{
  ValentClipboardAdapter *adapter = VALENT_CLIPBOARD_ADAPTER (self);

  g_clear_pointer (&self->mimetypes, g_strfreev);
  if (self->selection_offer != NULL)
    {
      offer_destroy_proxy (self->protocol, self->selection_offer);
      self->selection_offer = NULL;
    }

  if (offer != NULL)
    {
      gpointer key = NULL;
      gpointer value = NULL;

      if (g_hash_table_steal_extended (self->pending_offers, offer, &key, &value))
        {
          PendingOffer *pending = (PendingOffer *)value;

          g_ptr_array_add (pending->mimetypes, NULL);
          self->mimetypes = (GStrv)g_ptr_array_free (g_steal_pointer (&pending->mimetypes), FALSE);
          self->selection_offer = g_steal_pointer (&pending->proxy);
          g_free (pending);
        }
      else
        {
          self->selection_offer = offer;
        }
    }

  if (self->pending_set_selections > 0)
    {
      self->pending_set_selections--;
    }
  else
    {
      self->is_owner = FALSE;
      g_clear_pointer (&self->content, g_bytes_unref);
      self->timestamp = valent_timestamp_ms ();
    }

  valent_clipboard_adapter_changed (adapter);
}

static void
handle_primary_selection (ValentWaylandClipboard *self,
                          void                   *offer)
{
  if (offer == NULL)
    return;

  if (!g_hash_table_remove (self->pending_offers, offer))
    offer_destroy_proxy (self->protocol, offer);
}

static void
handle_device_finished (ValentWaylandClipboard *self)
{
  valent_wayland_clipboard_teardown (self);
  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_INACTIVE,
                                         NULL);
}

static void
on_ext_device_data_offer (void                             *data,
                          struct ext_data_control_device_v1 *device,
                          struct ext_data_control_offer_v1  *id)
{
  handle_data_offer (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static void
on_ext_device_selection (void                             *data,
                         struct ext_data_control_device_v1 *device,
                         struct ext_data_control_offer_v1  *id)
{
  handle_selection (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static void
on_ext_device_finished (void                             *data,
                        struct ext_data_control_device_v1 *device)
{
  handle_device_finished (VALENT_WAYLAND_CLIPBOARD (data));
}

static void
on_ext_device_primary_selection (void                             *data,
                                 struct ext_data_control_device_v1 *device,
                                 struct ext_data_control_offer_v1  *id)
{
  handle_primary_selection (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static const struct ext_data_control_device_v1_listener ext_device_listener = {
  .data_offer = on_ext_device_data_offer,
  .selection = on_ext_device_selection,
  .finished = on_ext_device_finished,
  .primary_selection = on_ext_device_primary_selection,
};

static void
on_wlr_device_data_offer (void                              *data,
                          struct zwlr_data_control_device_v1 *device,
                          struct zwlr_data_control_offer_v1  *id)
{
  handle_data_offer (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static void
on_wlr_device_selection (void                              *data,
                         struct zwlr_data_control_device_v1 *device,
                         struct zwlr_data_control_offer_v1  *id)
{
  handle_selection (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static void
on_wlr_device_finished (void                              *data,
                        struct zwlr_data_control_device_v1 *device)
{
  handle_device_finished (VALENT_WAYLAND_CLIPBOARD (data));
}

static void
on_wlr_device_primary_selection (void                              *data,
                                 struct zwlr_data_control_device_v1 *device,
                                 struct zwlr_data_control_offer_v1  *id)
{
  handle_primary_selection (VALENT_WAYLAND_CLIPBOARD (data), id);
}

static const struct zwlr_data_control_device_v1_listener wlr_device_listener = {
  .data_offer = on_wlr_device_data_offer,
  .selection = on_wlr_device_selection,
  .finished = on_wlr_device_finished,
  .primary_selection = on_wlr_device_primary_selection,
};

static void
g_output_stream_write_all_cb (GOutputStream *stream,
                              GAsyncResult  *result,
                              gpointer       user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  g_autoptr (GError) error = NULL;

  if (!g_output_stream_write_all_finish (stream, result, NULL, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_debug ("%s(): %s", G_STRFUNC, error->message);
}

static GBytes *
prepare_send_bytes (GBytes     *content,
                    const char *mimetype)
{
  const uint8_t *data = NULL;
  size_t size = 0;

  data = g_bytes_get_data (content, &size);
  if (g_strv_contains (text_mimetypes, mimetype) &&
      size > 0 &&
      data[size - 1] == '\0')
    return g_bytes_new_from_bytes (content, 0, size - 1);

  return g_bytes_ref (content);
}

static void
handle_source_send (ValentWaylandClipboard *self,
                    void                   *source,
                    const char             *mimetype,
                    int                     fd)
{
  g_autoptr (GOutputStream) stream = NULL;
  g_autoptr (GCancellable) cancellable = NULL;
  g_autoptr (GBytes) payload = NULL;
  g_autoptr (GTask) task = NULL;
  const uint8_t *data = NULL;
  size_t size = 0;

  if (source != self->wl_source ||
      self->content == NULL ||
      mimetype == NULL ||
      self->mimetypes == NULL ||
      !g_strv_contains ((const char * const *)self->mimetypes, mimetype))
    {
      close (fd);
      return;
    }

  if (!g_unix_set_fd_nonblocking (fd, TRUE, NULL))
    {
      close (fd);
      return;
    }

  payload = prepare_send_bytes (self->content, mimetype);
  data = g_bytes_get_data (payload, &size);

  stream = g_unix_output_stream_new (fd, TRUE);
  cancellable = valent_object_ref_cancellable (VALENT_OBJECT (self));
  task = g_task_new (self, cancellable, NULL, NULL);
  g_task_set_task_data (task, g_bytes_ref (payload), (GDestroyNotify)g_bytes_unref);
  g_task_set_source_tag (task, handle_source_send);

  g_output_stream_write_all_async (stream,
                                   data,
                                   size,
                                   G_PRIORITY_DEFAULT,
                                   cancellable,
                                   (GAsyncReadyCallback)g_output_stream_write_all_cb,
                                   g_steal_pointer (&task));
}

static void
handle_source_cancelled (ValentWaylandClipboard *self,
                         void                   *source)
{
  if (source == self->wl_source)
    {
      source_destroy_proxy (self->protocol, self->wl_source);
      self->wl_source = NULL;
      self->is_owner = FALSE;
      g_clear_pointer (&self->content, g_bytes_unref);
      return;
    }

  source_destroy_proxy (self->protocol, source);
}

static void
on_ext_source_send (void                             *data,
                    struct ext_data_control_source_v1 *source,
                    const char                       *mime_type,
                    int32_t                           fd)
{
  handle_source_send (VALENT_WAYLAND_CLIPBOARD (data), source, mime_type, fd);
}

static void
on_ext_source_cancelled (void                             *data,
                         struct ext_data_control_source_v1 *source)
{
  handle_source_cancelled (VALENT_WAYLAND_CLIPBOARD (data), source);
}

static const struct ext_data_control_source_v1_listener ext_source_listener = {
  .send = on_ext_source_send,
  .cancelled = on_ext_source_cancelled,
};

static void
on_wlr_source_send (void                              *data,
                    struct zwlr_data_control_source_v1 *source,
                    const char                        *mime_type,
                    int32_t                            fd)
{
  handle_source_send (VALENT_WAYLAND_CLIPBOARD (data), source, mime_type, fd);
}

static void
on_wlr_source_cancelled (void                              *data,
                         struct zwlr_data_control_source_v1 *source)
{
  handle_source_cancelled (VALENT_WAYLAND_CLIPBOARD (data), source);
}

static const struct zwlr_data_control_source_v1_listener wlr_source_listener = {
  .send = on_wlr_source_send,
  .cancelled = on_wlr_source_cancelled,
};

/*
 * Wayland Registry
 */
static void
on_registry_global (void               *data,
                    struct wl_registry *registry,
                    uint32_t            name,
                    const char         *interface,
                    uint32_t            version)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (data);

  if (g_str_equal (interface, wl_seat_interface.name) && self->seat == NULL)
    {
      self->seat = wl_registry_bind (registry, name, &wl_seat_interface, 1);
      self->seat_name = name;
    }
  else if (g_str_equal (interface, ext_data_control_manager_v1_interface.name) &&
           self->ext_manager_name == 0)
    {
      self->ext_manager_name = name;
      self->ext_manager_version = MIN (version, 1U);
    }
  else if (g_str_equal (interface, zwlr_data_control_manager_v1_interface.name) &&
           self->wlr_manager_name == 0)
    {
      self->wlr_manager_name = name;
      self->wlr_manager_version = MIN (version, 2U);
    }
}

static void
on_registry_global_remove (void               *data,
                           struct wl_registry *registry,
                           uint32_t            name)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (data);

  if ((self->seat != NULL && name == self->seat_name) ||
      (self->manager != NULL && name == self->manager_name))
    {
      valent_wayland_clipboard_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
    }
}

static const struct wl_registry_listener registry_listener = {
  .global = on_registry_global,
  .global_remove = on_registry_global_remove,
};

/*
 * Read Helper
 */
static void
read_chunk_cb (GInputStream *stream,
               GAsyncResult *result,
               gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  GCancellable *cancellable = g_task_get_cancellable (task);
  ReadData *read_data = g_task_get_task_data (task);
  g_autoptr (GBytes) chunk = NULL;
  g_autoptr (GError) error = NULL;
  size_t chunk_size = 0;

  chunk = g_input_stream_read_bytes_finish (stream, result, &error);
  if (chunk == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  chunk_size = g_bytes_get_size (chunk);
  if (chunk_size == 0)
    {
      g_task_return_pointer (task,
                             g_byte_array_free_to_bytes (g_steal_pointer (&read_data->buffer)),
                             (GDestroyNotify)g_bytes_unref);
      return;
    }

  if (read_data->buffer->len < CLIPBOARD_MAXSIZE)
    {
      size_t to_copy = MIN (chunk_size, CLIPBOARD_MAXSIZE - read_data->buffer->len);

      g_byte_array_append (read_data->buffer, g_bytes_get_data (chunk, NULL), to_copy);
    }

  if (read_data->buffer->len >= CLIPBOARD_MAXSIZE)
    {
      g_task_return_pointer (task,
                             g_byte_array_free_to_bytes (g_steal_pointer (&read_data->buffer)),
                             (GDestroyNotify)g_bytes_unref);
      return;
    }

  g_input_stream_read_bytes_async (stream,
                                   MIN (READ_CHUNK_SIZE, CLIPBOARD_MAXSIZE - read_data->buffer->len),
                                   G_PRIORITY_DEFAULT,
                                   cancellable,
                                   (GAsyncReadyCallback)read_chunk_cb,
                                   g_steal_pointer (&task));
}

/*
 * ValentClipboardAdapter
 */
static GStrv
valent_wayland_clipboard_get_mimetypes (ValentClipboardAdapter *adapter)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (adapter);

  g_assert (VALENT_IS_WAYLAND_CLIPBOARD (self));

  return g_strdupv (self->mimetypes);
}

static int64_t
valent_wayland_clipboard_get_timestamp (ValentClipboardAdapter *adapter)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (adapter);

  g_assert (VALENT_IS_WAYLAND_CLIPBOARD (self));

  return self->timestamp;
}

static void
valent_wayland_clipboard_read_bytes (ValentClipboardAdapter *adapter,
                                     const char             *mimetype,
                                     GCancellable           *cancellable,
                                     GAsyncReadyCallback     callback,
                                     gpointer                user_data)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (adapter);
  g_autoptr (GTask) task = NULL;
  g_autoptr (GError) error = NULL;
  ReadData *read_data = NULL;
  int fds[2] = { -1, -1 };

  g_assert (VALENT_IS_WAYLAND_CLIPBOARD (self));
  g_assert (mimetype != NULL && *mimetype != '\0');

  if (self->display == NULL || self->device == NULL)
    {
      g_task_report_new_error (adapter, callback, user_data,
                               valent_wayland_clipboard_read_bytes,
                               G_IO_ERROR,
                               G_IO_ERROR_NOT_SUPPORTED,
                               "Clipboard not available");
      return;
    }

  if (self->mimetypes == NULL)
    {
      g_task_report_new_error (adapter, callback, user_data,
                               valent_wayland_clipboard_read_bytes,
                               G_IO_ERROR,
                               G_IO_ERROR_NOT_SUPPORTED,
                               "Clipboard empty");
      return;
    }

  if (!g_strv_contains ((const char * const *)self->mimetypes, mimetype))
    {
      g_task_report_new_error (adapter, callback, user_data,
                               valent_wayland_clipboard_read_bytes,
                               G_IO_ERROR,
                               G_IO_ERROR_NOT_SUPPORTED,
                               "%s format not available.",
                               mimetype);
      return;
    }

  task = g_task_new (adapter, cancellable, callback, user_data);
  g_task_set_source_tag (task, valent_wayland_clipboard_read_bytes);

  if (self->is_owner && self->content != NULL)
    {
      g_task_return_pointer (task,
                             g_bytes_ref (self->content),
                             (GDestroyNotify)g_bytes_unref);
      return;
    }

  if (self->selection_offer == NULL)
    {
      g_task_return_new_error (task,
                               G_IO_ERROR,
                               G_IO_ERROR_NOT_SUPPORTED,
                               "Clipboard empty");
      return;
    }

  if (!g_unix_open_pipe (fds, O_CLOEXEC, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  offer_receive (self, self->selection_offer, mimetype, fds[1]);
  close (fds[1]);
  wl_display_flush (self->display);

  if (!g_unix_set_fd_nonblocking (fds[0], TRUE, &error))
    {
      close (fds[0]);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  read_data = g_new0 (ReadData, 1);
  read_data->stream = g_unix_input_stream_new (fds[0], TRUE);
  read_data->buffer = g_byte_array_new ();

  g_task_set_task_data (task, read_data, read_data_free);
  g_input_stream_read_bytes_async (read_data->stream,
                                   READ_CHUNK_SIZE,
                                   G_PRIORITY_DEFAULT,
                                   cancellable,
                                   (GAsyncReadyCallback)read_chunk_cb,
                                   g_steal_pointer (&task));
}

static void
valent_wayland_clipboard_write_bytes (ValentClipboardAdapter *adapter,
                                      const char             *mimetype,
                                      GBytes                 *bytes,
                                      GCancellable           *cancellable,
                                      GAsyncReadyCallback     callback,
                                      gpointer                user_data)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (adapter);
  g_autoptr (GTask) task = NULL;
  void *new_source = NULL;

  g_assert (VALENT_IS_WAYLAND_CLIPBOARD (self));
  g_assert (bytes == NULL || (mimetype != NULL && *mimetype != '\0'));

  if (self->display == NULL || self->manager == NULL || self->device == NULL)
    {
      g_task_report_new_error (adapter, callback, user_data,
                               valent_wayland_clipboard_write_bytes,
                               G_IO_ERROR,
                               G_IO_ERROR_NOT_SUPPORTED,
                               "Clipboard not available");
      return;
    }

  if (self->wl_source != NULL)
    {
      source_destroy_proxy (self->protocol, self->wl_source);
      self->wl_source = NULL;
    }

  g_clear_pointer (&self->content, g_bytes_unref);
  g_clear_pointer (&self->mimetypes, g_strfreev);

  if (bytes == NULL)
    {
      self->is_owner = FALSE;
      self->pending_set_selections = 0;
      self->timestamp = valent_timestamp_ms ();
      device_set_selection (self, NULL);
      wl_display_flush (self->display);

      task = g_task_new (adapter, cancellable, callback, user_data);
      g_task_set_source_tag (task, valent_wayland_clipboard_write_bytes);
      g_task_return_boolean (task, TRUE);
      return;
    }

  new_source = manager_create_data_source (self);
  if (new_source == NULL)
    {
      g_task_report_new_error (adapter, callback, user_data,
                               valent_wayland_clipboard_write_bytes,
                               G_IO_ERROR,
                               G_IO_ERROR_FAILED,
                               "Failed to create data source");
      return;
    }

  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_source_v1_add_listener (new_source, &ext_source_listener, self);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_source_v1_add_listener (new_source, &wlr_source_listener, self);

  if (g_str_equal (mimetype, "text/plain;charset=utf-8"))
    {
      static const char * const utf8_mimetypes[] = {
        "text/plain;charset=utf-8",
        "text/plain",
        "UTF8_STRING",
        NULL,
      };

      self->mimetypes = g_strdupv ((char **)utf8_mimetypes);
      for (size_t i = 0; utf8_mimetypes[i] != NULL; i++)
        source_offer_mimetype (self, new_source, utf8_mimetypes[i]);
    }
  else
    {
      self->mimetypes = g_strdupv ((char **)VALENT_STRV_INIT (mimetype));
      source_offer_mimetype (self, new_source, mimetype);
    }

  self->content = g_bytes_ref (bytes);
  self->wl_source = new_source;
  self->is_owner = TRUE;
  self->pending_set_selections++;
  self->timestamp = valent_timestamp_ms ();

  device_set_selection (self, new_source);
  wl_display_flush (self->display);

  task = g_task_new (adapter, cancellable, callback, user_data);
  g_task_set_source_tag (task, valent_wayland_clipboard_write_bytes);
  g_task_return_boolean (task, TRUE);
}

/*
 * Setup & Teardown
 */
static void
valent_wayland_clipboard_teardown (ValentWaylandClipboard *self)
{
  if (self->source != NULL)
    {
      ValentWaylandSource *wl_source = (ValentWaylandSource *)self->source;

      wl_source->clipboard = NULL;
      g_source_destroy (self->source);
      g_clear_pointer (&self->source, g_source_unref);
    }

  if (self->pending_offers != NULL)
    g_hash_table_remove_all (self->pending_offers);

  if (self->selection_offer != NULL)
    {
      offer_destroy_proxy (self->protocol, self->selection_offer);
      self->selection_offer = NULL;
    }

  if (self->wl_source != NULL)
    {
      source_destroy_proxy (self->protocol, self->wl_source);
      self->wl_source = NULL;
    }

  if (self->device != NULL)
    {
      device_destroy_proxy (self->protocol, self->device);
      self->device = NULL;
    }

  if (self->manager != NULL)
    {
      manager_destroy_proxy (self->protocol, self->manager);
      self->manager = NULL;
    }

  g_clear_pointer (&self->seat, wl_seat_destroy);
  g_clear_pointer (&self->registry, wl_registry_destroy);
  g_clear_pointer (&self->display, wl_display_disconnect);

  self->protocol = VALENT_DATA_CONTROL_NONE;
  self->is_owner = FALSE;
  self->pending_set_selections = 0;
  g_clear_pointer (&self->content, g_bytes_unref);
  g_clear_pointer (&self->mimetypes, g_strfreev);
}

/*
 * ValentObject
 */
static void
valent_wayland_clipboard_destroy (ValentObject *object)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (object);

  valent_wayland_clipboard_teardown (self);
  g_clear_pointer (&self->pending_offers, g_hash_table_unref);

  VALENT_OBJECT_CLASS (valent_wayland_clipboard_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_wayland_clipboard_constructed (GObject *object)
{
  ValentWaylandClipboard *self = VALENT_WAYLAND_CLIPBOARD (object);
  ValentWaylandSource *wl_source = NULL;

  G_OBJECT_CLASS (valent_wayland_clipboard_parent_class)->constructed (object);

  self->display = wl_display_connect (NULL);
  if (self->display == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  self->registry = wl_display_get_registry (self->display);
  wl_registry_add_listener (self->registry, &registry_listener, self);

  if (wl_display_roundtrip (self->display) < 0)
    {
      valent_wayland_clipboard_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  if (self->seat != NULL && self->ext_manager_name != 0)
    {
      self->protocol = VALENT_DATA_CONTROL_EXT;
      self->manager_name = self->ext_manager_name;
      self->manager = wl_registry_bind (self->registry,
                                        self->ext_manager_name,
                                        &ext_data_control_manager_v1_interface,
                                        self->ext_manager_version);
    }
  else if (self->seat != NULL && self->wlr_manager_name != 0)
    {
      self->protocol = VALENT_DATA_CONTROL_WLR;
      self->manager_name = self->wlr_manager_name;
      self->manager = wl_registry_bind (self->registry,
                                        self->wlr_manager_name,
                                        &zwlr_data_control_manager_v1_interface,
                                        self->wlr_manager_version);
    }

  if (self->manager == NULL || self->seat == NULL)
    {
      valent_wayland_clipboard_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  self->device = manager_get_data_device (self);
  if (self->device == NULL)
    {
      valent_wayland_clipboard_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  if (self->protocol == VALENT_DATA_CONTROL_EXT)
    ext_data_control_device_v1_add_listener (self->device, &ext_device_listener, self);
  else if (self->protocol == VALENT_DATA_CONTROL_WLR)
    zwlr_data_control_device_v1_add_listener (self->device, &wlr_device_listener, self);

  if (wl_display_roundtrip (self->display) < 0)
    {
      valent_wayland_clipboard_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  self->source = g_source_new (&wayland_source_funcs, sizeof (ValentWaylandSource));
  wl_source = (ValentWaylandSource *)self->source;
  wl_source->clipboard = self;
  wl_source->display = self->display;
  wl_source->fd_tag = g_source_add_unix_fd (self->source,
                                            wl_display_get_fd (self->display),
                                            G_IO_IN | G_IO_ERR | G_IO_HUP);
  g_source_attach (self->source, g_main_context_get_thread_default ());

  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_ACTIVE,
                                         NULL);
}

static void
valent_wayland_clipboard_class_init (ValentWaylandClipboardClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentClipboardAdapterClass *clipboard_class = VALENT_CLIPBOARD_ADAPTER_CLASS (klass);

  object_class->constructed = valent_wayland_clipboard_constructed;

  vobject_class->destroy = valent_wayland_clipboard_destroy;

  clipboard_class->get_mimetypes = valent_wayland_clipboard_get_mimetypes;
  clipboard_class->get_timestamp = valent_wayland_clipboard_get_timestamp;
  clipboard_class->read_bytes = valent_wayland_clipboard_read_bytes;
  clipboard_class->write_bytes = valent_wayland_clipboard_write_bytes;
}

static void
valent_wayland_clipboard_init (ValentWaylandClipboard *self)
{
  self->pending_offers = g_hash_table_new_full (NULL, NULL, NULL, pending_offer_free);
}
