# Engine patches

Optional, independently installable Unreal Engine source repairs found while developing the Linux Vulkan FSR plugin. None of them is required by the plugin, and the plugin does not install them.

| Patch | Engine | Fixes | Status |
| --- | --- | --- | --- |
| [UE-5.6.1-Vulkan-secondary-state](UE-5.6.1-Vulkan-secondary-state/README.md) | UE 5.6.1 CL 44394996, Linux Vulkan | Viewport/scissor/pipeline state reused after parallel raster secondary command buffers (`VUID-…-07831/07832`); wrong-view and camera-angle-dependent black composition | Validated stock vs patched with FSR disabled (TSR) and with FSR; parallel rendering and async compute kept |

Each patch pins the exact engine version and source digests, applies and reverses with a checking helper, and documents its own validation. Unreal Engine itself is licensed by Epic Games; these directories contain only minimal diffs and tooling for engine licensees. See [LICENSE](LICENSE).
