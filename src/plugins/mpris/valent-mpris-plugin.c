// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-mpris-plugin"

#include "config.h"

#include <math.h>
#include <string.h>

#include <glib/gi18n.h>
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <libportal/portal.h>
#include <valent.h>

#include "vdp-mpris-adapter.h"
#include "vdp-mpris-player.h"
#include "valent-mpris-utils.h"

#include "valent-mpris-plugin.h"

struct _ValentMprisPlugin
{
  ValentDevicePlugin  parent_instance;

  ValentMedia        *media;
  unsigned int        media_watch : 1;
  ValentMediaAdapter *adapter;
  GPtrArray          *players;

  GHashTable         *transfers;
  GHashTable         *pending_art;
  GHashTable         *pending;
  unsigned int        pending_list : 1;
  unsigned int        flush_id;
};

G_DEFINE_FINAL_TYPE (ValentMprisPlugin, valent_mpris_plugin, VALENT_TYPE_DEVICE_PLUGIN)

static void valent_mpris_plugin_send_player_info    (ValentMprisPlugin *self,
                                                     ValentMediaPlayer *player,
                                                     gboolean           now_playing,
                                                     gboolean           volume);
static void valent_mpris_plugin_send_player_list    (ValentMprisPlugin *self);


static gpointer
valent_mpris_plugin_lookup_player (ValentMprisPlugin *self,
                                   const char        *name)
{
  for (unsigned int i = 0; i < self->players->len; i++)
    {
      ValentMediaPlayer *player = g_ptr_array_index (self->players, i);
      if (g_strcmp0 (valent_media_player_get_name (player), name) == 0)
        return player;
    }

  return NULL;
}

/*
 * Local Players
 */
static void
send_album_art_cb (ValentTransfer    *transfer,
                   GAsyncResult      *result,
                   ValentMprisPlugin *self)
{
  g_autoptr (GError) error = NULL;
  const char *requested_uri = NULL;

  g_assert (VALENT_IS_TRANSFER (transfer));

  if (!valent_transfer_execute_finish (transfer, result, &error))
    g_debug ("%s(): %s", G_STRFUNC, error->message);

  if (self->transfers != NULL)
    {
      requested_uri = g_object_get_data (G_OBJECT (transfer), "requested-uri");
      if (requested_uri != NULL)
        g_hash_table_remove (self->transfers, requested_uri);
    }
}

static GFile *
valent_mpris_plugin_cache_album_art (ValentMprisPlugin *self,
                                     const uint8_t     *data,
                                     size_t             data_len)
{
  ValentContext *context = NULL;
  g_autofree char *checksum = NULL;
  g_autoptr (GFile) file = NULL;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  if (data == NULL || data_len == 0)
    return NULL;

  context = valent_extension_get_context (VALENT_EXTENSION (self));
  checksum = g_compute_checksum_for_data (G_CHECKSUM_SHA256, data, data_len);
  file = valent_context_get_cache_file (context, checksum);
  if (file == NULL)
    return NULL;

  if (!g_file_query_exists (file, NULL) &&
      !g_file_replace_contents (file,
                                (const char *)data,
                                data_len,
                                NULL,
                                FALSE,
                                G_FILE_CREATE_PRIVATE,
                                NULL,
                                NULL,
                                NULL))
    return NULL;

  return g_steal_pointer (&file);
}

