// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-fdo-notifications"

#include "config.h"

#include <errno.h>

#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <valent.h>

#ifdef HAVE_GLYCIN
#include <glycin.h>
#endif /* HAVE_GLYCIN */

#include "valent-fdo-notifications.h"


struct _ValentFdoNotifications
{
  ValentNotificationsAdapter  parent_instance;

  GHashTable                 *active;
  GHashTable                 *pending;
  GDBusConnection            *connection;
  GDBusConnection            *monitor;
  char                       *name_owner;
  unsigned int                name_owner_id;
  unsigned int                filter_id;
};

static void   g_async_initable_iface_init (GAsyncInitableIface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE (ValentFdoNotifications, valent_fdo_notifications, VALENT_TYPE_NOTIFICATIONS_ADAPTER,
                               G_IMPLEMENT_INTERFACE (G_TYPE_ASYNC_INITABLE, g_async_initable_iface_init))


/*
 * Map of notification-spec urgency to GNotificationPriority
 *
 * See: https://developer-old.gnome.org/notification-spec/#urgency-levels
 */
static const unsigned int urgencies[] = {
  G_NOTIFICATION_PRIORITY_LOW,
  G_NOTIFICATION_PRIORITY_NORMAL,
  G_NOTIFICATION_PRIORITY_URGENT
};


/*
 * GDBusInterfaceSkeleton
 */
static const char *interface_matches[] = {
  "interface='org.freedesktop.Notifications',member='Notify',type='method_call'",
  "interface='org.freedesktop.Notifications',member='NotificationClosed',type='signal'",
  "type='method_return'",
  NULL
};


static GIcon *
_g_icon_new_for_variant (GVariant *image_data)
{
#ifdef HAVE_GLYCIN
  int32_t width, height, rowstride;
  gboolean has_alpha;
  int32_t bits_per_sample, n_channels;
  g_autoptr (GVariant) data_variant = NULL;
  g_autoptr (GlyCreator) creator = NULL;
  g_autoptr (GlyNewFrame) frame = NULL;
  g_autoptr (GlyEncodedImage) image = NULL;
  g_autoptr (GBytes) texture = NULL;
  g_autoptr (GBytes) encoded = NULL;
  g_autoptr (GError) error = NULL;
  size_t required_size;

  g_variant_get (image_data, "(iiibii@ay)",
                 &width,
                 &height,
                 &rowstride,
                 &has_alpha,
                 &bits_per_sample,
                 &n_channels,
                 &data_variant);

  if (width <= 0 || height <= 0 || rowstride <= 0 ||
      bits_per_sample != 8 || n_channels != (has_alpha ? 4 : 3))
    {
      g_debug ("%s(): Unsupported image-data format (%dx%d, stride=%d, bps=%d, channels=%d)",
               G_STRFUNC, width, height, rowstride, bits_per_sample, n_channels);
      return NULL;
    }

  required_size = (size_t)rowstride * (size_t)(height - 1) +
                  (size_t)width * (size_t)n_channels;
  if (g_variant_get_size (data_variant) < required_size)
    {
      g_debug ("%s(): Truncated image-data buffer (%" G_GSIZE_FORMAT " < %" G_GSIZE_FORMAT ")",
               G_STRFUNC, g_variant_get_size (data_variant), required_size);
      return NULL;
    }

  texture = g_bytes_new (g_variant_get_data (data_variant),
                         g_variant_get_size (data_variant));

  creator = gly_creator_new ("image/png", &error);
  if (creator == NULL)
    {
      g_warning ("%s(): Creating image: %s", G_STRFUNC, error->message);
      return NULL;
    }

  frame = gly_creator_add_frame_with_stride (creator,
                                             width,
                                             height,
                                             rowstride,
                                             has_alpha
                                               ? GLY_MEMORY_R8G8B8A8
                                               : GLY_MEMORY_R8G8B8,
                                             texture,
                                             &error);
  if (frame == NULL)
    {
      g_warning ("%s(): Adding frame: %s", G_STRFUNC, error->message);
      return NULL;
    }

  image = gly_creator_create (creator, &error);
  if (image == NULL)
    {
      g_warning ("%s(): Encoding image: %s", G_STRFUNC, error->message);
      return NULL;
    }

  encoded = gly_encoded_image_get_data (image);

  return g_bytes_icon_new (encoded);
#else
  return NULL;
#endif /* HAVE_GLYCIN */
}

static char *
_pending_key (const char *peer,
              uint32_t    serial)
{
  return g_strdup_printf ("%s:%u", peer != NULL ? peer : "", serial);
}

static gboolean
_is_own_notification (GVariant *hints)
{
  GApplication *app = NULL;
  const char *app_id = NULL;
  const char *desktop_entry = NULL;
  g_autofree char *stripped = NULL;

  if (!g_variant_lookup (hints, "desktop-entry", "&s", &desktop_entry) ||
      *desktop_entry == '\0')
    return FALSE;

  if (g_str_has_suffix (desktop_entry, ".desktop"))
    {
      stripped = g_strndup (desktop_entry,
                            strlen (desktop_entry) - strlen (".desktop"));
      desktop_entry = stripped;
    }

  if (g_str_equal (desktop_entry, APPLICATION_ID))
    return TRUE;

  app = g_application_get_default ();
  app_id = app != NULL ? g_application_get_application_id (app) : NULL;

  return app_id != NULL && g_str_equal (desktop_entry, app_id);
}

static char *
_resolve_app_name (const char *app_name,
                   GVariant   *hints)
{
  const char *desktop_entry = NULL;
  g_autofree char *desktop_id = NULL;
  g_autoptr (GDesktopAppInfo) desktop_info = NULL;

  if (app_name != NULL && *app_name != '\0')
    return g_strdup (app_name);

  if (!g_variant_lookup (hints, "desktop-entry", "&s", &desktop_entry) ||
      *desktop_entry == '\0')
    return NULL;

  desktop_id = g_str_has_suffix (desktop_entry, ".desktop")
    ? g_strdup (desktop_entry)
    : g_strdup_printf ("%s.desktop", desktop_entry);
  desktop_info = g_desktop_app_info_new (desktop_id);
  if (desktop_info != NULL)
    {
      const char *display_name = g_app_info_get_display_name (G_APP_INFO (desktop_info));

      if (display_name != NULL && *display_name != '\0')
        return g_strdup (display_name);
    }

  return g_strdup (desktop_entry);
}

static void
_prune_stale_pending (GHashTable *pending,
                      int64_t     now_ms)
{
  GHashTableIter iter;
  gpointer key, value;

  if (g_hash_table_size (pending) <= 64)
    return;

  g_hash_table_iter_init (&iter, pending);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      ValentNotification *item = VALENT_NOTIFICATION (value);

      if (now_ms - valent_notification_get_time (item) > 60000)
        g_hash_table_iter_remove (&iter);
    }
}

