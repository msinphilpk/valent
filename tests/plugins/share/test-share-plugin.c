// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#include <locale.h>

#include <gio/gio.h>
#include <libportal/portal.h>
#include <valent.h>
#include <libvalent-test.h>


static const char * const test_files[] = {
    "resource:///tests/image.png",
    "resource:///tests/contact.vcf",
    "resource:///tests/contact2.vcf",
    "resource:///tests/contact3.vcf",
};

static const char * const test_uris[] = {
  "mailto:contact@andyholmes.ca",
  "tel:5552368",
  "https://gnome.org",
  "resource:///tests/image.png",
  "resource:///tests/contact.vcf",
  "resource:///tests/contact2.vcf",
  "resource:///tests/contact3.vcf",
};
static size_t n_test_uris = G_N_ELEMENTS (test_uris);


static void
test_share_plugin_basic (ValentTestFixture *fixture,
                         gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);

  VALENT_TEST_CHECK ("Plugin has expected actions");
  g_assert_true (g_action_group_has_action (actions, "share.accept"));
  g_assert_true (g_action_group_has_action (actions, "share.cancel"));
  g_assert_true (g_action_group_has_action (actions, "share.open"));
  g_assert_true (g_action_group_has_action (actions, "share.reject"));
  g_assert_true (g_action_group_has_action (actions, "share.text"));
  g_assert_true (g_action_group_has_action (actions, "share.uri"));
  g_assert_true (g_action_group_has_action (actions, "share.uris"));
  g_assert_true (g_action_group_has_action (actions, "share.view"));

  valent_test_fixture_connect (fixture);

  VALENT_TEST_CHECK ("Plugin actions are enabled when connected");
  g_assert_true (g_action_group_get_action_enabled (actions, "share.accept"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.cancel"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.open"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.reject"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.text"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.uri"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.uris"));
  g_assert_true (g_action_group_get_action_enabled (actions, "share.view"));
}

static void
upload_done_cb (GObject      *source,
                GAsyncResult *result,
                gpointer      user_data)
{
  gboolean *done = user_data;
  g_autoptr (GError) error = NULL;

  *done = valent_test_upload_finish (VALENT_CHANNEL (source), result, &error);
  g_assert_no_error (error);
}

static void
upload_and_accept (ValentTestFixture *fixture,
                   JsonNode          *packet,
                   GFile             *file)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  gboolean done = FALSE;

  valent_test_upload (fixture->endpoint,
                      packet,
                      file,
                      NULL,
                      upload_done_cb,
                      &done);
  valent_test_await_timeout (50);
  g_action_group_activate_action (actions, "share.accept", g_variant_new_string (""));
  valent_test_await_boolean (&done);
}

static void
test_share_plugin_handle_request (ValentTestFixture *fixture,
                                  gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (GFile) file = NULL;
  JsonNode *packet;

  valent_test_fixture_connect (fixture);
  file = g_file_new_for_uri ("resource:///tests/image.png");

  VALENT_TEST_CHECK ("Plugin requires confirmation and handles receiving a file");
  packet = valent_test_fixture_lookup_packet (fixture, "share-file");
  upload_and_accept (fixture, packet, file);

  VALENT_TEST_CHECK ("Plugin handles receiving a file (legacy)");
  packet = valent_test_fixture_lookup_packet (fixture, "share-file-legacy");
  upload_and_accept (fixture, packet, file);

  VALENT_TEST_CHECK ("Plugin handles receiving text");
  packet = valent_test_fixture_lookup_packet (fixture, "share-text");
  valent_test_fixture_handle_packet (fixture, packet);

  if (xdp_portal_running_under_sandbox ())
    {
      g_test_skip ("TODO: skipping tests that launch URLs in Flatpak");
      return;
    }

  VALENT_TEST_CHECK ("Plugin handles receiving a file, then opening it");
  packet = valent_test_fixture_lookup_packet (fixture, "share-file-open");
  upload_and_accept (fixture, packet, file);

  VALENT_TEST_CHECK ("Plugin handles receiving a URL, then opening it");
  packet = valent_test_fixture_lookup_packet (fixture, "share-url");
  valent_test_fixture_handle_packet (fixture, packet);
  valent_test_await_pending ();
  g_action_group_activate_action (actions, "share.accept", g_variant_new_string (""));
  valent_test_await_pending ();
}

