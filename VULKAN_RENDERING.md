# UE 5.6.1 Vulkan wrong-view regression

## Cause and repair

Unreal 5.6.1’s `FVulkanCommandListContext::RHIEndParallelRenderPass()` executes secondary command buffers without invalidating the parent’s cached graphics state. Vulkan makes that state undefined after `vkCmdExecuteCommands`. UE then compares the desired viewport and scissor with the parent’s cached values and can skip recording them. It also caches whether a pipeline and vertex streams are already bound. In the affected graph, opaque scene color sampled by the after-DOF composition raster pass came from the wrong view, even though the graph passed the right resource, extent and coordinates. The subsequent FSR dispatch upscaled that already-corrupt input.

[`UE-5.6.1-Vulkan-secondary-state.patch`](EnginePatches/UE-5.6.1-Vulkan-secondary-state/UE-5.6.1-Vulkan-secondary-state.patch) invalidates the cached viewport, scissor, stencil reference, pipeline and vertex-stream bindings on the parent at the secondary-execution boundary. The next draw re-records the required state. The fix does not change the composition shader, which preserves UE’s existing modulation, translucency scaling, DOF and post-process material order. It applies independently of the FSR provider.

## Source comparison

| Area | Installed UE 5.6.1, AMD 4.1.2 UE 5.6 source, Intel XeSS 3.2.1 |
| --- | --- |
| View and family | UE calls the family's forked `ITemporalUpscaler` for each `FViewInfo`. AMD and the port install a family proxy and take `Inputs.SceneColor`; XeSS also forks and uses this input. The corrupt capture records the expected game-view state, camera transform and view rectangle. |
| Color and pass order | `PostProcessing.cpp` composites separate after-DOF translucency before invoking the third-party interface. TSR normally blends that layer in its own compute work. Native TAAU uses the external raster composition and provides a better same-draw control. |
| Rectangles and dynamic resolution | UE supplies an input view rectangle independent of the allocated texture extent and requires an exact `OutputViewRect`. The port prepares a 0-based subrect for SDK dispatch; the captured `854×481` active input within `856×484` is already corrupt before that copy. XeSS passes source and destination rectangles to its backend. |
| History and extraction | UE supplies `PrevHistory` from the matching view and checks its debug name; the port and XeSS return an `IHistory` tied to their SDK state. AMD's older compatibility blocks still extract SSR history, while XeSS leaves UE 5.3+ extraction to the renderer. A fresh process with the original RDG pass and no SDK dispatch reproduced corruption with no SDK history participating. |
| Secondary views and lifetime | The pass graph declared the correct `SceneColor` SRV, `Translucency.AfterDOF.Color`, modulation dummy and raster result. Changing the producer's lifetime or copying the source did not repair the read. A shader probe showed both `SampleLevel` and direct `Load` receiving the wrong opaque image with the correct dimensions; the layer and modulation were neutral. |
| Native Vulkan | The pinned `ffx-vk-linux` backend records into a Vulkan buffer supplied by the app; it does not schedule Unreal raster or RDG passes. XeSS uses UE’s immediate-buffer accessor in UE 5.6 and the executing command list in UE 5.8. The port now verifies the context, as supported by UE 5.6. |

## Reproduction and acceptance

The application fixture is `SourceAssets/Rendering/run_fsr_execution.sh` in `ShrinkBallwoodBOTM`. Run:

```bash
ASSMAN_FSR_EXECUTION_HDR=0 ASSMAN_CLEAN_HUMAN_PROFILES=default \
ASSMAN_CLEAN_HUMAN_CAPTURE_DISPATCH=1479 \
bash SourceAssets/Rendering/run_fsr_execution.sh
```

Repeat in a fresh process with `ASSMAN_ENGINE` pointing to the patched engine’s `Engine` directory. Check both receipts with `python SourceAssets/Rendering/inspect_fsr_dispatch.py --check-composition <profile>/Saved/FSRDispatchAudit/1`. This pixel check compares the stock raster result with its same-frame inputs in the unscaled, no-DOF fixture. The patch was tested with renderer composition active, native FSR dispatch, `r.RDG.ParallelExecute=2`, and default Vulkan RHI threading.

