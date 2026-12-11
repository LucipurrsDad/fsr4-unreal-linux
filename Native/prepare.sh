#!/usr/bin/env bash
set -euo pipefail

if [[ $# -gt 1 ]]; then
    printf 'Usage: bash Native/prepare.sh [/path/to/FidelityFX-SDK-2.4.0]\n' >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
plugin="$root/Plugins/FSR"
build="$root/artifacts"
bridge_source="$build/ffx-vk-linux"
runtime="$plugin/Binaries/ThirdParty/Linux"
sdk="$runtime"
if [[ $# -eq 1 ]]; then
    sdk="$(realpath -- "$1")/Kits/FidelityFX/signedbin"
fi
revision=e1d5a415ed78dd5db7c6d00258d06acccb424307

(
    cd -- "$sdk"
    sha256sum --check "$plugin/SDK-SHA256SUMS"
)

mkdir -p -- "$build"
if [[ ! -d "$bridge_source/.git" ]]; then
    git clone https://github.com/DuIslingr/ffx-vk-linux.git "$bridge_source"
    git -C "$bridge_source" switch --detach "$revision"
fi
if [[ $(git -C "$bridge_source" rev-parse HEAD) != "$revision" ]]; then
    printf 'Unexpected bridge revision in %s (expected %s)\n' "$bridge_source" "$revision" >&2
    exit 1
fi
patch="$root/Native/ffx-vk-linux-rdna4.patch"
if ! git -C "$bridge_source" apply --reverse --check "$patch" 2>/dev/null; then
    git -C "$bridge_source" apply "$patch"
fi

cmake -S "$bridge_source" -B "$build/bridge" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build/bridge" --parallel "${BUILD_JOBS:-8}"
ctest --test-dir "$build/bridge" --output-on-failure
cmake -S "$root/Native" -B "$build/features" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build/features" --parallel "${BUILD_JOBS:-8}"

mkdir -p -- "$runtime"
cp -- "$build/bridge/libffx_vk_linux.so" "$build/features/libffx_fsr4_features.so" \
    "$root/Native/VkLayer_FFX_fsr4_features.json" "$runtime/"
if [[ ! "$sdk" -ef "$runtime" ]]; then
    cp -- "$sdk/amd_fidelityfx_loader_vk.dll" "$sdk/amd_fidelityfx_upscaler_vk.dll" "$runtime/"
    # frame generation (FSR 3.1.6 and FSR 4.0.2 ML live in the same signed DLL); optional
    if [[ -f "$sdk/amd_fidelityfx_framegeneration_vk.dll" ]]; then
        cp -- "$sdk/amd_fidelityfx_framegeneration_vk.dll" "$runtime/"
    fi
fi