static void
test_share_plugin_security (ValentTestFixture *fixture,
                            gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (GFile) file = NULL;
  g_autoptr (GFile) rejected_dest = NULL;
  g_autoptr (GFile) traversal_dest = NULL;
  g_autoptr (JsonNode) reject_packet = NULL;
  g_autoptr (JsonNode) traversal_packet = NULL;
  JsonObject *payload_info = NULL;
  const char *downloads_path = NULL;
  JsonNode *packet;

  valent_test_fixture_connect (fixture);
  file = g_file_new_for_uri ("resource:///tests/image.png");
  g_settings_reset (fixture->settings, "download-folder");
  downloads_path = valent_get_user_directory (G_USER_DIRECTORY_DOWNLOAD);

  VALENT_TEST_CHECK ("Plugin does not download rejected files");
  packet = valent_test_fixture_lookup_packet (fixture, "share-file-legacy");
  reject_packet = json_node_copy (packet);
  payload_info = json_object_new ();
  json_object_set_int_member (payload_info, "port", 1739);
  valent_packet_set_payload_full (reject_packet, payload_info, 882);

  valent_test_fixture_handle_packet (fixture, reject_packet);
  valent_test_await_pending ();
  g_action_group_activate_action (actions, "share.reject", g_variant_new_string (""));
  valent_test_await_pending ();
  rejected_dest = valent_get_user_file (downloads_path, "image.png", FALSE);
  g_assert_false (g_file_query_exists (rejected_dest, NULL));

  VALENT_TEST_CHECK ("Plugin rejects unsupported incoming URL schemes");
  {
    static const char * const blocked_urls[] = {
      "file:///etc/passwd",
      "javascript:alert(1)",
      "data:text/html,hi",
      "mailto:test@example.com",
      "tel:5551234",
      "ftp://example.com/file",
    };

    for (size_t i = 0; i < G_N_ELEMENTS (blocked_urls); i++)
      {
        g_autoptr (JsonBuilder) builder = NULL;
        g_autoptr (JsonNode) blocked_packet = NULL;

        valent_packet_init (&builder, "kdeconnect.share.request");
        json_builder_set_member_name (builder, "url");
        json_builder_add_string_value (builder, blocked_urls[i]);
        blocked_packet = valent_packet_end (&builder);
        valent_test_fixture_handle_packet (fixture, blocked_packet);
      }
    valent_test_await_pending ();
  }

  VALENT_TEST_CHECK ("Plugin sanitizes path-traversal filenames");
  packet = valent_test_fixture_lookup_packet (fixture, "share-file-legacy");
  traversal_packet = json_node_copy (packet);
  json_object_set_string_member (valent_packet_get_body (traversal_packet),
                                 "filename",
                                 "../../escaped.png");
  upload_and_accept (fixture, traversal_packet, file);
  traversal_dest = valent_get_user_file (downloads_path, "escaped.png", FALSE);
  for (unsigned int attempts = 0;
       !g_file_query_exists (traversal_dest, NULL) && attempts < 100;
       attempts++)
    valent_test_await_timeout (20);
  g_assert_true (g_file_query_exists (traversal_dest, NULL));

  VALENT_TEST_CHECK ("Plugin rate-limits incoming share requests");
  packet = valent_test_fixture_lookup_packet (fixture, "share-url");
  for (unsigned int i = 0; i < 8; i++)
    valent_test_fixture_handle_packet (fixture, packet);
  valent_test_await_pending ();
  for (unsigned int i = 0; i < 5; i++)
    g_action_group_activate_action (actions, "share.reject", g_variant_new_string (""));

  valent_test_fixture_handle_packet (fixture, reject_packet);
  valent_test_await_pending ();
  g_action_group_activate_action (actions, "share.accept", g_variant_new_string (""));
  valent_test_await_pending ();
  g_assert_false (g_file_query_exists (rejected_dest, NULL));
}

