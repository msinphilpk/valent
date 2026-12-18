// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-session-adapter"

#include "config.h"

#include <gio/gio.h>
#include <libvalent-core.h>

#include "valent-session-adapter.h"


/**
 * ValentSessionAdapter:
 *
 * An abstract base class for session managers.
 *
 * `ValentSessionAdapter` is a base class for plugins that provide an interface
 * to the desktop session manager. This usually means monitoring the idle state,
 * locking and unlocking the session.
 *
 * ## `.plugin` File
 *
 * Implementations may define the following extra fields in the `.plugin` file:
 *
 * - `X-SessionAdapterPriority`
 *
 *     An integer indicating the adapter priority. The implementation with the
 *     lowest value will be used as the primary adapter.
 *
 * Since: 1.0
 */

typedef struct
{
  uint8_t  active : 1;
  uint8_t  locked : 1;
} ValentSessionAdapterPrivate;

G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (ValentSessionAdapter, valent_session_adapter, VALENT_TYPE_EXTENSION)

typedef enum {
  PROP_ACTIVE = 1,
  PROP_LOCKED,
} ValentSessionAdapterProperty;

static GParamSpec *properties[PROP_LOCKED + 1] = { NULL, };


/* LCOV_EXCL_START */
static gboolean
valent_session_adapter_real_get_active (ValentSessionAdapter *adapter)
{
  ValentSessionAdapterPrivate *priv = valent_session_adapter_get_instance_private (adapter);

  g_assert (VALENT_IS_SESSION_ADAPTER (adapter));

  return priv->active;
}

static gboolean
valent_session_adapter_real_get_locked (ValentSessionAdapter *adapter)
{
  ValentSessionAdapterPrivate *priv = valent_session_adapter_get_instance_private (adapter);

  g_assert (VALENT_IS_SESSION_ADAPTER (adapter));

  return priv->locked;
}

static void
valent_session_adapter_real_set_locked (ValentSessionAdapter *adapter,
                                        gboolean              state)
{
  ValentSessionAdapterPrivate *priv = valent_session_adapter_get_instance_private (adapter);

  g_assert (VALENT_IS_SESSION_ADAPTER (adapter));

  if (priv->active == !!state)
    return;

  priv->locked = !!state;
  g_object_notify_by_pspec (G_OBJECT (adapter), properties [PROP_LOCKED]);
}

static void
valent_session_adapter_real_inhibit (ValentSessionAdapter *adapter,
                                     const char           *reason)
{
  g_assert (VALENT_IS_SESSION_ADAPTER (adapter));
}

static void
valent_session_adapter_real_uninhibit (ValentSessionAdapter *adapter)
{
  g_assert (VALENT_IS_SESSION_ADAPTER (adapter));
}
/* LCOV_EXCL_STOP */

/*
 * GObject
 */