| Stock side view | Active pixels | RGB samples deviating by >3% |
| --- | ---: | ---: |
| UE 5.6.1, FSR 4.1.2 ML, `RDGExecution.Igkcyv` | 410,774 | 99.66% |
| Same control, only `r.ParallelShadows=0`, `RDGExecution.FkCAAL` | 410,774 | 99.63% |
| Patched UE 5.6.1, FSR 4.1.2 ML, `RDGExecution.guuoOe` | 410,774 | 0% |
| Patched UE 5.6.1, FSR 3.1.6, `RDGExecution.rctmZe` | 410,774 | 0% |

Khronos validation on unmodified UE reported `07831` and `07832`: viewport and scissor were invalidated specifically by secondary command execution. Neither appeared with the patch in the matched FSR 3.1.6 validation run. Unrelated engine validation messages are outside that result.

The packaged `FsrVulkanTest` Lit control rendered normally with and without `r.ParallelShadows=0`, including with virtual shadow maps disabled. The project does not reproduce the reported CSM corruption in that small fixture. The single shadow switch also did not repair the stock City Sample repro. A separate control disabling native parallel render passes confirmed that the problematic execution path was secondary raster recording; the source patch retains that path.

The native HDR10 Big City sweep used the same eight game camera poses with VSM, separate translucency, FSR 4.1.2, Vulkan RHI thread mode 2 and parallel RDG. Two views failed the same-frame composition check on stock UE (88.82% and 89.74% bad RGB samples) and with only `r.ParallelShadows=0` (76.05% and 89.36%). All eight passed with the VulkanRHI patch at 0% bad samples. The dispatch audit and presentation capture occur on different frames, so the composition comparison uses the same-frame texture copies. Profile roots under `Saved/FactionRebuild/` are `CityRHI_lit.yxS4fe`, `CityRHI_parallel_shadows_off.3jopuB` and `CityRHI_patched.oH6rCJ`.

To repeat the City sweep, use `ASSMAN_FSR_EXECUTION_WORKLOAD=city_sweep bash SourceAssets/Rendering/run_fsr_execution.sh`. Run once on stock, once with `ASSMAN_FSR_STARTUP_CVARS='r.ParallelShadows 0'`, and once with `ASSMAN_ENGINE` set to the patched engine and the shadow override unset. Run the composition checker against each profile’s `Saved/FSRDispatchAudit/{1..8}`.

The patched stock fixture also rendered a separate modulation material (`Translucency.AfterDOF.Modulate`, non-neutral down to 0.6484; 0.015% of RGB samples exceeded the tolerance), 50% separate translucency with nearest-depth upsampling, and cinematic DOF followed by a post-process material (`PostProcessMaterial` reached the FSR input). The latter two checks use the recorded renderer settings, resource names and visible output; the simple same-resolution composition formula does not apply. The profiles are `RDGExecution.eu2uPT`, `RDGExecution.AsRIvZ` and `RDGExecution.HDCIyj`. Repeat by setting `ASSMAN_CLEAN_HUMAN_COMPOSITION_VARIANT` to `modulate`, `depth_resolve`, or `dof_material` in the stock test.

Translucent tint passed the same-frame check (`RDGExecution.FXlgWm`, 0.0086% beyond tolerance). The stock history sequence with ready grooms passed all six same-frame composition checks: steady, spawn, mesh swap, despawn, a camera cut, and a 40° continuous orbit. The cut logged `cut=1 reset=1`, and the mid-orbit capture records a moved camera and nonzero motion vectors (`RDGExecution.pdZsN8`). To run it, set `ASSMAN_CLEAN_HUMAN_UPSCALER=fsr41` and `ASSMAN_CLEAN_HUMAN_HISTORY=1` in the stock test command.

The independent Linux Development game target compiled and linked all four VulkanRHI compilation units from the patched source. With existing cooked test content and the relinked executable, `-FsrProviderExercise` passed all five switches in both runs (`artifacts/cooked-vulkan-rhi.uEktUd`). Automatic picked 4.1.2 with FP8 and 3.1.6 without it. Explicit 4.1.2 reported unavailable with FP8 disabled; explicit 3.1.6 worked in both runs. Warm dispatch samples were about 0.31 ms for 4.1.2 and 0.19 ms for 3.1.6 at 1280×720 output. These are dispatch times for the test scene.

## Fixed-camera Big City performance

Two warmed intervals per process at 1920×1080 HDR10, with the same rain preset, render camera, FSR 4.1.2 Quality, VSM, and parallel RDG/RHI. The fixture checked camera ownership, streaming completion, and actual render size. Vulkan hardware ray tracing was unavailable in both runs.