static void
test_share_plugin_open (ValentTestFixture *fixture,
                        gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (GFile) file = NULL;
  g_autoptr (GFileInfo) info = NULL;
  goffset size = 0;
  JsonNode *packet;
  GError *error = NULL;

  valent_test_fixture_connect (fixture);

  g_assert_true (g_action_group_get_action_enabled (actions, "share.open"));

  VALENT_TEST_CHECK ("Plugin action `share.open` rejects invalid URIs");
  if (g_test_subprocess ())
    {
      g_action_group_activate_action (actions,
                                      "share.open",
                                      g_variant_new_string ("Bogus URI"));
      return;
    }
  g_test_trap_subprocess (NULL, 0, 0);
  g_test_trap_assert_failed ();

  VALENT_TEST_CHECK ("Plugin action `share.open` sends a request to open a URI");
  g_action_group_activate_action (actions,
                                  "share.open",
                                  g_variant_new_string ("tel:5552368"));

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "url", ==, "tel:5552368");
  json_node_unref (packet);

  VALENT_TEST_CHECK ("Plugin action `share.open` sends a request to open a file");
  file = g_file_new_for_uri (test_files[0]);
  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NONE,
                            NULL,
                            &error);
  g_assert_no_error (error);
  size = g_file_info_get_size (info);

  g_action_group_activate_action (actions,
                                  "share.open",
                                  g_variant_new_string (test_files[0]));

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "filename", ==, "image.png");
  v_assert_packet_cmpint (packet, "creationTime", >=, 0);
  v_assert_packet_cmpint (packet, "lastModified", >=, 0);
  v_assert_packet_true (packet, "open");
  g_assert_cmpint (valent_packet_get_payload_size (packet), ==, size);

  valent_test_fixture_download (fixture, packet, &error);
  g_assert_no_error (error);

  json_node_unref (packet);
}

static void
test_share_plugin_text (ValentTestFixture *fixture,
                        gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autofree char *text = NULL;
  JsonNode *packet;

  valent_test_fixture_connect (fixture);

  g_assert_true (g_action_group_get_action_enabled (actions, "share.text"));

  VALENT_TEST_CHECK ("Plugin action `share.text` sends a request to share text");
  text = g_uuid_string_random ();
  g_action_group_activate_action (actions,
                                  "share.text",
                                  g_variant_new_string (text));

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "text", ==, text);
  json_node_unref (packet);
}

static gboolean
download_dir_has_text_file (GFile *dir)
{
  g_autoptr (GFileEnumerator) iter = NULL;
  GFileInfo *info = NULL;

  iter = g_file_enumerate_children (dir,
                                    G_FILE_ATTRIBUTE_STANDARD_NAME,
                                    G_FILE_QUERY_INFO_NONE,
                                    NULL,
                                    NULL);
  if (iter == NULL)
    return FALSE;

  while (g_file_enumerator_iterate (iter, &info, NULL, NULL, NULL) && info)
    {
      if (g_str_has_suffix (g_file_info_get_name (info), ".txt"))
        return TRUE;
    }

  return FALSE;
}

static void
test_share_plugin_save (ValentTestFixture *fixture,
                        gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (GFile) dir = NULL;
  g_autofree char *text = NULL;
  unsigned int attempts = 0;

  valent_test_fixture_connect (fixture);
  dir = g_file_new_for_path (valent_get_user_directory (G_USER_DIRECTORY_DOWNLOAD));
  g_file_make_directory_with_parents (dir, NULL, NULL);

  VALENT_TEST_CHECK ("Plugin action `share.save` saves text to a file");
  g_assert_true (g_action_group_has_action (actions, "share.save"));
  text = g_uuid_string_random ();
  g_action_group_activate_action (actions,
                                  "share.save",
                                  g_variant_new_string (text));

  while (!download_dir_has_text_file (dir) && attempts++ < 100)
    valent_test_await_timeout (50);

  g_assert_true (download_dir_has_text_file (dir));

  /* Allow the completion callback to run, which previously aborted */
  valent_test_await_timeout (100);
}

