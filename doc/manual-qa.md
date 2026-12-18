<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# Phase 1 Manual QA Guide

Checklist and commands for manually verifying desktop-environment independence
across the target environments: **GNOME**, **KDE Plasma**, **Sway**,
**Hyprland**, **Niri**, **XFCE**, and **Cinnamon**.

## 1. Rebuild and restart the user Flatpak

[`io.github.msinphilpk.ValentMS.json`](../build-aux/flatpak/io.github.msinphilpk.ValentMS.json)
builds from `main`:

```sh
flatpak kill io.github.msinphilpk.ValentMS
flatpak-builder --user --install --force-clean \
  --state-dir=~/.cache/valent-ms-flatpak/.flatpak-builder \
  ~/.cache/valent-ms-flatpak \
  build-aux/flatpak/io.github.msinphilpk.ValentMS.json
flatpak run io.github.msinphilpk.ValentMS --gapplication-service &
```

## 2. D-Bus smoke check for `statusnotifier` (`#431`)

Works even when the current session has no `StatusNotifierWatcher` (for
example, vanilla GNOME without an AppIndicator extension):

```sh
gdbus introspect --session --dest io.github.msinphilpk.ValentMS --object-path /StatusNotifierItem
gdbus call --session --dest io.github.msinphilpk.ValentMS --object-path /MenuBar \
  --method com.canonical.dbusmenu.GetLayout 0 -1 '[]'
```

Expected:

* `/StatusNotifierItem` exposes `org.kde.StatusNotifierItem` with
  `IconName = "io.github.msinphilpk.ValentMS-symbolic"`, `Status`, `ToolTip`,
  and `Menu = "/MenuBar"`.
* `GetLayout` returns paired/connected devices (with battery state in the label
  when connected), device submenus/actions (`Run Command`, `Browse Folders`,
  `Ping`, `Ring`, `Open Device`), and app actions (`Open Valent`, `Send Files`,
  `Messages`, `Media Controls`, `Remote Input`, `Quit`).

## 3. Feature checks

### Tray / StatusNotifierItem (`#431`)

* **GNOME:** enable the *AppIndicator and KStatusNotifierItem Support* Shell
  extension (`appindicatorsupport@rgcjonas.gmail.com`) and verify the panel icon,
  tooltip, left-click activation, right-click menu, device submenus, and `Quit`.
* **KDE Plasma / Waybar (Sway, Hyprland, Niri) / XFCE / Cinnamon:**
  * Icon renders cleanly and follows panel theme recoloring.
  * Tooltip updates when a device connects, disconnects, or charges.
  * Incoming pair request switches `Status` to `NeedsAttention` and exposes
    `Accept` / `Reject` in the device submenu.
  * `Run Command` and `Browse Folders` submenus populate and activate actions.
  * `Open Device`, `Open Valent`, and `Quit` work from the menu.

### Wayland background clipboard (`#624`, `#1087`)

* **KDE Plasma / Sway / Hyprland / Niri:** copy text on the desktop while
  Valent has no focused window and verify it syncs to the phone; copy text on
  the phone and verify it syncs to the desktop clipboard (primary selection
  remains ignored).

### Wayland remote input (`ValentWaylandInput`)

* **Sway / Hyprland / wlroots:** test pointer motion, left/right/middle clicks,
  scroll, and keyboard typing (including non-ASCII/shifted keys) from the
  phone's Remote Input screen.

### Notifications (`#983`)

*Note:* Inside Flatpak, `BecomeMonitor` requires opting in with
`flatpak override --user --socket=session-bus io.github.msinphilpk.ValentMS`
(and host Run Command requires
`flatpak override --user --talk-name=org.freedesktop.Flatpak io.github.msinphilpk.ValentMS`).

* **XFCE (`xfce4-notifyd`) / `mako` / `dunst` / `swaync` / KDE Plasma:**
  confirm `BecomeMonitor` receives desktop notifications and forwards them to
  the phone, and phone notifications appear with icons (`#1082`) and focus
  tokens (`#1031`).

## 4. Per-DE QA matrix (run before each beta)

| DE / Compositor | Pairing | Clipboard (2-way) | Notifications (2-way) | Share | Input | Media | SFTP mount | Run command | Tray (`#431`) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| GNOME (Wayland) | | | | | | | | | |
| KDE Plasma (Wayland) | | | | | | | | | |
| Sway | | | | | | | | | |
| Hyprland | | | | | | | | | |
| Niri | | | | | | | | | |
| XFCE | | | | | | | | | |
| Cinnamon | | | | | | | | | |
