#!/usr/bin/env bash
set -euo pipefail

if [[ $# -eq 0 ]]; then
    printf 'Usage: bash %s /path/to/executable [arguments...]\n' "$0" >&2
    exit 2
fi

# Kept for existing launch scripts. The plugin now loads its layer itself.
unset FFXVK_DRIVER_DLL FFXVK_FSR4_MODEL
exec "$@"
