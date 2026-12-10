// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#pragma once

#include <glib.h>
#include <wayland-client.h>

G_BEGIN_DECLS

typedef void (*ValentWaylandDisconnectFunc) (gpointer user_data);

GSource * valent_wayland_source_new (struct wl_display           *display,
                                     ValentWaylandDisconnectFunc  on_disconnect,
                                     gpointer                     user_data);
void      valent_wayland_source_clear_owner (GSource             *source);

G_END_DECLS
