# AMD FSR 4.1.2 for UE 5.6.1 on Linux

This community port provides temporal upscaling for x86-64 Linux, AMD RDNA 4 and Vulkan SM6. It was tested on Radeon RX 9070 XT with Mesa RADV 26.3.1. The Linux bridge uses the original signed AMD SDK 2.4.0 Vulkan loader and upscaler from this package.

1. Place this `FSR` folder under `YourProject/Plugins/`, so the descriptor is `YourProject/Plugins/FSR/FSR.uplugin`. Enable **FSR** in the project's Plugins settings.
2. Use Vulkan SM6 (`SF_VULKAN_SM6`), temporal AA or TSR, and temporal upsampling.
3. Launch Unreal normally from the desktop or IDE. The plugin discovers its bundled Vulkan layer before device creation; it also works when launching a staged game directly.

Use **Project Settings → Plugins → FSR Upscaling** or the `r.FidelityFX.FSR.*` console variables. Enable **Enabled in Editor Viewport** for FSR in the regular editor viewport as well as Play in Editor. A running upscaler reports `Active provider: AMD FSR 4.1.2` in the log. If FP8 features were not enabled at startup, the plugin logs an explicit error and rejects the enable request. There are no frame-generation or D3D12 controls.

The prebuilt Linux bridge uses the build distro's system libraries. Run `ldd Binaries/ThirdParty/Linux/libffx_vk_linux.so` to check dependencies. If the loader reports a missing library or ABI version, rebuild the native runtime on your target distro with `Native/prepare.sh` from the port's source repository and replace the generated runtime files. See [third-party notices and licensing](THIRD-PARTY-NOTICES.md).
