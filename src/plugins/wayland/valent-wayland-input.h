// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#pragma once

#include <valent.h>

G_BEGIN_DECLS

#define VALENT_TYPE_WAYLAND_INPUT (valent_wayland_input_get_type())

G_DECLARE_FINAL_TYPE (ValentWaylandInput, valent_wayland_input, VALENT, WAYLAND_INPUT, ValentInputAdapter)

G_END_DECLS