static unsigned char *
valent_mpris_plugin_decode_data_uri (const char *uri,
                                     size_t     *out_len)
{
  const char *header;
  const char *comma;
  size_t header_len;
  gboolean is_base64;

  g_assert (uri != NULL);
  g_assert (out_len != NULL);

  *out_len = 0;

  if (!g_str_has_prefix (uri, "data:"))
    return NULL;

  header = uri + strlen ("data:");
  comma = strchr (header, ',');
  if (comma == NULL || comma[1] == '\0')
    return NULL;

  header_len = (size_t)(comma - header);
  is_base64 = header_len >= 6 &&
              g_ascii_strncasecmp (comma - 6, "base64", 6) == 0 &&
              (header_len == 6 || comma[-7] == ';');

  if (is_base64)
    {
      unsigned char *decoded = g_base64_decode (comma + 1, out_len);

      if (*out_len == 0)
        g_clear_pointer (&decoded, g_free);

      return decoded;
    }

  {
    char *unescaped = g_uri_unescape_string (comma + 1, NULL);

    if (unescaped != NULL)
      {
        *out_len = strlen (unescaped);
        if (*out_len == 0)
          g_clear_pointer (&unescaped, g_free);
      }

    return (unsigned char *)unescaped;
  }
}

static void
valent_mpris_plugin_start_album_art_transfer (ValentMprisPlugin *self,
                                              ValentMediaPlayer *player,
                                              const char        *requested_uri,
                                              GFile             *source_file)
{
  g_autoptr (JsonBuilder) builder = NULL;
  g_autoptr (JsonNode) packet = NULL;
  g_autoptr (ValentTransfer) transfer = NULL;
  g_autoptr (GCancellable) cancellable = NULL;
  ValentDevice *device;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));
  g_assert (VALENT_IS_MEDIA_PLAYER (player));
  g_assert (requested_uri != NULL);
  g_assert (G_IS_FILE (source_file));

  if (valent_object_in_destruction (VALENT_OBJECT (self)) ||
      self->transfers == NULL ||
      g_hash_table_contains (self->transfers, requested_uri))
    return;

  /* Build the payload packet */
  valent_packet_init (&builder, "kdeconnect.mpris");
  json_builder_set_member_name (builder, "player");
  json_builder_add_string_value (builder, valent_media_player_get_name (player));
  json_builder_set_member_name (builder, "albumArtUrl");
  json_builder_add_string_value (builder, requested_uri);
  json_builder_set_member_name (builder, "transferringAlbumArt");
  json_builder_add_boolean_value (builder, TRUE);
  packet = valent_packet_end (&builder);

  /* Start the transfer */
  device = valent_object_get_parent (VALENT_OBJECT (self));
  transfer = valent_device_transfer_new (device, packet, source_file);
  g_object_set_data_full (G_OBJECT (transfer),
                          "requested-uri",
                          g_strdup (requested_uri),
                          g_free);

  g_hash_table_insert (self->transfers,
                       g_strdup (requested_uri),
                       g_object_ref (transfer));

  cancellable = valent_object_ref_cancellable (VALENT_OBJECT (self));
  valent_transfer_execute (transfer,
                           cancellable,
                           (GAsyncReadyCallback)send_album_art_cb,
                           self);
}

typedef struct
{
  ValentMediaPlayer *player;
  char              *requested_uri;
} HostAlbumArtRequest;

static void
host_album_art_request_free (gpointer data)
{
  HostAlbumArtRequest *req = data;

  g_clear_object (&req->player);
  g_clear_pointer (&req->requested_uri, g_free);
  g_free (req);
}

static void
read_host_album_art_cb (GSubprocess  *process,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentMprisPlugin *self = g_task_get_source_object (task);
  HostAlbumArtRequest *req = g_task_get_task_data (task);
  g_autoptr (GBytes) stdout_bytes = NULL;
  g_autoptr (GError) error = NULL;
  const uint8_t *data = NULL;
  size_t data_len = 0;
  g_autoptr (GFile) cached_file = NULL;

  if (self->pending_art != NULL)
    g_hash_table_remove (self->pending_art, req->requested_uri);

  if (!g_subprocess_communicate_finish (process, result, &stdout_bytes, NULL, &error))
    {
      g_debug ("%s(): %s", G_STRFUNC, error->message);
      return;
    }

  if (!g_subprocess_get_successful (process) || stdout_bytes == NULL)
    {
      g_debug ("%s(): failed to read host album art \"%s\"",
               G_STRFUNC, req->requested_uri);
      return;
    }

  data = g_bytes_get_data (stdout_bytes, &data_len);
  if (data_len == 0 || data_len > 16 * 1024 * 1024)
    {
      g_debug ("%s(): ignoring host album art \"%s\" (size %" G_GSIZE_FORMAT ")",
               G_STRFUNC, req->requested_uri, data_len);
      return;
    }

  cached_file = valent_mpris_plugin_cache_album_art (self, data, data_len);
  if (cached_file != NULL)
    valent_mpris_plugin_start_album_art_transfer (self,
                                                  req->player,
                                                  req->requested_uri,
                                                  cached_file);
}