static void
test_share_plugin_uri (ValentTestFixture *fixture,
                       gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  g_autoptr (GFile) file = NULL;
  g_autoptr (GFileInfo) info = NULL;
  goffset size = 0;
  JsonNode *packet;
  GError *error = NULL;

  valent_test_fixture_connect (fixture);

  g_assert_true (g_action_group_get_action_enabled (actions, "share.uri"));

  VALENT_TEST_CHECK ("Plugin action `share.uri` rejects invalid URIs");
  if (g_test_subprocess ())
    {
      g_action_group_activate_action (actions,
                                      "share.uri",
                                      g_variant_new_string ("Bogus URI"));
      return;
    }
  g_test_trap_subprocess (NULL, 0, 0);
  g_test_trap_assert_failed ();

  VALENT_TEST_CHECK ("Plugin action `share.uri` sends a request to share a URI");
  g_action_group_activate_action (actions,
                                  "share.uri",
                                  g_variant_new_string ("https://gnome.org"));

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "url", ==, "https://gnome.org");
  json_node_unref (packet);

  VALENT_TEST_CHECK ("Plugin action `share.uri` converts file URIs to uploads");
  file = g_file_new_for_uri (test_files[0]);
  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NONE,
                            NULL,
                            &error);
  g_assert_no_error (error);
  size = g_file_info_get_size (info);

  g_action_group_activate_action (actions,
                                  "share.uri",
                                  g_variant_new_string (test_files[0]));

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request.update");
  v_assert_packet_cmpint (packet, "numberOfFiles", ==, 1);
  v_assert_packet_cmpint (packet, "totalPayloadSize", ==, size);
  json_node_unref (packet);

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "filename", ==, "image.png");
  v_assert_packet_cmpint (packet, "creationTime", >=, 0);
  v_assert_packet_cmpint (packet, "lastModified", >=, 0);
  g_assert_cmpint (valent_packet_get_payload_size (packet), ==, size);

  valent_test_fixture_download (fixture, packet, &error);
  g_assert_no_error (error);

  json_node_unref (packet);
}

static void
test_share_plugin_uris (ValentTestFixture *fixture,
                        gconstpointer      user_data)
{
  GActionGroup *actions = G_ACTION_GROUP (fixture->device);
  JsonNode *packet;
  GError *error = NULL;

  valent_test_fixture_connect (fixture);

  g_assert_true (g_action_group_get_action_enabled (actions, "share.uris"));

  VALENT_TEST_CHECK ("Plugin action `share.uris` sends multiple requests");
  g_action_group_activate_action (actions,
                                  "share.uris",
                                  g_variant_new_strv (test_uris, n_test_uris));

  VALENT_TEST_CHECK ("Plugin action `share.uris` requests to share URIs as URLs");
  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "url", ==, "mailto:contact@andyholmes.ca");
  json_node_unref (packet);

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "url", ==, "tel:5552368");
  json_node_unref (packet);

  packet = valent_test_fixture_expect_packet (fixture);
  v_assert_packet_type (packet, "kdeconnect.share.request");
  v_assert_packet_cmpstr (packet, "url", ==, "https://gnome.org");
  json_node_unref (packet);

  /* Expect File URIs to be converted to uploads */
  VALENT_TEST_CHECK ("Plugin action `share.uris` converts file URIs to uploads");
  for (unsigned int i = 0; i < 4; i++)
    {
      packet = valent_test_fixture_expect_packet (fixture);

      while (g_str_equal ("kdeconnect.share.request.update",
                          valent_packet_get_type (packet)))
        {
          v_assert_packet_field (packet, "numberOfFiles");
          v_assert_packet_field (packet, "totalPayloadSize");
          json_node_unref (packet);

          packet = valent_test_fixture_expect_packet (fixture);
        }

      v_assert_packet_type (packet, "kdeconnect.share.request");
      v_assert_packet_field (packet, "filename");
      v_assert_packet_field (packet, "creationTime");
      v_assert_packet_field (packet, "lastModified");
      v_assert_packet_field (packet, "numberOfFiles");
      v_assert_packet_field (packet, "totalPayloadSize");

      valent_test_fixture_download (fixture, packet, &error);
      g_assert_no_error (error);
      json_node_unref (packet);
    }
}

static const char *schemas[] = {
  "/tests/kdeconnect.share.request.json",
  "/tests/kdeconnect.share.request.update.json",
};

static void
test_share_plugin_fuzz (ValentTestFixture *fixture,
                        gconstpointer      user_data)

{
  valent_test_fixture_connect (fixture);
  g_test_log_set_fatal_handler (valent_test_mute_fuzzing, NULL);

  for (size_t s = 0; s < G_N_ELEMENTS (schemas); s++)
    valent_test_fixture_schema_fuzz (fixture, schemas[s]);
}

int
main (int   argc,
      char *argv[])
{
  const char *path = "plugin-share.json";

  valent_test_init (&argc, &argv, NULL);

  g_test_add ("/plugins/share/basic",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_basic,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/handle-request",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_handle_request,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/security",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_security,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/open",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_open,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/text",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_text,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/save",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_save,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/uri",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_uri,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/uris",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_uris,
              valent_test_fixture_clear);

  g_test_add ("/plugins/share/fuzz",
              ValentTestFixture, path,
              valent_test_fixture_init,
              test_share_plugin_fuzz,
              valent_test_fixture_clear);

  return g_test_run ();
}
