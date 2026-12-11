# Changelog

## 4.2.0-linux

Major release: frame generation, engine and driver fixes. Upscaling is unchanged from 4.1.2-unified.3 (AMD FSR 4.1.2 and 3.1.6).


- FSR frame generation on Linux Vulkan with both of AMD's models from the signed `amd_fidelityfx_framegeneration_vk.dll` (SDK 2.4.0): FSR 4.0.2 ML and FSR 3.1.6, through AMD's frame generation swapchain 4.0.0. New module `FFXFrameGeneration` (PostSplashScreen) swaps Unreal's exported VulkanRHI swapchain entry points for the frame generation swapchain's; no engine patch.
- `r.FidelityFX.FG.Mode` 0 Off / 1 Automatic / 3 FSR 3 / 4 FSR 4 ML (explicit requests never fall back), `r.FidelityFX.FG.Swapchain` (startup), `-FSRFrameGeneration`, player setting `[FidelityFX.FrameGeneration] Mode` in the game user settings. Read-only `r.FidelityFX.FG.Status`, `.ActiveVersion`, `.RenderedFPS`, `.PresentedFPS`; a `FG health` log line every 5 s. Debug: `r.FidelityFX.FG.Debug`, `r.FidelityFX.FG.AllowAsync`.
- The device layer adds three queues of an otherwise unused compute family for AMD's frame generation threads; the game queue is shared through a lock that Unreal's own `vkQueueSubmit` also takes.
- Generation continues when Unreal stretches a lower output resolution to the window (`r.SecondaryScreenPercentage.GameViewport` below 100), and reports itself active again after a pause (camera cut, loading frame).
- Bridge (`Native/ffx-vk-linux-rdna4.patch`): frame generation imports and callbacks, Windows named events, fair critical sections, 10 MHz performance counter, refusal reporting and `ffxvkGetStats` health counters.
- FSR 4 ML frame generation needs RADV with `DriverPatches/mesa-radv-r64-sampled`; FSR 3 frame generation runs on stock Mesa.

## 4.1.2-unified.3

- Install FSR only on the game world’s game viewport, including both PIE modes, or on a registered level editor viewport with the new experimental opt-in. Preview editors, thumbnails and secondary views keep their native temporal path. Previously saved editor-enable flags do not opt in.
- Scope reflection and post-process inputs to the submitting view, and opaque and stencil snapshots to the submitting RDG graph and view family. Unrelated view families leave those resources alone.
- Keep editor-process rendering CVars and default SSR shader permutations under Unreal’s control so mixed editor and gameplay viewports do not switch process-wide rendering settings. Native Linux provider selection is unchanged.
- Add a bounded view-family camera trace for the separate experimental editor viewport observation. The underlying editor symptom has not been established as the same VulkanRHI defect.

## 4.1.2-unified.2

- Added a UE 5.6.1 VulkanRHI source patch for wrong-view corruption after execution of secondary raster command buffers. The primary command buffer now invalidates its graphics pipeline, viewport, scissor, stencil reference, and vertex-stream caches at that boundary, so they are recorded again before the next draw.
- Development builds assert that Vulkan dispatch uses the same RHI context as its RDG resource transitions.
- The repair retains Unreal's normal translucency, lighting and post-processing graph, parallel RDG, and native Vulkan graphics. Existing provider version pins, capability and error reporting, and Automatic selection are unchanged.

The Unreal patch is shipped in `EnginePatches/`. Rebuild VulkanRHI for the editor and the game target; replacing only the FSR plugin does not patch an existing Unreal binary.
