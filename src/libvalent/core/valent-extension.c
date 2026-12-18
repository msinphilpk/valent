// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#define G_LOG_DOMAIN "valent-extension"

#include "config.h"

#include <glib/gi18n-lib.h>
#include <gio/gio.h>
#include <libpeas.h>

#include "valent-context.h"
#include "valent-core-enums.h"
#include "valent-object.h"

#include "valent-extension.h"


/**
 * ValentExtension:
 *
 * An abstract base class for extensions.
 *
 * `ValentExtension` is a base class for extensions with conveniences for
 * [iface@Gio.Action], [class@Gio.Settings] backed by [class@Valent.Context].
 *
 * ## Implementation Notes
 *
 * Implementations that also implement [iface@Gio.Initable] or
 * [iface@Gio.AsyncInitable] are marked as `VALENT_PLUGIN_STATE_INACTIVE` during
 * construction and must call [method@Valent.Extension.plugin_state_changed] to
 * reflect the result of initialization.
 *
 * ## Plugin Actions
 *
 * `ValentExtension` implements the [iface@Gio.ActionGroup] and
 * [iface@Gio.ActionMap] interfaces, providing a simple way for plugins to
 * expose functions and states. Each [iface@Gio.Action] added to the action map
 * will be included in the object action group with the plugin's module name as
 * a prefix (eg. `share.uri`).
 *
 * ## `.plugin` File
 *
 * Implementations may define the extra fields in the `.plugin` file, to take
 * advantage of core features in the base class.
 *
 * The field names are inferred from the GType name of the implementation, with
 * `Valent` being stripped if present. For example `ValentDevicePlugin` becomes
 * `X-DevicePluginSettings`, while `NameDevicePlugin` would become
 * `X-NameDevicePluginSettings`.
 *
 * - Extension Category Field
 *
 *     A list of categories separated by semi-colons, serving as a hint for
 *     organizational purposes. This should be in the form `Main;Additional;`,
 *     with values from the freedesktop.org Desktop Menu Specification.
 *
 *     Field pattern: `X-<type name>Category`
 *
 * - [class@Gio.Settings] Schema Field
 *
 *     A [class@Gio.Settings] schema ID for the extensions's settings. See
 *     [method@Valent.Context.get_plugin_settings] for more information.
 *
 *     Field pattern: `X-<type name>Settings`
 *
 * Since: 1.0
 */

typedef struct
{
  PeasPluginInfo    *plugin_info;
  ValentPluginState  plugin_state;
  GError            *plugin_error;

  GHashTable        *actions;
  ValentContext     *context;
  GSettings         *settings;
} ValentExtensionPrivate;

static void   g_action_group_iface_init (GActionGroupInterface *iface);
static void   g_action_map_iface_init   (GActionMapInterface   *iface);

G_DEFINE_ABSTRACT_TYPE_WITH_CODE (ValentExtension, valent_extension, VALENT_TYPE_OBJECT,
                                  G_ADD_PRIVATE (ValentExtension)
                                  G_IMPLEMENT_INTERFACE (G_TYPE_ACTION_GROUP, g_action_group_iface_init)
                                  G_IMPLEMENT_INTERFACE (G_TYPE_ACTION_MAP, g_action_map_iface_init))

typedef enum {
  PROP_CONTEXT = 1,
  PROP_PLUGIN_INFO,
  PROP_PLUGIN_STATE,
  PROP_SETTINGS,
} ValentExtensionProperty;

typedef struct
{
  char            *path;
  char            *plugin_name;
  GError          *error;
  ValentExtension *owner;
} PluginErrorEntry;

typedef struct
{
  unsigned int           id;
  ValentPluginErrorFunc  func;
  gpointer               user_data;
  GDestroyNotify         destroy_notify;
} PluginErrorWatcher;

typedef struct
{
  char   *path;
  char   *plugin_name;
  GError *error;
} PluginErrorDispatch;

G_LOCK_DEFINE_STATIC (plugin_errors);
static GHashTable *plugin_errors = NULL;
static GPtrArray *error_watchers = NULL;
static unsigned int next_watch_id = 1;

