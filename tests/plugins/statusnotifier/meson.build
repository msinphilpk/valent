# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

# Dependencies
plugin_statusnotifier_test_deps = [
  libvalent_test_dep,
  plugin_statusnotifier_deps,
]

plugin_statusnotifier_tests = [
  'test-statusnotifier',
]

foreach test : plugin_statusnotifier_tests
  test_program = executable(test, '@0@.c'.format(test),
                 c_args: tests_c_args,
           dependencies: plugin_statusnotifier_test_deps,
    include_directories: plugin_statusnotifier_include_directories,
              link_args: tests_link_args,
             link_whole: [libvalent_test, plugin_statusnotifier],
                install: get_option('installed_tests'),
            install_dir: installed_tests_execdir,
         export_dynamic: true,
  )

  test(test, test_program,
           args: ['--tap'],
            env: tests_env,
    is_parallel: false,
       protocol: 'tap',
          suite: ['plugins', 'statusnotifier'],
        timeout: tests_timeout,
  )

  installed_tests_plan += [{
    'program': test_program,
  }]
endforeach
