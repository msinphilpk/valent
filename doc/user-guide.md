<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# User Guide and Troubleshooting

Setup notes for running **valent-ms** across desktop environments, firewall
rules, Flatpak permissions, and common connection issues.

## Desktop Environment Setup

**valent-ms** installs alongside upstream Valent with its own app ID
(`io.github.msinphilpk.ValentMS`), settings, and paired devices. Devices
paired with upstream Valent must be paired again.

| Environment | Clipboard | Remote Input | Tray Icon | Notifications (Desktop -> Phone) |
| --- | --- | --- | --- | --- |
| **GNOME** | Built-in (`gtk` / Mutter) | XDG portal (`libei`) | Built-in `statusnotifier` (requires AppIndicator extension) | `gtk` / `fdo` (`BecomeMonitor` optional) |
| **KDE Plasma** | `wayland` (`ext-data-control-v1` / `zwlr-data-control-v1`) | XDG portal (`libei`) | Built-in `statusnotifier` | `fdo` (`BecomeMonitor`) |
| **Sway / Hyprland** | `wayland` (`ext-data-control-v1` / `zwlr-data-control-v1`) | `wayland` (`zwp_virtual_keyboard_v1` / `zwlr_virtual_pointer_v1`) | Built-in `statusnotifier` (e.g. Waybar) | `fdo` (`BecomeMonitor` with `mako` / `dunst` / `swaync`) |
| **Niri** | `wayland` (`ext-data-control-v1`) | XDG portal (`libei`) | Built-in `statusnotifier` (e.g. Waybar) | `fdo` (`BecomeMonitor` with `mako` / `dunst` / `swaync`) |
| **XFCE / Cinnamon** | `gtk` (X11) | XDG portal / X11 | Built-in `statusnotifier` | `fdo` (`BecomeMonitor` with `xfce4-notifyd` / daemon) |

> **Note:** On Wayland compositors without GNOME Shell, background clipboard
> sync requires `ext-data-control-v1` or `zwlr-data-control-v1` support in the
> compositor.

### Autostart

The XDG autostart entry starts `valent-ms --gapplication-service` in the
background with `StartupNotify=false` so non-GNOME panels do not show a stuck
busy cursor. On compositors or desktops without a `Background` portal backend,
missing portal errors are ignored gracefully.

## Optional Flatpak Permissions

By default, the Flatpak uses a narrowed D-Bus sandbox without host command
execution or unrestricted session-bus monitoring. Enable these only if needed:

* **Run Command on the host** (also allows reading host-only `/tmp` album art
  for MPRIS):

  ```sh
  flatpak override --user --talk-name=org.freedesktop.Flatpak io.github.msinphilpk.ValentMS
  ```

* **Desktop-to-phone notification mirroring** (Flatpak's D-Bus proxy blocks
  `org.freedesktop.DBus.Monitoring.BecomeMonitor` unless full session-bus
  access is granted):

  ```sh
  flatpak override --user --socket=session-bus io.github.msinphilpk.ValentMS
  ```

To reset all user overrides:

```sh
flatpak override --user --reset io.github.msinphilpk.ValentMS
```

## Firewall Ports

**valent-ms** uses the KDE Connect protocol over LAN:

| Traffic | Protocol / Port | Purpose |
| --- | --- | --- |
| Primary LAN discovery & packets | **UDP** `1716–1764`, **TCP** `1716–1764` | Broadcast discovery (`1716` default) and TLS packet channels |
| Auxiliary transfers / SFTP | **TCP** `1739–1764` | File transfers and SFTP mounts (subset of the range above) |
| mDNS discovery | **UDP** `5353` | DNS-SD service `_kdeconnect._udp` (requires Avahi) |

For compatibility with older KDE Connect clients, opening `1714–1764` TCP/UDP
is safe:

### `firewalld` (Fedora, openSUSE, RHEL)

```sh
sudo firewall-cmd --permanent --add-service=kdeconnect
sudo firewall-cmd --reload
```

Or explicitly:

```sh
sudo firewall-cmd --permanent --add-port=1714-1764/tcp --add-port=1714-1764/udp
sudo firewall-cmd --permanent --add-service=mdns
sudo firewall-cmd --reload
```

### `ufw` (Ubuntu, Debian, Arch)

```sh
sudo ufw allow 1714:1764/tcp
sudo ufw allow 1714:1764/udp
sudo ufw allow 5353/udp
```

## Troubleshooting

### Devices do not discover each other

1. Confirm both devices are on the same LAN/VLAN and AP/client isolation is
   disabled on your router.
2. Verify the firewall ports above are open on the desktop.
3. Check that Avahi is running if you rely on mDNS (`systemctl status avahi-daemon`).
4. Try connecting directly by IP address from the app's device connection dialog
   (uses TCP port `1716` by default).
5. On Flatpak, verify `--share=network` has not been overridden and restart the
   service (`flatpak kill io.github.msinphilpk.ValentMS`).

### Certificate expired or mismatch errors

* **Certificate expired:** **valent-ms** automatically regenerates its own
  expired certificate while keeping the same device ID. If a *remote* device's
  certificate has expired, renew it on that device, then **Unpair** and pair
  again.
* **Certificate mismatch:** this means a paired device presented a different
  TLS certificate than the pinned `certificate.pem`. If you expected this
  (for example, after reinstalling the app or resetting a phone), **Unpair**
  and pair again after verifying the 8-character key on both devices.

### Incoming files or links do not open automatically

For security, incoming files, `open: true` files, and URLs require explicit
confirmation (**Accept** / **Open**) from the notification within 60 seconds.
Repeated rapid requests are rate-limited.

### MPRIS album art missing in Flatpak

Common native and Flatpak player caches are mounted read-only. If a player
writes temporary cover art to host `/tmp`, enable the
`org.freedesktop.Flatpak` override above so `valent-ms` can read it.
