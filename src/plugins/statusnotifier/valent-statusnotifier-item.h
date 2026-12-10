// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#pragma once

#include <valent.h>

G_BEGIN_DECLS

#define VALENT_TYPE_STATUS_NOTIFIER_ITEM (valent_statusnotifier_item_get_type())

G_DECLARE_FINAL_TYPE (ValentStatusNotifierItem, valent_statusnotifier_item, VALENT, STATUS_NOTIFIER_ITEM, ValentApplicationPlugin)

G_END_DECLS