static gboolean
valent_fdo_notifications_notify_main (gpointer data)
{
  GTask *task = G_TASK (data);
  ValentFdoNotifications *self = g_task_get_source_object (task);
  GDBusMessage *message = g_task_get_task_data (task);
  g_autoptr (ValentNotification) notification = NULL;
  GVariant *parameters;
  const char *app_name;
  uint32_t replaces_id;
  const char *app_icon;
  const char *summary;
  const char *body;
  g_autoptr (GVariant) actions = NULL;
  g_autoptr (GVariant) hints = NULL;
  int32_t expire_timeout;
  g_autoptr (GVariant) image_data = NULL;
  const char *image_path;
  g_autoptr (GIcon) icon = NULL;
  unsigned char urgency;
  g_autofree char *resolved_app = NULL;
  g_autofree char *id_str = NULL;
  const char *sender;
  uint32_t serial;
  int64_t now_ms;

  g_assert (VALENT_IS_MAIN_THREAD ());

  parameters = g_dbus_message_get_body (message);
  if (parameters == NULL ||
      !g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(susssasa{sv}i)")))
    {
      g_task_return_boolean (task, TRUE);
      return G_SOURCE_REMOVE;
    }

  g_variant_get (parameters, "(&su&s&s&s@as@a{sv}i)",
                 &app_name,
                 &replaces_id,
                 &app_icon,
                 &summary,
                 &body,
                 &actions,
                 &hints,
                 &expire_timeout);

  /* Ignore notifications sent by Valent itself to prevent echo loops
   */
  if (_is_own_notification (hints))
    {
      g_task_return_boolean (task, TRUE);
      return G_SOURCE_REMOVE;
    }

  /* The notification ID hasn't been received yet,
   * so use `replaces_id` for the new notification
   */
  id_str = g_strdup_printf ("%u", replaces_id);
  resolved_app = _resolve_app_name (app_name, hints);
  now_ms = valent_timestamp_ms ();

  notification = valent_notification_new (NULL);
  valent_notification_set_id (notification, id_str);
  valent_notification_set_application (notification, resolved_app);
  valent_notification_set_title (notification, summary);
  valent_notification_set_body (notification, body);

  if (actions != NULL)
    {
      g_autoptr (GStrvBuilder) actions_builder = g_strv_builder_new ();
      g_auto (GStrv) action_labels = NULL;
      size_t n_actions = g_variant_n_children (actions);

      for (size_t i = 0; i + 1 < n_actions; i += 2)
        {
          const char *key = NULL;
          const char *label = NULL;

          g_variant_get_child (actions, i, "&s", &key);
          g_variant_get_child (actions, i + 1, "&s", &label);

          if (g_strcmp0 (key, "inline-reply") == 0)
            {
              g_autofree char *reply_id = g_uuid_string_random ();

              valent_notification_set_reply_id (notification, reply_id);
            }
          else if (key != NULL && *key != '\0' && label != NULL && *label != '\0')
            {
              g_strv_builder_add (actions_builder, label);
            }
        }

      action_labels = g_strv_builder_end (actions_builder);
      if (action_labels != NULL && action_labels[0] != NULL)
        valent_notification_set_actions (notification, (const char * const *)action_labels);
    }

  /* This ordering is required by the specification.
   * See: https://specifications.freedesktop.org/notification-spec/latest/icons-and-images.html
   */
  if (g_variant_lookup (hints, "image-data", "@(iiibiiay)", &image_data) ||
      g_variant_lookup (hints, "image_data", "@(iiibiiay)", &image_data))
    {
      icon = _g_icon_new_for_variant (image_data);
      valent_notification_set_icon (notification, icon);
    }
  else if ((g_variant_lookup (hints, "image-path", "&s", &image_path) && *image_path != '\0') ||
           (g_variant_lookup (hints, "image_path", "&s", &image_path) && *image_path != '\0'))
    {
      icon = g_icon_new_for_string (image_path, NULL);
      valent_notification_set_icon (notification, icon);
    }
  else if (*app_icon != '\0')
    {
      icon = g_icon_new_for_string (app_icon, NULL);
      valent_notification_set_icon (notification, icon);
    }
  else if (g_variant_lookup (hints, "icon_data", "@(iiibiiay)", &image_data))
    {
      icon = _g_icon_new_for_variant (image_data);
      valent_notification_set_icon (notification, icon);
    }

  /* Map libnotify urgency to GNotification priority
   */
  if (g_variant_lookup (hints, "urgency", "y", &urgency) && urgency < G_N_ELEMENTS (urgencies))
    valent_notification_set_priority (notification, urgencies[urgency]);
  else
    valent_notification_set_priority (notification, G_NOTIFICATION_PRIORITY_NORMAL);

  valent_notification_set_time (notification, now_ms);

  /* Wait for the reply matching (caller, serial) to get the notification ID
   */
  _prune_stale_pending (self->pending, now_ms);
  sender = g_dbus_message_get_sender (message);
  serial = g_dbus_message_get_serial (message);
  g_hash_table_replace (self->pending,
                        _pending_key (sender, serial),
                        g_object_ref (notification));
  g_task_return_boolean (task, TRUE);

  return G_SOURCE_REMOVE;
}

static gboolean
valent_fdo_notifications_notify_return_main (gpointer data)
{
  GTask *task = G_TASK (data);
  ValentFdoNotifications *self = g_task_get_source_object (task);
  ValentNotificationsAdapter *adapter = g_task_get_source_object (task);
  GDBusMessage *message = g_task_get_task_data (task);
  g_autoptr (ValentNotification) notification = NULL;
  g_autoptr (ValentNotification) replaced = NULL;
  const char *destination;
  uint32_t reply_serial;
  g_autofree char *pending_key = NULL;
  g_autofree char *stolen_key = NULL;
  GVariant *body = NULL;
  uint32_t id;
  g_autofree char *id_str = NULL;

  g_assert (VALENT_IS_MAIN_THREAD ());

  destination = g_dbus_message_get_destination (message);
  reply_serial = g_dbus_message_get_reply_serial (message);
  pending_key = _pending_key (destination, reply_serial);
  if (!g_hash_table_steal_extended (self->pending,
                                    pending_key,
                                    (void **)&stolen_key,
                                    (void **)&notification))
    {
      g_task_return_boolean (task, TRUE);
      return G_SOURCE_REMOVE;
    }

  body = g_dbus_message_get_body (message);
  if (body == NULL || !g_variant_is_of_type (body, G_VARIANT_TYPE ("(u)")))
    {
      g_task_return_boolean (task, TRUE);
      return G_SOURCE_REMOVE;
    }

  g_variant_get (body, "(u)", &id);
  id_str = g_strdup_printf ("%u", id);
  valent_notification_set_id (notification, id_str);

  if (g_hash_table_steal_extended (self->active,
                                   id_str,
                                   NULL,
                                   (void **)&replaced))
    {
      valent_notifications_adapter_notification_removed (adapter, replaced);
    }

  g_hash_table_replace (self->active,
                        (char *)valent_notification_get_id (notification),
                        g_object_ref (notification));
  valent_notifications_adapter_notification_added (adapter, notification);

  g_task_return_boolean (task, TRUE);

  return G_SOURCE_REMOVE;
}

static gboolean
valent_fdo_notifications_notification_closed_main (gpointer data)
{
  GTask *task = G_TASK (data);
  ValentFdoNotifications *self = g_task_get_source_object (task);
  ValentNotificationsAdapter *adapter = g_task_get_source_object (task);
  GDBusMessage *message = g_task_get_task_data (task);
  g_autoptr (ValentNotification) notification = NULL;
  uint32_t id, reason;
  GVariant *body = NULL;
  g_autofree char *id_str = NULL;

  g_assert (VALENT_IS_MAIN_THREAD ());

  body = g_dbus_message_get_body (message);
  if (body == NULL || !g_variant_is_of_type (body, G_VARIANT_TYPE ("(uu)")))
    {
      g_task_return_boolean (task, TRUE);
      return G_SOURCE_REMOVE;
    }

  g_variant_get (body, "(uu)", &id, &reason);
  id_str = g_strdup_printf ("%u", id);

  if (g_hash_table_steal_extended (self->active,
                                   id_str,
                                   NULL,
                                   (void **)&notification))
    {
      valent_notifications_adapter_notification_removed (adapter, notification);
    }

  g_task_return_boolean (task, TRUE);

  return G_SOURCE_REMOVE;
}

static GDBusMessage *
valent_fdo_notifications_filter (GDBusConnection *connection,
                                 GDBusMessage    *message,
                                 gboolean         incoming,
                                 gpointer         user_data)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (user_data);
  GDBusMessageType message_type = G_DBUS_MESSAGE_TYPE_INVALID;
  GSourceFunc dispatch_func = NULL;

  g_assert (VALENT_IS_FDO_NOTIFICATIONS (self));

  message_type = g_dbus_message_get_message_type (message);
  if (message_type == G_DBUS_MESSAGE_TYPE_METHOD_CALL)
    {
      const char *interface;
      const char *member;

      interface = g_dbus_message_get_interface (message);
      member = g_dbus_message_get_member (message);
      if (g_strcmp0 (interface, "org.freedesktop.Notifications") == 0 &&
          g_strcmp0 (member, "Notify") == 0)
        {
          const char *destination;

          valent_object_lock (VALENT_OBJECT (self));
          destination = g_dbus_message_get_destination (message);
          if (g_strcmp0 (destination, "org.freedesktop.Notifications") == 0 ||
              (self->name_owner != NULL && g_strcmp0 (destination, self->name_owner) == 0))
            {
              dispatch_func = valent_fdo_notifications_notify_main;
            }
          valent_object_unlock (VALENT_OBJECT (self));
        }
    }
  else if (message_type == G_DBUS_MESSAGE_TYPE_METHOD_RETURN)
    {
      const char *signature;

      /* NOTE: The method return will have no member name, but checking
       *       the signature avoids unnecessary locking
       */
      signature = g_dbus_message_get_signature (message);
      if (g_str_equal (signature, "u"))
        {
          const char *sender = NULL;

          /* Allow replies through when name_owner is unset (e.g. D-Bus
           * activation before NameOwnerChanged arrives); notify_return_main()
           * matches against (destination, reply_serial) in self->pending.
           */
          valent_object_lock (VALENT_OBJECT (self));
          sender = g_dbus_message_get_sender (message);
          if (self->name_owner == NULL ||
              g_strcmp0 (sender, "org.freedesktop.Notifications") == 0 ||
              g_strcmp0 (sender, self->name_owner) == 0)
            {
              dispatch_func = valent_fdo_notifications_notify_return_main;
            }
          valent_object_unlock (VALENT_OBJECT (self));
        }
    }
  else if (message_type == G_DBUS_MESSAGE_TYPE_SIGNAL)
    {
      const char *interface;
      const char *member;

      /* NOTE: If a proxy daemon is running (i.e. GNOME Shell),
       *       NotificationClosed is not re-emitted by the name owner
       */
      interface = g_dbus_message_get_interface (message);
      member = g_dbus_message_get_member (message);
      if (g_strcmp0 (interface, "org.freedesktop.Notifications") == 0 &&
          g_strcmp0 (member, "NotificationClosed") == 0)
        {
          dispatch_func = valent_fdo_notifications_notification_closed_main;
        }
    }

  if (dispatch_func != NULL)
    {
      g_autoptr (GTask) task = NULL;

      task = g_task_new (self, NULL, NULL, NULL);
      g_task_set_source_tag (task, dispatch_func);
      g_task_set_task_data (task, g_object_ref (message), g_object_unref);

      g_idle_add_full (g_task_get_priority (task),
                       dispatch_func,
                       g_object_ref (task),
                       g_object_unref);
    }

  g_object_unref (message);
  return NULL;
}

