<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# Roadmap to a Production Release

Status as of 2026-12-26. The baseline is `1.0.0.alpha.50` on `main`, which is
identical to upstream `andyholmes/valent@df82168b` (upstream `main` has had no
commits since 2026-03-15).

## Session log and next steps

### 2026-12-26 (session 12)

* Closed the Phase 2 written-review exit criterion with
  [doc/security-review.md](doc/security-review.md) covering the LAN TLS
  handshake, certificate pinning, pairing state machine, incoming share
  handling, Flatpak sandbox, and fuzzing.
* Resolved the 3 actionable follow-ups from the security review (with
  regression coverage in `test-device` and `test-share-plugin`):
  * Fail-closed `certificate.pem` persistence in `valent_device_set_paired()`
    and missing-pin rejection in `valent_device_verify_channel()`.
  * Restricted `valent_share_plugin_handle_url()` to `http` and `https`
    schemes.
  * Stripped `/` and `\` in `valent_device_sanitize_name()` so saved filename
    prefixes in `share.save` are not truncated.
* Started Phase 4 release-engineering prep without prematurely tagging
  `1.0.0.beta.1` before Phase 1 live QA:
  * Added [doc/user-guide.md](doc/user-guide.md) (per-DE matrix, autostart,
    optional Flatpak overrides, firewall rules for `1716–1764` / `1714–1764`
    TCP/UDP and `5353` UDP mDNS, discovery and certificate troubleshooting).
  * Updated [CHANGELOG.md](CHANGELOG.md) `[Unreleased]` with all Phase 0–3
    changes since `1.0.0.alpha.49`.
  * Linked the user guide, security review, and manual QA guide from
    [README.md](README.md) and updated its Status section.
  * Decided `libvalent-1` stays public and ABI-stable at `1.0.0` (matching
    upstream `Valent-1` plugins; native packages declare a conflict with
    upstream `valent`) and documented the policy in
    [CONTRIBUTING.md](CONTRIBUTING.md).
  * Fixed the stale suppression line number in
    `tests/extra/cppcheck.supp` (`valent-global.c:35` -> `:36`). Verified
    local CI after the security fixes: `lint`, `build`, `test` (73/73),
    `asan` (with `-Dfuzz_tests=true` + UBSan), `analyzer`, and `cppcheck`
    all pass. `tsan` reported 0 ThreadSanitizer race warnings (28/73 passed;
    45 failed in the container because Podman's default system-call filter
    denies `personality(ADDR_NO_RANDOMIZE)`).
  * Added [doc/release-checklist.md](doc/release-checklist.md) covering the
    version-bump sequence, string freeze and translation checklist, stable
    Flatpak/Flathub submission prep, distro packaging dependencies and
    upstream conflict requirement, and pre-RC `abidiff` check.
  * Pushed `49d22ae7`, `50f568d8`, `7ff6795a`, `8f61f163`, and `a4bb7cbd` to
    `origin/main`. Project parked here pending Phase 1 live DE QA.

### 2026-12-18 (session 11)

* Completed **Phase 3 (Feature completeness and UX)** (excluding optional `#993`):
  * **Notifications (`1382fff1`):** implemented incoming
    `kdeconnect.notification.action`, `.reply`, and `.request` handling and
    outgoing action/reply/active-notification forwarding across
    `ValentNotification`, `ValentNotificationsAdapter`, `ValentFdoNotifications`,
    `ValentGtkNotifications`, `ValentNotificationPlugin`, and unit tests.
  * **#576 Unpaired device removal (`b81f7b47`):** added
    `valent_device_manager_remove_device()`, `device.remove` action, and UI
    removal actions in `ValentDevicePage` with device/manager/UI tests.
  * **#463 / #1014 / #892 Telephony & SMS (`8eacfb3a`):** fixed telephony volume
    restoration and attenuation checks, fixed group SMS thread SPARQL queries
    and sidebar/conversation participant resolution, replaced sync SMS
    attachment reads with async I/O and safe cancellation, and expanded SMS and
    telephony unit tests.
  * **#917 / #856 / Share progress (`ecc1bf33`):** added `ValentSession` suspend
    inhibition (`logind` and `libportal`) held across active file transfers,
    surfaced `VALENT_PLUGIN_STATE_ERROR` via desktop notifications, window
    toasts, and preferences rows, fixed `ValentShareDownload` `GListModel`
    item reporting, and added byte-level transfer progress tracking.
  * **#418 Accessibility (`21b91e14`):** added missing accessible labels and
    relations on GNOME lists, dropdowns, mute toggles, sliders, and message
    entry, added `<Control>w` close shortcuts to media/presenter remote windows,
    and updated outbox message bubble styling to preserve text contrast.
  * **#993 Digitizer plugin (optional):** assessed against `ValentInputAdapter`
    (currently mouse/keyboard only) and left deferred post-1.0; audited all 17
    plugins to confirm no unimplemented capabilities are advertised.

