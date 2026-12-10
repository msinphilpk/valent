// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#include "config.h"

#include <libpeas.h>
#include <valent.h>

#include "valent-wayland-clipboard.h"
#ifdef HAVE_XKBCOMMON
# include "valent-wayland-input.h"
#endif /* HAVE_XKBCOMMON */


_VALENT_EXTERN void
valent_wayland_plugin_register_types (PeasObjectModule *module)
{
  peas_object_module_register_extension_type (module,
                                              VALENT_TYPE_CLIPBOARD_ADAPTER,
                                              VALENT_TYPE_WAYLAND_CLIPBOARD);
#ifdef HAVE_XKBCOMMON
  peas_object_module_register_extension_type (module,
                                              VALENT_TYPE_INPUT_ADAPTER,
                                              VALENT_TYPE_WAYLAND_INPUT);
#endif /* HAVE_XKBCOMMON */
}