/*
 * Setup
 */
static void
on_name_appeared (GDBusConnection *connection,
                  const char      *name,
                  const char      *name_owner,
                  gpointer         user_data)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (user_data);

  valent_object_lock (VALENT_OBJECT (self));
  g_set_str (&self->name_owner, name_owner);
  valent_object_unlock (VALENT_OBJECT (self));

  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_ACTIVE,
                                         NULL);
}

static void
on_name_vanished (GDBusConnection *connection,
                  const char      *name,
                  gpointer         user_data)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (user_data);

  valent_object_lock (VALENT_OBJECT (self));
  g_clear_pointer (&self->name_owner, g_free);
  valent_object_unlock (VALENT_OBJECT (self));

  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_INACTIVE,
                                         NULL);
}

static void
become_monitor_cb (GDBusConnection *connection,
                   GAsyncResult    *result,
                   gpointer         user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentFdoNotifications *self = g_task_get_source_object (task);
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GError) error = NULL;

  reply = g_dbus_connection_call_finish (connection, result, &error);
  if (reply == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_clear_object (&self->monitor);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Attach the filter immediately so D-Bus-activated daemons (e.g.
   * xfce4-notifyd) do not miss Notify calls before NameOwnerChanged arrives.
   */
  self->filter_id =
    g_dbus_connection_add_filter (self->monitor,
                                  valent_fdo_notifications_filter,
                                  g_object_ref (self),
                                  g_object_unref);

  self->name_owner_id = g_bus_watch_name (G_BUS_TYPE_SESSION,
                                          "org.freedesktop.Notifications",
                                          G_BUS_NAME_WATCHER_FLAGS_NONE,
                                          on_name_appeared,
                                          on_name_vanished,
                                          self, NULL);

  g_task_return_boolean (task, TRUE);
}

