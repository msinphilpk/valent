// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-fdo-session"

#include "config.h"

#include <glib/gstdio.h>
#include <gio/gunixfdlist.h>
#include <libpeas.h>
#include <valent.h>

#include "valent-fdo-session.h"


struct _ValentFdoSession
{
  ValentSessionAdapter  parent_instance;

  GDBusProxy           *proxy;
  GCancellable         *inhibit_cancellable;
  int                   inhibit_fd;

  unsigned int          active : 1;
  unsigned int          inhibited : 1;
  unsigned int          locked : 1;
};

static void   g_async_initable_iface_init (GAsyncInitableIface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE (ValentFdoSession, valent_fdo_session, VALENT_TYPE_SESSION_ADAPTER,
                               G_IMPLEMENT_INTERFACE (G_TYPE_ASYNC_INITABLE, g_async_initable_iface_init))


/*
 * DBus Callbacks
 */
static void
on_properties_changed (GDBusProxy       *proxy,
                       GVariant         *changed_properties,
                       GStrv             invalidated_properties,
                       ValentFdoSession *self)
{
  gboolean active;

  g_assert (VALENT_IS_FDO_SESSION (self));

  if (!g_variant_lookup (changed_properties, "Active", "b", &active))
    return;

  self->active = !!active;
  g_object_notify (G_OBJECT (self), "active");
}

static void
on_signal (GDBusProxy       *proxy,
           const char       *sender_name,
           const char       *signal_name,
           GVariant         *parameters,
           ValentFdoSession *self)
{
  g_assert (VALENT_IS_FDO_SESSION (self));

  if (g_strcmp0 (signal_name, "Lock") == 0)
    self->locked = TRUE;
  else if (g_strcmp0 (signal_name, "Unlock") == 0)
    self->locked = FALSE;

  g_object_notify (G_OBJECT (self), "locked");
}

/*
 * ValentSessionAdapter
 */
static gboolean
valent_fdo_session_get_active (ValentSessionAdapter *adapter)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (adapter);

  g_assert (VALENT_IS_FDO_SESSION (self));

  return self->active;
}

static gboolean
valent_fdo_session_get_locked (ValentSessionAdapter *adapter)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (adapter);

  g_assert (VALENT_IS_FDO_SESSION (self));

  return self->locked;
}

static void
valent_fdo_session_set_locked (ValentSessionAdapter *adapter,
                               gboolean              state)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (adapter);

  g_assert (VALENT_IS_FDO_SESSION (self));
  g_return_if_fail (G_IS_DBUS_PROXY (self->proxy));

  g_dbus_proxy_call (self->proxy,
                     state ? "Lock" : "Unlock",
                     NULL,
                     G_DBUS_CALL_FLAGS_NONE,
                     -1,
                     NULL,
                     NULL,
                     NULL);
}

static void
manager_inhibit_cb (GDBusConnection *connection,
                    GAsyncResult    *result,
                    gpointer         user_data)
{
  g_autoptr (ValentFdoSession) self = VALENT_FDO_SESSION (user_data);
  g_autoptr (GUnixFDList) fd_list = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GError) error = NULL;
  int32_t fd_index = -1;
  int fd = -1;

  g_clear_object (&self->inhibit_cancellable);

  reply = g_dbus_connection_call_with_unix_fd_list_finish (connection,
                                                             &fd_list,
                                                             result,
                                                             &error);
  if (reply == NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_debug ("%s(): %s", G_STRFUNC, error->message);
      return;
    }

  g_variant_get (reply, "(h)", &fd_index);
  fd = g_unix_fd_list_get (fd_list, fd_index, &error);
  if (fd < 0)
    {
      g_debug ("%s(): %s", G_STRFUNC, error->message);
      return;
    }

  if (!self->inhibited || self->inhibit_fd >= 0)
    {
      g_clear_fd (&fd, NULL);
      return;
    }

  self->inhibit_fd = fd;
}

static void
valent_fdo_session_inhibit (ValentSessionAdapter *adapter,
                            const char           *reason)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (adapter);
  GDBusConnection *connection;

  g_assert (VALENT_IS_FDO_SESSION (self));

  self->inhibited = TRUE;

  if (self->inhibit_fd >= 0 || self->inhibit_cancellable != NULL || self->proxy == NULL)
    return;

  connection = g_dbus_proxy_get_connection (self->proxy);
  self->inhibit_cancellable = g_cancellable_new ();
  g_dbus_connection_call_with_unix_fd_list (connection,
                                            "org.freedesktop.login1",
                                            "/org/freedesktop/login1",
                                            "org.freedesktop.login1.Manager",
                                            "Inhibit",
                                            g_variant_new ("(ssss)",
                                                           "sleep",
                                                           "Valent",
                                                           reason != NULL ? reason : "Transfer in progress",
                                                           "block"),
                                            G_VARIANT_TYPE ("(h)"),
                                            G_DBUS_CALL_FLAGS_NONE,
                                            -1,
                                            NULL,
                                            self->inhibit_cancellable,
                                            (GAsyncReadyCallback)manager_inhibit_cb,
                                            g_object_ref (self));
}

static void
valent_fdo_session_uninhibit (ValentSessionAdapter *adapter)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (adapter);

  g_assert (VALENT_IS_FDO_SESSION (self));

  self->inhibited = FALSE;
  g_cancellable_cancel (self->inhibit_cancellable);
  g_clear_object (&self->inhibit_cancellable);
  g_clear_fd (&self->inhibit_fd, NULL);
}

