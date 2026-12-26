# valent-ms

**Connect, Control and Sync Devices, on any desktop**

Securely connect your devices to open files and links where you need them, get
notifications when you need them, stay in control of your media and more.

Features:

* Sync contacts, notifications and clipboard content
* Control media players and volume
* Share files, links and text
* Virtual touchpad and keyboard
* Call and text notification
* Execute custom commands
* More…

valent-ms is a fork of [Valent], an implementation of the [KDE Connect]
protocol built on [GNOME] platform libraries. The fork's goal is a production
release that works equally well outside GNOME (KDE Plasma, Sway, Hyprland,
Niri, XFCE and others). See [ROADMAP.md](ROADMAP.md) for the plan.

valent-ms installs alongside upstream Valent: it has its own app ID
(`io.github.msinphilpk.ValentMS`), settings and paired devices. Devices
paired with Valent need to be paired again.

## Documentation

* [User guide & troubleshooting](doc/user-guide.md) — per-DE setup, firewall
  ports, Flatpak overrides, discovery and certificate issues
* [Security review](doc/security-review.md) — LAN handshake, pairing, share
  handling, and residual risks
* [Manual QA guide](doc/manual-qa.md) — per-DE checklist before beta releases
* [Release checklist](doc/release-checklist.md) — version bumps, string freeze,
  Flathub, and distro packaging notes

## Status

This project is currently in alpha, with Phase 0–3 implementation complete and
manual desktop-environment QA remaining before `1.0.0.beta.1`. It generally
works as intended, but may still contain bugs.

## Building

Build and install the Flatpak with [flatpak-builder]:

```sh
git submodule update --init
flatpak-builder --user --install --force-clean _flatpak \
    build-aux/flatpak/io.github.msinphilpk.ValentMS.json
flatpak run io.github.msinphilpk.ValentMS
```

### Optional Flatpak Permissions

By default, the Flatpak runs inside the filtered D-Bus sandbox without host command execution (`org.freedesktop.Flatpak`) or unrestricted session-bus monitoring (`--socket=session-bus`):

* **Run Command on the host** (also enables reading host-only `/tmp` album art):

  ```sh
  flatpak override --user --talk-name=org.freedesktop.Flatpak io.github.msinphilpk.ValentMS
  ```

* **Desktop-to-phone notification mirroring** (`org.freedesktop.DBus.Monitoring.BecomeMonitor` is blocked by Flatpak's D-Bus proxy without full session-bus access):

  ```sh
  flatpak override --user --socket=session-bus io.github.msinphilpk.ValentMS
  ```

To revoke overrides, run `flatpak override --user --reset io.github.msinphilpk.ValentMS`.

Or build natively with Meson:

```sh
meson setup _build
meson compile -C _build
meson install -C _build   # installs the `valent-ms` binary
```

Run the CI locally before contributing; see [CONTRIBUTING.md](CONTRIBUTING.md)
and [build-aux/ci/README.md](build-aux/ci/README.md).

## Reporting Issues

Report bugs in valent-ms at <https://github.com/msinphilpk/valent/issues>, and
security issues privately as described in [SECURITY.md](.github/SECURITY.md).
Please don't report problems with this fork to upstream Valent.

## Acknowledgements

valent-ms is based on [Valent], developed by Andy Holmes and contributors.

The [KDE Connect] project is developed and maintained by Albert Vaka, et al.

[flatpak-builder]: https://docs.flatpak.org/en/latest/flatpak-builder.html
[GNOME]: https://www.gnome.org
[KDE Connect]: https://kdeconnect.kde.org
[Valent]: https://github.com/andyholmes/valent
