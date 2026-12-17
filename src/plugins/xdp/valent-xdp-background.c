// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-xdp-background"

#include "config.h"

#include <glib/gi18n.h>
#include <libportal/portal.h>
#if defined(HAVE_GTK4) && defined(HAVE_LIBPORTAL_GTK4)
#include <gtk/gtk.h>
#include <libportal-gtk4/portal-gtk4.h>
#endif /* HAVE_GTK4 && HAVE_LIBPORTAL_GTK4 */
#include <valent.h>

#include "valent-xdp-background.h"
#include "valent-xdp-utils.h"


struct _ValentXdpBackground
{
  ValentApplicationPlugin  parent;

  GSettings               *settings;
  unsigned int             autostart : 1;
  unsigned long            active_id;
};

G_DEFINE_FINAL_TYPE (ValentXdpBackground, valent_xdp_background, VALENT_TYPE_APPLICATION_PLUGIN)


static void
xdp_portal_set_background_status_cb (GObject      *object,
                                     GAsyncResult *result,
                                     gpointer      user_data)
{
  XdpPortal *portal = XDP_PORTAL (object);
  g_autoptr (GError) error = NULL;

  g_assert (XDP_IS_PORTAL (portal));

  if (!xdp_portal_set_background_status_finish (portal, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_debug ("ValentXdpPlugin: %s", error->message);
}

static void
valent_xdp_background_set_status (ValentXdpBackground *self,
                                  GCancellable        *cancellable)
{
  g_assert (VALENT_IS_XDP_BACKGROUND (self));

  xdp_portal_set_background_status (valent_xdp_get_default (),
                                    _("Syncing Devices"),
                                    cancellable,
                                    xdp_portal_set_background_status_cb,
                                    NULL);
}

static void
xdp_portal_request_background_cb (GObject      *object,
                                  GAsyncResult *result,
                                  gpointer      user_data)
{
  XdpPortal *portal = XDP_PORTAL (object);
  g_autoptr (ValentXdpBackground) self = VALENT_XDP_BACKGROUND (user_data);
  g_autoptr (GError) error = NULL;

  g_assert (XDP_IS_PORTAL (portal));
  g_assert (VALENT_IS_XDP_BACKGROUND (self));

  if (!xdp_portal_request_background_finish (portal, result, &error))
    {
      if (error == NULL)
        g_debug ("ValentXdpPlugin: permission denied");
      else if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ||
               g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
               g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
               g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED))
        g_debug ("ValentXdpPlugin: %s", error->message);
      else
        g_warning ("ValentXdpPlugin: %s", error->message);
    }
  else if (!valent_object_in_destruction (VALENT_OBJECT (self)))
    {
      g_autoptr (GCancellable) destroy = NULL;

      destroy = valent_object_ref_cancellable (VALENT_OBJECT (self));
      valent_xdp_background_set_status (self, destroy);
    }
}

static void
valent_xdp_background_request (ValentXdpBackground *self,
                               GCancellable        *cancellable)
{
  g_autoptr (GPtrArray) command_line = NULL;
  g_autoptr (XdpParent) parent = NULL;
  XdpBackgroundFlags flags = XDP_BACKGROUND_FLAG_NONE;

  g_assert (VALENT_IS_XDP_BACKGROUND (self));

  if (self->autostart)
    {
      command_line = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (command_line, g_strdup (PACKAGE_NAME));
      g_ptr_array_add (command_line, g_strdup ("--gapplication-service"));

      flags |= XDP_BACKGROUND_FLAG_AUTOSTART;
    }

  parent = valent_xdp_get_parent ();
  xdp_portal_request_background (valent_xdp_get_default (),
                                 parent,
                                 _("Valent wants to run as a service"),
                                 command_line,
                                 flags,
                                 cancellable,
                                 xdp_portal_request_background_cb,
                                 g_object_ref (self));
}

#if defined(HAVE_GTK4) && defined(HAVE_LIBPORTAL_GTK4)
static void
on_window_is_active (GtkWindow           *window,
                     GParamSpec          *pspec,
                     ValentXdpBackground *self)
{
  GListModel *windows = NULL;
  unsigned int n_windows = 0;

  g_autoptr (GCancellable) destroy = NULL;

  if (!gtk_window_is_active (window))
    return;

  windows = gtk_window_get_toplevels ();
  n_windows = g_list_model_get_n_items (windows);

  for (unsigned int i = 0; i < n_windows; i++)
    {
      g_autoptr (GtkWindow) item = g_list_model_get_item (windows, i);

      g_signal_handlers_disconnect_by_func (item, on_window_is_active, self);
    }

  g_clear_signal_handler (&self->active_id, windows);
  destroy = valent_object_ref_cancellable (VALENT_OBJECT (self));
  valent_xdp_background_request (self, destroy);
}

