<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# Release and Packaging Checklist

Operational checklist for moving **valent-ms** from `1.0.0.alpha.50` through
`1.0.0.beta.1`, `1.0.0.rc.1`, and `1.0.0`.

## Release Gates

| Gate | Required before tagging |
| --- | --- |
| **1.0.0.beta.1** | Phase 0 and Phase 1 complete, including the per-DE manual QA matrix in [manual-qa.md](manual-qa.md) |
| **1.0.0.rc.1** | Phase 2 complete (zero open `security`-labelled GitHub issues), Phase 3 milestone items complete, `libvalent-1.so` ABI check clean, string freeze started |
| **1.0.0** | Two weeks on `1.0.0.rc.1` with no new crashers or regressions |

## Version Bump Steps

Keep these three files in lockstep for each release tag (`vX.Y.Z` or
`v1.0.0.beta.1`):

1. `meson.build` — update `version:` (`project('valent-ms', ...)`).
2. `CHANGELOG.md` — promote entries from `## [Unreleased]` under a dated
   heading (`## [1.0.0.beta.1] - YYYY-MM-DD`).
3. `data/metainfo/io.github.msinphilpk.ValentMS.metainfo.xml.in.in` — prepend a
   `<release>` entry pointing `<url>` to
   `https://github.com/msinphilpk/valent/releases/tag/v<version>` (use
   `type="development"` for beta/RC and `type="stable"` for `1.0.0`).
4. Run `build-aux/ci/run.sh lint build test` (this runs
   `validate-appstream-metadata` via `appstreamcli validate --no-net` when
   available, plus `cspell`, `reuse`, `shellcheck`, and `POTFILES`).

## String Freeze and Translations

Start the string freeze two weeks before tagging `1.0.0.rc.1`:

1. Avoid adding or changing translatable strings in `src/` and `data/`.
2. Verify `po/POTFILES.in` covers all translatable files with
   `./tests/extra/potfiles-check.sh` (also part of `lint`).
3. Regenerate `po/valent.pot` from the build directory (`meson compile -C
   _build valent-ms-pot`) and notify translators.
4. Confirm existing translations in `po/LINGUAS` build cleanly (`es`, `et`,
   `fr`, `gl`, `it`, `nl`, `pt_BR`, `ru`, `te`, `zh_CN`).

## Stable Flatpak and Flathub Preparation

`build-aux/flatpak/io.github.msinphilpk.ValentMS.Devel.json` serves as the
development/nightly channel. For the stable Flathub submission based on
`build-aux/flatpak/io.github.msinphilpk.ValentMS.json`:

* **Pin the release source:** replace `"branch": "main"` in the `valent`
  module with the release `"tag"` and `"commit"` hash (required by Flathub).
* **Check runtime version:** verify `runtime-version` (`org.gnome.Platform` /
  `org.gnome.Sdk` `49`) is still supported when submitting.
* **Verify sandbox permissions for review:**
  * Already narrowed: `--socket=session-bus`, `org.freedesktop.DBus`, and
    `org.freedesktop.Flatpak` are omitted (opt-in overrides are documented in
    [user-guide.md](user-guide.md)).
  * Prepare brief review justifications for remaining broad permissions:
    `--filesystem=xdg-download` (incoming shared files), read-only music and
    player cache mounts (MPRIS album art), `--filesystem=xdg-run/gvfsd` (SFTP
    mounts), `--filesystem=xdg-run/pipewire-0:ro` (system volume),
    `--socket=ssh-auth` (SFTP), `--talk-name=org.gnome.evolution.dataserver.*`
    (contacts/SMS), `--talk-name=org.kde.StatusNotifierWatcher` (tray icon),
    `--talk-name=org.mpris.MediaPlayer2.*` (media control), and system bus
    talks (`bluez`, `Avahi`, `hostname1`, `login1`, `ModemManager1`, `UPower`).
* **Self-hosted repo (optional):** `.github/workflows/cd.yml` already builds
  `x86_64` and `aarch64` Flatpaks when `GPG_PRIVATE_KEY` and `GPG_PASSPHRASE`
  secrets are configured and GitHub Pages is enabled.
* **Validation:** run `flatpak-builder` and `flathub-build`/lint checks on the
  submission manifest before opening the Flathub PR.

## Distro Packaging Notes

`libvalent-1` stays public and ABI-stable at `1.0.0` (see
[CONTRIBUTING.md](../CONTRIBUTING.md)). Native packages for **Fedora** (COPR
then official), **Arch** (AUR then extra), and **Debian/Ubuntu** should:

* Declare a conflict with upstream `valent` (both install `libvalent-1.so`,
  `Valent-1` GIR/typelib, headers, `libvalent-1.pc`, and VAPI).
* Build with Meson `>= 1.1` (`--buildtype=release`).

### Dependencies (from `meson.build`)

* **Required:**
  * `glib2` / `gio-2.0` / `gio-unix-2.0` `>= 2.84.0`
  * `gnutls` `>= 3.1.3`
  * `json-glib-1.0` `>= 1.6.0`
  * `libdex-1` `>= 1.0`
  * `libpeas-2` `>= 2.0.0`
  * `libportal` `>= 0.9`
  * `tracker-sparql-3.0` (`tinysparql`) `>= 3.0`
  * `libebook-1.2` (`evolution-data-server`) `>= 3.48`
  * `libphonenumber`
* **Optional / default plugins:**
  * UI (`gnome` / `gtk` plugins): `gtk4` `>= 4.15.2`, `libadwaita-1` `>= 1.6`,
    `glycin-2` `>= 2.0.1`, `libportal-gtk4` `>= 0.9`
  * Remote input (`xdp` / `wayland`): `libei-1.0` `>= 1.3.0`, `wayland-client`,
    `wayland-scanner`, `xkbcommon` `>= 1.0.0`
  * Audio/media: `libpipewire-0.3` `>= 1.0.0`, `gstreamer-1.0`
  * Profiling/tests: `sysprof-capture-4` `>= 3.38`, `libwalbottle-0` `>= 0.3.0`
    (`wayland-server` for Wayland mock tests)

### Pre-`1.0.0.rc.1` ABI Check

Before tagging `1.0.0.rc.1`, compare `libvalent-1.so` against the previous
baseline with `abidiff` (`.github/workflows/ci.yml` defines the `abidiff`
suite with `-Dintrospection=false -Dplugins=false`).
