#!/usr/bin/env bash

# SPDX-License-Identifier: CC0-1.0
# SPDX-FileCopyrightText: No rights reserved

# Local CI pipeline for Valent.
#
# Snapshots a revision, then runs each stage in a fresh rootless Podman
# container built from build-aux/docker/Dockerfile + build-aux/ci/Containerfile.
# Logs are kept under ${XDG_CACHE_HOME:-~/.cache}/valent-ci/runs/.

set -uo pipefail

usage() {
    cat <<EOF
Usage: build-aux/ci/run.sh [OPTIONS] [STAGE...]

Stages:
  lint       commitlint, cspell, reuse, shellcheck, POTFILES check
  build      release build with API documentation
  test       debug build and full test suite under a headless display
  asan       AddressSanitizer + UBSan build and test suite
  analyzer   build with the GCC static analyzer (-fanalyzer)
  cppcheck   cppcheck over src/

  Default: lint build test. --all runs every stage.

Options:
  -r, --rev REV        Revision to test (default: HEAD)
  -w, --worktree       Test the working tree, including uncommitted changes
  -b, --base REV       Base for commit/changed-file checks
                       (default: merge-base with origin/main, or main)
  -c, --compiler CC    gcc (default) or clang
  -n, --repeat N       Run the test suite N times (default: 1)
  -a, --all            Run every stage
  -f, --fail-fast      Stop at the first failing stage
  -k, --keep           Keep the source snapshot and build directories
      --rebuild-image  Rebuild the CI image even if it is up to date
  -h, --help           Show this help
EOF
}

REV="HEAD"
WORKTREE=0
BASE=""
COMPILER="gcc"
REPEAT=1
FAIL_FAST=0
KEEP=0
REBUILD_IMAGE=0
STAGES=()
ALL_STAGES=(lint build test asan analyzer cppcheck)
DEFAULT_STAGES=(lint build test)

while [ $# -gt 0 ]; do
    case "$1" in
        -r|--rev)        REV="$2"; shift 2 ;;
        -w|--worktree)   WORKTREE=1; shift ;;
        -b|--base)       BASE="$2"; shift 2 ;;
        -c|--compiler)   COMPILER="$2"; shift 2 ;;
        -n|--repeat)     REPEAT="$2"; shift 2 ;;
        -a|--all)        STAGES=("${ALL_STAGES[@]}"); shift ;;
        -f|--fail-fast)  FAIL_FAST=1; shift ;;
        -k|--keep)       KEEP=1; shift ;;
        --rebuild-image) REBUILD_IMAGE=1; shift ;;
        -h|--help)       usage; exit 0 ;;
        -*)              echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
        *)               STAGES+=("$1"); shift ;;
    esac
done

[ ${#STAGES[@]} -eq 0 ] && STAGES=("${DEFAULT_STAGES[@]}")

for stage in "${STAGES[@]}"; do
    case " ${ALL_STAGES[*]} " in
        *" ${stage} "*) ;;
        *) echo "unknown stage: ${stage}" >&2; exit 2 ;;
    esac
done

case "${COMPILER}" in
    gcc|clang) ;;
    *) echo "unknown compiler: ${COMPILER}" >&2; exit 2 ;;
esac

if ! command -v podman >/dev/null; then
    echo "podman is required" >&2
    exit 1
fi

ROOT="$(git rev-parse --show-toplevel)" || exit 1
cd "${ROOT}" || exit 1

CACHE="${XDG_CACHE_HOME:-${HOME}/.cache}/valent-ci"
BASE_IMAGE="localhost/valent-ci-base:latest"
IMAGE="localhost/valent-ci:latest"

if [ -t 1 ]; then
    C_OK=$'\e[32m'; C_FAIL=$'\e[31m'; C_DIM=$'\e[2m'; C_OFF=$'\e[0m'
else
    C_OK=""; C_FAIL=""; C_DIM=""; C_OFF=""
fi

log() {
    printf '%s\n' "$*"
}


