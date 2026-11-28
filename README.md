# AMD FSR 4.1.2 for Unreal 5.6 on Linux

This port runs AMD's **4.1.2 FP8 ML upscaler** in a native x86-64 Vulkan process. It retains AMD's Unreal temporal upscaler and settings and adds a Vulkan backend. The Linux bridge runs the two signed SDK 2.4.0 Vulkan DLLs in-process, without Wine, Proton, or the Windows AMD driver. The host/engine is native Linux; the AMD provider binaries are PE DLLs.

The initial target is UE 5.6.1, AMD RDNA 4 and RADV with Vulkan SM6. The plugin pins and verifies provider ID `f5a5ca1e01001002` and stops with a diagnostic on failure. Frame generation is outside this build. See [AUDIT.md](AUDIT.md) for the source audit and provider selection.

## Build and run

1. Get the [AMD FSR SDK 2.4.0](https://gpuopen.com/amd-fsr-sdk/) and a Vulkan development stack with `VK_EXT_shader_float8`, `VK_KHR_cooperative_matrix` and `VK_EXT_cooperative_matrix_maintenance1`. The installed build was tested with Mesa RADV 26.3.1. The separate native build needs Git, CMake, a C++20 x86-64 GCC/Clang, Python 3, Vulkan headers/loader and `vk.xml`, OpenSSL, libdrm with libdrm_amdgpu, SPIRV-Headers, and SPIRV-Tools. `glslc` enables the optional upstream benchmark. Use a current Vulkan validation layer for FP8 validation.
   On CachyOS, SPIRV-Headers and the optional Khronos layer are in `spirv-headers` and `vulkan-validation-layers`.
2. From this repository, build and stage the bridge and layer. The script verifies both SDK DLL hashes, applies the patch to a pinned upstream revision, and runs the upstream tests.

   ```bash
   bash Native/prepare.sh "$HOME/projects/FidelityFX-SDK-2.4.0"
   ```

3. Build the independent editor target:

   ```bash
   UE="$HOME/Documents/Linux_Unreal_Engine_5.6.1"
   "$UE/Engine/Build/BatchFiles/Linux/Build.sh" FsrVulkanTestEditor Linux Development \
     -Project="$PWD/FsrVulkanTest.uproject"
   ```

4. Launch the game view or remove `-game` for the editor and use Play in Editor.

   ```bash
   bash Native/run-with-fsr4.sh "$UE/Engine/Binaries/Linux/UnrealEditor" \
     "$PWD/FsrVulkanTest.uproject" -vulkan -game
   ```

   The launcher loads the Vulkan feature layer before `vkCreateDevice`; no UE source change is required. For another project, copy `Plugins/FSR` with its prepared runtime, enable it in that project, set `SF_VULKAN_SM6`, choose temporal AA and enable temporal upsampling. Set `FSR4_RUNTIME_DIR` to the copied `FSR/Binaries/ThirdParty/Linux` when using the launcher with that project.

Use `r.FidelityFX.FSR.QualityMode` 0–4 for Native AA, Quality, Balanced, Performance and Ultra Performance (1.0×, 1.5×, 1.7×, 2.0×, 3.0×). `r.FidelityFX.FSR.Sharpness` controls RCAS. This port feeds UE's eye adaptation and pre-exposure to FSR, and does not turn on provider auto-exposure. `r.FidelityFX.FSR.RequestProvider` 0 or 4 both require the verified 4.1.2 provider.

## Reproduce the standalone proof

```bash
RUNTIME="$PWD/Plugins/FSR/Binaries/ThirdParty/Linux"
build/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --output /tmp/fsr4.ppm
build/bridge/ffxquery "$RUNTIME" --require-fsr4 --dispatch --validate --compute-queue
build/bridge/ffxasync "$RUNTIME" --fsr 4 --size 3840x2160 --ratio 1.5 --frames 120 --loads 0.5 --output rgba16f
```

The proof submits three consecutive frames, reads back the accumulated image, dispatches the same inputs with reset, and verifies that the accumulated and reset images differ and both match the test pattern. It reports the Vulkan GPU timestamps per dispatch.

## Unreal capture and packaging

The test game builds its scene from stock engine assets. Add `-RenderOffscreen -windowed -ResX=1280 -ResY=720 -FsrCapture=/absolute/path.png` for an automated capture and exit. `-FsrExercise` cycles through all quality modes, adds a camera cut, resizes to 1600×900 and sets sharpness. Launch with `-vulkandebug` and a current Vulkan validation layer for diagnostics. Look for `Active provider: AMD FSR 4.1.2`, successful dispatch, and `GPU dispatch` in the log.

To build and cook:

```bash
"$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$PWD/FsrVulkanTest.uproject" -targetplatform=Linux -clientconfig=Development \
  -map=/Engine/Maps/Entry -noP4 -unattended -build -cook -stage -pak -archive \
  -archivedirectory="$PWD/build/package"

FSR4_RUNTIME_DIR="$PWD/build/package/Linux/FsrVulkanTest/Plugins/FSR/Binaries/ThirdParty/Linux" \
  bash Native/run-with-fsr4.sh "$PWD/build/package/Linux/FsrVulkanTest.sh" -vulkan
```

To package just the plugin, run `RunUAT.sh BuildPlugin -plugin="$PWD/Plugins/FSR/FSR.uplugin" -package="$PWD/build/plugin" -targetplatforms=Linux` after preparing its runtime.

## Third-party provenance

- AMD's UE plugin source is covered by [its MIT notice](Plugins/FSR/LICENSE.txt). The SDK file-specific terms are in `Plugins/FSR/Source/fidelityfx-sdk/Kits/FidelityFX/docs/license.md`; the two signed Vulkan SDK inputs are explicitly MIT-listed there.
- [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) is MIT; see [its notice](Plugins/FSR/ffx-vk-linux.LICENSE). Local modifications are in `Native/ffx-vk-linux-rdna4.patch`.
- The project acquires SDK binaries from the user's local SDK. No Windows driver binary, model extraction, shader dump, or generated ELF is tracked. Vulkan loader, OpenSSL, libdrm, and SPIRV-Tools are built/loaded as system dependencies.