static void
plugin_error_entry_free (gpointer data)
{
  PluginErrorEntry *entry = data;

  g_clear_pointer (&entry->path, g_free);
  g_clear_pointer (&entry->plugin_name, g_free);
  g_clear_error (&entry->error);
  g_free (entry);
}

static void
plugin_error_watcher_free (gpointer data)
{
  PluginErrorWatcher *watcher = data;

  if (watcher->destroy_notify != NULL)
    watcher->destroy_notify (watcher->user_data);

  g_free (watcher);
}

static void
plugin_error_dispatch_free (gpointer data)
{
  PluginErrorDispatch *dispatch = data;

  g_clear_pointer (&dispatch->path, g_free);
  g_clear_pointer (&dispatch->plugin_name, g_free);
  g_clear_error (&dispatch->error);
  g_free (dispatch);
}

static void
valent_extension_notify_error_ui (const char   *path,
                                  const char   *plugin_name,
                                  const GError *error)
{
  GApplication *app = g_application_get_default ();
  g_autofree char *notification_id = NULL;
  g_autoptr (GPtrArray) snapshots = NULL;

  if (app != NULL &&
      g_application_get_is_registered (app) &&
      !g_application_get_is_remote (app))
    {
      notification_id = g_strdup_printf ("plugin-error:%s", path);

      if (error != NULL)
        {
          g_autoptr (GNotification) notification = NULL;
          g_autoptr (GIcon) icon = NULL;
          g_autofree char *title = NULL;

          // TRANSLATORS: %s is the plugin display name (e.g. "Network")
          title = g_strdup_printf (_("%s Plugin Error"), plugin_name);
          icon = g_themed_icon_new ("dialog-error-symbolic");

          notification = g_notification_new (title);
          g_notification_set_body (notification, error->message);
          g_notification_set_icon (notification, icon);
          g_notification_set_priority (notification, G_NOTIFICATION_PRIORITY_HIGH);
          g_application_send_notification (app, notification_id, notification);
        }
      else
        {
          g_application_withdraw_notification (app, notification_id);
        }
    }

  G_LOCK (plugin_errors);
  if (error_watchers != NULL && error_watchers->len > 0)
    {
      snapshots = g_ptr_array_new ();
      for (unsigned int i = 0; i < error_watchers->len; i++)
        {
          PluginErrorWatcher *watcher = g_ptr_array_index (error_watchers, i);

          g_ptr_array_add (snapshots, GUINT_TO_POINTER (watcher->id));
        }
    }
  G_UNLOCK (plugin_errors);

  if (snapshots == NULL)
    return;

  for (unsigned int i = 0; i < snapshots->len; i++)
    {
      unsigned int id = GPOINTER_TO_UINT (g_ptr_array_index (snapshots, i));
      ValentPluginErrorFunc func = NULL;
      gpointer user_data = NULL;

      G_LOCK (plugin_errors);
      if (error_watchers != NULL)
        {
          for (unsigned int j = 0; j < error_watchers->len; j++)
            {
              PluginErrorWatcher *watcher = g_ptr_array_index (error_watchers, j);

              if (watcher->id == id)
                {
                  func = watcher->func;
                  user_data = watcher->user_data;
                  break;
                }
            }
        }
      G_UNLOCK (plugin_errors);

      if (func != NULL)
        func (path, plugin_name, error, user_data);
    }
}

static gboolean
valent_extension_dispatch_idle (gpointer data)
{
  PluginErrorDispatch *dispatch = data;

  valent_extension_notify_error_ui (dispatch->path,
                                    dispatch->plugin_name,
                                    dispatch->error);

  return G_SOURCE_REMOVE;
}