#
# Image
#
ensure_image() {
    local hash current

    hash="$(cat build-aux/docker/Dockerfile build-aux/ci/Containerfile | \
            sha256sum | cut -c1-16)"
    current="$(podman image inspect "${IMAGE}" \
                 --format '{{index .Labels "valent.ci.hash"}}' 2>/dev/null)"

    if [ "${REBUILD_IMAGE}" -eq 0 ] && [ "${current}" = "${hash}" ]; then
        return 0
    fi

    log "==> Building CI image (one-time; this takes a while)"
    mkdir -p "${CACHE}/runs"

    podman build --tag "${BASE_IMAGE}" \
                 --file build-aux/docker/Dockerfile \
                 build-aux/docker > "${CACHE}/image-build.log" 2>&1 && \
    podman build --tag "${IMAGE}" \
                 --label "valent.ci.hash=${hash}" \
                 --build-arg "BASE=${BASE_IMAGE}" \
                 --file build-aux/ci/Containerfile \
                 build-aux/ci >> "${CACHE}/image-build.log" 2>&1

    # shellcheck disable=SC2181
    if [ $? -ne 0 ]; then
        log "${C_FAIL}Image build failed${C_OFF}; see ${CACHE}/image-build.log"
        tail -n 20 "${CACHE}/image-build.log"
        exit 1
    fi
}


#
# Source snapshot
#
ensure_submodules() {
    if [ ! -e subprojects/gvc/meson.build ]; then
        log "==> Initializing submodules"
        git submodule update --init --recursive || exit 1
    fi
}

snapshot() {
    local dest="$1"
    local sha="$2"

    mkdir -p "${dest}"

    if [ "${WORKTREE}" -eq 1 ]; then
        # Tracked and untracked (but not ignored) files, as they are on disk
        git ls-files -z --cached --others --exclude-standard | \
            grep -zv '^subprojects/gvc$' | \
            xargs -0 cp --parents --no-dereference -t "${dest}" || return 1
        mkdir -p "${dest}/subprojects/gvc"
        git -C subprojects/gvc archive HEAD | \
            tar -x -C "${dest}/subprojects/gvc" || return 1
    else
        local gvc

        git archive "${sha}" | tar -x -C "${dest}" || return 1
        gvc="$(git ls-tree "${sha}" subprojects/gvc | awk '{print $3}')"
        if [ -n "${gvc}" ]; then
            mkdir -p "${dest}/subprojects/gvc"
            git -C subprojects/gvc archive "${gvc}" | \
                tar -x -C "${dest}/subprojects/gvc" || return 1
        fi
    fi
}

write_meta() {
    local meta="$1"
    local sha="$2"
    local base_ref base_sha

    mkdir -p "${meta}"

    if [ -n "${BASE}" ]; then
        base_ref="${BASE}"
    elif git rev-parse --verify -q origin/main >/dev/null; then
        base_ref="origin/main"
    else
        base_ref="main"
    fi

    base_sha="$(git merge-base "${base_ref}" "${sha}" 2>/dev/null)"

    : > "${meta}/commits"
    : > "${meta}/changed"

    if [ -n "${base_sha}" ] && [ "${base_sha}" != "${sha}" ]; then
        git log -z --no-merges --format='%B' "${base_sha}..${sha}" \
            > "${meta}/commits"
        git diff --name-only --diff-filter=d "${base_sha}" "${sha}" \
            > "${meta}/changed"
    fi

    if [ "${WORKTREE}" -eq 1 ]; then
        {
            git diff --name-only --diff-filter=d HEAD
            git ls-files --others --exclude-standard
        } >> "${meta}/changed"
        sort -u -o "${meta}/changed" "${meta}/changed"
    fi

    echo "${base_sha:-none}"
}


