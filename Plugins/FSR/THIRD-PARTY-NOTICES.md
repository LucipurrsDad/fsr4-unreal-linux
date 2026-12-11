# Third-party notices

## AMD FSR SDK v2.4.0

The [official AMD FSR SDK v2.4.0 license](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/Kits/FidelityFX/docs/license.md) lists the original signed `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`, `amd_fidelityfx_framegeneration_vk.dll`, `amd_fidelityfx_loader_dx12.dll`, and `amd_fidelityfx_upscaler_dx12.dll` under its MIT-style exception. The exception permits modification, redistribution, and commercial use, subject to including the copyright and permission notices in all copies or substantial portions. AMD's default SDK terms apply to files outside the listed exception.

The DLLs are byte-for-byte copies from the SDK's `Kits/FidelityFX/signedbin` directory. Linux ships the Vulkan loader, upscaler and frame generation DLLs; Win64 uses the same Vulkan pair and the DirectX 12 pair. The distributed SDK source files are also in the exception list. See the [full SDK license](Source/fidelityfx-sdk/Kits/FidelityFX/docs/license.md), the [upstream SDK third-party notice](AMD-SDK-3RDPARTY.md), and the [Linux](SDK-SHA256SUMS) or [Win64](SDK-Win64-SHA256SUMS) checksums.

## AMD FSR Unreal Engine plugin

The official [AMD Unreal Engine plugin](https://gpuopen.com/learn/ue-fsr/) `FSR-560` distribution has its own [MIT license](LICENSE.txt), copyright © 2023–2025 Advanced Micro Devices, Inc. The port retains that notice, the original source notices, and the separate SDK terms.

## Linux bridge

[ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) at `e1d5a415ed78dd5db7c6d00258d06acccb424307` (plus `Native/ffx-vk-linux-rdna4.patch`, which adds frame generation) is redistributed under [its MIT license](ffx-vk-linux.LICENSE). Linux and RADV adaptations are implemented in the bridge and its Vulkan feature layer; the on-disk AMD DLLs are unchanged. The runtime uses Linux Vulkan, libdrm, OpenSSL and SPIRV-Tools as system dependencies. An Adrenalin or other Windows display driver is not required or included.
