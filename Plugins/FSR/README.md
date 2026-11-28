# Unified FSR upscaling for Unreal Engine 5.6.1

Place `FSR` in `YourProject/Plugins/`, enable **FSR**, and use temporal AA or TSR with temporal upsampling enabled. The Linux release uses native Vulkan SM6 and activates its local Vulkan ML feature layer before the device is created. Adjust settings under **Project Settings → Plugins → FSR Upscaling**.

| Backend | Eligible providers | Verification |
| --- | --- | --- |
| Linux Vulkan SM6 | FSR 4.1.2 or FSR 3.1.6 | Both runtime-tested on RX 9070 XT / RADV 26.3.1, including compute with the ML layer disabled. |
| Win64 DirectX 12 | FSR 4.1.2 or FSR 3.1, if enumerated by the SDK | Implementation and staging included; compilation and runtime unverified. |
| Win64 Vulkan | FSR 3.1, if enumerated by the SDK | Implementation and staging included; compilation and runtime unverified. |

`r.FidelityFX.FSR.RequestProvider`: **0** Automatic, **4** FSR 4.1.2 ML, **3** FSR 3.1 compute, **1** Disabled. The existing `r.FidelityFX.FSR.Enabled` master switch still applies. Automatic uses compute when the device or backend cannot support ML; unexpected runtime errors remain errors. Explicit modes never substitute a different FSR provider. No NVIDIA or Intel GPU was available for validation.

Use `r.FidelityFX.FSR.QualityMode` (0–4) and `r.FidelityFX.FSR.Sharpness` (0–1) to tune upscaling. `r.FidelityFX.FSR.EnabledInEditorViewport=1` enables FSR outside Play in Editor. `UFFXFSRRuntimeLibrary` exposes **Get FSR Runtime Info** and **Set FSR Provider Mode** to C++ and Blueprint. The output log and read-only CVars `r.FidelityFX.FSR.ActiveVersion`, `.ActiveBackend`, `.CapabilityStatus`, `.SupportsFSR412`, and `.SupportsFSR31` report capabilities and the verified provider. This plugin includes upscaling only.

On Linux, run `ldd Binaries/ThirdParty/Linux/libffx_vk_linux.so` to check the bridge against your distro's system libraries. Rebuild it on the target distro with `Native/prepare.sh` from the source repository if needed. See [third-party notices](THIRD-PARTY-NOTICES.md) for SDK binary provenance and licensing.