static void
valent_mpris_plugin_read_host_album_art (ValentMprisPlugin *self,
                                         ValentMediaPlayer *player,
                                         const char        *requested_uri,
                                         const char        *host_path)
{
  g_autoptr (GSubprocess) process = NULL;
  g_autoptr (GCancellable) cancellable = NULL;
  g_autoptr (GTask) task = NULL;
  g_autoptr (GError) error = NULL;
  HostAlbumArtRequest *req;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));
  g_assert (VALENT_IS_MEDIA_PLAYER (player));
  g_assert (requested_uri != NULL);
  g_assert (host_path != NULL);

  if (self->pending_art == NULL ||
      g_hash_table_contains (self->pending_art, requested_uri))
    return;

  process = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                              G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                              &error,
                              "flatpak-spawn",
                              "--host",
                              "cat",
                              "--",
                              host_path,
                              NULL);
  if (process == NULL)
    {
      g_debug ("%s(): %s", G_STRFUNC, error->message);
      return;
    }

  req = g_new0 (HostAlbumArtRequest, 1);
  req->player = g_object_ref (player);
  req->requested_uri = g_strdup (requested_uri);

  cancellable = valent_object_ref_cancellable (VALENT_OBJECT (self));
  task = g_task_new (self, cancellable, NULL, NULL);
  g_task_set_source_tag (task, valent_mpris_plugin_read_host_album_art);
  g_task_set_task_data (task, req, host_album_art_request_free);

  g_hash_table_add (self->pending_art, g_strdup (requested_uri));
  g_subprocess_communicate_async (process,
                                  NULL,
                                  cancellable,
                                  (GAsyncReadyCallback)read_host_album_art_cb,
                                  g_steal_pointer (&task));
}

static void
valent_mpris_plugin_send_album_art (ValentMprisPlugin *self,
                                    ValentMediaPlayer *player,
                                    const char        *requested_uri)
{
  g_autoptr (GVariant) metadata = NULL;
  const char *real_uri;
  g_autoptr (GFile) real_file = NULL;
  g_autoptr (GFile) requested_file = NULL;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  /* Ignore concurrent requests */
  if (g_hash_table_contains (self->transfers, requested_uri))
    return;

  /* Check player and URL are safe */
  if ((metadata = valent_media_player_get_metadata (player)) == NULL ||
      !g_variant_lookup (metadata, "mpris:artUrl", "&s", &real_uri))
    {
      g_warning ("Album art request \"%s\" for track without album art",
                 requested_uri);
      return;
    }

  /* Handle data: URIs directly via the plugin cache */
  if (g_str_has_prefix (real_uri, "data:"))
    {
      g_autofree unsigned char *data = NULL;
      size_t data_len = 0;
      g_autoptr (GFile) cached_file = NULL;

      if (!g_str_equal (requested_uri, real_uri))
        {
          g_warning ("Album art request \"%s\" doesn't match current track \"%s\"",
                     requested_uri, real_uri);
          return;
        }

      data = valent_mpris_plugin_decode_data_uri (real_uri, &data_len);
      if (data == NULL)
        {
          g_debug ("%s(): failed to decode data URI album art", G_STRFUNC);
          return;
        }

      cached_file = valent_mpris_plugin_cache_album_art (self, data, data_len);
      if (cached_file != NULL)
        valent_mpris_plugin_start_album_art_transfer (self,
                                                      player,
                                                      requested_uri,
                                                      cached_file);
      return;
    }

  /* Compare normalized URLs */
  requested_file = g_file_new_for_uri (requested_uri);
  real_file = g_file_new_for_uri (real_uri);

  if (!g_file_equal (requested_file, real_file))
    {
      g_warning ("Album art request \"%s\" doesn't match current track \"%s\"",
                 requested_uri, real_uri);
      return;
    }

  /* Inside Flatpak, host /tmp or unmounted player caches are invisible in the
   * sandbox; fall back to reading via flatpak-spawn when available.
   */
  if (xdp_portal_running_under_flatpak () &&
      g_file_is_native (real_file) &&
      !g_file_query_exists (real_file, NULL))
    {
      g_autofree char *host_path = g_file_get_path (real_file);

      if (host_path != NULL)
        valent_mpris_plugin_read_host_album_art (self,
                                                 player,
                                                 requested_uri,
                                                 host_path);
      return;
    }

  valent_mpris_plugin_start_album_art_transfer (self,
                                                player,
                                                requested_uri,
                                                real_file);
}

