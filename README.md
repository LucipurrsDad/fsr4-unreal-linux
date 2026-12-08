# Unified FSR upscaling for Unreal Engine 5.6.1
<img width="3840" height="2160" alt="Screenshot_20261206_185950" src="https://github.com/user-attachments/assets/53aae09e-db9c-4879-85d9-efe6762e72da" />

An unofficial community extension of AMD's Unreal plugin with one temporal upscaler for **FSR 4.1.2 ML** and **FSR 3.1 compute**. The Linux Vulkan backend uses [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) to load AMD's original signed Vulkan DLLs in-process; Unreal and Vulkan run natively. Win64 uses AMD's native SDK binaries.

## Optional Vulkan RHI repair (UE 5.6.1)

Stock UE 5.6.1 on Linux Vulkan can draw with viewport, scissor and pipeline state left undefined after parallel raster passes execute secondary command buffers (Khronos `VUID-…-07831/07832`). In City Sample scenes this showed up as wrong-view or camera-angle-dependent black rendering. [`EnginePatches/UE-5.6.1-Vulkan-secondary-state`](EnginePatches/UE-5.6.1-Vulkan-secondary-state/README.md) is a small, hash-pinned engine source patch with apply/check/reverse tooling and installation steps for both source-built and Epic's installed Linux engine. It is independent of this plugin, validated with FSR disabled and stock TSR, and keeps parallel rendering and async compute enabled. The plugin works without it; apply it if your project shows these symptoms or validation messages. See [`EnginePatches/`](EnginePatches/README.md) and the [regression report](VULKAN_RENDERING.md).

## Platforms and hardware

| Platform / backend | Providers | Validation |
| --- | --- | --- |
| Linux x86-64 / Vulkan SM6 | FSR 4.1.2 and FSR 3.1.6 | Built and runtime-tested in UE 5.6.1 on a Radeon RX 9070 XT, Mesa RADV 26.3.1. Also tested FSR 3.1 with FP8 intentionally disabled on this GPU. |
| Win64 / DirectX 12 | FSR 4.1.2 or FSR 3.1, subject to the SDK's device/driver enumeration | Implementation and SDK staging included. The installed Linux UE distribution rejects Win64 builds; compilation and runtime are unverified. |
| Win64 / Vulkan | FSR 3.1 when enumerated | Native SDK backend and staging included; compilation and runtime are unverified. This path does not enable the Vulkan ML feature chain. |

Linux ML needs the SDK's exact `4.1.2` provider (`f5a5ca1e01001002`) plus FP8, cooperative matrices and the enabled Vulkan features checked by the bundled layer. The compute path has no FP8 gate or vendor whitelist, and is available when the SDK enumerates a `3.1.x` provider for the actual device and backend. NVIDIA, Intel and other AMD GPUs have not been runtime-tested here. There is no DirectX 11 or frame-generation backend in this release. See [AUDIT.md](AUDIT.md) for the original Linux port.

## Install the release

1. Extract the matching build into your project's `Plugins/` folder, so the descriptor is `YourProject/Plugins/FSR/FSR.uplugin`. Keep the full repository outside Unreal's plugin directories.
2. Enable **FSR**. Use TSR or temporal AA with temporal upsampling. Select Vulkan SM6 (`SF_VULKAN_SM6`) on Linux; use DirectX 12 on Windows to make ML eligible.
3. Restart Unreal. Choose the provider, quality and sharpness under **Project Settings → Plugins → FSR Upscaling**. Enable **Enabled in Editor Viewport** for editor views outside Play in Editor.

The Linux package contains only Linux Vulkan runtime assets and their notices. The prebuilt bridge from CachyOS needs compatible system libraries (including glibc 2.43, OpenSSL 4.1, SPIRV-Tools and libdrm). Rebuild the native runtime against your distro if needed.

## Build from source on Linux