static void
valent_extension_update_error_registry (ValentExtension   *extension,
                                        ValentPluginState  state,
                                        const GError      *error)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);
  const char *path = NULL;
  const char *plugin_name = NULL;
  gboolean changed = FALSE;

  if (priv->context == NULL)
    return;

  path = valent_context_get_path (priv->context);
  if (path == NULL)
    return;

  if (priv->plugin_info != NULL)
    plugin_name = peas_plugin_info_get_name (priv->plugin_info);
  if (plugin_name == NULL || *plugin_name == '\0')
    plugin_name = G_OBJECT_TYPE_NAME (extension);

  G_LOCK (plugin_errors);
  if (state == VALENT_PLUGIN_STATE_ERROR && error != NULL)
    {
      PluginErrorEntry *entry;

      if (plugin_errors == NULL)
        {
          plugin_errors = g_hash_table_new_full (g_str_hash,
                                                 g_str_equal,
                                                 NULL,
                                                 plugin_error_entry_free);
        }

      entry = g_new0 (PluginErrorEntry, 1);
      entry->path = g_strdup (path);
      entry->plugin_name = g_strdup (plugin_name);
      entry->error = g_error_copy (error);
      entry->owner = extension;
      g_hash_table_replace (plugin_errors, entry->path, entry);
      changed = TRUE;
    }
  else if (plugin_errors != NULL)
    {
      PluginErrorEntry *entry = g_hash_table_lookup (plugin_errors, path);

      if (entry != NULL && entry->owner == extension)
        {
          g_hash_table_remove (plugin_errors, path);
          changed = TRUE;
        }
    }
  G_UNLOCK (plugin_errors);

  if (!changed)
    return;

  {
    GMainContext *main_context = g_main_context_default ();
    gboolean acquired = FALSE;

    if (g_main_context_is_owner (main_context) ||
        (acquired = g_main_context_acquire (main_context)))
      {
        valent_extension_notify_error_ui (path,
                                          plugin_name,
                                          state == VALENT_PLUGIN_STATE_ERROR ? error : NULL);
        if (acquired)
          g_main_context_release (main_context);
      }
    else
      {
        PluginErrorDispatch *dispatch = g_new0 (PluginErrorDispatch, 1);

        dispatch->path = g_strdup (path);
        dispatch->plugin_name = g_strdup (plugin_name);
        dispatch->error = (state == VALENT_PLUGIN_STATE_ERROR && error != NULL)
          ? g_error_copy (error)
          : NULL;
        g_idle_add_full (G_PRIORITY_DEFAULT,
                         valent_extension_dispatch_idle,
                         dispatch,
                         plugin_error_dispatch_free);
      }
  }
}

static GParamSpec *properties[PROP_SETTINGS + 1] = { NULL, };


/*
 * GActionGroup
 */
static void
valent_extension_activate_action (GActionGroup *action_group,
                                  const char   *action_name,
                                  GVariant     *parameter)
{
  ValentExtension *self = VALENT_EXTENSION (action_group);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  GAction *action;

  if ((action = g_hash_table_lookup (priv->actions, action_name)) != NULL)
    g_action_activate (action, parameter);
}

static void
valent_extension_change_action_state (GActionGroup *action_group,
                                      const char   *action_name,
                                      GVariant     *value)
{
  ValentExtension *self = VALENT_EXTENSION (action_group);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  GAction *action;

  if ((action = g_hash_table_lookup (priv->actions, action_name)) != NULL)
    g_action_change_state (action, value);
}

static char **
valent_extension_list_actions (GActionGroup *action_group)
{
  ValentExtension *self = VALENT_EXTENSION (action_group);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  g_auto (GStrv) actions = NULL;
  GHashTableIter iter;
  gpointer key;
  unsigned int i = 0;

  actions = g_new0 (char *, g_hash_table_size (priv->actions) + 1);

  g_hash_table_iter_init (&iter, priv->actions);

  while (g_hash_table_iter_next (&iter, &key, NULL))
    actions[i++] = g_strdup (key);

  return g_steal_pointer (&actions);
}

static gboolean
valent_extension_query_action (GActionGroup        *action_group,
                               const char          *action_name,
                               gboolean            *enabled,
                               const GVariantType **parameter_type,
                               const GVariantType **state_type,
                               GVariant           **state_hint,
                               GVariant           **state)
{
  ValentExtension *self = VALENT_EXTENSION (action_group);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  GAction *action;

  if ((action = g_hash_table_lookup (priv->actions, action_name)) == NULL)
    return FALSE;

  if (enabled)
    *enabled = g_action_get_enabled (action);

  if (parameter_type)
    *parameter_type = g_action_get_parameter_type (action);

  if (state_type)
    *state_type = g_action_get_state_type (action);

  if (state_hint)
    *state_hint = g_action_get_state_hint (action);

  if (state)
    *state = g_action_get_state (action);

  return TRUE;
}

