<!--
SPDX-License-Identifier: CC0-1.0
SPDX-FileCopyrightText: No rights reserved
-->

# Local CI

This fork runs its CI on the developer's machine, in rootless Podman, instead
of on GitHub Actions. The inherited `.github/workflows` are left unchanged (to
keep upstream merges clean), and Actions stays disabled on the fork.

## Usage

```sh
build-aux/ci/run.sh                 # lint, build, test on HEAD
build-aux/ci/run.sh --worktree      # include uncommitted changes
build-aux/ci/run.sh --all           # also asan, analyzer, cppcheck
build-aux/ci/run.sh -c clang test   # one stage, with clang
build-aux/ci/run.sh -n 3 test       # repeat the test suite (flaky tests)
build-aux/ci/install-hook.sh        # run before every `git push`
```

`run.sh --help` lists every option. The only host requirement is `podman`
(and `git`).

## Stages

| Stage | What it runs | Upstream workflow job |
| --- | --- | --- |
| `lint` | commitlint (new commits), cspell (changed files), reuse, shellcheck, POTFILES check | CSpell, Commitlint, REUSE, Translations, Pre-Tests |
| `build` | release build with API documentation | Build (Documentation) |
| `test` | debug build, all tests under `dbus-run-session` + `xwfb-run` | Tests (test) |
| `asan` | AddressSanitizer + UBSan build and tests | Tests (asan) |
| `tsan` | ThreadSanitizer build and tests | Flatpak (tsan) |
| `fuzz` | AddressSanitizer + UBSan build with `-Dfuzz_tests=true` | Scheduled Fuzzing |
| `analyzer` | build with `gcc -fanalyzer` | Tests (analyzer) |
| `cppcheck` | cppcheck over `src/` | Static Analysis (cppcheck) |

Not covered locally: CodeQL, abidiff, installed tests and the Flatpak
builds.

## How it works

1. **Image.** `localhost/valent-ci` is built from
   `build-aux/docker/Dockerfile` plus `build-aux/ci/Containerfile` (the lint
   tools and ccache). It is rebuilt automatically when either file changes.
2. **Snapshot.** The revision under test (`git archive`, plus the `gvc`
   submodule) is copied under `~/.cache/valent-ci/work/` and mounted
   read-only, so the results match the commit, not the working tree.
3. **Stages.** Each stage runs `build-aux/ci/stages.sh` from the snapshot, in
   a fresh container with an empty build directory. The stage definitions
   are versioned with the code they test.
4. **Results.** Logs, plus meson's `testlog.txt` for build stages, go to
   `~/.cache/valent-ci/runs/<time>-<commit>/`. The last 30 runs are kept.
   ccache is shared between runs in `~/.cache/valent-ci/ccache`.

Containers run with `--security-opt label=disable`. Without it, SELinux stops
`bwrap` (which glycin uses to sandbox image loaders) from starting inside the
container, and the image tests fail. No extra capabilities are added.

## The pre-push hook

`install-hook.sh` installs a `pre-push` hook that runs `lint build test` on
each revision being pushed, and blocks the push if a stage fails.

- Skip it once: `git push --no-verify` or `VALENT_CI_SKIP=1 git push`
- Choose the stages: `VALENT_CI_STAGES="lint test" git push`
