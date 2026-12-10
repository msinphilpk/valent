// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#define G_LOG_DOMAIN "valent-wayland-utils"

#include "config.h"

#include <errno.h>

#include <glib.h>
#include <wayland-client.h>

#include "valent-wayland-utils.h"

typedef struct
{
  GSource                      parent;
  struct wl_display           *display;
  ValentWaylandDisconnectFunc  on_disconnect;
  gpointer                     user_data;
  gpointer                     fd_tag;
  gboolean                     read_prepared;
} ValentWaylandSource;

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
  GIOCondition revents = 0;

  if (source->display == NULL)
    return G_SOURCE_REMOVE;

  revents = g_source_query_unix_fd (base, source->fd_tag);

  if ((revents & G_IO_OUT) != 0)
    wl_display_flush (source->display);

  if (wl_display_dispatch_pending (source->display) < 0 ||
      source->display == NULL ||
      wl_display_get_error (source->display) != 0 ||
      (revents & (G_IO_ERR | G_IO_HUP)) != 0)
    {
      ValentWaylandDisconnectFunc on_disconnect = source->on_disconnect;
      gpointer owner = source->user_data;

      source->display = NULL;
      source->on_disconnect = NULL;
      source->user_data = NULL;

      if (on_disconnect != NULL)
        on_disconnect (owner);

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
  source->on_disconnect = NULL;
  source->user_data = NULL;
}

static GSourceFuncs wayland_source_funcs = {
  .prepare = wayland_source_prepare,
  .check = wayland_source_check,
  .dispatch = wayland_source_dispatch,
  .finalize = wayland_source_finalize,
};

/**
 * valent_wayland_source_new:
 * @display: a `struct wl_display`
 * @on_disconnect: (nullable): callback invoked on disconnect/error
 * @user_data: user data passed to @on_disconnect
 *
 * Create a `GSource` integrating @display with a `GMainContext`.
 *
 * Returns: (transfer full): a new `GSource`
 */
GSource *
valent_wayland_source_new (struct wl_display           *display,
                           ValentWaylandDisconnectFunc  on_disconnect,
                           gpointer                     user_data)
{
  GSource *base = NULL;
  ValentWaylandSource *source = NULL;

  g_return_val_if_fail (display != NULL, NULL);

  base = g_source_new (&wayland_source_funcs, sizeof (ValentWaylandSource));
  source = (ValentWaylandSource *)base;
  source->display = display;
  source->on_disconnect = on_disconnect;
  source->user_data = user_data;
  source->fd_tag = g_source_add_unix_fd (base,
                                         wl_display_get_fd (display),
                                         G_IO_IN | G_IO_ERR | G_IO_HUP);

  return base;
}

/**
 * valent_wayland_source_clear_owner:
 * @source: a `GSource` created by valent_wayland_source_new()
 *
 * Detach the owner and display pointer before destroying @source.
 */
void
valent_wayland_source_clear_owner (GSource *source)
{
  ValentWaylandSource *wl_source = NULL;

  if (source == NULL)
    return;

  wl_source = (ValentWaylandSource *)source;
  if (wl_source->read_prepared && wl_source->display != NULL)
    {
      wl_display_cancel_read (wl_source->display);
      wl_source->read_prepared = FALSE;
    }

  wl_source->display = NULL;
  wl_source->on_disconnect = NULL;
  wl_source->user_data = NULL;
}