1. The native bridge and layer build needs Git, CMake, a C++20 x86-64 GCC/Clang, Python 3, current Vulkan headers/loader and `vk.xml`, OpenSSL, libdrm with libdrm_amdgpu, SPIRV-Headers, and SPIRV-Tools. `glslc` enables the optional upstream benchmark. Recent headers are needed to compile the ML layer; the compute backend can run on a device without FP8, subject to SDK support.
   On CachyOS, SPIRV-Headers and the optional Khronos layer are in `spirv-headers` and `vulkan-validation-layers`.
2. From this repository, build and stage the bridge and layer. The script verifies both SDK DLL hashes, applies the patch to a pinned upstream revision, and runs the upstream tests.

   ```bash
   bash Native/prepare.sh
   ```

   The source distribution includes both signed DLLs. To restore them from a local [AMD FSR SDK 2.4.0](https://gpuopen.com/amd-fsr-sdk/) instead, pass its root as the optional argument to `Native/prepare.sh`.

3. Build the independent editor target:

   ```bash
   UE="$HOME/Documents/Linux_Unreal_Engine_5.6.1"
   "$UE/Engine/Build/BatchFiles/Linux/Build.sh" FsrVulkanTestEditor Linux Development \
     -Project="$PWD/FsrVulkanTest.uproject"
   ```

4. Launch the game view or remove `-game` for the editor and use Play in Editor.

   ```bash
   "$UE/Engine/Binaries/Linux/UnrealEditor" \
     "$PWD/FsrVulkanTest.uproject" -vulkan -game
   ```

    The plugin's `PostConfigInit` module enables its bundled implicit layer only inside the Unreal process, before device creation. No engine edits, system layer registration, or special launch command are required. Use `DISABLE_UE_FSR4_VULKAN_LAYER=1` for a controlled test on a Vulkan device without the enabled ML features. To re-enable the layer, **unset** that variable.

## Build from source on Windows

On a Windows UE 5.6.1 installation with the matching Visual Studio C++ toolchain and Windows SDK, point `$UE` to the engine installation and run from the repository root:

```powershell
& "$UE\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin `
  "-Plugin=$PWD\Plugins\FSR\FSR.uplugin" "-Package=$PWD\artifacts\Win64" -TargetPlatforms=Win64 -NoP4
```

Win64 stages the signed DirectX 12 loader and upscaler, and copies the byte-identical Vulkan pair into the Win64 runtime directory. No Vulkan layer, Linux `.so`, or frame-generation library is needed on Windows. See [the SDK notices](Plugins/FSR/THIRD-PARTY-NOTICES.md) and [the Win64 checksums](Plugins/FSR/SDK-Win64-SHA256SUMS).
The test project targets D3D12 SM6 (`-d3d12`) and Vulkan SM6 (`-vulkan`) on Win64.

## Select a provider and report status

`r.FidelityFX.FSR.Enabled` remains the master switch. `r.FidelityFX.FSR.RequestProvider` accepts:

| Value | Mode |
| ---: | --- |
| `0` | Automatic: prefer verified FSR 4.1.2, otherwise use an enumerated FSR 3.1 provider when ML capabilities are unavailable. |
| `4` | Explicit FSR 4.1.2 ML. |
| `3` | Explicit FSR 3.1 compute. |
| `1` | Disabled: leave temporal upscaling to Unreal. |

Explicit requests never substitute another FSR provider. A broken or missing runtime is reported as an error; it does not trigger a provider swap. Context creation pins the enumerated ID, then queries the SDK to confirm the selected provider. Context, resource, and dispatch errors identify the failing path. When switching, old contexts stay alive until their GPU work completes; temporal history is reset before reuse.

In C++ or Blueprint, use `UFFXFSRRuntimeLibrary::GetFSRRuntimeInfo()` to read the requested mode, backend, capabilities, ML diagnostic, and active version. The active version is empty until the selected provider first dispatches successfully. `SetFSRProviderMode()` changes the live request without changing the master switch. The read-only CVars are `r.FidelityFX.FSR.ActiveVersion`, `.ActiveBackend`, `.CapabilityStatus`, `.SupportsFSR412`, and `.SupportsFSR31`; capability CVars use `-1` until probed.

Use `r.FidelityFX.FSR.QualityMode` 0–4 for Native AA, Quality, Balanced, Performance and Ultra Performance (1.0×, 1.5×, 1.7×, 2.0×, 3.0×). `r.FidelityFX.FSR.Sharpness` controls RCAS. Both providers use the same UE history, exposure, reactive-mask and dynamic-resolution integration. The Linux Vulkan backend logs a warm GPU dispatch timestamp for each context; the Unreal GPU stat is `FSRUpscalingDispatch`.

## Reproduce the standalone proof

```bash
RUNTIME="$PWD/Plugins/FSR/Binaries/ThirdParty/Linux"
artifacts/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --output /tmp/fsr4.ppm
artifacts/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --compute-queue
artifacts/bridge/ffxasync "$RUNTIME" --fsr 4 --size 3840x2160 --ratio 1.5 --frames 120 --loads 0.5 --output rgba16f
```

The proof submits three consecutive frames, reads back the accumulated image, dispatches the same inputs with reset, and verifies that the accumulated and reset images differ and both match the test pattern. It reports the Vulkan GPU timestamps per dispatch.

## Unreal capture and packaging

The test game builds its scene from stock engine assets. Add `-RenderOffscreen -windowed -ResX=1280 -ResY=720 -FsrCapture=/absolute/path.png` for an automated capture and exit. `-FsrExercise` cycles through all quality modes, adds a camera cut, resizes to 1600×900 and sets sharpness. `-FsrProviderExercise` switches through Automatic → FSR 3.1 → FSR 4.1.2 → Disabled → Automatic and checks the runtime CVars after each change. Run it once normally and once with `DISABLE_UE_FSR4_VULKAN_LAYER=1` on Linux. Launch with `-vulkandebug` and a current Vulkan validation layer for driver diagnostics.

Both providers passed the independent quality/resize exercise. Warm dispatch samples for 854×481 → 1280×720 Quality were **0.31 ms** for 4.1.2 and **0.18 ms** for 3.1.6 on the RX 9070 XT. These are isolated dispatch timings. Stock UE 5.6.1 Linux Vulkan does not enable engine-controlled dynamic resolution, so the dynamic-resolution path was retained but could not be exercised on this installation.

To build and cook:

```bash
"$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$PWD/FsrVulkanTest.uproject" -targetplatform=Linux -clientconfig=Development \
  -map=/Engine/Maps/Entry -noP4 -unattended -build -cook -stage -pak -archive \
  -archivedirectory="$PWD/artifacts/package"

"$PWD/artifacts/package/Linux/FsrVulkanTest.sh" -vulkan
```

To build the **Linux release asset**, run `bash Native/package-plugin.sh "$UE"` after preparing the runtime. It builds the Linux plugin with UAT, checks the staged SDK DLLs, and writes `artifacts/FSR-4.1.2-unified.1-UE5.6.1-Linux-x86_64.zip` with `FSR/` as its top-level folder.

## Licenses and credits

- AMD's [official Unreal plugin](https://gpuopen.com/learn/ue-fsr/) is the basis for this port and carries its own [MIT notice](Plugins/FSR/LICENSE.txt).
- The [bundled AMD SDK 2.4.0 license](Plugins/FSR/Source/fidelityfx-sdk/Kits/FidelityFX/docs/license.md) lists the Vulkan and DirectX 12 loader and upscaler DLLs under its MIT-style exception. These are redistributed unmodified.
- [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) is MIT; see [its notice](Plugins/FSR/ffx-vk-linux.LICENSE). Local modifications are in `Native/ffx-vk-linux-rdna4.patch`.
- See the [third-party notices](Plugins/FSR/THIRD-PARTY-NOTICES.md) for the bundled upstream texts and SDK binary checksums. The release uses Vulkan, OpenSSL, libdrm, and SPIRV-Tools from the system and has no Adrenalin driver dependency.
