# VulkanRHI reuses invalid viewport and scissor state after a parallel render pass in UE 5.6.1

**Prepared for Epic Games. Draft; not submitted.**

## Environment

- Unreal Engine 5.6.1, build `5.6.1-44394996+++UE5+Release-5.6`; compatible CL 43139311.
- Linux x86-64, CachyOS, kernel `7.3.7-2-cachyos-deckify`.
- AMD Radeon RX 9070 XT (RADV GFX1201; PCI `1002:7550`), Mesa 26.3.1, driver build string `Mesa 26.3.1-arch3.5`; distro package `vulkan-radeon 3:26.3.1-5`.
- `VK_LAYER_KHRONOS_validation`, API version 1.4.363. Validation comparison used compute provider 3.1.6 with the FP8 layer disabled. Normal rendering and performance use separate validation-off processes.

## Steps and expected result

1. Start the City Sample-derived reproduction fixture in a fresh UE 5.6.1 Linux Vulkan editor process. Use the stock City Sample crowd character with its scalp and facial grooms, a `1280×720` separate game viewport in Lit mode, and the side camera at `(54.95,132.66,178.18)`, rotation `(-8,-112.5,0)`. The project's recorded launch is:

   ```bash
   ASSMAN_FSR_EXECUTION_HDR=0 ASSMAN_CLEAN_HUMAN_PROFILES=default \
   ASSMAN_CLEAN_HUMAN_CAPTURE_DISPATCH=1479 \
   bash SourceAssets/Rendering/run_fsr_execution.sh
   ```

2. Keep `r.RDG.ParallelExecute=2`, `r.Vulkan.RHIThread=2`, `r.RHICmd.ParallelTranslate.Enable=1`, `r.ParallelShadows=1`, VSM and separate translucency active. Use the stock raster compositor and select the third-party temporal-upscaler route at 66.7% resolution. The active view rectangle in the dispatch is `(0,0)–(854,481)` within an allocated `856×484` scene image.
3. Inspect the same frame before and after `PostDOFTranslucency.SceneColor`. `SceneColor` before composition should show the same camera as the composited scene, with the appropriate translucency applied. Validation should not report invalidated viewport or scissor at the composition draw.
4. Repeat from a fresh process with only `r.ParallelShadows=0`. Then restore the original settings, apply the supplied VulkanRHI engine diff and rerun on the rebuilt executable. For the validation comparison, set `ASSMAN_FSR_NO_ML=1`, `ASSMAN_FSR_VULKAN_VALIDATION=2`, `ASSMAN_CLEAN_HUMAN_PROVIDER=3.1.6`, and `ASSMAN_FSR_STARTUP_CVARS='r.FidelityFX.FSR.RequestProvider 3'`, with Vulkan validation layer 1.4.363 discoverable.

These commands use the local City Sample-derived fixture. The small standalone FSR example did not reproduce the same visual defect. An engine-only command-stream repro would exercise a primary that sets viewport/scissor, executes a parallel raster secondary buffer, then draws with the same intended viewport/scissor without recording those setters again.

## Actual result

Opaque scene color contains the intended character, but the next raster compositing result contains another view. The issue is also visible in two of eight matched aerial Big City poses, including a frame where an unrelated ground-level view replaces part of the aerial scene. The view, active rectangle, producer, neutral translucency, and dispatch input were captured within the same frame. Both tested upscaler providers consume the already-corrupt texture.

| Variant | Stock character: RGB samples outside 3% tolerance |
| --- | ---: |
| Stock VulkanRHI, Lit | 99.66% |
| Stock VulkanRHI, Lit, only parallel shadows disabled | 99.63% |
| Patched VulkanRHI, Lit, original parallel settings, explicit FSR 4.1.2 | 0% |
| Patched VulkanRHI, Lit, original parallel settings, explicit FSR 3.1.6 | 0% |

Each row used 410,774 active pixels. The error metric is per RGB sample with a floor of 0.02 in the relative-error denominator. In Big City HDR10, two views failed with stock VulkanRHI and still failed with only parallel shadows disabled; all eight passed after applying the patch.

### Validation and SDK isolation

- `VUID-vkCmdDrawIndexed-None-07831`: dynamic viewport was set but subsequently invalidated.
- `VUID-vkCmdDrawIndexed-None-07832`: dynamic scissor was set but subsequently invalidated.

