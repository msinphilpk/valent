# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

# Dependencies
plugin_statusnotifier_deps = [
  libvalent_dep,
]

# Sources
plugin_statusnotifier_sources = files([
  'statusnotifier-plugin.c',
  'valent-statusnotifier-item.c',
])

plugin_statusnotifier_include_directories = [include_directories('.')]

# Resources
plugin_statusnotifier_info = i18n.merge_file(
    args: plugins_po_args,
   input: configure_file(
            input: files('statusnotifier.plugin.desktop.in'),
           output: 'statusnotifier.plugin.desktop',
    configuration: plugins_conf,
  ),
  output: 'statusnotifier.plugin',
  po_dir: po_dir,
    type: 'desktop',
)

plugin_statusnotifier_resources = gnome.compile_resources('statusnotifier-resources',
                                                          'statusnotifier.gresource.xml',
        c_name: 'statusnotifier',
  dependencies: [plugin_statusnotifier_info],
)
plugin_statusnotifier_sources += plugin_statusnotifier_resources

# Static Build
plugin_statusnotifier = static_library('plugin-statusnotifier',
                                       plugin_statusnotifier_sources,
    include_directories: plugin_statusnotifier_include_directories,
           dependencies: plugin_statusnotifier_deps,
                 c_args: plugins_c_args + release_args,
  gnu_symbol_visibility: 'hidden',
)

plugins_static += [plugin_statusnotifier]
