#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    printf 'Usage: bash Native/prepare.sh /path/to/FidelityFX-SDK-2.4.0\n' >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk=$(realpath -- "$1")/Kits/FidelityFX/signedbin
build="$root/build"
bridge_source="$build/ffx-vk-linux"
runtime="$root/Plugins/FSR/Binaries/ThirdParty/Linux"
revision=e1d5a415ed78dd5db7c6d00258d06acccb424307

(
    cd -- "$sdk"
    sha256sum --check <<'CHECKSUMS'
38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9  amd_fidelityfx_loader_vk.dll
4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7  amd_fidelityfx_upscaler_vk.dll
CHECKSUMS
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
    "$root/Native/VkLayer_FFX_fsr4_features.json" \
    "$sdk/amd_fidelityfx_loader_vk.dll" "$sdk/amd_fidelityfx_upscaler_vk.dll" "$runtime/"