| Engine, interval | Frames | Wall p50 / p95 (ms) | GPU p50 / p95 (ms) | Process RSS / resident VRAM (MiB) |
| --- | ---: | ---: | ---: | ---: |
| Stock, 1 | 160 | 15.38 / 48.28 | 11.25 / 11.76 | 14,212 / 9,615 |
| Stock, 2 | 231 | 17.46 / 25.05 | 10.69 / 11.62 | 14,790 / 9,802 |
| Patched, 1 | 166 | 17.62 / 47.28 | 10.90 / 11.75 | 14,780 / 9,978 |
| Patched, 2 | 115 | 18.53 / 35.08 | 10.85 / 15.14 | 15,731 / 10,874 |

Process-memory readings come from `/proc/self/status` and per-client DRM `fdinfo`; they include the editor and the whole loaded scene. These short runs overlap a background cook, and scene residency and frame-time tails varied. They measure the tested runs and do not isolate a patch overhead. The two `benchmark_1920x1080.json` receipts are under `Saved/FactionRebuild/RDGExecution.jkiRTh` and `RDGExecution.U0d0w0`. Repeat with:

```bash
ASSMAN_FSR_EXECUTION_WORKLOAD=city ASSMAN_FSR_EXECUTION_HDR=1 \
ASSMAN_RENDER_MODES=FSR41 ASSMAN_RDG_COMPARE= \
ASSMAN_RENDER_TRACE=0 ASSMAN_RENDER_CAPTURE=0 \
bash SourceAssets/Rendering/run_fsr_execution.sh
```

### Repeated three-way comparison

The follow-up used two fresh processes per condition, in forward and reverse order, with three 12-second measurement intervals in each process. The benchmark waited for World Partition completion, checked the camera position and rotation, used the same 1920×1080 HDR10 camera, rain preset, VSM and exact FSR 4.1.2, and verified that the validation library was not loaded. The raster-off control disabled only native parallel raster passes; parallel RDG, RHI translation and shadow scheduling remained enabled.

Numbers below are medians of the six **per-interval** p50/p95/p99 readings, in milliseconds, rather than percentiles of a pooled frame set.

| UE condition | Frames | Wall | Game thread | Render thread | RHI thread | GPU | RSS / resident VRAM, median MiB |
| --- | ---: | --- | --- | --- | --- | --- | ---: |
| Stock, parallel | 1,563 | 42.103 / 72.510 / 139.432 | 13.670 / 26.473 / 67.049 | 0.005 / 0.008 / 0.009 | 7.718 / 15.429 / 17.841 | 31.886 / 33.431 / 34.500 | 15,613 / 9,557 |
| Stock, native parallel raster off | 1,690 | 31.337 / 57.287 / 118.969 | 14.530 / 25.684 / 67.660 | 0.004 / 0.007 / 0.010 | 4.000 / 12.668 / 15.733 | 23.560 / 27.418 / 29.341 | 15,696 / 8,907 |
| Patched, parallel | 1,518 | 36.900 / 66.194 / 139.796 | 13.879 / 41.324 / 59.566 | 0.005 / 0.007 / 0.010 | 7.064 / 13.909 / 15.721 | 26.332 / 31.415 / 33.023 | 15,475 / 9,392 |

**The data do not isolate a measurable patch cost.** In block one, stock/patched wall medians were 24.091/24.286 ms and GPU medians 13.087/12.775 ms. In block two they were 59.934/49.207 ms wall and 45.126/40.051 ms GPU; the raster-off control also shifted from 13.435 to 33.261 ms GPU. The large across-block change and residency variation are larger than the first-block differences. Do not interpret aggregate figures as a speedup or as zero overhead. Thread metrics are Unreal’s `GGameThreadTime`, `GRenderThreadTime` and `GRHIThreadTime`; the render-thread number does not sum worker time.

Reproduce with `bash SourceAssets/Rendering/run_vulkan_rhi_benchmark.sh "$STOCK/Engine" "$PATCHED/Engine"` from the ASSMAN project. The six raw summary receipts are in `Saved/FactionRebuild/VulkanRHIBenchmark.qKc3hd`; the compact table inputs are `artifacts/upstream-vulkanrhi-draft/BenchmarkSummary.json`.

## Separate editor viewport observation

With repaired VulkanRHI and intended settings enabled, the user reported correct gameplay and an apparent pause or rubberband in ordinary editor viewport rotation at some previously affected angles when editor FSR is active. Turning FSR off for that viewport removed the symptom. This is distinct from the proven VulkanRHI invalid-state defect until a matched trace establishes a connection.