static gboolean
valent_mpris_plugin_flush (gpointer data)
{
  ValentMprisPlugin *self = VALENT_MPRIS_PLUGIN (data);
  GHashTableIter iter;
  ValentMediaPlayer *player;

  g_hash_table_iter_init (&iter, self->pending);
  while (g_hash_table_iter_next (&iter, (void **)&player, NULL))
    {
      valent_mpris_plugin_send_player_info (self, player, TRUE, TRUE);
      g_hash_table_iter_remove (&iter);
    }

  if (self->pending_list)
    {
      valent_mpris_plugin_send_player_list (self);
      self->pending_list = FALSE;
    }

  self->flush_id = 0;

  return G_SOURCE_REMOVE;
}

static void
on_player_seeked (ValentMediaPlayer *player,
                  double             position,
                  ValentMprisPlugin *self)
{
  const char *name;
  g_autoptr (JsonBuilder) builder = NULL;
  g_autoptr (JsonNode) packet = NULL;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  name = valent_media_player_get_name (player);

  /* Convert seconds to milliseconds */
  valent_packet_init (&builder, "kdeconnect.mpris");
  json_builder_set_member_name (builder, "player");
  json_builder_add_string_value (builder, name);
  json_builder_set_member_name (builder, "pos");
  json_builder_add_int_value (builder, (int64_t)(position * 1000L));
  packet = valent_packet_end (&builder);

  valent_device_plugin_queue_packet (VALENT_DEVICE_PLUGIN (self), packet);
}

static void
on_player_changed (ValentMediaPlayer *player,
                   GParamSpec        *pspec,
                   ValentMprisPlugin *self)
{
  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  if (g_str_equal (pspec->name, "position"))
    {
      double position = 0.0;

      position = valent_media_player_get_position (player);
      on_player_seeked (player, position, self);
    }
  else
    {
      g_hash_table_add (self->pending, player);
      if (self->flush_id == 0)
        self->flush_id = g_idle_add (valent_mpris_plugin_flush, self);
    }
}

static void
on_player_destroy (ValentMediaPlayer *player,
                   ValentMprisPlugin *self)
{
  g_hash_table_remove (self->pending, player);
  g_ptr_array_remove (self->players, player);

  self->pending_list = TRUE;
  if (self->flush_id == 0)
    self->flush_id = g_idle_add (valent_mpris_plugin_flush, self);
}

