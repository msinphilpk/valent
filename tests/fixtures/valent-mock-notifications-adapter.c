// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-mock-notifications"

#include "config.h"

#include <valent.h>

#include "valent-mock-notifications-adapter.h"


struct _ValentMockNotificationsAdapter
{
  ValentNotificationsAdapter  parent_instance;

  char                       *last_action_id;
  char                       *last_action_name;
  char                       *last_reply_id;
  char                       *last_reply_text;
};

G_DEFINE_FINAL_TYPE (ValentMockNotificationsAdapter, valent_mock_notifications_adapter, VALENT_TYPE_NOTIFICATIONS_ADAPTER)


/*
 * ValentNotificationsAdapter
 */
static void
valent_mock_notifications_adapter_close_notification (ValentNotificationsAdapter *adapter,
                                                      ValentNotification         *notification)
{
  g_assert (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (adapter));
  g_assert (VALENT_IS_NOTIFICATION (notification));

  valent_notifications_adapter_notification_removed (adapter, notification);
}

static void
valent_mock_notifications_adapter_invoke_action (ValentNotificationsAdapter *adapter,
                                                 ValentNotification         *notification,
                                                 const char                 *action)
{
  ValentMockNotificationsAdapter *self = VALENT_MOCK_NOTIFICATIONS_ADAPTER (adapter);

  g_assert (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (self));
  g_assert (VALENT_IS_NOTIFICATION (notification));

  g_set_str (&self->last_action_id, valent_notification_get_id (notification));
  g_set_str (&self->last_action_name, action);
}

static void
valent_mock_notifications_adapter_reply_notification (ValentNotificationsAdapter *adapter,
                                                      ValentNotification         *notification,
                                                      const char                 *message)
{
  ValentMockNotificationsAdapter *self = VALENT_MOCK_NOTIFICATIONS_ADAPTER (adapter);

  g_assert (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (self));
  g_assert (VALENT_IS_NOTIFICATION (notification));

  g_set_str (&self->last_reply_id, valent_notification_get_reply_id (notification));
  g_set_str (&self->last_reply_text, message);
}

/*
 * GObject
 */
static void
valent_mock_notifications_adapter_finalize (GObject *object)
{
  ValentMockNotificationsAdapter *self = VALENT_MOCK_NOTIFICATIONS_ADAPTER (object);

  g_clear_pointer (&self->last_action_id, g_free);
  g_clear_pointer (&self->last_action_name, g_free);
  g_clear_pointer (&self->last_reply_id, g_free);
  g_clear_pointer (&self->last_reply_text, g_free);

  G_OBJECT_CLASS (valent_mock_notifications_adapter_parent_class)->finalize (object);
}

static void
valent_mock_notifications_adapter_class_init (ValentMockNotificationsAdapterClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentNotificationsAdapterClass *adapter_class = VALENT_NOTIFICATIONS_ADAPTER_CLASS (klass);

  object_class->finalize = valent_mock_notifications_adapter_finalize;

  adapter_class->close_notification = valent_mock_notifications_adapter_close_notification;
  adapter_class->invoke_action = valent_mock_notifications_adapter_invoke_action;
  adapter_class->reply_notification = valent_mock_notifications_adapter_reply_notification;
}

static void
valent_mock_notifications_adapter_init (ValentMockNotificationsAdapter *self)
{
}

const char *
valent_mock_notifications_adapter_get_last_action_id (ValentMockNotificationsAdapter *adapter)
{
  g_return_val_if_fail (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (adapter), NULL);

  return adapter->last_action_id;
}

const char *
valent_mock_notifications_adapter_get_last_action_name (ValentMockNotificationsAdapter *adapter)
{
  g_return_val_if_fail (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (adapter), NULL);

  return adapter->last_action_name;
}

const char *
valent_mock_notifications_adapter_get_last_reply_id (ValentMockNotificationsAdapter *adapter)
{
  g_return_val_if_fail (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (adapter), NULL);

  return adapter->last_reply_id;
}

const char *
valent_mock_notifications_adapter_get_last_reply_text (ValentMockNotificationsAdapter *adapter)
{
  g_return_val_if_fail (VALENT_IS_MOCK_NOTIFICATIONS_ADAPTER (adapter), NULL);

  return adapter->last_reply_text;
}

