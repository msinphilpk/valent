# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

if not wayland_server_dep.found()
  subdir_done()
endif

wayland_server_protocols = [
  'ext-data-control-v1',
  'virtual-keyboard-unstable-v1',
  'wlr-data-control-unstable-v1',
  'wlr-virtual-pointer-unstable-v1',
]

wayland_test_protocol_headers = []
foreach protocol : wayland_server_protocols
  xml = files('../../../src/plugins/wayland/protocols/@0@.xml'.format(protocol))

  header = custom_target('@0@-server-protocol.h'.format(protocol),
      input: xml,
     output: '@0@-server-protocol.h'.format(protocol),
    command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
  )

  wayland_test_protocol_headers += [header]
endforeach

# Dependencies
plugin_wayland_test_deps = [
  libvalent_test_dep,
  plugin_wayland_deps,
  wayland_server_dep,
]

plugin_wayland_tests = {
  'test-wayland-clipboard': disabler(),
}

if xkbcommon_dep.found()
  plugin_wayland_tests += {
    'test-wayland-input': disabler(),
  }
endif

foreach test, test_wrapper : plugin_wayland_tests
  plugin_wayland_tests_env = [
    'G_TEST_EXE=@0@'.format(join_paths(meson.current_build_dir(), test)),
    'G_TEST_LIBDIR=@0@'.format(get_option('tests_libdir')),
  ]
  foreach envvar : tests_env
    if not (test_wrapper.found() and envvar.startswith('LD_LIBRARY_PATH'))
      plugin_wayland_tests_env += envvar
    endif
  endforeach

  test_program = executable(test, ['@0@.c'.format(test)] + wayland_test_protocol_headers,
                 c_args: tests_c_args,
           dependencies: plugin_wayland_test_deps,
    include_directories: plugin_wayland_include_directories,
              link_args: tests_link_args,
             link_whole: [libvalent_test, plugin_wayland],
                install: get_option('installed_tests'),
            install_dir: installed_tests_execdir,
         export_dynamic: true,
  )

  if not test_wrapper.found()
    test_wrapper = test_program
  endif

  test(test, test_wrapper,
            env: plugin_wayland_tests_env,
    is_parallel: false,
       protocol: 'tap',
          suite: ['plugins', 'wayland'],
        timeout: tests_timeout,
  )

  installed_tests_plan += [{
    'program': test_program,
    'wrapper': test_wrapper,
  }]
endforeach