static void
new_for_address_cb (GObject      *object,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentFdoNotifications *self = g_task_get_source_object (task);
  GCancellable *cancellable = g_task_get_cancellable (task);
  g_autoptr (GError) error = NULL;

  self->monitor = g_dbus_connection_new_for_address_finish (result, &error);
  if (self->monitor == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Register as a monitor
   */
  g_dbus_connection_call (self->monitor,
                          "org.freedesktop.DBus",
                          "/org/freedesktop/DBus",
                          "org.freedesktop.DBus.Monitoring",
                          "BecomeMonitor",
                          g_variant_new ("(^asu)", interface_matches, 0),
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          cancellable,
                          (GAsyncReadyCallback)become_monitor_cb,
                          g_steal_pointer (&task));
}


/*
 * GAsyncInitable
 */
static void
valent_fdo_notifications_init_async (GAsyncInitable             *initable,
                                     int                         io_priority,
                                     GCancellable               *cancellable,
                                     GAsyncReadyCallback         callback,
                                     gpointer                    user_data)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (initable);
  g_autoptr (GTask) task = NULL;
  g_autofree char *address = NULL;
  g_autoptr (GError) error = NULL;

  g_assert (VALENT_IS_FDO_NOTIFICATIONS (initable));

  task = g_task_new (initable, cancellable, callback, user_data);
  g_task_set_priority (task, io_priority);
  g_task_set_source_tag (task, valent_fdo_notifications_init_async);

  /* Get a bus address and dedicated monitoring connection
   */
  address = g_dbus_address_get_for_bus_sync (G_BUS_TYPE_SESSION,
                                             cancellable,
                                             &error);
  if (address == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (initable),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  self->connection = g_bus_get_sync (G_BUS_TYPE_SESSION, cancellable, NULL);

  g_dbus_connection_new_for_address (address,
                                     G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                     G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                     NULL,
                                     cancellable,
                                     (GAsyncReadyCallback)new_for_address_cb,
                                     g_steal_pointer (&task));
}

static void
g_async_initable_iface_init (GAsyncInitableIface *iface)
{
  iface->init_async = valent_fdo_notifications_init_async;
}

/*
 * ValentNotificationsAdapter
 */
static void
close_notification_cb (GDBusConnection *connection,
                       GAsyncResult    *result,
                       gpointer         user_data)
{
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GError) error = NULL;

  reply = g_dbus_connection_call_finish (connection, result, &error);
  if (reply == NULL && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_debug ("%s(): %s", G_STRFUNC, error->message);
}

static void
valent_fdo_notifications_close_notification (ValentNotificationsAdapter *adapter,
                                             ValentNotification         *notification)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (adapter);
  const char *id_str;
  uint64_t id;
  char *endptr = NULL;

  g_assert (VALENT_IS_FDO_NOTIFICATIONS (self));
  g_assert (VALENT_IS_NOTIFICATION (notification));

  if (self->connection == NULL)
    return;

  id_str = valent_notification_get_id (notification);
  errno = 0;
  id = g_ascii_strtoull (id_str, &endptr, 10);
  if (errno != 0 || endptr == id_str || *endptr != '\0' || id > G_MAXUINT32)
    {
      g_debug ("%s(): invalid freedesktop notification id \"%s\"",
               G_STRFUNC, id_str);
      return;
    }

  g_dbus_connection_call (self->connection,
                          "org.freedesktop.Notifications",
                          "/org/freedesktop/Notifications",
                          "org.freedesktop.Notifications",
                          "CloseNotification",
                          g_variant_new ("(u)", (uint32_t)id),
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          NULL,
                          (GAsyncReadyCallback)close_notification_cb,
                          NULL);
}