static void
new_session_cb (GObject      *object,
                GAsyncResult *result,
                gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentFdoSession *self = g_task_get_source_object (task);
  g_autoptr (GVariant) active = NULL;
  g_autoptr (GVariant) locked = NULL;
  g_autoptr (GError) error = NULL;

  g_assert (G_IS_TASK (task));
  g_assert (VALENT_IS_FDO_SESSION (self));

  self->proxy = g_dbus_proxy_new_for_bus_finish (result, &error);
  if (self->proxy == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Preload properties and watch for changes
   */
  active = g_dbus_proxy_get_cached_property (self->proxy, "Active");
  if (active != NULL)
    self->active = g_variant_get_boolean (active);

  locked = g_dbus_proxy_get_cached_property (self->proxy, "LockedHint");
  if (locked != NULL)
    self->locked = g_variant_get_boolean (locked);

  g_signal_connect_object (self->proxy,
                           "g-properties-changed",
                           G_CALLBACK (on_properties_changed),
                           self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (self->proxy,
                           "g-signal",
                           G_CALLBACK (on_signal),
                           self,
                           G_CONNECT_DEFAULT);

  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_ACTIVE,
                                         NULL);
  g_task_return_boolean (task, TRUE);
}

static void
get_display_cb (GDBusConnection *connection,
                GAsyncResult    *result,
                gpointer         user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentFdoSession *self = g_task_get_source_object (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GVariant) value = NULL;
  const char *session_id, *object_path;

  g_assert (G_IS_TASK (task));

  reply = g_dbus_connection_call_finish (connection, result, &error);
  if (reply == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_variant_get (reply, "(v)", &value);
  g_variant_get (value, "(&s&o)", &session_id, &object_path);
  g_dbus_proxy_new (connection,
                    G_DBUS_PROXY_FLAGS_NONE,
                    NULL,
                    "org.freedesktop.login1",
                    object_path,
                    "org.freedesktop.login1.Session",
                    g_task_get_cancellable (task),
                    (GAsyncReadyCallback)new_session_cb,
                    g_object_ref (task));
}

static void
get_user_cb (GDBusConnection *connection,
             GAsyncResult    *result,
             gpointer         user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  ValentFdoSession *self = g_task_get_source_object (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = NULL;
  const char *object_path;

  g_assert (G_IS_TASK (task));

  reply = g_dbus_connection_call_finish (connection, result, &error);
  if (reply == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_variant_get (reply, "(&o)", &object_path);
  g_dbus_connection_call (connection,
                          "org.freedesktop.login1",
                          object_path,
                          "org.freedesktop.DBus.Properties",
                          "Get",
                          g_variant_new ("(ss)",
                                         "org.freedesktop.login1.User",
                                         "Display"),
                          G_VARIANT_TYPE ("(v)"),
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          g_task_get_cancellable (task),
                          (GAsyncReadyCallback)get_display_cb,
                          g_object_ref (task));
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
  g_autoptr (GTask) task = NULL;
  g_autoptr (GDBusConnection) connection = NULL;
  g_autoptr (GError) error = NULL;

  g_assert (VALENT_IS_FDO_SESSION (initable));

  task = g_task_new (initable, cancellable, callback, user_data);
  g_task_set_priority (task, io_priority);
  g_task_set_source_tag (task, valent_fdo_notifications_init_async);

  /* Get a system connection and the current user
   */
  connection = g_bus_get_sync (G_BUS_TYPE_SYSTEM, cancellable, &error);
  if (connection == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (initable),
                                             VALENT_PLUGIN_STATE_ERROR,
                                             error);
      g_dbus_error_strip_remote_error (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_dbus_connection_call (connection,
                          "org.freedesktop.login1",
                          "/org/freedesktop/login1",
                          "org.freedesktop.login1.Manager",
                          "GetUser",
                          g_variant_new ("(u)", geteuid ()),
                          G_VARIANT_TYPE ("(o)"),
                          G_DBUS_CALL_FLAGS_NONE,
                          -1,
                          cancellable,
                          (GAsyncReadyCallback)get_user_cb,
                          g_steal_pointer (&task));
}

static void
g_async_initable_iface_init (GAsyncInitableIface *iface)
{
  iface->init_async = valent_fdo_notifications_init_async;
}

/*
 * ValentObject
 */
static void
valent_fdo_session_destroy (ValentObject *object)
{
  ValentFdoSession *self = VALENT_FDO_SESSION (object);

  g_cancellable_cancel (self->inhibit_cancellable);
  g_clear_object (&self->inhibit_cancellable);
  g_clear_fd (&self->inhibit_fd, NULL);
  g_clear_object (&self->proxy);

  VALENT_OBJECT_CLASS (valent_fdo_session_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_fdo_session_class_init (ValentFdoSessionClass *klass)
{
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentSessionAdapterClass *session_class = VALENT_SESSION_ADAPTER_CLASS (klass);

  vobject_class->destroy = valent_fdo_session_destroy;

  session_class->get_active = valent_fdo_session_get_active;
  session_class->get_locked = valent_fdo_session_get_locked;
  session_class->set_locked = valent_fdo_session_set_locked;
  session_class->inhibit = valent_fdo_session_inhibit;
  session_class->uninhibit = valent_fdo_session_uninhibit;
}

static void
valent_fdo_session_init (ValentFdoSession *self)
{
  self->inhibit_fd = -1;
}

