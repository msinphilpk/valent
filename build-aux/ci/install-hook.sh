#!/usr/bin/env bash

# SPDX-License-Identifier: CC0-1.0
# SPDX-FileCopyrightText: No rights reserved

# Install the local CI pipeline as this clone's git pre-push hook.

set -euo pipefail

ROOT="$(git rev-parse --show-toplevel)"
HOOKS="$(git rev-parse --git-path hooks)"
HOOK="${HOOKS}/pre-push"

mkdir -p "${HOOKS}"

if [ -e "${HOOK}" ] && ! grep -q 'valent-ci' "${HOOK}"; then
    echo "${HOOK} already exists and is not the Valent CI hook; not replacing it" >&2
    exit 1
fi

# A small wrapper, so the hook always runs the copy in the current checkout
cat > "${HOOK}" <<'EOF'
#!/usr/bin/env bash
# valent-ci: installed by build-aux/ci/install-hook.sh
exec "$(git rev-parse --show-toplevel)/build-aux/ci/pre-push" "$@"
EOF
chmod +x "${HOOK}"

echo "Installed ${HOOK} (runs ${ROOT}/build-aux/ci/pre-push)"
