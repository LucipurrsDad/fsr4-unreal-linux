# AMD FSR 4.1.2 upscaling for Unreal on Linux

An unofficial community port of AMD's Unreal upscaling plugin. It keeps AMD's temporal upscaler integration and settings and adds a Linux Vulkan backend using [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux). Unreal runs natively on Linux; the bridge loads AMD's original signed Vulkan DLLs in-process without Wine, Proton, or the Windows AMD driver.

**Tested on:** Unreal Engine 5.6.1, x86-64 CachyOS, Radeon RX 9070 XT (RDNA 4), and Mesa RADV 26.3.1 with Vulkan SM6. Other setups haven't been verified. This release covers upscaling only and requires the exact AMD FSR 4.1.2 FP8 provider (`f5a5ca1e01001002`). See [AUDIT.md](AUDIT.md) for details.

## Install the release

1. Download `FSR-4.1.2-UE5.6.1-Linux-x86_64.zip` from **Releases** and extract it into your project's `Plugins/` folder. The installed descriptor should be `YourProject/Plugins/FSR/FSR.uplugin`. Keep the full repository outside Unreal's plugin directories.
2. In **Edit → Plugins**, enable **FSR**. Use Vulkan SM6 (`SF_VULKAN_SM6`) and TSR or temporal AA with temporal upsampling enabled.
3. Restart Unreal normally. The plugin activates its bundled Vulkan layer before device creation. Adjust quality and sharpness under **Project Settings → Plugins → FSR Upscaling**. Enable **Enabled in Editor Viewport** to see it outside Play in Editor.

The downloadable ZIP contains the original signed loader and upscaler, the two Linux runtime libraries, and their notices. The prebuilt bridge was built on CachyOS and needs compatible system libraries (including glibc 2.43, OpenSSL 4.1, SPIRV-Tools and libdrm). For a different distro, rebuild the native runtime from source against that distro's libraries.

## Build from source

1. Use a Vulkan development stack with `VK_EXT_shader_float8`, `VK_KHR_cooperative_matrix` and `VK_EXT_cooperative_matrix_maintenance1`. The installed build was tested with Mesa RADV 26.3.1. The separate native build needs Git, CMake, a C++20 x86-64 GCC/Clang, Python 3, Vulkan headers/loader and `vk.xml`, OpenSSL, libdrm with libdrm_amdgpu, SPIRV-Headers, and SPIRV-Tools. `glslc` enables the optional upstream benchmark. Use a current Vulkan validation layer for FP8 validation.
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

   UE's public Vulkan hooks can request layer and extension names but cannot append the FP8 structs to `VkDeviceCreateInfo`. The plugin's `PostConfigInit` module enables discovery of its bundled implicit layer only inside the Unreal process. The layer verifies the project and engine names before choosing device features. No engine edits, system layer registration, or special launch command is required. A missing or inactive layer explicitly rejects FSR instead of substituting another provider.

Use `r.FidelityFX.FSR.QualityMode` 0–4 for Native AA, Quality, Balanced, Performance and Ultra Performance (1.0×, 1.5×, 1.7×, 2.0×, 3.0×). `r.FidelityFX.FSR.Sharpness` controls RCAS. This port feeds UE's eye adaptation and pre-exposure to FSR, and does not turn on provider auto-exposure. `r.FidelityFX.FSR.RequestProvider` 0 or 4 both require the verified 4.1.2 provider.

## Reproduce the standalone proof

```bash
RUNTIME="$PWD/Plugins/FSR/Binaries/ThirdParty/Linux"
artifacts/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --output /tmp/fsr4.ppm
artifacts/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --compute-queue
artifacts/bridge/ffxasync "$RUNTIME" --fsr 4 --size 3840x2160 --ratio 1.5 --frames 120 --loads 0.5 --output rgba16f
```

The proof submits three consecutive frames, reads back the accumulated image, dispatches the same inputs with reset, and verifies that the accumulated and reset images differ and both match the test pattern. It reports the Vulkan GPU timestamps per dispatch.

## Unreal capture and packaging

The test game builds its scene from stock engine assets. Add `-RenderOffscreen -windowed -ResX=1280 -ResY=720 -FsrCapture=/absolute/path.png` for an automated capture and exit. `-FsrExercise` cycles through all quality modes, adds a camera cut, resizes to 1600×900 and sets sharpness. Launch with `-vulkandebug` and a current Vulkan validation layer for diagnostics. Look for `Active provider: AMD FSR 4.1.2`, successful dispatch, and `GPU dispatch` in the log.

To build and cook:

```bash
"$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$PWD/FsrVulkanTest.uproject" -targetplatform=Linux -clientconfig=Development \
  -map=/Engine/Maps/Entry -noP4 -unattended -build -cook -stage -pak -archive \
  -archivedirectory="$PWD/artifacts/package"

"$PWD/artifacts/package/Linux/FsrVulkanTest.sh" -vulkan
```

To build the **GitHub release asset**, run `bash Native/package-plugin.sh "$UE"` after preparing the runtime. It builds the Linux plugin with UAT, checks the staged SDK DLLs, and writes `artifacts/FSR-4.1.2-UE5.6.1-Linux-x86_64.zip` with `FSR/` as its top-level folder.

## Licenses and credits

- AMD's [official Unreal plugin](https://gpuopen.com/learn/ue-fsr/) is the basis for this port and carries its own [MIT notice](Plugins/FSR/LICENSE.txt).
- The [bundled AMD SDK 2.4.0 license](Plugins/FSR/Source/fidelityfx-sdk/Kits/FidelityFX/docs/license.md) explicitly lists `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`, and `amd_fidelityfx_framegeneration_vk.dll` under its MIT-style exception, which permits modification, redistribution, and commercial use subject to preserving the copyright and permission notices. This release includes the first two files, unmodified.
- [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) is MIT; see [its notice](Plugins/FSR/ffx-vk-linux.LICENSE). Local modifications are in `Native/ffx-vk-linux-rdna4.patch`.
- See the [third-party notices](Plugins/FSR/THIRD-PARTY-NOTICES.md) for the bundled upstream texts and SDK binary checksums. The release uses Vulkan, OpenSSL, libdrm, and SPIRV-Tools from the system and has no Adrenalin driver dependency.