static void
valent_session_adapter_get_property (GObject    *object,
                                     guint       prop_id,
                                     GValue     *value,
                                     GParamSpec *pspec)
{
  ValentSessionAdapter *self = VALENT_SESSION_ADAPTER (object);

  switch ((ValentSessionAdapterProperty)prop_id)
    {
    case PROP_ACTIVE:
      g_value_set_boolean (value, valent_session_adapter_get_active (self));
      break;

    case PROP_LOCKED:
      g_value_set_boolean (value, valent_session_adapter_get_locked (self));
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
valent_session_adapter_set_property (GObject      *object,
                                     guint         prop_id,
                                     const GValue *value,
                                     GParamSpec   *pspec)
{
  ValentSessionAdapter *self = VALENT_SESSION_ADAPTER (object);

  switch ((ValentSessionAdapterProperty)prop_id)
    {
    case PROP_LOCKED:
      valent_session_adapter_set_locked (self, g_value_get_boolean (value));
      break;

    case PROP_ACTIVE:
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
valent_session_adapter_class_init (ValentSessionAdapterClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = valent_session_adapter_get_property;
  object_class->set_property = valent_session_adapter_set_property;

  klass->get_active = valent_session_adapter_real_get_active;
  klass->get_locked = valent_session_adapter_real_get_locked;
  klass->set_locked = valent_session_adapter_real_set_locked;
  klass->inhibit = valent_session_adapter_real_inhibit;
  klass->uninhibit = valent_session_adapter_real_uninhibit;

  /**
   * ValentSessionAdapter:active: (getter get_active)
   *
   * Whether the session is active.
   *
   * Since: 1.0
   */
  properties [PROP_ACTIVE] =
    g_param_spec_boolean ("active", NULL, NULL,
                          FALSE,
                          (G_PARAM_READABLE |
                           G_PARAM_EXPLICIT_NOTIFY |
                           G_PARAM_STATIC_STRINGS));

  /**
   * ValentSessionAdapter:locked: (getter get_locked) (setter set_locked)
   *
   * Whether the session is locked.
   *
   * Since: 1.0
   */
  properties [PROP_LOCKED] =
    g_param_spec_boolean ("locked", NULL, NULL,
                          FALSE,
                          (G_PARAM_READWRITE |
                           G_PARAM_EXPLICIT_NOTIFY |
                           G_PARAM_STATIC_STRINGS));

  g_object_class_install_properties (object_class, G_N_ELEMENTS (properties), properties);
}

static void
valent_session_adapter_init (ValentSessionAdapter *adapter)
{
}

/**
 * valent_session_adapter_get_active: (virtual get_active) (get-property active)
 * @adapter: a `ValentSessionAdapter`
 *
 * Get whether the session is active.
 *
 * Returns: %TRUE if active, %FALSE if idle
 *
 * Since: 1.0
 */
gboolean
valent_session_adapter_get_active (ValentSessionAdapter *adapter)
{
  gboolean ret;

  VALENT_ENTRY;

  g_return_val_if_fail (VALENT_IS_SESSION_ADAPTER (adapter), FALSE);

  ret = VALENT_SESSION_ADAPTER_GET_CLASS (adapter)->get_active (adapter);

  VALENT_RETURN (ret);
}

/**
 * valent_session_adapter_get_locked: (virtual get_locked) (get-property locked)
 * @adapter: a `ValentSessionAdapter`
 *
 * Get whether the session is locked.
 *
 * Returns: %TRUE if locked, %FALSE if unlocked
 *
 * Since: 1.0
 */
gboolean
valent_session_adapter_get_locked (ValentSessionAdapter *adapter)
{
  gboolean ret;

  VALENT_ENTRY;

  g_return_val_if_fail (VALENT_IS_SESSION_ADAPTER (adapter), FALSE);

  ret = VALENT_SESSION_ADAPTER_GET_CLASS (adapter)->get_locked (adapter);

  VALENT_RETURN (ret);
}

/**
 * valent_session_adapter_set_locked: (virtual set_locked) (set-property locked)
 * @adapter: a `ValentSessionAdapter`
 * @state: %TRUE to lock, %FALSE to unlock
 *
 * Set whether the session is locked.
 *
 * Since: 1.0
 */
void
valent_session_adapter_set_locked (ValentSessionAdapter *adapter,
                                   gboolean              state)
{
  VALENT_ENTRY;

  g_return_if_fail (VALENT_IS_SESSION_ADAPTER (adapter));

  VALENT_SESSION_ADAPTER_GET_CLASS (adapter)->set_locked (adapter, state);

  VALENT_EXIT;
}

/**
 * valent_session_adapter_inhibit: (virtual inhibit)
 * @adapter: a `ValentSessionAdapter`
 * @reason: (nullable): a human-readable reason for inhibiting suspend
 *
 * Inhibit session suspend.
 *
 * Since: 1.0
 */
void
valent_session_adapter_inhibit (ValentSessionAdapter *adapter,
                                const char           *reason)
{
  VALENT_ENTRY;

  g_return_if_fail (VALENT_IS_SESSION_ADAPTER (adapter));

  VALENT_SESSION_ADAPTER_GET_CLASS (adapter)->inhibit (adapter, reason);

  VALENT_EXIT;
}

/**
 * valent_session_adapter_uninhibit: (virtual uninhibit)
 * @adapter: a `ValentSessionAdapter`
 *
 * Release a suspend inhibit held by @adapter.
 *
 * Since: 1.0
 */
void
valent_session_adapter_uninhibit (ValentSessionAdapter *adapter)
{
  VALENT_ENTRY;

  g_return_if_fail (VALENT_IS_SESSION_ADAPTER (adapter));

  VALENT_SESSION_ADAPTER_GET_CLASS (adapter)->uninhibit (adapter);

  VALENT_EXIT;
}