Both messages say: “It was invalidated by vkCmdExecuteCommands because all state of a primary command buffer is undefined after recording a secondary command buffer.” Both VUIDs appeared twice in the stock validation run and neither appeared in the matched patched run.

In the same RDG pass, replacing downstream SDK recording with `ClearUAVFloat` while retaining the declared dependencies still gave 99.02% mismatched composition samples. No SDK dispatch or SDK history is required for that reproduction. An entirely removed upscaler pass changes the graph and was not used to establish causality.

## Proposed fix

`FVulkanCommandListContext::RHIEndParallelRenderPass` in `VulkanContext.cpp` calls `vkCmdExecuteCommands` and returns with the active parent buffer's cached graphics-state flags untouched. In `FVulkanPendingGfxState::UpdateDynamicStates`, the equality checks can suppress viewport/scissor re-recording even though they are undefined on Vulkan. Reset the parent’s graphics pipeline, viewport, scissor and stencil cache flags after a nonempty secondary list executes. Preserve the desired logical state and mark pending vertex streams dirty using the added `FVulkanPendingGfxState::InvalidateVertexStreams()` method in `VulkanPendingState.h`. The existing graphics setup then re-records these bindings. The patch adds no waits or barriers.

The Vulkan specification's [`vkCmdExecuteCommands` reference](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdExecuteCommands.html) describes state invalidation and feature-specific exceptions.

## Regression coverage and performance

Ready stock grooms, both providers, Automatic with and without FP8, unsupported explicit ML rejection, TSR, SDR/HDR10, modulation, depth-based translucency upsampling, DOF/post-process materials, camera reset and moving capture, and eight Big City camera angles have run with the patched RHI. Relinked cooked Linux targets ran with the same RHI, including independent provider exercises and a seeded Scorched Mars map with both explicit providers in SDR and Automatic in native HDR10.

The repeated validation-off three-way test used two fresh processes per condition and the same settled HDR10 camera. Block-one GPU medians were 13.087 ms (stock), 13.435 ms (native parallel raster off), and 12.775 ms (patched); block two shifted to 45.126, 33.261, and 40.051 ms respectively. Across-block variance prevents an overhead estimate. See `VULKAN_RENDERING.md` and the attached `BenchmarkSummary.json` for timing percentiles and memory.

## Attachments to review before submitting

- `EnginePatches/UE-5.6.1-Vulkan-secondary-state/UE-5.6.1-Vulkan-secondary-state.patch` and its independent README.
- `Saved/FactionRebuild/CityRHI_patched.oH6rCJ/SameFrameBeforeAfter.jpg` (stock opaque source, corrupt raster input to upscaler, repaired raster input).
- `Saved/FactionRebuild/CityRHI_patched.oH6rCJ/MatchedHDR10.json` (matched pose and error rows).
- Stock validation log `RDGExecution.Lfvu6u/review.log` and patched validation log `RDGExecution.rctmZe/review.log`; attach excerpts rather than whole machine logs.
- Exact-pass SDK-clear control `RDGExecution.hSZRK4` and stock/shadow-only/patched audits: `RDGExecution.Igkcyv`, `RDGExecution.FkCAAL`, `RDGExecution.guuoOe`, `RDGExecution.rctmZe`.

Related, not confirmed as the same defect: [Epic forum thread about Vulkan parallel rendering in 5.7.3](https://forums.unrealengine.com/t/ue-5-7-3-vulkan-parallel-rendering-is-broken-on-amd-gpus/2717996). That report uses a different release and OS. [GPUOpen SDK issue #161](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/issues/161) describes a luminance-history image-format mismatch and does not account for this reproduction.

## Separate editor observation

After the engine repair, a user manually verified correct gameplay rendering with their intended features enabled. With FSR installed into an ordinary level editor viewport, the user still saw apparent camera rotation stalls or rubberbanding at some previously affected angles. Disabling editor viewport FSR removed that effect. It is not yet known whether editor camera movement stops, or whether a stale or incorrect image is displayed while the camera continues moving. The community plugin now keeps FSR out of ordinary editor viewports by default and offers a bounded camera/view-family trace for opt-in investigation. This observation is separate from the validated viewport/scissor-invalidating command stream above.
