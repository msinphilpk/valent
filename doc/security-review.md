<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# Security Review: LAN Handshake, Pairing, and Share

Summary of the Phase 2 security audit covering the code on `main` (sessions
8–10, reviewed on `c97a9831`, with follow-up fixes landed in `49d22ae7`). This
records what the current code enforces, the fuzzing and sandbox controls in
place, and residual risks to keep in mind before `1.0.0`.

## Scope

* `src/plugins/lan/valent-lan-utils.c` — TLS handshake, SNI, certificate
  validation, and pinning
* `src/libvalent/device/valent-device.c` — device ID/name handling, channel
  pinning verification, and pairing state machine
* `src/plugins/share/valent-share-plugin.c` — incoming file, `open: true`,
  text, and URL handling
* `build-aux/flatpak/io.github.msinphilpk.ValentMS.json` — default Flatpak
  sandbox permissions

## Controls Verified

### 1. LAN TLS handshake and certificate pinning

* **Mandatory mutual authentication:** server connections set
  `authentication-mode` to `G_TLS_AUTHENTICATION_REQUIRED`.
* **Post-handshake verification:** `valent_lan_connection_accept_certificate_cb()`
  returns `TRUE` so GLib does not skip trust-on-first-use (TOFU) self-signed
  certificates; all validation happens immediately after the handshake in
  `valent_lan_verify_peer_certificate()`.
* **Device ID and SNI checks:**
  * The peer certificate common name (`CN`) must pass
    `valent_device_validate_id()` (`[A-Za-z0-9_-]{32,38}`) before it is used
    to build any configuration path.
  * When an expected peer `device_id` is supplied, `CN` must match it exactly.
  * Client handshakes set TLS SNI (`server-identity`) when the expected device
    ID contains only DNS-safe characters (`[A-Za-z0-9-]`); legacy IDs with
    underscores are skipped because GnuTLS SNI requires valid DNS labels.
* **Exact pinning and expiry:**
  * When a pinned certificate is passed or found at `certificate.pem`,
    verification enforces both `g_tls_certificate_verify()` and exact identity
    matching via `g_tls_certificate_is_same()`.
  * Expiry and not-yet-activated flags are checked on both the peer certificate
    and the pinned CA certificate, surfacing `G_TLS_ERROR_BAD_CERTIFICATE` to
    the device UI and desktop notifications.
* **Defense-in-depth at device layer:** `valent_device_add_channel()` calls
  `valent_device_verify_channel()` to re-verify exact pinning and `CN == id`
  for paired devices before accepting any channel (including non-LAN channels).
* **Local cert renewal:** expired local certificates are regenerated while
  preserving the existing device ID common name (`valent_certificate_new_sync()`).

### 2. Pairing path

* **Protocol v8 replay/freshness check:** incoming `kdeconnect.pair` requests
  on protocol v8 require an integer `timestamp` within `±1800 s`
  (`PAIR_CLOCK_SKEW_THRESHOLD`) of local time.
* **Rate limiting and DoS bounds:**
  * Pending pairing requests expire after `30 s` (`PAIR_REQUEST_TIMEOUT`).
  * Rejections apply a `60 s` per-device cooldown (`PAIR_REJECT_COOLDOWN_SEC`).
  * Sliding-window limit of `3` requests per `120 s` per device
    (`PAIR_RATE_MAX_REQUESTS` / `PAIR_RATE_WINDOW_SEC`).
  * Global cap of `3` concurrent incoming pairing requests across all devices
    (`PAIR_MAX_CONCURRENT`).
  * Rejection and unpaired-packet replies are throttled to at most once every
    `5 s` (`PAIR_REPLY_INTERVAL_SEC`).
* **Pinned key storage:** `certificate.pem` is written with
  `G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION`.

### 3. Incoming shares

* **User confirmation:** incoming files, `open: true` files, and URLs require
  explicit `share.accept` / `share.reject` confirmation before downloading or
  opening. Prompts time out after `60 s` (`SHARE_PENDING_TIMEOUT_SEC`) and are
  cleared on disconnect or unpair.
* **Rate and batch limits:** at most `5` requests per `10 s`
  (`SHARE_RATE_MAX_REQUESTS` / `SHARE_RATE_WINDOW_SEC`), `5` pending prompts
  (`SHARE_MAX_PENDING`), and `100` packets per unconfirmed multi-file batch
  (`SHARE_MAX_PENDING_BATCH`).
* **URL scheme allowlist:** `valent_share_plugin_handle_url()` accepts only
  `http` and `https` schemes (case-insensitive) and drops other schemes before
  queueing or rate-limiting.
* **Path traversal protection:** `valent_share_plugin_create_download_file()`
  strips directory components with `g_path_get_basename()` and falls back to
  `"download"` for empty, `.`, `..`, or separator-only names.
* **Payload sanity:** negative `payloadSize` values are rejected.

### 4. Flatpak sandbox and fuzzing

* Default Flatpak manifests omit `--socket=session-bus`,
  `--talk-name=org.freedesktop.DBus`, and `--talk-name=org.freedesktop.Flatpak`,
  using explicit `--talk-name`s instead. Opt-in overrides are documented in
  [README.md](../README.md) and [user-guide.md](user-guide.md).
* `libwalbottle` fuzzing is enabled (`-Dfuzz_tests=true`) across packet,
  identity, pair, and LAN handshake tests with ASan + UBSan (`build-aux/ci/`
  `fuzz` stage and `.github/workflows/fuzz.yml`).

## Follow-Ups Resolved (2026-12-26)

1. **Fail-closed certificate pinning:** `valent_device_set_paired()` now
   returns `gboolean` and refuses to mark a device paired (and sends
   `pair: false`) if no active channel/peer certificate is available or if
   persisting `certificate.pem` fails. `valent_device_verify_channel()` now
   rejects channels when `certificate.pem` is missing on an already-paired
   device (covered in `test-device`).
2. **Incoming share URL scheme allowlist:** `valent_share_plugin_handle_url()`
   now accepts only `http` and `https` schemes (covered in
   `test-share-plugin`).
3. **Slash/backslash sanitization in device names:**
   `valent_device_sanitize_name()` now strips `/` and `\` so device names
   cannot truncate saved filename prefixes in `share.save` (covered in
   `test-device`).

## Residual Risks and Open Items

1. **Protocol v8 re-pair auto-accept:** when an already-paired device sends a
   v8 pair request with a fresh timestamp over an already pinned TLS channel,
   it is auto-accepted. This matches the protocol design and relies on TLS
   certificate pinning remaining enforced.
2. **BlueZ channel verification:** `src/plugins/bluez/valent-bluez-muxer.c`
   exchanges PEM certificates in identity packets; it relies on
   `valent_device_verify_channel()` for pinning rather than the LAN TLS
   handshake helper. Keep both paths in mind during future changes.
3. **GitHub security issues:** confirm zero open `security`-labelled issues on
   GitHub before tagging `1.0.0.rc.1`.
