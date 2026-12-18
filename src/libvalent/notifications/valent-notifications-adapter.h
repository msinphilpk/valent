// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#pragma once

#if !defined (VALENT_INSIDE) && !defined (VALENT_COMPILATION)
# error "Only <valent.h> can be included directly."
#endif

#include "../core/valent-extension.h"
#include "valent-notification.h"

G_BEGIN_DECLS

#define VALENT_TYPE_NOTIFICATIONS_ADAPTER (valent_notifications_adapter_get_type())

VALENT_AVAILABLE_IN_1_0
G_DECLARE_DERIVABLE_TYPE (ValentNotificationsAdapter, valent_notifications_adapter, VALENT, NOTIFICATIONS_ADAPTER, ValentExtension)

struct _ValentNotificationsAdapterClass
{
  ValentExtensionClass   parent_class;

  /* signals */
  void                   (*notification_added)   (ValentNotificationsAdapter *adapter,
                                                  ValentNotification         *notification);
  void                   (*notification_removed) (ValentNotificationsAdapter *adapter,
                                                  ValentNotification         *notification);

  /* virtual functions */
  void                   (*close_notification)   (ValentNotificationsAdapter *adapter,
                                                  ValentNotification         *notification);
  void                   (*invoke_action)        (ValentNotificationsAdapter *adapter,
                                                  ValentNotification         *notification,
                                                  const char                 *action);
  void                   (*reply_notification)   (ValentNotificationsAdapter *adapter,
                                                  ValentNotification         *notification,
                                                  const char                 *message);

  /*< private >*/
  gpointer               padding[5];
};

VALENT_AVAILABLE_IN_1_0
void  valent_notifications_adapter_notification_added   (ValentNotificationsAdapter *adapter,
                                                         ValentNotification         *notification);
VALENT_AVAILABLE_IN_1_0
void  valent_notifications_adapter_notification_removed (ValentNotificationsAdapter *adapter,
                                                         ValentNotification         *notification);
VALENT_AVAILABLE_IN_1_0
void  valent_notifications_adapter_close_notification   (ValentNotificationsAdapter *adapter,
                                                         ValentNotification         *notification);
VALENT_AVAILABLE_IN_1_0
void  valent_notifications_adapter_invoke_action        (ValentNotificationsAdapter *adapter,
                                                         ValentNotification         *notification,
                                                         const char                 *action);
VALENT_AVAILABLE_IN_1_0
void  valent_notifications_adapter_reply_notification   (ValentNotificationsAdapter *adapter,
                                                         ValentNotification         *notification,
                                                         const char                 *message);

G_END_DECLS

