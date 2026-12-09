// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#pragma once

#include <valent.h>

G_BEGIN_DECLS

#define VALENT_TYPE_WAYLAND_CLIPBOARD (valent_wayland_clipboard_get_type())

G_DECLARE_FINAL_TYPE (ValentWaylandClipboard, valent_wayland_clipboard, VALENT, WAYLAND_CLIPBOARD, ValentClipboardAdapter)

G_END_DECLS