The integration now uses the actual world and render target identity to bind the upscaler only to the game world’s game viewport, or to a registered level editor viewport after `r.FidelityFX.FSR.ExperimentalEditorViewport=1`. The test is independent of the editor’s Game View show flag. Captures, reflections and preview worlds do not participate. Unreal’s native temporal path is retained when no third-party interface is bound (`PostProcessing.cpp`, `GetTemporalUpscalerInterface`, `EMainTAAPassConfig::TSR`/`TAA`). [AMD’s official guide](https://gpuopen.com/learn/ue-fsr/) exposes a separate editor viewport setting; its supported official Unreal backend is D3D12. Intel’s XeSS 3.2.1 UE 5.6 `IsActiveThisFrame_Unified` also checks the actual viewport and distinguishes PIE from editor viewports.

For investigation in a private editor session, set `r.FidelityFX.FSR.TraceViewportFamilies 240`, run a fixed-position yaw sweep through the affected poses, and compare `editor_origin`/`editor_rotation` with `origin`/`rotation` on each submitted scene view. The log includes view-family frame, render target, view state, world type, AA method and whether FSR is bound. Repeat with the experimental flag off at `r.AntiAliasingMethod=4` (TSR) and `2` (TAAU with temporal upsampling). A consistent trace proves camera transforms advance; it does not prove presentation images are fresh. To diagnose visual stalling, pair the trace with view-matched output captures and compare the pixels as well. The project fixture is `SourceAssets/Rendering/review_fsr_viewport_policy.py`.

Two Big City qualification runs completed in a project overlay with the repaired engine and `4.1.2-unified.3`. The SDR offscreen run and the private Wayland run each passed three consecutive PIE sessions: selected viewport with explicit 4.1.2, new window with explicit 3.1.6, then selected viewport with Automatic → 4.1.2. Each session used a distinct view state and logged a reset on its first dispatch. Editor views were excluded during PIE, as were the observed PIE scene captures. During the sweeps, ordinary editor views used TSR or TAAU with the experimental flag off, switched to FSR with the flag on, and rendered concurrently with material preview families that remained outside FSR. All 1,385 logged level camera poses matched the submitted views to the trace precision. The SDR process faulted after the completed receipt during exit; the private Wayland run returned without that fault. The receipts are in `Saved/FactionRebuild/FSRViewportPolicy_sdr.ihgLil` and `FSRViewportPolicy_hdr_rt.fsSP3a`.

An additional SDR readback run warmed the editor scene for 24 seconds and stepped through 16 matched yaw poses, 165°–210° in 3° increments, at an 822×550 viewport. The nearest image for each opt-in 4.1.2 sample was the same yaw in TSR, TAAU, and a repeated TSR control (16/16 in each). There were no repeated adjacent images. The initial unwarmed run changed visible City geometry during the sequence, so its between-provider image differences cannot be attributed to FSR. The warmed run did not reproduce a stale image; synchronous readbacks and scripted pose changes do not cover continuous manual navigation or the live presentation cadence. The user-reported symptom remains unresolved. The side-by-side and normalized RGB comparisons are `Saved/FactionRebuild/FSRViewportPolicy_sdr.Vgf1vw/MatchedEditorYaw.jpg` and `FrameComparison.json`.

The private Wayland run reported HDR10 surface support and requested PQ/Rec.2020. Its paired GPU profile observed hardware RT geometry and scene passes, Nanite, Nanite and non-Nanite VSM, Lumen, and volumetric fog. The recorded labels do not independently identify the Lumen hardware tracing permutation.

A follow-up in `Saved/FactionRebuild/FSRViewportPolicy_hdr_rt.X4DstJ` enabled RDG pass names for the GPU profile. Under explicit FSR 4.1.2, `LumenScreenProbeGather` ran its hardware-ray-tracing indirect-args and ray-generation passes, and `LumenReflections` ran `ReflectionHardwareRayTracingRGS`. The same private Wayland run passed the three PIE provider requests. Six continuous editor sweeps had zero backward camera steps. Mesa main-surface buffer-attachment p95 was 10.53/11.15 ms for experimental FSR, 9.63/10.31 ms for TSR, and 11.76/13.16 ms for TAAU (`WaylandCadence.json`). These intervals describe app submissions; they cannot establish compositor image order or resolve the reported desktop navigation symptom.

The four-pane offscreen lab run (`Saved/FactionRebuild/FSRPreviewViews.2AvbFg`) submitted two independent level perspective view states. Both remained native by default and used experimental FSR when enabled. All sampled skeletal mesh and animation preview families remained native while the two level viewports continued submitting FSR families.

The fixed-eye HDR10 game viewport sweep in `Saved/HDRGameRotation.LrQZwA` matched 181 measured yaw poses at 2° intervals over 360°. The continuous SDR editor sweep in `Saved/ViewportRotation_editor.yUWo95` and the Slate right-button mouse-look sweep in `Saved/ViewportRotation_editor.BzRGw1` each compared 64 matched angles at 2° intervals. The mouse-look run captured 288 FSR 4.1.2 frames and 289 TSR frames; all 294 traced scene-camera pairs per mode agreed with the editor to the logged precision. None of the three sweeps found a near-black frame or a 20° region that stayed almost unchanged with FSR while the TSR control moved. The editor captures sample Slate's backbuffer before presentation on an offscreen virtual Wayland session. The game captures sample the packed HDR10 game render target. Neither measures physical desktop scanout. No stale-view call site has been confirmed.

The hardware-RT mouse-look repeat (`Saved/ViewportRotation_editor.g4nO1g`) also found no near-black frame or stale region at 64 matched angles. It verified hardware-RT support in both processes, used a 120 FPS cap and measured the actual cropped viewport as 822×550, despite the larger requested virtual output. Directly resizing the editor main window raised the actual viewport to 1671×1264 in both modes (`Saved/ViewportRotation_editor.LuQ6vn`). The resized run captured 350 FSR and 158 TSR frames, with 64 comparisons at 2° intervals and no near-black frames or stale regions. All 294 traced camera yaw pairs per mode agreed to the logged precision.

The full continuous Slate mouse-look run in `Saved/ViewportRotation_editor.7E0Akd` captured 451 frames per mode at 1473×1264 with active Vulkan hardware RT. The test set and read back the experimental level-editor checkbox on the FSR settings object, and recorded actual unwrapped yaw through 360°, with fixed eye and pitch. The 181 time-near, yaw-matched pairs at 2° intervals found no 20° stale region or near-black frame. Maximum yaw traversed during a readback was 0.6° for FSR and 0.2° for TSR. `RotationComparison.mp4` is the 15-second side-by-side clip. This is offscreen Slate backbuffer evidence; no new renderer call site was implicated.

## Release candidate checks

The cooked ASSMAN hardware-RT harbor-return test first reproduced a separate Vulkan resource-retirement crash. The stack symbolized to `FVulkanRayTracingGeometry::ReleaseBindlessHandles()` from `FVulkanDynamicRHI::RHIReplaceResources()`: the deferred deletion proxy had no device, and the acceleration-structure buffer was assigned instead of transferred with its native handle. The private 5.6.1 engine now initializes the proxy device and transfers the handle, backing buffer, initializer and descriptor ownership together after removing queued compaction requests. On the same cooked stage, the relinked executable completed the harbor → construction roof → harbor route with FSR 4.1.2 and Vulkan ray-tracing shaders enabled (`LinuxBigCityLatest.YlHU5x/CookedRTRepair.rWcR0f/Stream.log` on the private build drive). A separate Tuna Boy direct start hit a crowd RigLogic DNA cache fault after all three appearances generated. Four matched hardware-RT controls (two TSR and two FSR) produced all three appearances and reproduced neither crash (`TunaRigLogicControl.YTb1gg/Summary.json`). The RigLogic fault and the editor rotation report remain outside the Vulkan ownership fix.

The Linux `4.1.2-unified.3` ZIP passed archive integrity checking. Standalone `-game` from an independent ZIP extraction and the relinked cooked test each passed all five provider requests with FP8 enabled and all five with it disabled. Scorched Mars, relinked with the repaired VulkanRHI and candidate plugin, passed explicit 4.1.2 and 3.1.6 in SDR and Automatic → 4.1.2 on a native HDR10 PQ/Rec.2020 surface.

The supplemental `-VulkanSecondaryStateRepro` test records a native RDG secondary list with FSR disabled. The 64×64 readback was 4,096/4,096 green on both stock and patched UE, with neither target VUID reported. It exercises the API but is not a minimal reproduction of the corruption. The matched City Sample composition capture and validation run remain the regression evidence.

## FSR-independent check with stock TSR (2026-12-07)

The same installed UE 5.6.1 tree was tested before and after applying the patch, with the FSR plugin disabled and stock TSR, eight fixed Big City yaws, SDR offscreen PIE, `r.RDG.ParallelExecute=2`, native parallel render passes and `r.Vulkan.AllowAsyncCompute=1` (logged "Vulkan Async Compute has been ENABLED"). Mesa RADV 27.0.0-devel (b30bc66ed2), Khronos layer 1.4.363. Stock validation reported the four target messages (`vkCmdDrawIndexed` and `vkCmdDrawIndexedIndirect`, `07831` and `07832`), each citing `vkCmdExecuteCommands`. The patched run reported none, with the same five unrelated VUID kinds in both. Neither run lost the device. TSR images were not visibly black on stock at these yaws (near-black ≤ 4.52% in all four runs), so for TSR the evidence is the corrected command stream. Details: [`EnginePatches/UE-5.6.1-Vulkan-secondary-state/README.md`](EnginePatches/UE-5.6.1-Vulkan-secondary-state/README.md#validate).

## References

- [AMD FSR Unreal Engine plugin guide and source downloads](https://gpuopen.com/learn/ue-fsr/), and [AMD’s 4.1.2 release notes](https://gpuopen.com/learn/amd-fsr-ue-plugin-412/). AMD’s official Unreal 4.1.2 plugin is D3D12; the SDK also supplies a separate Vulkan backend.
- [GPUOpen integration guide: placement, input textures and Vulkan resource state](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-upscaler/).
- [Epic temporal upscaler pipeline](https://dev.epicgames.com/documentation/en-us/unreal-engine/temporal-upscalers-in-unreal-engine) and [UE 5.7 release notes](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-5-7-release-notes?application_version=5.7). Compared installed `Renderer/Public/TemporalUpscaler.h`, `PostProcessing.cpp`, `TemporalSuperResolution.cpp`, `TranslucentRendering.cpp` and VulkanRHI source directly.
- [Intel XeSS Unreal plugin releases](https://github.com/GameTechDev/XeSSUnrealPlugin/releases/tag/v3.2.1); examined the UE 5.6 package’s `XeSSUpscaler.cpp` and `XeSSUnrealVulkanRHI.cpp`.
- [Vulkan `vkCmdExecuteCommands` state rules](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdExecuteCommands.html).
- [Epic community report: Vulkan parallel rendering, AMD, and cascaded shadows in UE 5.7.3](https://forums.unrealengine.com/t/ue-5-7-3-vulkan-parallel-rendering-is-broken-on-amd-gpus/2717996). The shadow-only switch resolved one team's CSM repro; other users reported translucency and velocity triggers.
- [FidelityFX SDK #161](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/issues/161) describes a separate storage-image format mismatch in the SDK 1.1.4 FSR 3.1.4 luminance history. Neither the input failure without an SDK dispatch nor the same defect under 4.1.2 ML matches that issue.
- [DuIslingr/ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux/tree/e1d5a415ed78dd5db7c6d00258d06acccb424307). The branch head matches `Native/prepare.sh`’s pin. The local diff covers RDNA 4 FP8 capabilities and shader compatibility. Both projects use the same bridge binary. The direct bridge probe, independent of UE, selected exact 4.1.2 with FP8, verified output readbacks and reported zero validation errors. All three bridge regression tests passed.

## Releases after UE 5.6.1

The authorized local source inspection covers UE 5.6.1 CL 44394996. No authorized newer source checkout was available; the authenticated EpicGames/UnrealEngine request returned 404. Newer source, compilation and runtime behavior are unverified. The installer explicitly rejects those builds.

The public [5.7 notes](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-5-7-release-notes?application_version=5.7) did not identify this cache boundary. The 5.7.3 forum report describes similar symptoms with different triggers and does not establish the same cause. The public [5.8 notes](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-5-8-release-notes?application_version=5.8) and [5.9 notes](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-5-9-release-notes?application_version=5.9) returned entries about desktop Vulkan dynamic rendering, PC dynamic resolution and fractional-viewport scissor validation. None names primary graphics state invalidation after secondary execution. These entries are changelog evidence; they do not establish that any newer build needs or already contains this fix.

## Upstream handoff

[Epic report draft](Upstream/Epic-VulkanRHI-report.md) · [Forum follow-up draft](Upstream/Forum-follow-up.md). Nothing has been submitted.