static void
g_action_group_iface_init (GActionGroupInterface *iface)
{
  iface->activate_action = valent_extension_activate_action;
  iface->change_action_state = valent_extension_change_action_state;
  iface->list_actions = valent_extension_list_actions;
  iface->query_action = valent_extension_query_action;
}

/*
 * GActionMap
 */
static void
on_action_enabled_changed (GAction      *action,
                           GParamSpec   *pspec,
                           GActionGroup *action_group)
{
  g_action_group_action_enabled_changed (action_group,
                                         g_action_get_name (action),
                                         g_action_get_enabled (action));
}

static void
on_action_state_changed (GAction      *action,
                         GParamSpec   *pspec,
                         GActionGroup *action_group)
{
  g_autoptr (GVariant) value = NULL;

  value = g_action_get_state (action);
  g_action_group_action_state_changed (action_group,
                                       g_action_get_name (action),
                                       value);
}

static void
valent_extension_disconnect_action (ValentExtension *self,
                                    GAction         *action)
{
  g_signal_handlers_disconnect_by_func (action, on_action_enabled_changed, self);
  g_signal_handlers_disconnect_by_func (action, on_action_state_changed, self);
}

static GAction *
valent_extension_lookup_action (GActionMap *action_map,
                                const char *action_name)
{
  ValentExtension *self = VALENT_EXTENSION (action_map);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  return g_hash_table_lookup (priv->actions, action_name);
}

static void
valent_extension_add_action (GActionMap *action_map,
                             GAction    *action)
{
  ValentExtension *self = VALENT_EXTENSION (action_map);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  const char *action_name;
  GAction *replacing;

  action_name = g_action_get_name (action);

  if ((replacing = g_hash_table_lookup (priv->actions, action_name)) == action)
    return;

  if (replacing != NULL)
    {
      g_action_group_action_removed (G_ACTION_GROUP (action_map), action_name);
      valent_extension_disconnect_action (self, replacing);
    }

  g_signal_connect_object (action,
                           "notify::enabled",
                           G_CALLBACK (on_action_enabled_changed),
                           self,
                           G_CONNECT_DEFAULT);

  if (g_action_get_state_type (action) != NULL)
    {
      g_signal_connect_object (action,
                               "notify::state",
                               G_CALLBACK (on_action_state_changed),
                               self,
                               G_CONNECT_DEFAULT);
    }

  g_hash_table_replace (priv->actions,
                        g_strdup (action_name),
                        g_object_ref (action));
  g_action_group_action_added (G_ACTION_GROUP (action_map), action_name);
}

static void
valent_extension_remove_action (GActionMap *action_map,
                                const char *action_name)
{
  ValentExtension *self = VALENT_EXTENSION (action_map);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  GAction *action;

  if ((action = g_hash_table_lookup (priv->actions, action_name)) != NULL)
    {
      g_action_group_action_removed (G_ACTION_GROUP (action_map), action_name);
      valent_extension_disconnect_action (self, action);
      g_hash_table_remove (priv->actions, action_name);
    }
}

static void
g_action_map_iface_init (GActionMapInterface *iface)
{
  iface->add_action = valent_extension_add_action;
  iface->lookup_action = valent_extension_lookup_action;
  iface->remove_action = valent_extension_remove_action;
}

/*
 * ValentObject
 */
