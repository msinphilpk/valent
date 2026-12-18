// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#include <gio/gio.h>
#include <valent.h>
#include <libvalent-test.h>

static void
test_application_plugin (void)
{
  GApplication *application = NULL;
  GObject *extension = NULL;
  PeasEngine *engine;
  PeasPluginInfo *plugin_info;
  g_autoptr (ValentContext) context = NULL;

  engine = valent_get_plugin_engine ();
  plugin_info = peas_engine_get_plugin_info (engine, "mock");
  context = valent_context_new (NULL, "plugin", "mock");

  VALENT_TEST_CHECK ("Application can be constructed");
  application = g_application_new ("io.github.msinphilpk.ValentMS.Tests",
                                   G_APPLICATION_DEFAULT_FLAGS);

  VALENT_TEST_CHECK ("Application plugin can be constructed");
  extension = peas_engine_create_extension (engine,
                                            plugin_info,
                                            VALENT_TYPE_APPLICATION_PLUGIN,
                                            "iri",     "urn:valent:application:mock",
                                            // FIXME: root source
                                            "parent",  NULL,
                                            "context", context,
                                            NULL);

  v_await_finalize_object (extension);
  v_await_finalize_object (valent_device_manager_get_default ());
  v_await_finalize_object (application);
}

typedef struct
{
  char     *path;
  char     *message;
  gboolean  cleared;
} ErrorWatchState;

static void
on_extension_error (const char   *path,
                      const char   *plugin_name,
                      const GError *error,
                      gpointer      user_data)
{
  ErrorWatchState *state = user_data;

  g_free (state->path);
  state->path = g_strdup (path);

  if (error != NULL)
    {
      g_free (state->message);
      state->message = g_strdup (error->message);
    }
  else
    {
      state->cleared = TRUE;
    }
}

static void
test_extension_error (void)
{
  g_autoptr (ValentContext) context = NULL;
  g_autoptr (GError) fatal = NULL;
  g_autoptr (GError) looked_up = NULL;
  GObject *extension = NULL;
  PeasEngine *engine;
  PeasPluginInfo *plugin_info;
  ErrorWatchState watch = { 0, };
  unsigned int watch_id;

  engine = valent_get_plugin_engine ();
  plugin_info = peas_engine_get_plugin_info (engine, "mock");
  context = valent_context_new (NULL, "plugin", "mock-error-test");

  extension = peas_engine_create_extension (engine,
                                            plugin_info,
                                            VALENT_TYPE_APPLICATION_PLUGIN,
                                            "iri",     "urn:valent:application:mock",
                                            "parent",  NULL,
                                            "context", context,
                                            NULL);

  watch_id = valent_extension_watch_errors (on_extension_error, &watch, NULL);

  fatal = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "Fatal failure");
  valent_extension_plugin_state_changed (VALENT_EXTENSION (extension),
                                         VALENT_PLUGIN_STATE_ERROR,
                                         fatal);

  g_assert_cmpstr (watch.path, ==, valent_context_get_path (context));
  g_assert_cmpstr (watch.message, ==, "Fatal failure");
  g_assert_true (valent_extension_lookup_error (context, &looked_up));
  g_assert_error (looked_up, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_clear_error (&looked_up);

  valent_extension_plugin_state_changed (VALENT_EXTENSION (extension),
                                         VALENT_PLUGIN_STATE_ACTIVE,
                                         NULL);
  g_assert_true (watch.cleared);
  g_assert_false (valent_extension_lookup_error (context, &looked_up));
  g_assert_no_error (looked_up);

  valent_extension_unwatch_errors (watch_id);
  g_free (watch.path);
  g_free (watch.message);

  v_await_finalize_object (extension);
  v_await_finalize_object (valent_device_manager_get_default ());
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_test_add_func ("/libvalent/core/application-plugin",
                   test_application_plugin);
  g_test_add_func ("/libvalent/core/extension-error",
                   test_extension_error);

  return g_test_run ();
}