### 2026-12-18 (session 10)

* Completed the remaining **Phase 2 (Security and protocol hardening)** items:
  * **Fuzzing (`-Dfuzz_tests=true`):** wired `fuzz_tests` (`VALENT_TEST_FUZZ=1`)
    in `tests/meson.build` and `tests/fixtures/`, fixed the missing
    `config.h` include in `tests/fixtures/valent-test-fixture.c` (which had
    silently kept `HAVE_WALBOTTLE` disabled across all plugin fuzz tests), and
    added `valent_test_fuzz_begin()` / `valent_test_fuzz_end()` and
    `valent_test_schema_generate()` in `tests/fixtures/valent-test-utils.c`.
  * Fixed three bugs uncovered by enabling `libwalbottle` + ASan fuzzing:
    `g_assert_not_reached()` crash and non-string `playerList` handling in
    `src/plugins/mpris/vdp-mpris-adapter.c`, `g_critical` on malformed
    identity fields in `src/libvalent/device/valent-device.c`, and a
    `StreamState` / signal-handler leak in `media_state_free()` /
    `media_state_restore()` in `src/plugins/telephony/valent-telephony-plugin.c`.
  * Added packet, identity, pair, and LAN handshake fuzzers in
    `tests/libvalent/device/test-packet.c` (`/libvalent/device/packet/fuzz`),
    `tests/libvalent/device/test-device.c` (`/libvalent/device/device/fuzz`),
    and `tests/plugins/lan/test-lan-plugin.c` (`/plugins/lan/fuzz`), plus a
    `fuzz` stage in `build-aux/ci/` and scheduled `.github/workflows/fuzz.yml`.
  * **Flatpak sandbox hardening:** dropped `--socket=session-bus`,
    `--talk-name=org.freedesktop.DBus`, and `--talk-name=org.freedesktop.Flatpak`
    from `build-aux/flatpak/io.github.msinphilpk.ValentMS.json` and
    `.Devel.json`, added explicit `--talk-name`s (`org.freedesktop.Notifications`,
    `org.gtk.Notifications`, `org.kde.StatusNotifierWatcher`), and documented
    opt-in `flatpak override` commands in `README.md` and `doc/manual-qa.md`.
  * **Pairing and share protections:** added per-device rejection cooldown,
    sliding-window pairing rate-limiting, unpaired reply throttling, and a
    concurrent incoming pairing cap in `src/libvalent/device/valent-device.c`;
    added incoming share rate-limiting, path-traversal filename sanitization,
    and user confirmation (`share.accept` / `share.reject`) before downloading
    files, opening `open: true` files, or opening incoming URLs in
    `src/plugins/share/valent-share-plugin.c`, with updated regression tests in
    `tests/libvalent/device/test-device.c`,
    `tests/plugins/share/test-share-plugin.c`, and
    `tests/plugins/share/test-share-download.c`.
  * **Security policy:** updated `.github/SECURITY.md` with supported version
    policy and vulnerability response/disclosure timelines.

### 2026-12-17 (session 9)

* Implemented **certificate pinning and TLS SNI device-ID checks** (Phase 2):
  * Updated `valent_lan_connection_handshake*()` in
    `src/plugins/lan/valent-lan-utils.c` / `.h` to accept the expected peer
    `device_id`, set TLS SNI (`server-identity`) on client handshakes for
    DNS-safe device IDs, reject `CN != expected_id` during the TLS handshake,
    and enforce exact certificate pinning via `g_tls_certificate_is_same()` in
    addition to `g_tls_certificate_verify()`.
  * Passed the expected device ID from `ValentLanChannelService` and
    `ValentLanChannel`.
  * Enforced certificate pinning in `valent_device_add_channel()`
    (`valent_device_verify_channel()` in `src/libvalent/device/valent-device.c`)
    against the device's pinned `certificate.pem` when paired, and updated UI
    notifications/status pages (`ValentDevicePage`, `ValentDeviceRow`) to
    distinguish pinned certificate mismatches from expiration.
  * Fixed `TEST_INCOMING_TLS_CERTIFICATE` / `TEST_OUTGOING_TLS_CERTIFICATE` in
    `tests/plugins/lan/test-lan-plugin.c` to test real pinned certificate
    mismatches with matching `CN`, and added
    `/libvalent/device/device/certificate-pinning` in
    `tests/libvalent/device/test-device.c`.

### 2026-12-17 (session 8)