static void
valent_extension_destroy (ValentObject *object)
{
  ValentExtension *self = VALENT_EXTENSION (object);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);
  GHashTableIter iter;
  const char *action_name;
  GAction *action;

  g_hash_table_iter_init (&iter, priv->actions);
  while (g_hash_table_iter_next (&iter, (void **)&action_name, (void **)&action))
    {
      g_action_group_action_removed (G_ACTION_GROUP (self), action_name);
      valent_extension_disconnect_action (self, action);
      g_hash_table_iter_remove (&iter);
    }

  valent_extension_plugin_state_changed (self, VALENT_PLUGIN_STATE_INACTIVE, NULL);

  VALENT_OBJECT_CLASS (valent_extension_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_extension_constructed (GObject *object)
{
  ValentExtension *self = VALENT_EXTENSION (object);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  G_OBJECT_CLASS (valent_extension_parent_class)->constructed (object);

  /* If this is an extension backed by a plugin, try to create
   * a settings object from the plugin info.
   */
  if (priv->plugin_info != NULL && priv->context != NULL)
    {
      GType type_base = g_type_parent (G_OBJECT_TYPE (self));
      const char *type_name = g_type_name (type_base);
      g_autofree char *key = NULL;

      if (g_str_has_prefix (type_name, "Valent"))
        key = g_strdup_printf ("X-%sSettings", &type_name[strlen ("Valent")]);
      else
        key = g_strdup_printf ("X-%sSettings", type_name);

      priv->settings = valent_context_get_plugin_settings (priv->context,
                                                           priv->plugin_info,
                                                           key);
    }

  /* If this is an extension with failable initialization, it is
   * expected to update the state with the result.
   */
  if (G_IS_INITABLE (object) || G_IS_ASYNC_INITABLE (object))
    priv->plugin_state = VALENT_PLUGIN_STATE_INACTIVE;
}
static void
valent_extension_finalize (GObject *object)
{
  ValentExtension *self = VALENT_EXTENSION (object);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  valent_extension_update_error_registry (self, VALENT_PLUGIN_STATE_INACTIVE, NULL);

  g_clear_error (&priv->plugin_error);
  g_clear_pointer (&priv->actions, g_hash_table_unref);
  g_clear_object (&priv->context);
  g_clear_object (&priv->plugin_info);
  g_clear_object (&priv->settings);

  G_OBJECT_CLASS (valent_extension_parent_class)->finalize (object);
}

static void
valent_extension_get_property (GObject    *object,
                               guint       prop_id,
                               GValue     *value,
                               GParamSpec *pspec)
{
  ValentExtension *self = VALENT_EXTENSION (object);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  switch ((ValentExtensionProperty)prop_id)
    {
    case PROP_CONTEXT:
      g_value_set_object (value, priv->context);
      break;

    case PROP_PLUGIN_INFO:
      g_value_set_object (value, priv->plugin_info);
      break;

    case PROP_PLUGIN_STATE:
      g_value_set_enum (value, priv->plugin_state);
      break;

    case PROP_SETTINGS:
      g_value_set_object (value, priv->settings);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
valent_extension_set_property (GObject      *object,
                               guint         prop_id,
                               const GValue *value,
                               GParamSpec   *pspec)
{
  ValentExtension *self = VALENT_EXTENSION (object);
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  switch ((ValentExtensionProperty)prop_id)
    {
    case PROP_CONTEXT:
      priv->context = g_value_dup_object (value);
      break;

    case PROP_PLUGIN_INFO:
      priv->plugin_info = g_value_dup_object (value);
      break;

    case PROP_PLUGIN_STATE:
    case PROP_SETTINGS:
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
valent_extension_class_init (ValentExtensionClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);

  object_class->constructed = valent_extension_constructed;
  object_class->finalize = valent_extension_finalize;
  object_class->get_property = valent_extension_get_property;
  object_class->set_property = valent_extension_set_property;

  vobject_class->destroy = valent_extension_destroy;

  /**
   * ValentExtension:context: (getter get_context)
   *
   * The [class@Valent.Device] this plugin is bound to.
   *
   * Since: 1.0
   */
  properties [PROP_CONTEXT] =
    g_param_spec_object ("context", NULL, NULL,
                         VALENT_TYPE_CONTEXT,
                         (G_PARAM_READWRITE |
                          G_PARAM_CONSTRUCT_ONLY |
                          G_PARAM_EXPLICIT_NOTIFY |
                          G_PARAM_STATIC_STRINGS));

  /**
   * ValentExtension:plugin-info:
   *
   * The [class@Peas.PluginInfo] describing this plugin.
   *
   * Since: 1.0
   */
  properties [PROP_PLUGIN_INFO] =
    g_param_spec_object ("plugin-info", NULL, NULL,
                         PEAS_TYPE_PLUGIN_INFO,
                         (G_PARAM_READWRITE |
                          G_PARAM_CONSTRUCT_ONLY |
                          G_PARAM_EXPLICIT_NOTIFY |
                          G_PARAM_STATIC_STRINGS));

  /**
   * ValentExtension:plugin-state:
   *
   * The [enum@Valent.PluginState] describing the state of the extension.
   *
   * Since: 1.0
   */
  properties [PROP_PLUGIN_STATE] =
    g_param_spec_enum ("plugin-state", NULL, NULL,
                       VALENT_TYPE_PLUGIN_STATE,
                       VALENT_PLUGIN_STATE_ACTIVE,
                       (G_PARAM_READABLE |
                        G_PARAM_EXPLICIT_NOTIFY |
                        G_PARAM_STATIC_STRINGS));

  /**
   * ValentExtension:settings: (getter get_settings)
   *
   * The [class@Gio.Settings] for this plugin.
   *
   * Since: 1.0
   */
  properties [PROP_SETTINGS] =
    g_param_spec_object ("settings", NULL, NULL,
                         G_TYPE_SETTINGS,
                         (G_PARAM_READABLE |
                          G_PARAM_EXPLICIT_NOTIFY |
                          G_PARAM_STATIC_STRINGS));

  g_object_class_install_properties (object_class, G_N_ELEMENTS (properties), properties);
}

static void
valent_extension_init (ValentExtension *self)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (self);

  priv->actions = g_hash_table_new_full (g_str_hash,
                                         g_str_equal,
                                         g_free,
                                         g_object_unref);
}

/**
 * valent_extension_get_context: (get-property context)
 * @extension: a `ValentExtension`
 *
 * Get the settings for this plugin.
 *
 * Returns: (transfer none) (nullable): a `ValentContext`
 *
 * Since: 1.0
 */
ValentContext *
valent_extension_get_context (ValentExtension *extension)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);

  g_return_val_if_fail (VALENT_IS_EXTENSION (extension), NULL);

  return priv->context;
}

/**
 * valent_extension_get_settings: (get-property settings)
 * @extension: a `ValentExtension`
 *
 * Get the settings for this plugin.
 *
 * Returns: (transfer none) (nullable): a `GSettings`
 *
 * Since: 1.0
 */
GSettings *
valent_extension_get_settings (ValentExtension *extension)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);

  g_return_val_if_fail (VALENT_IS_EXTENSION (extension), NULL);

  return priv->settings;
}