static void
valent_fdo_notifications_invoke_action (ValentNotificationsAdapter *adapter,
                                        ValentNotification         *notification,
                                        const char                 *action)
{
  g_debug ("%s(): org.freedesktop.Notifications does not support remote action invocation",
           G_STRFUNC);
}

static void
valent_fdo_notifications_reply_notification (ValentNotificationsAdapter *adapter,
                                             ValentNotification         *notification,
                                             const char                 *message)
{
  g_debug ("%s(): org.freedesktop.Notifications does not support remote replies",
           G_STRFUNC);
}

/*
 * ValentObject
 */
static void
valent_fdo_notifications_destroy (ValentObject *object)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (object);

  if (self->filter_id > 0)
    {
      g_dbus_connection_remove_filter (self->monitor, self->filter_id);
      self->filter_id = 0;
    }

  if (self->name_owner_id > 0)
    {
      g_clear_handle_id (&self->name_owner_id, g_bus_unwatch_name);
      valent_object_lock (VALENT_OBJECT (self));
      g_clear_pointer (&self->name_owner, g_free);
      valent_object_unlock (VALENT_OBJECT (self));
    }

  if (self->monitor != NULL)
    {
      g_dbus_connection_close (self->monitor, NULL, NULL, NULL);
      g_clear_object (&self->monitor);
    }

  g_clear_object (&self->connection);

  VALENT_OBJECT_CLASS (valent_fdo_notifications_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_fdo_notifications_finalize (GObject *object)
{
  ValentFdoNotifications *self = VALENT_FDO_NOTIFICATIONS (object);

  g_clear_pointer (&self->active, g_hash_table_unref);
  g_clear_pointer (&self->pending, g_hash_table_unref);

  G_OBJECT_CLASS (valent_fdo_notifications_parent_class)->finalize (object);
}

static void
valent_fdo_notifications_class_init (ValentFdoNotificationsClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentNotificationsAdapterClass *adapter_class = VALENT_NOTIFICATIONS_ADAPTER_CLASS (klass);

  object_class->finalize = valent_fdo_notifications_finalize;

  vobject_class->destroy = valent_fdo_notifications_destroy;

  adapter_class->close_notification = valent_fdo_notifications_close_notification;
  adapter_class->invoke_action = valent_fdo_notifications_invoke_action;
  adapter_class->reply_notification = valent_fdo_notifications_reply_notification;
}

static void
valent_fdo_notifications_init (ValentFdoNotifications *self)
{
  self->active = g_hash_table_new_full (g_str_hash,
                                        g_str_equal,
                                        NULL,
                                        g_object_unref);
  self->pending = g_hash_table_new_full (g_str_hash,
                                         g_str_equal,
                                         g_free,
                                         g_object_unref);
}