static void
on_players_changed (GListModel        *list,
                    unsigned int       position,
                    unsigned int       removed,
                    unsigned int       added,
                    ValentMprisPlugin *self)
{
  for (unsigned int i = 0; i < added; i++)
    {
      g_autoptr (ValentMediaPlayer) player = NULL;

      player = g_list_model_get_item (list, position + i);
      g_signal_connect_object (player,
                               "notify",
                               G_CALLBACK (on_player_changed),
                               self,
                               G_CONNECT_DEFAULT);
      g_signal_connect_object (player,
                               "destroy",
                               G_CALLBACK (on_player_destroy),
                               self,
                               G_CONNECT_DEFAULT);
      g_ptr_array_add (self->players, player);
    }

  self->pending_list = TRUE;
  if (self->flush_id == 0)
    self->flush_id = g_idle_add (valent_mpris_plugin_flush, self);
}

static void
on_adapters_changed (GListModel        *list,
                     unsigned int       position,
                     unsigned int       removed,
                     unsigned int       added,
                     ValentMprisPlugin *self)
{
  g_assert (VALENT_IS_MEDIA (list));
  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  for (unsigned int i = 0; i < added; i++)
    {
      g_autoptr (ValentMediaAdapter) adapter = NULL;

      adapter = g_list_model_get_item (list, position + i);
      if (VDP_IS_MPRIS_ADAPTER (adapter))
        continue;

      g_signal_connect_object (adapter,
                               "items-changed",
                               G_CALLBACK (on_players_changed),
                               self,
                               G_CONNECT_DEFAULT);
      on_players_changed (G_LIST_MODEL (adapter),
                          0,
                          0,
                          g_list_model_get_n_items (G_LIST_MODEL (adapter)),
                          self);
    }
}

static void
valent_mpris_plugin_watch_media (ValentMprisPlugin *self,
                                 gboolean           watch)
{
  ValentMedia *media = valent_media_get_default ();

  if (self->media_watch == watch)
    return;

  if (watch)
    {
      g_signal_connect_object (media,
                               "items-changed",
                               G_CALLBACK (on_adapters_changed),
                               self,
                               G_CONNECT_DEFAULT);
      on_adapters_changed (G_LIST_MODEL (media),
                           0,
                           0,
                           g_list_model_get_n_items (G_LIST_MODEL (media)),
                           self);

      if (self->adapter == NULL)
        {
          ValentDevice *device = NULL;

          device = valent_object_get_parent (VALENT_OBJECT (self));
          self->adapter = vdp_mpris_adapter_new (device);
          valent_component_export_adapter (VALENT_COMPONENT (media),
                                           VALENT_EXTENSION (self->adapter));
        }
    }
  else
    {
      unsigned int n_adapters = 0;

      n_adapters = g_list_model_get_n_items (G_LIST_MODEL (media));
      for (unsigned int i = 0; i < n_adapters; i++)
        {
          g_autoptr (ValentMediaAdapter) adapter = NULL;

          adapter = g_list_model_get_item (G_LIST_MODEL (media), i);
          g_signal_handlers_disconnect_by_data (adapter, self);
        }

      for (unsigned int i = 0; i < self->players->len; i++)
        {
          ValentMediaPlayer *player = NULL;

          player = g_ptr_array_index (self->players, i);
          g_signal_handlers_disconnect_by_data (player, self);
        }

      g_hash_table_remove_all (self->pending);
      g_ptr_array_remove_range (self->players, 0, self->players->len);
      g_clear_handle_id (&self->flush_id, g_source_remove);
      g_signal_handlers_disconnect_by_data (media, self);

      if (self->adapter != NULL)
        {
          valent_component_unexport_adapter (VALENT_COMPONENT (media),
                                             VALENT_EXTENSION (self->adapter));
          g_clear_object (&self->adapter);
        }
    }

  self->media_watch = watch;
}