/**
 * valent_extension_plugin_state_check:
 * @extension: a `ValentExtension`
 * @error: (nullable): a `GError`
 *
 * Get the extension state, while propagating any errors that describe it.
 *
 * Returns: a `ValentPluginState`
 *
 * Since: 1.0
 */
ValentPluginState
valent_extension_plugin_state_check (ValentExtension  *extension,
                                     GError          **error)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);

  g_return_val_if_fail (VALENT_IS_EXTENSION (extension), VALENT_PLUGIN_STATE_INACTIVE);
  g_return_val_if_fail (error == NULL || *error == NULL, VALENT_PLUGIN_STATE_INACTIVE);

  if (priv->plugin_error != NULL && error != NULL)
    *error = g_error_copy (priv->plugin_error);

  return priv->plugin_state;
}

/**
 * valent_extension_plugin_state_changed:
 * @extension: a `ValentExtension`
 * @state: a `ValentPluginState`
 * @error: (nullable): a `GError`
 *
 * Emits [signal@GObject.Object::notify] for
 * [property@Valent.Extension:plugin-state].
 *
 * Implementations should call this method to inform the managing object of
 * changes to the state of the extension, especially unrecoverable errors.
 *
 * Since: 1.0
 */
void
valent_extension_plugin_state_changed (ValentExtension   *extension,
                                       ValentPluginState  state,
                                       const GError      *error)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);

  g_return_if_fail (VALENT_IS_EXTENSION (extension));
  g_return_if_fail (state != VALENT_PLUGIN_STATE_ERROR || error != NULL);

  g_clear_error (&priv->plugin_error);
  if (state == VALENT_PLUGIN_STATE_ERROR && error != NULL)
    priv->plugin_error = g_error_copy (error);

  if (priv->plugin_state != state || priv->plugin_error != NULL)
    {
      priv->plugin_state = state;
      valent_extension_update_error_registry (extension, state, error);
      g_object_notify_by_pspec (G_OBJECT (extension),
                                properties[PROP_PLUGIN_STATE]);
    }
  else
    {
      valent_extension_update_error_registry (extension, state, error);
    }
}