#
# Stages
#
run_stage() {
    local stage="$1"
    local builddir="${WORK}/build-${stage}"
    local logfile="${RUN_DIR}/${stage}.log"
    local start status elapsed

    rm -rf "${builddir}"
    mkdir -p "${builddir}"

    printf '  %-10s ' "${stage}"
    start="$(date +%s)"

    podman run --rm \
               --security-opt label=disable \
               --env "CI_COMPILER=${COMPILER}" \
               --env "CI_REPEAT=${REPEAT}" \
               --volume "${WORK}/src:/src:ro" \
               --volume "${builddir}:/build" \
               --volume "${CACHE}/ccache:/ccache" \
               --volume "${WORK}/meta:/meta:ro" \
               --volume "${STAGES_SCRIPT}:/ci/stages.sh:ro" \
               "${IMAGE}" \
               bash /ci/stages.sh "${stage}" \
               > "${logfile}" 2>&1
    status=$?
    elapsed=$(( $(date +%s) - start ))

    # Keep meson's logs (testlog.txt etc.) next to the stage log
    if [ -d "${builddir}/_build/meson-logs" ]; then
        cp -r "${builddir}/_build/meson-logs" "${RUN_DIR}/${stage}-meson-logs"
    fi

    # Keep the first attempt's log if failed tests were retried
    if [ -f "${builddir}/testlog-first-attempt.txt" ]; then
        cp "${builddir}/testlog-first-attempt.txt" \
           "${RUN_DIR}/${stage}-testlog-first-attempt.txt"
    fi

    if [ "${status}" -eq 0 ] && [ -s "${builddir}/flaky" ]; then
        local flaky
        flaky="$(tr '\n' ' ' < "${builddir}/flaky")"
        printf '%sPASS%s %s(%ss)%s  %sflaky: %s%s\n' "${C_OK}" "${C_OFF}" \
               "${C_DIM}" "${elapsed}" "${C_OFF}" "${C_FAIL}" "${flaky% }" "${C_OFF}"
        echo "${stage} PASS ${elapsed}s flaky: ${flaky% }" >> "${RUN_DIR}/summary"
        FLAKY_TESTS+=("${flaky% }")
    elif [ "${status}" -eq 0 ]; then
        printf '%sPASS%s %s(%ss)%s\n' "${C_OK}" "${C_OFF}" "${C_DIM}" "${elapsed}" "${C_OFF}"
        echo "${stage} PASS ${elapsed}s" >> "${RUN_DIR}/summary"
    else
        printf '%sFAIL%s %s(%ss)%s\n' "${C_FAIL}" "${C_OFF}" "${C_DIM}" "${elapsed}" "${C_OFF}"
        echo "${stage} FAIL ${elapsed}s" >> "${RUN_DIR}/summary"
        tail -n 25 "${logfile}" | sed 's/^/      /'
        printf '      full log: %s\n' "${logfile}"
    fi

    return "${status}"
}


#
# Main
#
ensure_submodules
ensure_image

if [ "${WORKTREE}" -eq 1 ]; then
    SHA="$(git rev-parse HEAD)"
    LABEL="$(git rev-parse --short HEAD)-worktree"
else
    SHA="$(git rev-parse --verify "${REV}^{commit}")" || exit 1
    LABEL="$(git rev-parse --short "${SHA}")"
fi

RUN_ID="$(date +%Y%m%d-%H%M%S)-${LABEL}"
RUN_DIR="${CACHE}/runs/${RUN_ID}"
WORK="${CACHE}/work/${RUN_ID}"
mkdir -p "${RUN_DIR}" "${WORK}" "${CACHE}/ccache"

# shellcheck disable=SC2329  # invoked by the EXIT trap
cleanup() {
    if [ "${KEEP}" -eq 0 ]; then
        rm -rf "${WORK}"
    fi
}
trap cleanup EXIT

snapshot "${WORK}/src" "${SHA}" || { log "snapshot failed"; exit 1; }

# Use the stage definitions versioned with the revision under test. Older
# revisions (from before the local CI existed) use the current checkout's.
STAGES_SCRIPT="${WORK}/src/build-aux/ci/stages.sh"
if [ ! -f "${STAGES_SCRIPT}" ]; then
    STAGES_SCRIPT="${ROOT}/build-aux/ci/stages.sh"
    log "    (no build-aux/ci/stages.sh in this revision; using the checkout's)"
fi
BASE_SHA="$(write_meta "${WORK}/meta" "${SHA}")"

log "==> Valent CI: ${LABEL} (${COMPILER}), base ${BASE_SHA:0:12}"
log "    stages: ${STAGES[*]}"
{
    echo "revision ${SHA}"
    echo "worktree ${WORKTREE}"
    echo "base ${BASE_SHA}"
    echo "compiler ${COMPILER}"
} > "${RUN_DIR}/info"

FAILED=0
FLAKY_TESTS=()
for stage in "${STAGES[@]}"; do
    if ! run_stage "${stage}"; then
        FAILED=1
        [ "${FAIL_FAST}" -eq 1 ] && break
    fi
done

# Keep the 30 most recent runs
find "${CACHE}/runs" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | \
    sort -r | tail -n +31 | \
    while read -r old; do rm -rf "${CACHE:?}/runs/${old}"; done

if [ "${FAILED}" -eq 0 ]; then
    log "${C_OK}==> All stages passed${C_OFF}  (logs: ${RUN_DIR})"
    if [ ${#FLAKY_TESTS[@]} -gt 0 ]; then
        log "    note: flaky tests passed on retry: ${FLAKY_TESTS[*]}"
    fi
else
    log "${C_FAIL}==> Pipeline failed${C_OFF}  (logs: ${RUN_DIR})"
fi

[ "${KEEP}" -eq 1 ] && log "    kept: ${WORK}"
exit "${FAILED}"