static void
valent_mpris_plugin_handle_action (ValentMprisPlugin *self,
                                   ValentMediaPlayer *player,
                                   const char        *action)
{
  g_assert (VALENT_IS_MPRIS_PLUGIN (self));
  g_assert (VALENT_IS_MEDIA_PLAYER (player));
  g_assert (action && *action);

  if (g_str_equal (action, "Next"))
    valent_media_player_next (player);

  else if (g_str_equal (action, "Pause"))
    valent_media_player_pause (player);

  else if (g_str_equal (action, "Play"))
    valent_media_player_play (player);

  else if (g_str_equal (action, "PlayPause"))
    valent_mpris_play_pause (player);

  else if (g_str_equal (action, "Previous"))
    valent_media_player_previous (player);

  else if (g_str_equal (action, "Stop"))
    valent_media_player_stop (player);

  else
    g_warning ("%s(): Unknown action: %s", G_STRFUNC, action);
}

static void
valent_mpris_plugin_handle_mpris_request (ValentMprisPlugin *self,
                                          JsonNode          *packet)
{
  ValentMediaPlayer *player = NULL;
  const char *name;
  const char *action;
  const char *url;
  int64_t offset_us;
  int64_t position;
  gboolean request_now_playing;
  gboolean request_volume;
  const char *loop_status;
  ValentMediaRepeat repeat;
  gboolean shuffle;
  int64_t volume;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  /* Start by checking for a player */
  if (valent_packet_get_string (packet, "player", &name))
    player = valent_mpris_plugin_lookup_player (self, name);

  if (player == NULL || valent_packet_check_field (packet, "requestPlayerList"))
    {
      valent_mpris_plugin_send_player_list (self);
      return;
    }

  /* A request for a player's status */
  request_now_playing = valent_packet_check_field (packet, "requestNowPlaying");
  request_volume = valent_packet_check_field (packet, "requestVolume");

  if (request_now_playing || request_volume)
    valent_mpris_plugin_send_player_info (self,
                                          player,
                                          request_now_playing,
                                          request_volume);

  if (valent_packet_get_string (packet, "action", &action))
    valent_mpris_plugin_handle_action (self, player, action);

  /* A request to change the relative position (microseconds to seconds) */
  if (valent_packet_get_int (packet, "Seek", &offset_us))
    valent_media_player_seek (player, offset_us / G_TIME_SPAN_SECOND);

  /* A request to change the absolute position (milliseconds to seconds) */
  if (valent_packet_get_int (packet, "SetPosition", &position))
    valent_media_player_set_position (player, position / 1000L);

  if (valent_packet_get_string (packet, "setLoopStatus", &loop_status))
    {
      repeat = valent_mpris_repeat_from_string (loop_status);
      valent_media_player_set_repeat (player, repeat);
    }

  if (valent_packet_get_boolean (packet, "setShuffle", &shuffle))
    valent_media_player_set_shuffle (player, shuffle);

  if (valent_packet_get_int (packet, "setVolume", &volume))
    valent_media_player_set_volume (player, volume / 100.0);

  if (valent_packet_get_string (packet, "albumArtUrl", &url))
    valent_mpris_plugin_send_album_art (self, player, url);
}

