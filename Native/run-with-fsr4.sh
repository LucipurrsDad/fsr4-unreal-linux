#!/usr/bin/env bash
set -euo pipefail

if [[ $# -eq 0 ]]; then
    printf 'Usage: bash Native/run-with-fsr4.sh /path/to/executable [arguments...]\n' >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
runtime=${FSR4_RUNTIME_DIR:-"$root/Plugins/FSR/Binaries/ThirdParty/Linux"}
runtime=$(realpath -- "$runtime")
if [[ ! -f "$runtime/VkLayer_FFX_fsr4_features.json" || ! -f "$runtime/libffx_vk_linux.so" ]]; then
    printf 'FSR runtime not prepared in %s\n' "$runtime" >&2
    exit 1
fi

export VK_LAYER_PATH="$runtime:${VK_LAYER_PATH:-/usr/share/vulkan/explicit_layer.d:/etc/vulkan/explicit_layer.d}"
export VK_INSTANCE_LAYERS="VK_LAYER_FFX_fsr4_features${VK_INSTANCE_LAYERS:+:$VK_INSTANCE_LAYERS}"
unset FFXVK_DRIVER_DLL FFXVK_FSR4_MODEL
exec "$@"
