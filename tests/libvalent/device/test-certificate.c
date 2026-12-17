// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#include <time.h>

#include <gnutls/gnutls.h>
#include <gnutls/crypto.h>
#include <gnutls/x509.h>

#include <valent.h>
#include <libvalent-test.h>


static void
new_certificate_cb (GObject          *object,
                    GAsyncResult     *result,
                    GTlsCertificate **certificate)
{
  GError *error = NULL;

  if (certificate != NULL)
    *certificate = valent_certificate_new_finish (result, &error);

  g_assert_no_error (error);
}

static void
test_certificate_new (void)
{
  g_autoptr (GTlsCertificate) generated = NULL;
  g_autoptr (GTlsCertificate) loaded = NULL;
  g_autoptr (GTlsCertificate) memory = NULL;
  g_autofree char *path = NULL;
  g_autoptr (GFile) cert = NULL;
  g_autoptr (GFile) privkey = NULL;

  path = g_dir_make_tmp ("XXXXXX.valent", NULL);
  cert = g_file_new_build_filename (path, "certificate.pem", NULL);
  privkey = g_file_new_build_filename (path, "private.pem", NULL);

  g_assert_false (g_file_query_exists (cert, NULL));
  g_assert_false (g_file_query_exists (privkey, NULL));

  VALENT_TEST_CHECK ("A certificate can be generated for a path");
  valent_certificate_new (path,
                          NULL,
                          (GAsyncReadyCallback)new_certificate_cb,
                          &generated);
  valent_test_await_pointer (&generated);
  g_assert_true (G_IS_TLS_CERTIFICATE (generated));
  g_assert_true (g_file_query_exists (cert, NULL));
  g_assert_true (g_file_query_exists (privkey, NULL));

  VALENT_TEST_CHECK ("A certificate can be loaded from a path");
  valent_certificate_new (path,
                          NULL,
                          (GAsyncReadyCallback)new_certificate_cb,
                          &loaded);
  valent_test_await_pointer (&loaded);
  g_assert_true (G_IS_TLS_CERTIFICATE (loaded));
  g_assert_true (g_tls_certificate_is_same (loaded, generated));

  VALENT_TEST_CHECK ("A certificate can be generated in-memory");
  valent_certificate_new (NULL,
                          NULL,
                          (GAsyncReadyCallback)new_certificate_cb,
                          &memory);
  valent_test_await_pointer (&memory);
  g_assert_true (G_IS_TLS_CERTIFICATE (memory));
}

static void
test_certificate_properties (void)
{
  g_autoptr (GTlsCertificate) certificate = NULL;
  const char *common_name = NULL;
  GByteArray *public_key = NULL;

  certificate = valent_certificate_new_sync (NULL, NULL);
  g_assert_true (G_IS_TLS_CERTIFICATE (certificate));

  common_name = valent_certificate_get_common_name (certificate);
  g_assert_true (common_name != NULL && *common_name != '\0');

  public_key = valent_certificate_get_public_key (certificate);
  g_assert_true (public_key != NULL);
  g_assert_cmpuint (public_key->len, >, 0);

  g_clear_object (&certificate);
}

static void
write_expired_certificate (const char *path,
                           const char *common_name)
{
  gnutls_x509_crt_t crt = NULL;
  gnutls_x509_privkey_t privkey = NULL;
  gnutls_datum_t crt_out = { 0, };
  gnutls_datum_t privkey_out = { 0, };
  g_autofree char *dn = NULL;
  g_autofree char *cert_path = NULL;
  g_autofree char *key_path = NULL;
  unsigned char serial[20] = { 1, };
  time_t now = time (NULL);
  int rc;

  rc = gnutls_x509_privkey_init (&privkey);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_privkey_generate (privkey,
                                     GNUTLS_PK_ECDSA,
                                     GNUTLS_CURVE_TO_BITS (GNUTLS_ECC_CURVE_SECP256R1),
                                     0);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_privkey_export2 (privkey, GNUTLS_X509_FMT_PEM, &privkey_out);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  rc = gnutls_x509_crt_init (&crt);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_key (crt, privkey);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_version (crt, 3);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_activation_time (crt, now - 7200);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_expiration_time (crt, now - 3600);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_set_serial (crt, serial, sizeof (serial));
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  dn = g_strdup_printf ("O=Valent,OU=Valent,CN=%s", common_name);
  rc = gnutls_x509_crt_set_dn (crt, dn, NULL);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_sign2 (crt, crt, privkey, GNUTLS_DIG_SHA512, 0);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);
  rc = gnutls_x509_crt_export2 (crt, GNUTLS_X509_FMT_PEM, &crt_out);
  g_assert_cmpint (rc, ==, GNUTLS_E_SUCCESS);

  cert_path = g_build_filename (path, "certificate.pem", NULL);
  key_path = g_build_filename (path, "private.pem", NULL);
  g_assert_true (g_file_set_contents (cert_path, (const char *)crt_out.data, crt_out.size, NULL));
  g_assert_true (g_file_set_contents (key_path, (const char *)privkey_out.data, privkey_out.size, NULL));

  gnutls_x509_crt_deinit (crt);
  gnutls_x509_privkey_deinit (privkey);
  gnutls_free (crt_out.data);
  gnutls_free (privkey_out.data);
}

static void
test_certificate_expired (void)
{
  g_autofree char *path = NULL;
  g_autofree char *cn = NULL;
  g_autofree char *cert_path = NULL;
  g_autofree char *key_path = NULL;
  g_autoptr (GTlsCertificate) expired = NULL;
  g_autoptr (GTlsCertificate) regenerated = NULL;
  g_autoptr (GTlsCertificate) reloaded = NULL;
  g_autoptr (GError) error = NULL;

  path = g_dir_make_tmp ("XXXXXX.valent", NULL);
  cn = valent_device_generate_id ();
  write_expired_certificate (path, cn);

  cert_path = g_build_filename (path, "certificate.pem", NULL);
  key_path = g_build_filename (path, "private.pem", NULL);
  expired = g_tls_certificate_new_from_files (cert_path, key_path, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (g_tls_certificate_verify (expired, NULL, expired) & G_TLS_CERTIFICATE_EXPIRED, !=, 0);

  VALENT_TEST_CHECK ("Expired local certificates are regenerated with the same ID");
  regenerated = valent_certificate_new_sync (path, &error);
  g_assert_no_error (error);
  g_assert_true (G_IS_TLS_CERTIFICATE (regenerated));
  g_assert_false (g_tls_certificate_is_same (regenerated, expired));
  g_assert_cmpuint (g_tls_certificate_verify (regenerated, NULL, regenerated), ==, G_TLS_CERTIFICATE_NO_FLAGS);
  g_assert_cmpstr (valent_certificate_get_common_name (regenerated), ==, cn);

  VALENT_TEST_CHECK ("Regenerated certificates are persisted to disk");
  reloaded = valent_certificate_new_sync (path, &error);
  g_assert_no_error (error);
  g_assert_true (g_tls_certificate_is_same (reloaded, regenerated));
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_test_add_func ("/libvalent/device/certificate/new",
                   test_certificate_new);
  g_test_add_func ("/libvalent/device/certificate/properties",
                   test_certificate_properties);
  g_test_add_func ("/libvalent/device/certificate/expired",
                   test_certificate_expired);

  return g_test_run ();
}