static void
valent_mpris_plugin_send_player_info (ValentMprisPlugin *self,
                                      ValentMediaPlayer *player,
                                      gboolean           request_now_playing,
                                      gboolean           request_volume)
{
  g_autoptr (JsonBuilder) builder = NULL;
  g_autoptr (JsonNode) response = NULL;
  const char *name;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));
  g_assert (VALENT_IS_MEDIA_PLAYER (player));

  name = valent_media_player_get_name (player);

  valent_packet_init (&builder, "kdeconnect.mpris");
  json_builder_set_member_name (builder, "player");
  json_builder_add_string_value (builder, name);

  /* Player State & Metadata */
  if (request_now_playing)
    {
      ValentMediaActions flags;
      ValentMediaRepeat repeat;
      gboolean is_playing;
      double position;
      gboolean shuffle;
      const char *loop_status = "None";
      g_autoptr (GVariant) metadata = NULL;
      g_autofree char *artist = NULL;
      const char *title = NULL;

      /* Player State */
      flags = valent_media_player_get_flags (player);
      json_builder_set_member_name (builder, "canPause");
      json_builder_add_boolean_value (builder, (flags & VALENT_MEDIA_ACTION_PAUSE) != 0);
      json_builder_set_member_name (builder, "canPlay");
      json_builder_add_boolean_value (builder, (flags & VALENT_MEDIA_ACTION_PLAY) != 0);
      json_builder_set_member_name (builder, "canGoNext");
      json_builder_add_boolean_value (builder, (flags & VALENT_MEDIA_ACTION_NEXT) != 0);
      json_builder_set_member_name (builder, "canGoPrevious");
      json_builder_add_boolean_value (builder,(flags & VALENT_MEDIA_ACTION_PREVIOUS) != 0);
      json_builder_set_member_name (builder, "canSeek");
      json_builder_add_boolean_value (builder, (flags & VALENT_MEDIA_ACTION_SEEK) != 0);

      repeat = valent_media_player_get_repeat (player);
      loop_status = valent_mpris_repeat_to_string (repeat);
      json_builder_set_member_name (builder, "loopStatus");
      json_builder_add_string_value (builder, loop_status);

      shuffle = valent_media_player_get_shuffle (player);
      json_builder_set_member_name (builder, "shuffle");
      json_builder_add_boolean_value (builder, shuffle);

      is_playing = valent_media_player_get_state (player) == VALENT_MEDIA_STATE_PLAYING;
      json_builder_set_member_name (builder, "isPlaying");
      json_builder_add_boolean_value (builder, is_playing);

      /* Convert seconds to milliseconds */
      position = valent_media_player_get_position (player);
      json_builder_set_member_name (builder, "pos");
      json_builder_add_int_value (builder, (int64_t)(position * 1000L));

      /* Track Metadata
       *
       * See: https://www.freedesktop.org/wiki/Specifications/mpris-spec/metadata/
       */
      if ((metadata = valent_media_player_get_metadata (player)) != NULL)
        {
          g_autofree const char **artists = NULL;
          int64_t length_us;
          const char *art_url;
          const char *album;

          if (g_variant_lookup (metadata, "xesam:artist", "^a&s", &artists) &&
              artists[0] != NULL && *artists[0] != '\0')
            {
              artist = g_strjoinv (", ", (char **)artists);
              json_builder_set_member_name (builder, "artist");
              json_builder_add_string_value (builder, artist);
            }

          if (g_variant_lookup (metadata, "xesam:title", "&s", &title) &&
              *title != '\0')
            {
              json_builder_set_member_name (builder, "title");
              json_builder_add_string_value (builder, title);
            }

          if (g_variant_lookup (metadata, "xesam:album", "&s", &album) &&
              *album != '\0')
            {
              json_builder_set_member_name (builder, "album");
              json_builder_add_string_value (builder, album);
            }

          /* Convert microseconds to milliseconds */
          if (g_variant_lookup (metadata, "mpris:length", "x", &length_us))
            {
              json_builder_set_member_name (builder, "length");
              json_builder_add_int_value (builder, length_us / 1000L);
            }

          if (g_variant_lookup (metadata, "mpris:artUrl", "&s", &art_url))
            {
              json_builder_set_member_name (builder, "albumArtUrl");
              json_builder_add_string_value (builder, art_url);
            }
        }
    }

  /* Volume Level */
  if (request_volume)
    {
      int64_t level;

      level = (int64_t)floor (valent_media_player_get_volume (player) * 100);
      json_builder_set_member_name (builder, "volume");
      json_builder_add_int_value (builder, level);
    }

  /* Send Response */
  response = valent_packet_end (&builder);
  valent_device_plugin_queue_packet (VALENT_DEVICE_PLUGIN (self), response);
}

