#!/usr/bin/env bash

# SPDX-License-Identifier: CC0-1.0
# SPDX-FileCopyrightText: No rights reserved

# Runs one CI stage inside the CI container. Invoked by build-aux/ci/run.sh,
# which mounts:
#
#   /src      a read-only snapshot of the revision under test
#   /build    an empty, writable build directory for this stage
#   /ccache   a persistent compiler cache
#   /meta     run metadata (commit messages, changed files)
#
# Usage: stages.sh STAGE

set -uo pipefail

STAGE="${1:?usage: stages.sh STAGE}"
COMPILER="${CI_COMPILER:-gcc}"
CC="${COMPILER}"
REPEAT="${CI_REPEAT:-1}"
JOBS="$(nproc)"

export LANG=en_US.UTF-8

if [ "${COMPILER}" = "clang" ]; then
    CXX=clang++
else
    CXX=g++
fi

# Meson only adds ccache itself when it picks the compiler, so add it here
export CC="ccache ${CC}"
export CXX="ccache ${CXX}"

cd /src || exit 1

step() {
    printf '\n==> %s\n' "$*"
}

# Run a test suite under a private D-Bus session and a headless display, as
# the upstream workflows do with `xwfb-run`.
run_tests() {
    local builddir="$1"
    shift

    local -a failed_tests

    if dbus-run-session -- xwfb-run -- \
           meson test -C "${builddir}" \
                      --no-rebuild \
                      --print-errorlogs \
                      --num-processes "${JOBS}" \
                      --timeout-multiplier 2 \
                      "$@"; then
        return 0
    fi

    # Retry the failed tests once, serially. A test that passes on retry is
    # reported as flaky (see /build/flaky) rather than failing the stage; a
    # test that fails twice still fails it.
    mapfile -t failed_tests < <(python3 - "${builddir}/meson-logs/testlog.json" <<'EOF'
import json, sys
names = set()
with open(sys.argv[1], encoding='utf-8') as log:
    for line in log:
        test = json.loads(line)
        if test.get('result') not in ('OK', 'SKIP', 'EXPECTEDFAIL'):
            # "project:suite / name" -> "name", as `meson test` expects
            names.add(test['name'].split(' / ')[-1])
print('\n'.join(sorted(names)))
EOF
    )

    if [ ${#failed_tests[@]} -eq 0 ]; then
        return 1
    fi

    cp "${builddir}/meson-logs/testlog.txt" /build/testlog-first-attempt.txt
    step "Retrying failed tests once: ${failed_tests[*]}"
    if dbus-run-session -- xwfb-run -- \
           meson test -C "${builddir}" \
                      --no-rebuild \
                      --print-errorlogs \
                      --num-processes 1 \
                      --timeout-multiplier 2 \
                      "${failed_tests[@]}"; then
        printf '%s\n' "${failed_tests[@]}" > /build/flaky
        echo "FLAKY: ${failed_tests[*]} failed once, then passed"
        return 0
    fi

    return 1
}

stage_lint() {
    local failed=0

    step "Commit messages (commitlint)"
    if [ -s /meta/commits ]; then
        local n=0
        while IFS= read -r -d '' msg; do
            n=$((n + 1))
            if ! printf '%s\n' "${msg}" | \
                 commitlint --extends @commitlint/config-conventional; then
                failed=1
            fi
        done < /meta/commits
        echo "checked ${n} commit message(s)"
    else
        echo "no new commits to check"
    fi

    step "Spelling (cspell, changed files)"
    if [ -s /meta/changed ]; then
        mapfile -t files < /meta/changed
        cspell lint --no-progress --no-cache --no-must-find-files \
                    --gitignore "${files[@]}" || failed=1
    else
        echo "no changed files to check"
    fi

    step "Licensing (reuse)"
    reuse lint || failed=1

    step "Shell scripts (shellcheck)"
    mapfile -t scripts < <(find . -path ./subprojects -prune -o \
                                -name '*.sh' -type f -print)
    shellcheck "${scripts[@]}" build-aux/ci/pre-push || failed=1

    step "Translations (POTFILES)"
    ./tests/extra/potfiles-check.sh || failed=1

    return "${failed}"
}

stage_build() {
    step "Release build with documentation (${COMPILER})"
    meson setup --buildtype=release \
                -Ddocumentation=true \
                /build/_build && \
    meson compile -C /build/_build
}

stage_test() {
    step "Debug build with tests (${COMPILER})"
    meson setup -Dtests=true /build/_build && \
    meson compile -C /build/_build || return 1

    step "Tests (repeat ${REPEAT})"
    run_tests /build/_build --repeat "${REPEAT}"
}

stage_asan() {
    step "AddressSanitizer + UBSan build (${COMPILER})"
    meson setup -Db_sanitize=address,undefined \
                -Db_lundef=false \
                -Dintrospection=false \
                -Dtests=true \
                /build/_build && \
    meson compile -C /build/_build || return 1

    step "Tests under sanitizers"
    run_tests /build/_build
}

stage_analyzer() {
    if [ "${COMPILER}" != "gcc" ]; then
        echo "the analyzer stage needs gcc (got ${COMPILER})"
        return 1
    fi

    # Third-party subprojects are analyzed too, but only warn
    step "GCC static analyzer build"
    meson setup -Dc_args=-fanalyzer \
                -Dgvc:werror=false \
                -Dintrospection=false \
                -Dtests=true \
                /build/_build && \
    meson compile -C /build/_build
}

stage_cppcheck() {
    step "Configure (for compile_commands.json)"
    meson setup -Dintrospection=false -Dtests=true /build/_build || return 1

    # Generated headers (enums, resources) must exist before analysis
    meson compile -C /build/_build || return 1

    # Default checks (errors only), as in the upstream workflow
    step "cppcheck"
    cppcheck --project=/build/_build/compile_commands.json \
             --file-filter='/src/src/*' \
             -I/src/tests/fixtures \
             --library=/src/tests/extra/cppcheck.cfg \
             --suppressions-list=/src/tests/extra/cppcheck.supp \
             --inline-suppr \
             --suppress='*:/usr/include/*' \
             --error-exitcode=1 \
             --quiet \
             -j "${JOBS}"
}

case "${STAGE}" in
    lint|build|test|asan|analyzer|cppcheck)
        "stage_${STAGE}"
        ;;
    *)
        echo "unknown stage: ${STAGE}" >&2
        exit 2
        ;;
esac
