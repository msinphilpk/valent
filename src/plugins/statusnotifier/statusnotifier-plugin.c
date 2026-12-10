// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#include "config.h"

#include <libpeas.h>
#include <valent.h>

#include "valent-statusnotifier-item.h"


_VALENT_EXTERN void
valent_statusnotifier_plugin_register_types (PeasObjectModule *module)
{
  peas_object_module_register_extension_type (module,
                                              VALENT_TYPE_APPLICATION_PLUGIN,
                                              VALENT_TYPE_STATUS_NOTIFIER_ITEM);
}
