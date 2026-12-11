#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    printf 'Usage: bash Native/package-plugin.sh /path/to/UnrealEngine-5.6.1\n' >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
ue=$(realpath -e -- "$1")
plugin="$root/Plugins/FSR"
output="$root/artifacts"
name=FSR-4.1.2-unified.3-UE5.6.1-Linux-x86_64

check_runtime() (
    local packaged_plugin=$1
    cd -- "$packaged_plugin/Binaries/ThirdParty/Linux"
    sha256sum --check "$packaged_plugin/SDK-SHA256SUMS"
    for file in libffx_vk_linux.so libffx_fsr4_features.so VkLayer_FFX_fsr4_features.json; do
        if [[ ! -s "$file" ]]; then
            printf 'Missing %s in %s. Run Native/prepare.sh first.\n' "$file" "$PWD" >&2
            exit 1
        fi
    done
)

check_runtime "$plugin"
mkdir -p -- "$output"
staging=$(mktemp -d "$output/.plugin.XXXXXXXX")
trap 'rm -rf -- "$staging"' EXIT

"$ue/Engine/Build/BatchFiles/RunUAT.sh" BuildPlugin -plugin="$plugin/FSR.uplugin" \
    -package="$staging/FSR" -targetplatforms=Linux -unattended -noP4 -WaitForUATMutex
check_runtime "$staging/FSR"

python3 - "$staging" "$name" <<'PYTHON'
import shutil
import sys
from pathlib import Path

directory = Path(sys.argv[1])
shutil.make_archive(str(directory / sys.argv[2]), "zip", root_dir=directory, base_dir="FSR")
PYTHON
mv -f -- "$staging/$name.zip" "$output/$name.zip"
printf 'GitHub release asset: %s/%s.zip\n' "$output" "$name"
