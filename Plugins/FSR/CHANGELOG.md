# Changelog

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
