# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Renamed fork to `valent-ms` (`io.github.msinphilpk.ValentMS`) for side-by-side
  installation with upstream Valent
- `wayland` plugin with background clipboard sync (`ext-data-control-v1` /
  `zwlr-data-control-v1`) and wlroots remote input (`zwp_virtual_keyboard_v1` /
  `zwlr_virtual_pointer_v1`)
- Built-in `statusnotifier` plugin exposing `org.kde.StatusNotifierItem` and
  `com.canonical.dbusmenu` tray icon
- Incoming `kdeconnect.notification.action`, `.reply`, and `.request` handling
- Unpaired device removal/forgetting (`valent_device_manager_remove_device()`,
  `device.remove`, and UI controls)
- Suspend inhibition during active file transfers (`logind` and `libportal`)
  and user-visible plugin error notifications/toasts
- Written security review (`doc/security-review.md`), user guide and
  troubleshooting docs (`doc/user-guide.md`), Phase 1 manual QA guide
  (`doc/manual-qa.md`), release/packaging checklist (`doc/release-checklist.md`),
  and `libvalent-1` public/ABI-stable `1.0.0` policy (`CONTRIBUTING.md`)

### Changed

- Narrowed Flatpak sandbox permissions by removing `--socket=session-bus`,
  `org.freedesktop.DBus`, and `org.freedesktop.Flatpak` in favor of explicit
  `--talk-name`s with documented opt-in overrides
- Regenerate expired local TLS certificates while preserving the device ID, and
  enforce exact certificate pinning, TLS SNI device-ID checks, and expiry
  reporting across LAN handshakes and device channels
- Rate-limit pairing requests and incoming shares, sanitize incoming share
  filenames and device-name path separators, restrict incoming share URLs to
  `http`/`https`, fail closed if pinned certificates are missing or cannot be
  written, and require confirmation (`share.accept` / `share.reject`) before
  downloading files or opening incoming files and URLs
- Share progress tracks bytes instead of file counts and reports only available
  `GListModel` items
- Improved MPRIS album art access in Flatpak (`:ro` cache mounts, `data:` URI
  decoding, host-read fallback) and non-GNOME autostart (`StartupNotify=false`,
  graceful missing Background portal handling)
- Improved accessibility labels, keyboard close shortcuts (`<Control>w`), and
  message bubble contrast
- Updated `.github/SECURITY.md` with supported versions and response timelines

### Fixed

- Daemon abort on saving shared text, replayed notifications on reconnect, UDP
  broadcasts tearing down live channels, and newer protocol version handling
- Notification and telephony contact icons outside GNOME (`GFileIcon` caching)
- Ignored window activation tokens when launching from the desktop shell
- Missing `dex_init()` crash with `libdex` 1.2, `libei` 1.6 build failure,
  `tinysparql` 3.11 SPARQL queries, and GTK 4.24 / libadwaita 1.10 UI test
  issues
- Flaky SMS/contacts teardown use-after-free, non-phone sender crash in
  conversation page, group SMS thread queries, async SMS attachment I/O, and
  telephony volume restoration
- `ValentFdoNotifications` (`BecomeMonitor`) echo loop, D-Bus activation race,
  `(sender, serial)` reply collisions, and `replaces_id` cleanup
- Bugs uncovered by enabling `libwalbottle` fuzzing with ASan/UBSan (MPRIS,
  device identity parsing, and telephony stream teardown)
- SFTP existing-mount detection for KDE Connect ports 1739–1764

## [1.0.0.alpha.49] - 2025-11-17

### Added

- Support bluetooth connections
- Support notification IDs for XDG notifications
- Add Estonian (et) translation

### Changed

- Port from GdkPixbuf to Glycin
- Drop device GSettings
- Various protocol updates

### Fixed

- Fixes for VAPI and Vala plugins
- Protocol and security fixes

## [1.0.0.alpha.48] - 2025-09-14

### Added

- Support connecting to devices by IP address
- Support compose mode and grab release for input remote
- Support mounting specific SFTP volumes

### Changed

- Improve async operations for device connections, file transfers and mDNS
- Improve cross-platform support for launching URIs
- Various protocol updates
- Translation updates (Dutch @Vistaus)

### Fixed

- Fixes for certificates and devices IDs
- Fixes for modemmanager and signal strengths

## New Contributors

- @coreyoconnor made their first contribution in https://github.com/andyholmes/valent/pull/846

## [1.0.0.alpha.47] - 2025-03-04

### Changed

- Support v8 of the KDE Connect protocol
- The Contacts plugin has been rewritten with TinySPARQL
- Drop the Mutter input adapter in favour of the XDG portal
- Translation updates

## New Contributors

- @SpaciousCoder78 made their first contribution in https://github.com/andyholmes/valent/pull/733
- @rrrrrrmb made their first contribution in https://github.com/andyholmes/valent/pull/780
- @teohhanhui made their first contribution in https://github.com/andyholmes/valent/pull/783

## [1.0.0.alpha.46] - 2024-08-17

### Changed

- PipeWire support added
- The user interface has been absorbed the `gnome` plugin
- The SMS plugin has been rewritten with TinySPARQL
- The share dialog has been redesigned
- The media dialog has been refactored, with some UI improvements
- Port to libawaita-1.5
- Updates to protocol implementation; certificates, device metadata, security
- Translation updates

## New Contributors

- @glerroo made their first contribution in https://github.com/andyholmes/valent/pull/632
- @sungsphinx made their first contribution in https://github.com/andyholmes/valent/pull/628
- @vixalien made their first contribution in https://github.com/andyholmes/valent/pull/640

## [1.0.0.alpha.45] - 2024-03-10

### Changed

- Initial release.

[unreleased]: https://github.com/andyholmes/valent/compare/v1.0.0.alpha.48...HEAD
[1.0.0.alpha.47]: https://github.com/andyholmes/valent/compare/v1.0.0.alpha.47...v1.0.0.alpha.48
[1.0.0.alpha.47]: https://github.com/andyholmes/valent/compare/v1.0.0.alpha.46...v1.0.0.alpha.47
[1.0.0.alpha.46]: https://github.com/andyholmes/valent/compare/v1.0.0.alpha.45...v1.0.0.alpha.46
[1.0.0.alpha.45]: https://github.com/andyholmes/valent/releases/tag/v1.0.0.alpha.45