static void
valent_mpris_plugin_send_player_list (ValentMprisPlugin *self)
{
  g_autoptr (JsonBuilder) builder = NULL;
  g_autoptr (JsonNode) packet = NULL;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  valent_packet_init (&builder, "kdeconnect.mpris");

  /* Player List */
  json_builder_set_member_name (builder, "playerList");
  json_builder_begin_array (builder);

  for (unsigned int i = 0; i < self->players->len; i++)
    {
      ValentMediaPlayer *player = g_ptr_array_index (self->players, i);
      const char *name = valent_media_player_get_name (player);

      if (name != NULL)
        json_builder_add_string_value (builder, name);
    }

  json_builder_end_array (builder);

  /* Indicate that the remote device may send us album art payloads */
  json_builder_set_member_name (builder, "supportAlbumArtPayload");
  json_builder_add_boolean_value (builder, TRUE);

  packet = valent_packet_end (&builder);
  valent_device_plugin_queue_packet (VALENT_DEVICE_PLUGIN (self), packet);
}

/*
 * ValentDevicePlugin
 */
static void
valent_mpris_plugin_update_state (ValentDevicePlugin *plugin,
                                  ValentDeviceState   state)
{
  ValentMprisPlugin *self = VALENT_MPRIS_PLUGIN (plugin);
  gboolean available;

  g_assert (VALENT_IS_MPRIS_PLUGIN (self));

  available = (state & VALENT_DEVICE_STATE_CONNECTED) != 0 &&
              (state & VALENT_DEVICE_STATE_PAIRED) != 0;

  valent_mpris_plugin_watch_media (self, available);
}

static void
valent_mpris_plugin_handle_packet (ValentDevicePlugin *plugin,
                                   const char         *type,
                                   JsonNode           *packet)
{
  ValentMprisPlugin *self = VALENT_MPRIS_PLUGIN (plugin);

  g_assert (VALENT_IS_MPRIS_PLUGIN (plugin));
  g_assert (type != NULL);
  g_assert (VALENT_IS_PACKET (packet));

  if (g_str_equal (type, "kdeconnect.mpris"))
    vdp_mpris_adapter_handle_packet (VDP_MPRIS_ADAPTER (self->adapter), packet);
  else if (g_str_equal (type, "kdeconnect.mpris.request"))
    valent_mpris_plugin_handle_mpris_request (self, packet);
  else
    g_assert_not_reached ();
}

/*
 * ValentObject
 */
static void
valent_mpris_plugin_destroy (ValentObject *object)
{
  ValentMprisPlugin *self = VALENT_MPRIS_PLUGIN (object);

  valent_mpris_plugin_watch_media (self, FALSE);
  g_clear_pointer (&self->players, g_ptr_array_unref);
  g_clear_pointer (&self->pending, g_hash_table_unref);
  g_clear_pointer (&self->pending_art, g_hash_table_unref);
  g_clear_pointer (&self->transfers, g_hash_table_unref);

  VALENT_OBJECT_CLASS (valent_mpris_plugin_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_mpris_plugin_class_init (ValentMprisPluginClass *klass)
{
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentDevicePluginClass *plugin_class = VALENT_DEVICE_PLUGIN_CLASS (klass);

  vobject_class->destroy = valent_mpris_plugin_destroy;

  plugin_class->handle_packet = valent_mpris_plugin_handle_packet;
  plugin_class->update_state = valent_mpris_plugin_update_state;
}

static void
valent_mpris_plugin_init (ValentMprisPlugin *self)
{
  self->transfers = g_hash_table_new_full (g_str_hash,
                                           g_str_equal,
                                           g_free,
                                           g_object_unref);
  self->pending_art = g_hash_table_new_full (g_str_hash,
                                             g_str_equal,
                                             g_free,
                                             NULL);
  self->players = g_ptr_array_new ();
  self->pending = g_hash_table_new (NULL, NULL);
}