static void
on_windows_changed (GListModel          *list,
                    unsigned int         position,
                    unsigned int         removed,
                    unsigned int         added,
                    ValentXdpBackground *self)
{
  for (unsigned int i = 0; i < added; i++)
    {
      g_autoptr (GtkWindow) window = g_list_model_get_item (list, position + i);

      // If the new window is active, we can bail now
      on_window_is_active (window, NULL, self);
      if (self->active_id == 0)
        return;

      g_signal_connect_object (window,
                               "notify::is-active",
                               G_CALLBACK (on_window_is_active),
                               self,
                               G_CONNECT_DEFAULT);
    }
}

static void
on_autostart_changed (GSettings           *settings,
                      const char          *key,
                      ValentXdpBackground *self)
{
  g_assert (VALENT_IS_XDP_BACKGROUND (self));

  self->autostart = g_settings_get_boolean (self->settings, "autostart");

  /* Already waiting for an active window */
  if (self->active_id > 0)
    return;

  /* If there is no window or Valent is not the focused application, publish
   * the background status now and defer the interactive portal request until
   * a window becomes active. */
  if (!valent_xdp_has_parent ())
    {
      GListModel *windows = gtk_window_get_toplevels ();
      g_autoptr (GCancellable) destroy = NULL;

      destroy = valent_object_ref_cancellable (VALENT_OBJECT (self));
      valent_xdp_background_set_status (self, destroy);

      self->active_id = g_signal_connect_object (windows,
                                                 "items-changed",
                                                 G_CALLBACK (on_windows_changed),
                                                 self,
                                                 G_CONNECT_DEFAULT);
      on_windows_changed (windows, 0, 0, g_list_model_get_n_items (windows), self);
      return;
    }

  {
    g_autoptr (GCancellable) destroy = NULL;

    destroy = valent_object_ref_cancellable (VALENT_OBJECT (self));
    valent_xdp_background_request (self, destroy);
  }
}
#endif /* HAVE_GTK4 && HAVE_LIBPORTAL_GTK4 */

/*
 * ValentObject
 */
static void
valent_xdp_background_destroy (ValentObject *object)
{
  ValentXdpBackground *self = VALENT_XDP_BACKGROUND (object);

#if defined(HAVE_GTK4) && defined(HAVE_LIBPORTAL_GTK4)
  g_clear_signal_handler (&self->active_id, gtk_window_get_toplevels ());
#endif /* HAVE_GTK4 && HAVE_LIBPORTAL_GTK4 */
  g_clear_object (&self->settings);

  /* If the extension is being disabled during application shutdown, the main
   * window is already closed and this will be skipped. If the user has disabled
   * the extension, then the window must be active and it will succeed */
  if (valent_xdp_has_parent ())
    {
      self->autostart = FALSE;
      valent_xdp_background_request (self, NULL);
    }

  VALENT_OBJECT_CLASS (valent_xdp_background_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_xdp_background_constructed (GObject *object)
{
  ValentXdpBackground *self = VALENT_XDP_BACKGROUND (object);

  G_OBJECT_CLASS (valent_xdp_background_parent_class)->constructed (object);

  self->settings = g_settings_new ("io.github.msinphilpk.ValentMS.Plugin.xdp");

#if defined(HAVE_GTK4) && defined(HAVE_LIBPORTAL_GTK4)
  g_signal_connect_object (self->settings,
                           "changed::autostart",
                           G_CALLBACK (on_autostart_changed),
                           self,
                           G_CONNECT_DEFAULT);
  on_autostart_changed (self->settings, "autostart", self);
#endif /* HAVE_GTK4 && HAVE_LIBPORTAL_GTK4 */
}

static void
valent_xdp_background_class_init (ValentXdpBackgroundClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);

  object_class->constructed = valent_xdp_background_constructed;

  vobject_class->destroy = valent_xdp_background_destroy;
}

static void
valent_xdp_background_init (ValentXdpBackground *self)
{
}

