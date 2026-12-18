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

    dbus-run-session -- xwfb-run -- \
        meson test -C "${builddir}" \
                   --no-rebuild \
                   --print-errorlogs \
                   --num-processes "${JOBS}" \
                   --timeout-multiplier 2 \
                   "$@"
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
                -Dfuzz_tests=true \
                /build/_build && \
    meson compile -C /build/_build || return 1

    step "Tests under sanitizers"
    run_tests /build/_build
}

stage_fuzz() {
    step "Fuzzing build under AddressSanitizer + UBSan (${COMPILER})"
    meson setup -Db_sanitize=address,undefined \
                -Db_lundef=false \
                -Dintrospection=false \
                -Dtests=true \
                -Dfuzz_tests=true \
                /build/_build && \
    meson compile -C /build/_build || return 1

    step "Fuzz tests (repeat ${REPEAT})"
    run_tests /build/_build --repeat "${REPEAT}"
}

stage_tsan() {
    local tsan_args=()

    if [ "${COMPILER}" = "gcc" ] && [ -d /opt/tsan/lib ]; then
        tsan_args+=(-Dtests_libdir=/opt/tsan/lib)
    fi

    step "ThreadSanitizer build (${COMPILER})"
    meson setup -Db_sanitize=thread \
                -Db_lundef=false \
                -Dintrospection=false \
                -Dtests=true \
                "${tsan_args[@]}" \
                /build/_build && \
    meson compile -C /build/_build || return 1

    step "Tests under ThreadSanitizer"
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
    lint|build|test|asan|tsan|fuzz|analyzer|cppcheck)
        "stage_${STAGE}"
        ;;
    *)
        echo "unknown stage: ${STAGE}" >&2
        exit 2
        ;;
esac