* Implemented **#712 (expired certificates)**:
  * Updated `valent_certificate_new_sync()` in
    `src/libvalent/device/valent-certificate.c` to verify loaded local
    certificates and regenerate expired/not-yet-active certificates while
    preserving the existing device ID common name.
  * Refactored `src/plugins/lan/valent-lan-utils.c` (`valent_lan_verify_peer_certificate()`)
    to check both peer and pinned CA certificate expiry and report
    `G_TLS_ERROR_BAD_CERTIFICATE`, and updated `ValentLanChannelService` to emit
    `ValentChannelService::channel-error` instead of failing silently.
  * Added `ValentDevice:error` (`valent_device_get_error()` /
    `valent_device_set_error()`), cleared on connection or unpairing, wired
    `ValentDeviceManager` to `channel-error`, guarded `ValentDeviceImpl` against
    unrelated property notifications, and surfaced peer certificate expiration
    in `ValentDevicePage`, `ValentDeviceRow`, and desktop `GNotification` with
    an Unpair action for paired devices.
  * Added unit tests in `tests/libvalent/device/test-certificate.c`
    (`/libvalent/device/certificate/expired`) and
    `tests/plugins/lan/test-lan-plugin.c` (`/plugins/lan/expired-certificate`).

### 2026-12-17 (session 7)

* Verified and pushed Session 6 (`ab75f6ac`, `f3b91eb0`).
* Addressed **MPRIS album art in Flatpak (`#652`)**:
  * Added read-only filesystem permissions in
    `build-aux/flatpak/io.github.msinphilpk.ValentMS.json` and
    `build-aux/flatpak/io.github.msinphilpk.ValentMS.Devel.json` for `xdg-music`,
    `xdg-cache/media-art`, `xdg-cache/thumbnails`, common native player art
    caches (`amberol`, `clementine`, `elisa`, `lollypop`, `rhythmbox`, `spotify`,
    `strawberry`, `vlc`), and corresponding Flatpak player cache paths.
  * Updated `src/plugins/mpris/valent-mpris-plugin.c` to decode `data:` URI
    album art (`base64` and URL-encoded) into the plugin cache for transfer,
    cleanly clear completed transfer tracking by `requested-uri`, and fall back
    to async `flatpak-spawn --host cat` when running inside Flatpak and a
    native `file://` URI (e.g. host `/tmp`) is unreadable in the sandbox.
  * Added regression coverage in `tests/plugins/mpris/test-mpris-plugin.c` for
    `data:` URI album art transfer.
* Audited **autostart without GNOME**:
  * Changed `StartupNotify=true` to `StartupNotify=false` in
    `data/io.github.msinphilpk.ValentMS-autostart.desktop.in.in` so
    `--gapplication-service` does not leave a busy startup cursor on XFCE,
    Cinnamon, and other XDG autostart consumers.
  * Updated `src/plugins/xdp/valent-xdp-background.c` to publish the
    background status immediately when started headless without an active window,
    downgrade missing/unsupported `Background` portal backend errors to debug
    logging (for wlroots/XFCE/Cinnamon), avoid casting `GAsyncResult` directly
    to `GTask`, and avoid cancelling the disable-on-destroy portal call.

### 2026-12-16 (session 6)

* Audited and verified `ValentFdoNotifications` (`BecomeMonitor`, `#983`)
  in containers against `xfce4-notifyd` (pre-started and D-Bus-activated on
  raw `Notify`), `dunst`, `mako` (headless `sway`), and `swaync` (headless
  `sway`), plus `GNotification` (`GNOTIFICATION_BACKEND=freedesktop`) and
  `replaces_id` scenarios.
* Fixed the gaps found in `src/plugins/fdo/valent-fdo-notifications.c`:
  * Ignored notifications whose `desktop-entry` hint matches Valent's own
    application ID (`_is_own_notification()`) to stop the desktop-to-phone echo
    loop outside GNOME.
  * Attached the monitor filter immediately when `BecomeMonitor` succeeds (and
    kept it attached across `org.freedesktop.Notifications` vanish/appear) and
    allowed `METHOD_RETURN` replies through when `name_owner` is unset so
    D-Bus-activated daemons (`xfce4-notifyd`) do not drop initial `Notify`
    calls.
  * Keyed pending `Notify` calls by `(sender, serial)` instead of `serial`
    alone (fixing concurrent caller collisions and multi-service daemon reply
    collisions such as `plasmashell`), pruned stale pending entries, and
    validated D-Bus message body types and `image-data` dimensions.
  * Removed superseded notifications from `ValentNotificationsAdapter` on
    `replaces_id` updates instead of leaving duplicates in the list model, and
    resolved empty `app_name` via `desktop-entry` (`GDesktopAppInfo`) and
    skipped empty `image-path` hints before falling back to `app_icon`.
* Added regression coverage in `tests/plugins/fdo/test-fdo-notifications.c`
  for `replaces_id` replacement, own-notification filtering, empty
  `app_name`/`image-path` handling, and concurrent callers. Live KDE Plasma
  and full desktop-session QA remains in [doc/manual-qa.md](doc/manual-qa.md).

### 2026-12-10 (session 5)

* Committed and pushed `ValentWaylandInput` and its `ROADMAP.md` entry
  (`e66c94bc`, `5c123b64`).
