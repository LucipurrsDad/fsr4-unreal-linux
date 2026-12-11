# Engine patches

Optional, independently installable Unreal Engine source repairs found while developing the Linux Vulkan FSR plugin. None of them is required by the plugin, and the plugin does not install them.

| Patch | Engine | Fixes | Status |
| --- | --- | --- | --- |
| [UE-5.6.1-Vulkan-secondary-state](UE-5.6.1-Vulkan-secondary-state/README.md) | UE 5.6.1 CL 44394996, Linux Vulkan | Viewport/scissor/pipeline state reused after parallel raster secondary command buffers (`VUID-…-07831/07832`); wrong-view and camera-angle-dependent black composition | Validated stock vs patched with FSR disabled (TSR) and with FSR; parallel rendering and async compute kept |
| [UE-5.6.1-Vulkan-swapchain-image-count](UE-5.6.1-Vulkan-swapchain-image-count/README.md) | UE 5.6.1, VulkanRHI | Assertion `CreateSwapchain, image count is not expected to change` when VSync is toggled on Wayland (a recreated swapchain can have another image count) | In use in a production game; VSync on/off/on checked without crash |
| [UE-5.6.1-Vulkan-raytracing-geometry-swap](UE-5.6.1-Vulkan-raytracing-geometry-swap/README.md) | UE 5.6.1, VulkanRHI | Crash destroying ray tracing geometry with a null device after `RHIReplaceResources` (hardware ray traced Lumen while streaming) | In use; twelve far camera jumps and two city routes with hardware RT, no assertion or ensure |
| [UE-5.6.1-SimpleStreamableAssetManager-push-race](UE-5.6.1-SimpleStreamableAssetManager-push-race/README.md) | UE 5.6.1, Engine | Use-after-free in `TLocklessGrowingStorage::Push` (heap corruption, crash in mimalloc at `0x0000000100000001`) under heavy streaming | In use; high-speed traversal tests at 90–180 m/s, no crash |
| [UE-5.6.1-RigLogic-reader-cache-race](UE-5.6.1-RigLogic-reader-cache-race/README.md) | UE 5.6.1, RigLogicLib | Data race in the DNA reader's lazily built tables (`ArrayNum >= 0` assertion when crowds sharing a face mesh spawn) | In use; found by reading the source, the race was not reproduced on demand |
| [UE-5.6.1-PSOPrecaching-in-editor](UE-5.6.1-PSOPrecaching-in-editor/README.md) | UE 5.6.1, RHI | Opt-in PSO precaching for editor builds (PIE / `-game`), compile-on-miss with skipped draws instead of a stalled frame, and keep precompiled PSOs until first use on any vendor | In use; opt-in console variables, default is stock behaviour |

The Vulkan RHI patches apply to the VulkanRHI module; the others name the module to rebuild. Each README has the installed-build steps. Wayland HDR10 and the editor's Wayland crash need no engine patch (see the main README).

The secondary-state repair pins the engine version and source digests and applies and reverses with a checking helper. The others are plain `patch -p1` diffs against UE 5.6.1. Every patch documents its own validation. Unreal Engine itself is licensed by Epic Games; these directories contain only minimal diffs and tooling for engine licensees. See [LICENSE](LICENSE).
