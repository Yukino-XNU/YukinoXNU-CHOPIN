#!/usr/bin/env bash
set -euo pipefail
# Resolve both the root symlink and direct execution without GNU readlink -f
# (also works on macOS). Paths and arguments stay in arrays, never eval.
entry=${BASH_SOURCE[0]}
while [[ -L "$entry" ]]; do
    base=$(cd -P -- "$(dirname -- "$entry")" && pwd)
    entry=$(readlink "$entry")
    [[ "$entry" = /* ]] || entry="$base/$entry"
done
base=$(cd -P -- "$(dirname -- "$entry")" && pwd)
if ! command -v python3 >/dev/null 2>&1; then
    if ! command -v apt-get >/dev/null 2>&1; then
        echo 'python3 is required; automatic bootstrap supports Debian/Ubuntu apt-get.' >&2
        exit 1
    fi
    installer=()
    if [[ $(id -u) != 0 ]]; then
        command -v sudo >/dev/null && sudo -n true || { echo 'Installing python3 requires root or existing sudo access.' >&2; exit 1; }
        installer=(sudo -n)
    fi
    "${installer[@]}" apt-get update
    "${installer[@]}" apt-get install -y --no-install-recommends python3 ca-certificates
fi
exec python3 "$base/build.py" "$@"