* Implemented the built-in `statusnotifier` plugin (`ValentStatusNotifierItem`,
  #431) exposing `org.kde.StatusNotifierItem` (`/StatusNotifierItem`) and
  `com.canonical.dbusmenu` (`/MenuBar`), registering with
  `org.kde.StatusNotifierWatcher` (with automatic re-registration on watcher
  restart), reporting connected/pairing status and battery tooltips, mirroring
  per-device `GMenuModel` actions and submenus plus app quick actions, and
  adding unit coverage (`test-statusnotifier`). Verified 73/73 across local CI
  (`lint`, `build`, `test`, `asan`, `tsan`, and `clang` `test`).
* Recorded the Phase 1 manual QA checklist and Flatpak/D-Bus verification
  commands in [doc/manual-qa.md](doc/manual-qa.md).

### 2026-12-09 (session 4)

* Ran the manual `#853` UI check in the local Flatpak build against a real
  phone: rapid clicking across message threads hit a crash on alphanumeric/non-phone
  senders (`contact_medium_hash()` in `valent-conversation-page.c` passed `NULL`
  from `e_phone_number_from_string()` into `e_phone_number_to_string()` and
  `g_str_hash()`).
* Fixed `contact_medium_hash()` and `contact_medium_equal()` (including the
  `medium1` `@`-check typo and non-phone equality), cancelled pending
  `populate_id`/`update_id` idle callbacks in `valent_conversation_page_dispose()`,
  guarded `NULL` contacts/messages on activation, and added regression coverage in
  `test-conversation-page` (`aa9f4883`, pushed to `main`; `lint` and `test`
  70/70 passed in CI).
* Re-tested in the Flatpak build: rapid clicking on message banners loads
  conversations cleanly without crashing or mixing threads.
* Reproduced and fixed the two remaining Chimera Linux container failures
  (clang 23, musl, GTK 4.24.1, libadwaita 1.10.0):
  * `media-remote` (`valent-media-remote.ui`): removed the leftover
    `width-request=360` and `height-request=294` from `ValentMediaRemote`
    (`AdwBreakpointBin`), which forced `AdwOverlaySplitView` to request 360 px
    inside a 350 px X11 client area (10 px CSD border at `default-width=360`).
  * `send-notification` (`valent-notification-upload.c`): in GTK 4.24,
    built-in resource fallback icons (`/org/gtk/libgtk/icons/`) report
    `gtk_icon_theme_has_icon() == TRUE` with an empty `sizes` array;
    `_gtk_icon_theme_get_largest_size()` now falls back to `DEFAULT_ICON_SIZE`
    instead of returning `0`.
* Verified 69/69 passing in the Chimera Linux container and 70/70 (`lint` +
  `test`) in local CI.
* Implemented the `wayland` plugin (`ValentWaylandClipboard`, priority 50) for
  background clipboard sync via `ext-data-control-v1` with a
  `zwlr-data-control-v1` fallback (#624, #1087), plus an in-process
  `libwayland-server` unit test (`test-wayland-clipboard`). Verified 71/71
  across local CI (`lint`, `build`, `test`, `asan`, `tsan`, and `clang` `test`).
* Implemented `ValentWaylandInput` (priority 50) in the `wayland` plugin for
  wlroots remote input via `zwp_virtual_keyboard_v1` and
  `zwlr_virtual_pointer_v1` with compositor `keymap` mirroring (`xkbcommon`) and
  a shared `GSource` helper (`valent-wayland-utils.c`), plus an in-process
  `libwayland-server` unit test (`test-wayland-input`). Verified 72/72 across
  local CI (`lint`, `build`, `test`, `asan`, `tsan`, and `clang` `test`).

### 2026-12-07 (session 3)

* Re-ran `build-aux/ci/run.sh asan` on `4bb6415f`: 70/70 passed.
* Added a `tsan` stage to `build-aux/ci/` (`Containerfile` builds
  TSan-instrumented `glib-2-86` and `glib-networking` `glib-2-80` into
  `/opt/tsan/lib`, passed via `-Dtests_libdir=/opt/tsan/lib` in `stages.sh`).
* TSan caught a teardown race in `test-messages-component`:
  `valent_message_thread_load_message()` passed `self->cancellable` (`NULL`
  before lazy-loading), leaving queries uncancelled while
  `ValentMockMessagesAdapter` cleared `meta.db` on destroy. Switched it to
  `valent_object_ref_cancellable()`, guarded destruction, and had
  `ValentMessagesAdapter` destroy owned threads in `destroy()`.
* Full local CI (`lint`, `build`, `test`, `asan`, `tsan`) passes 70/70 with 0
  ThreadSanitizer warnings.
* Fixed telephony contact avatars outside GNOME (`valent-telephony-plugin.c`):
  cached decoded `phoneThumbnail` bytes by SHA-256 in the plugin's
  `ValentContext` cache and passed a `GFileIcon` instead of `GBytesIcon` (with
  `GBytesIcon` fallback if caching fails), matching #1082.

### 2026-12-03 (session 2)

* `main` fast-forwarded to the fork (`62a4f205`) and pushed; the pre-push
  pipeline passed. The stacked `fork/stabilize` and `fork/rename` branches
  were deleted locally and on GitHub.
* The release Flatpak manifest still built upstream's repository, and the
  API docs linked to upstream's source; both now point to
  `msinphilpk/valent`.
* First Flatpak build of the release manifest succeeded (GNOME 49 SDK
  installed for the user from Flathub; build dir `~/.cache/valent-ms-flatpak`).
* Smoke test with a real phone (Pixel 11, KDE Connect for Android), GSConnect
  disabled: pairing, notifications, file share both ways, opening a shared
  link, clipboard both ways, and mounting the phone's storage (SFTP) all
  work. The log had no warnings or critical messages.
* Private vulnerability reporting enabled on GitHub.
* Fixed the flaky SMS test (#853), which was a use-after-free shared with
  the contacts code; removed the CI's test retry. The full suite passed 5
  times in a row (350/350) without it.
* Audited the three lifetime `FIXME`s (none live; replaced with comments)
  and fixed SFTP not recognizing an existing mount.
* Fixed notification icons outside GNOME (#1082) and the ignored
  activation token (#1031); both checked on the desktop with a local
  Flatpak build.
* Reproduced and fixed #1074 in a Chimera Linux container, plus four
  portability bugs found there (see Phase 0). #820 closed as won't fix.
* Stopped with `main` at `5136b2f1` (pushed). Phase 0 exit criteria still
  open: ASan rerun and a first TSan run (see the list below).

### 2026-12-02 (session 1)

Stacked branches `fork/stabilize` (bug fixes, roadmap, test fixes, local CI)
and `fork/rename` (rename to `valent-ms`, updated docs), with the local CI
green on all 70 test suites. `test-sms-plugin` is a known pre-existing flake;
the CI retried it once and reported it (fixed and removed in session 2).

### Next session, in order

Phase 0, Phase 1 code items (`#624`/`#1087`, wlroots remote input, `#431`,
`#983`, `#652`, non-GNOME autostart), Phase 2 (Security and protocol hardening
and written review follow-ups), Phase 3 (Feature completeness and UX, except
optional `#993`), and Phase 4 docs/policy prep (`user-guide.md`,
`release-checklist.md`, `CONTRIBUTING.md` ABI policy, `CHANGELOG.md`,
`README.md`) are complete and pushed. Next up when resuming:

1. **Finish Phase 1 live QA:** work through the per-DE manual QA matrix in
   [doc/manual-qa.md](doc/manual-qa.md) (including live KDE Plasma for `#983`,
   Flatpak MPRIS album art, and autostart across target DEs). This is the only
   remaining gate before tagging `1.0.0.beta.1`.
2. **Execute Phase 4 release steps:** follow
   [doc/release-checklist.md](doc/release-checklist.md) for the
   `1.0.0.beta.1` version/metainfo bump, string freeze, local `abidiff` CI
   stage, Flathub submission, and distro packaging (and verify zero open
   `security`-labelled GitHub issues before `1.0.0.rc.1`).

Open decisions: a distinct app icon, and when to cut `1.0.0.beta.1` once
Phase 1 QA passes. `libvalent-1` stays public and ABI-stable at `1.0.0`
(decided 2026-12-26; see [CONTRIBUTING.md](CONTRIBUTING.md)).

## Where the project stands

| Area | State |
| --- | --- |
| Build & CI | Builds cleanly with `-Werror` (546 targets with tests enabled). Local CI passes `lint`, `build`, `test` (73/73), `asan` (with `-Dfuzz_tests=true` + UBSan), `analyzer`, and `cppcheck`; `tsan` reports 0 race warnings (28/73 passed, 45 hit container `personality(ADDR_NO_RANDOMIZE)` denials). |
| Tests | 73 suites. 52 pass headless. 21 need a display (all the GTK/`gnome` plugin tests, plus the `gtk`, `fdo` and `notification` suites) and fail without Xvfb. |
| Code debt | 51 `TODO`/`FIXME`/`HACK` markers in `src/`, concentrated in `plugins/gnome` (17), `libvalent/core` (12) and `libvalent/device` (4). |
| Upstream issues | 74 open at baseline (`#576`, `#463`, and `#418` from the `1.0.0.beta` milestone are implemented in this fork). |
| DE independence | Code complete. Background clipboard sync (`ext-data-control-v1` / `zwlr-data-control-v1`), wlroots remote input (`zwp_virtual_keyboard_v1` / `zwlr_virtual_pointer_v1`), StatusNotifierItem tray icon (`statusnotifier` plugin), `fdo` notifications hardening, MPRIS Flatpak album art, and non-GNOME autostart are implemented and tested; live DE/compositor QA remains. |
| Sandbox | Flatpak drops `--socket=session-bus`, `org.freedesktop.DBus`, and `org.freedesktop.Flatpak` in favour of explicit `--talk-name`s, with documented opt-in overrides for host Run Command and `BecomeMonitor` notification mirroring. |
| Security | Phase 2 hardening and written review ([doc/security-review.md](doc/security-review.md)) complete, including fail-closed certificate pinning, `http`/`https` incoming URL allowlist, and device-name separator sanitization. |
| Identity | Renamed to `valent-ms` / `io.github.msinphilpk.ValentMS` (see below). |

## Fork identity (decided 2026-12-02)

This project is run as a separate fork of `andyholmes/valent`, not as
upstream contributions.

* **Name:** `valent-ms`: the display name, binary, gettext domain, and
  data/config/plugin directory name.
* **App ID:** `io.github.msinphilpk.ValentMS` (`.Devel` for development
  builds). It also names the D-Bus service, GSettings schemas and Flatpak.
  Hyphens aren't allowed in the last part of an app ID, hence `ValentMS`.
  Settings live under `/io/github/msinphilpk/valentms/`.
* **Kept from upstream:** the `libvalent` library, the `Valent-1` GIR
  namespace, C symbols, internal resource paths (`/ca/andyholmes/Valent/`)
  and the messages ontology IRI, so upstream fixes still merge cleanly.
* **No migration:** the fork does not import upstream Valent's config,
  certificate or pairings. Users pair their devices again.
* **Side by side:** the Flatpaks are fully separate. Native packages still
  conflict with upstream on the shared library and developer files
  (`libvalent-1.so`, `Valent-1` typelib/GIR, headers, pkg-config, VAPI) and
  should declare a conflict with upstream `valent` (decided 2026-12-26; see
  [CONTRIBUTING.md](CONTRIBUTING.md)).
* **Done:** bug, homepage and security links (private vulnerability reporting
  enabled on GitHub), README, CONTRIBUTING (with `libvalent-1` ABI policy),
  metainfo, plugin metadata, Flatpak manifests, user guide, security review,
  and release checklist.
* **Still to do:** a Flatpak repo and signing key (or Flathub submission),
  and possibly a distinct icon (the fork still uses Valent's artwork).
* **Upstream fixes:** keep merging from `andyholmes/valent`, and offer
  general bug fixes back upstream where that's useful.

---

## Phase 0: Stabilize (done)

Goal: no known crashes, no known protocol misbehavior, and a CI that runs the
whole test suite.

Done on branch `fork/stabilize`:

- [x] **#1086** Fix the daemon abort on "Save" for shared text (NULL
      `user_data`). Added the regression test `/plugins/share/save`. It aborts
      on the old code and passes on the fix.
- [x] **#1067** Stop replaying already-seen notifications on every reconnect.
      Android sends `silent`, never `onlyOnce`.
- [x] **#1068** Stop UDP broadcasts from tearing down a live channel from the
      same host. A broadcast from a new host is still accepted, for network
      changes.
- [x] **#1071** Accept peers advertising a newer protocol version (reject only
      versions below the minimum).

Remaining:

- [x] Local CI (`build-aux/ci/`, see its README) runs all 70 suites under a
      headless display. Fixed along the way: dbusmock fixtures stalling on an
      unread stdout pipe (made `test-battery` hang), and a race in
      `test-lan-plugin` that left an identity read pending on the stream.
- [x] **#1082** Notification icons missing outside GNOME (fixed 2026-12-03).
      GLib's freedesktop backend drops `GBytesIcon`; cached icons are now
      passed as a `GFileIcon`. Checked with `GNOTIFICATION_BACKEND=freedesktop`
      and the portal. The telephony plugin's contact avatars still use a
      `GBytesIcon` and have the same problem (fixed 2026-12-07 in
      `valent-telephony-plugin.c` by caching `phoneThumbnail` in the plugin
      context cache as a `GFileIcon`).
- [x] **#1031** Use the activation token passed to `Activate` (fixed
      2026-12-03). `ValentApplication` keeps it from `before_emit()` and the
      GNOME plugin presents windows with it; no more "is ready" notification
      or 15 s stall when launched from the shell.
- [x] **#1074** `cannot create new instance of invalid` (fixed 2026-12-03).
      libvalent never called `dex_init()`; libdex 1.2 then crashed creating
      a rejected future when a LAN handshake fiber failed to spawn.
      Reproduced and verified in a Chimera Linux container (musl, clang,
      libdex 1.2, tinysparql 3.11, EDS without libphonenumber), which also
      found: a libei 1.6 build failure, SPARQL queries selecting ungrouped
      variables (unbound on tinysparql 3.11), and SMS threads from short
      codes, alphanumeric senders or EDS without phone number support never
      being listed. All fixed. On Chimera 69/69 tests pass (after fixing
      `ValentMediaRemote`'s `width-request`/`height-request` for X11 CSD +
      libadwaita 1.10 and empty `gtk_icon_theme_get_icon_sizes()` for GTK 4.24
      resource icons in `_gtk_icon_theme_get_largest_size()`).
- [x] **#820** Wrong API version reported: **won't fix in the fork**
      (decided 2026-12-03). The `1` names the library, the `Valent-1` GIR
      namespace, pkg-config and headers, which stay identical to upstream
      (see "Fork identity"). API additions are marked per symbol with
      `VALENT_AVAILABLE_IN_1_x`.
- [x] **#853** Flaky `test-sms-plugin` (fixed 2026-12-03). The messages and
      contacts adapters called `tracker_sparql_connection_close()` in
      `destroy()`, freeing the database under cursors that thread and
      contact-list models still had open; closing those cursors then crashed
      (`tracker_db_cursor_close`). ASan showed it in `test-sms-plugin` (2/30)
      and `test-contacts-component` (5/30); after the fix, 0/120. The adapters
      now only drop their reference. The CI retry is removed. The `#853` UI
      check (rapidly switching threads while loading) was verified in the app
      on 2026-12-09 after fixing a non-phone sender crash in
      `valent-conversation-page.c` (`aa9f4883`).
- [x] Audit the `FIXME`s that describe lifetime hazards (done 2026-12-03).
      None is a live hazard; each now has a comment saying why.
      `sftp` (device in destruction): the channel list outlives the plugins.
      `valent-device-plugin.c` (packet stash): replay can't re-enter the
      plugin iteration; moving it into `ValentDevice` is left as a TODO.
      `valent-context.c` (config dir removal): the root-context guard is
      correct, and device IDs are validated on every path, so clearing a
      device context can't escape its directory. Found on the way: SFTP
      never recognized an existing mount (its pattern couldn't match KDE
      Connect's ports 1739-1764); fixed.

Exit criteria: zero known crashers, all tests green in CI with a display, and
ASan/TSan runs (the manifests already exist) clean.

## Phase 1: DE independence (the core goal)

Goal: feature parity on GNOME, KDE Plasma, Sway, Hyprland, Niri, XFCE and
Cinnamon, with no GNOME Shell extension required.

- [x] **Clipboard (#624, #1087)**: added `ValentWaylandClipboard` in the
      `wayland` plugin (`X-ClipboardAdapterPriority=50`) using
      `ext-data-control-v1` with a `zwlr-data-control-v1` fallback for
      wlroots, Niri and KDE (verified with `test-wayland-clipboard`; live
      compositor QA remains in the matrix below). GDK's clipboard requires focus
      on Wayland, and the Mutter adapter is GNOME-only.
- [x] **Remote input on wlroots**: `ValentWaylandInput` (priority 50) adds a
      `zwp_virtual_keyboard_v1` / `zwlr_virtual_pointer_v1` adapter as a
      fallback to `xdp` + libei (verified with `test-wayland-input`; live
      compositor QA remains in the matrix below).
- [x] **Tray / status icon (#431)**: added the built-in `statusnotifier`
      plugin (`ValentStatusNotifierItem`) exposing `org.kde.StatusNotifierItem`
      and `com.canonical.dbusmenu` with device/battery status, pairing state,
      per-device action submenus, and app quick actions (verified with
      `test-statusnotifier`; live panel QA remains in the matrix below).
- [ ] **Notifications (#983)**: hardened `ValentFdoNotifications` (`BecomeMonitor`)
      for D-Bus activation (`xfce4-notifyd`), own-notification echo filtering,
      `(sender, serial)` reply matching, `replaces_id` cleanup, and hint/icon
      fallbacks; verified in headless containers against `xfce4-notifyd`,
      `dunst`, `mako`, and `swaync` (live KDE Plasma and desktop-session QA
      remain in [doc/manual-qa.md](doc/manual-qa.md)).
- [x] **MPRIS album art in Flatpak (#652)**: added `:ro` music/media-art/player
      cache mounts to the Flatpak manifests, added `data:` URI caching/transfer
      and Flatpak host-read fallback in `ValentMprisPlugin`, and added
      `test-mpris-plugin` coverage for `data:` URI transfers.
- [x] **Autostart without GNOME**: set `StartupNotify=false` in the XDG
      autostart `.desktop` for `--gapplication-service`, and hardened
      `ValentXdpBackground` to report headless background status and handle DEs
      without a `Background` portal backend cleanly (live Flatpak/DE QA remains
      in [doc/manual-qa.md](doc/manual-qa.md)).
- [ ] A per-DE manual QA matrix (pairing, clipboard both ways, notifications
      both ways, share, input, media, SFTP mount, run command), run before each
      beta — tracked in [doc/manual-qa.md](doc/manual-qa.md).

Exit criteria: the QA matrix passes on all target DEs.

## Phase 2: Security and protocol hardening

- [x] **#712** Handle expired certificates: regenerate our own (`valent_certificate_new_sync()`)
      while preserving the device ID, and surface the peer's expired/pinned
      certificate via `ValentChannelService::channel-error` -> `ValentDevice:error`
      in `ValentDevicePage`, `ValentDeviceRow`, and `GNotification` (verified with
      `test-certificate` and `test-lan-plugin`). `[Claude review]`
- [x] Certificate pinning and TLS SNI device-ID checks
      (`lan/valent-lan-utils.c`, `valent-device.c`): enforced exact certificate
      pinning (`g_tls_certificate_is_same()`), expected `deviceId` / TLS SNI
      checks in the LAN handshake, and channel verification in
      `valent_device_add_channel()` (verified with `test-lan-plugin` and
      `test-device`). `[Claude review]`
- [x] Turn on fuzzing (`-Dfuzz_tests=true`) in scheduled CI, and extend the
      packet schema fuzzers to identity/handshake parsing (`test-packet`,
      `test-device`, `test-lan-plugin`, `build-aux/ci/` `fuzz` stage, and
      `.github/workflows/fuzz.yml`).
- [x] Narrow the Flatpak permissions: dropped `--socket=session-bus`,
      `org.freedesktop.DBus`, and `org.freedesktop.Flatpak` from the Flatpak
      manifests in favour of explicit `--talk-name`s, and documented opt-in
      `flatpak override` commands in `README.md` and `doc/manual-qa.md`.
      `[Claude review]`
- [x] Rate-limit or confirm pairing requests and incoming shares
      (`ValentDevice` rejection cooldown + rate limit + concurrent cap;
      `ValentSharePlugin` rate limit + filename sanitization + `share.accept` /
      `share.reject` confirmation for incoming files, `open: true`, and URLs).
      `[Claude review]`
- [x] Update `SECURITY.md` with supported versions and response times.

Exit criteria: no open `security`-labelled issues, and a third-party or
self-review of the LAN handshake and pairing path, written down (`[Claude review]`).

## Phase 3: Feature completeness and UX

- [x] Handle incoming `kdeconnect.notification.action`, `.reply` and
      `.request` (`notification-plugin.c:541-561`, `:872`).
- [x] **#576** Remove/forget unpaired devices.
- [x] **#463** Telephony values. **#1014** group SMS shows as "unknown".
      **#892** messages not sending. Make the SMS `FIXME: async` paths async.
- [x] **#917** Inhibit suspend during transfers. **#856** Surface fatal plugin
      errors to the user. Share progress counts bytes rather than files and
      reports only available `GListModel` items (`valent-share-download.c`).
- [x] **#418** Accessibility checklist (keyboard navigation, screen reader
      labels, contrast).
- [ ] **#993** Digitizer plugin (optional for 1.0; deferred post-1.0).

Exit criteria: the `1.0.0.beta` milestone is empty, and no plugin advertises a
capability it doesn't implement.

## Phase 4: Release engineering

- [ ] Version scheme: move from `1.0.0.alpha.N` to `1.0.0.beta.1` →
      `1.0.0.rc.1` → `1.0.0`, and keep `meson.build`, `CHANGELOG.md` and the
      metainfo `<releases>` in step (the metainfo currently stops at alpha.49).
- [x] API/ABI policy for `libvalent-1`: public and ABI-stable at `1.0.0`
      (matching upstream `Valent-1` plugins; native packages declare a
      conflict with upstream `valent`) — documented in
      [CONTRIBUTING.md](CONTRIBUTING.md). Local `abidiff` CI stage still to
      wire before `1.0.0.rc.1`.
- [ ] String freeze for translators (Weblate) two weeks before RC (steps in
      [doc/release-checklist.md](doc/release-checklist.md)).
- [ ] A stable Flatpak channel alongside nightly, then a Flathub submission
      (Phase 2 permission work done; checklist in
      [doc/release-checklist.md](doc/release-checklist.md)).
- [ ] Distro packaging: Fedora (COPR, then official), Arch (AUR → extra),
      Debian/Ubuntu, nixpkgs (already packaged by the community; dependencies
      and conflict notes in [doc/release-checklist.md](doc/release-checklist.md)).
- [x] User documentation: setup per DE, firewall ports (1714–1764 TCP/UDP),
      and troubleshooting discovery (#1089-style reports) — see
      [doc/user-guide.md](doc/user-guide.md).
- [x] Update the README "Status" section (badges deferred until Flatpak/CI
      endpoints are set up).

Release gates:

| Gate | Requires |
| --- | --- |
| Beta | Phases 0 and 1 done |
| RC | Phase 2 done, Phase 3 milestone items done, string freeze |
| 1.0 | Two weeks of RC with no new crashers or regressions |