/**
 * valent_extension_lookup_error:
 * @context: a `ValentContext`
 * @error: (out) (optional) (nullable): a location to return a `GError`
 *
 * Check whether an active [class@Valent.Extension] bound to @context is
 * currently in `VALENT_PLUGIN_STATE_ERROR`.
 *
 * Returns: %TRUE if an active error was found, %FALSE otherwise
 *
 * Since: 1.0
 */
gboolean
valent_extension_lookup_error (ValentContext  *context,
                               GError        **error)
{
  const char *path = NULL;
  PluginErrorEntry *entry = NULL;
  gboolean ret = FALSE;

  g_return_val_if_fail (VALENT_IS_CONTEXT (context), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  path = valent_context_get_path (context);
  if (path == NULL)
    return FALSE;

  G_LOCK (plugin_errors);
  if (plugin_errors != NULL)
    entry = g_hash_table_lookup (plugin_errors, path);
  if (entry != NULL && entry->error != NULL)
    {
      if (error != NULL)
        *error = g_error_copy (entry->error);
      ret = TRUE;
    }
  G_UNLOCK (plugin_errors);

  return ret;
}

/**
 * valent_extension_watch_errors: (skip)
 * @func: callback invoked on plugin error state changes
 * @user_data: user data passed to @func
 * @destroy_notify: (nullable): destroy notify for @user_data
 *
 * Register a callback to be notified when any [class@Valent.Extension] enters
 * or clears `VALENT_PLUGIN_STATE_ERROR`.
 *
 * Returns: a watch identifier to pass to [func@Valent.Extension.unwatch_errors]
 *
 * Since: 1.0
 */
unsigned int
valent_extension_watch_errors (ValentPluginErrorFunc func,
                               gpointer              user_data,
                               GDestroyNotify        destroy_notify)
{
  PluginErrorWatcher *watcher;
  unsigned int id;

  g_return_val_if_fail (func != NULL, 0);

  G_LOCK (plugin_errors);
  if (error_watchers == NULL)
    error_watchers = g_ptr_array_new_with_free_func (plugin_error_watcher_free);

  id = next_watch_id++;
  watcher = g_new0 (PluginErrorWatcher, 1);
  watcher->id = id;
  watcher->func = func;
  watcher->user_data = user_data;
  watcher->destroy_notify = destroy_notify;
  g_ptr_array_add (error_watchers, watcher);
  G_UNLOCK (plugin_errors);

  return id;
}

/**
 * valent_extension_unwatch_errors: (skip)
 * @watch_id: an identifier returned by [func@Valent.Extension.watch_errors]
 *
 * Unregister a watch registered with [func@Valent.Extension.watch_errors].
 *
 * Since: 1.0
 */
void
valent_extension_unwatch_errors (unsigned int watch_id)
{
  if (watch_id == 0)
    return;

  G_LOCK (plugin_errors);
  if (error_watchers != NULL)
    {
      for (unsigned int i = 0; i < error_watchers->len; i++)
        {
          PluginErrorWatcher *watcher = g_ptr_array_index (error_watchers, i);

          if (watcher->id == watch_id)
            {
              g_ptr_array_remove_index (error_watchers, i);
              break;
            }
        }
    }
  G_UNLOCK (plugin_errors);
}

/**
 * valent_extension_toggle_actions:
 * @extension: a `ValentExtension`
 * @enabled: boolean
 *
 * Enable or disable all actions.
 *
 * Set the [property@Gio.Action:enabled] property of the actions for @extension to
 * @enabled.
 *
 * Since: 1.0
 */
void
valent_extension_toggle_actions (ValentExtension *extension,
                                 gboolean         enabled)
{
  ValentExtensionPrivate *priv = valent_extension_get_instance_private (extension);
  GHashTableIter iter;
  GSimpleAction *action;

  g_return_if_fail (VALENT_IS_EXTENSION (extension));

  g_hash_table_iter_init (&iter, priv->actions);

  while (g_hash_table_iter_next (&iter, NULL, (void **)&action))
    g_simple_action_set_enabled (action, enabled);
}

