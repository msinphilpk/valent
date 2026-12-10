# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

# Dependencies
if not (wayland_client_dep.found() and wayland_scanner.found())
  error('"@0@" plugin requires wayland-client and wayland-scanner'.format(plugin_name))
endif

plugin_wayland_deps = [
  libvalent_dep,
  wayland_client_dep,
]

# Wayland Protocols
wayland_protocols = [
  'ext-data-control-v1',
  'virtual-keyboard-unstable-v1',
  'wlr-data-control-unstable-v1',
  'wlr-virtual-pointer-unstable-v1',
]

plugin_wayland_protocol_sources = []
foreach protocol : wayland_protocols
  xml = files('protocols/@0@.xml'.format(protocol))

  header = custom_target('@0@-client-protocol.h'.format(protocol),
      input: xml,
     output: '@0@-client-protocol.h'.format(protocol),
    command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
  )

  code = custom_target('@0@-protocol.c'.format(protocol),
      input: xml,
     output: '@0@-protocol.c'.format(protocol),
    command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
  )

  plugin_wayland_protocol_sources += [header, code]
endforeach

# Sources
plugin_wayland_sources = files([
  'wayland-plugin.c',
  'valent-wayland-clipboard.c',
  'valent-wayland-utils.c',
]) + plugin_wayland_protocol_sources

if xkbcommon_dep.found()
  plugin_wayland_deps += xkbcommon_dep
  plugin_wayland_sources += files(['valent-wayland-input.c'])
endif

plugin_wayland_include_directories = [include_directories('.')]

# Resources
plugin_wayland_info = i18n.merge_file(
    args: plugins_po_args,
   input: configure_file(
            input: files('wayland.plugin.desktop.in'),
           output: 'wayland.plugin.desktop',
    configuration: plugins_conf,
  ),
  output: 'wayland.plugin',
  po_dir: po_dir,
    type: 'desktop',
)

plugin_wayland_resources = gnome.compile_resources('wayland-resources',
                                                   'wayland.gresource.xml',
        c_name: 'wayland',
  dependencies: [plugin_wayland_info],
)
plugin_wayland_sources += plugin_wayland_resources

# Static Build
plugin_wayland = static_library('plugin-wayland',
                                plugin_wayland_sources,
    include_directories: plugin_wayland_include_directories,
           dependencies: plugin_wayland_deps,
                 c_args: plugins_c_args + release_args,
  gnu_symbol_visibility: 'hidden',
)

plugins_static += [plugin_wayland]
