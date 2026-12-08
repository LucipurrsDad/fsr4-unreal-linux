# UE 5.6.1 Vulkan: re-record graphics state after secondary raster execution

An optional, independent engine repair. It does **not** require the FSR plugin, and the FSR plugin does not require it.

## Affected versions

| Engine | Status |
| --- | --- |
| UE 5.6.1, CL 44394996, `++UE5+Release-5.6` (compatible CL 43139311), Linux Vulkan | Affected; patch verified here. |
| Other 5.6.x, 5.7.x, 5.8.x, licensee builds, locally edited VulkanRHI | Not verified. The applier refuses files whose digests differ; review the source boundary below and test before porting. |

Public 5.7–5.9 release notes reviewed in [`VULKAN_RENDERING.md`](../../VULKAN_RENDERING.md) do not name this cache boundary. That does not establish whether newer engines need or already contain an equivalent fix.

## Root cause

`vkCmdExecuteCommands` leaves the primary command buffer's dynamic and bound graphics state undefined. `FVulkanCommandListContext::RHIEndParallelRenderPass()` (`VulkanContext.cpp`) executes the secondary command buffers recorded for a parallel raster pass, but UE 5.6.1 leaves the parent `FVulkanCommandBuffer`'s cached pipeline, viewport, scissor and stencil-reference flags marked valid, and the pending state's vertex streams marked bound. When a later pass on the same primary requests the same values, `FVulkanPendingGfxState::UpdateDynamicStates` skips `vkCmdSetViewport` / `vkCmdSetScissor` and draws with undefined state.

Khronos validation reports `VUID-vkCmdDrawIndexed-None-07831` (viewport) and `-07832` (scissor), and the same pair for `vkCmdDrawIndexedIndirect`, each explained as *"invalidated by vkCmdExecuteCommands because all state of a primary command buffer is undefined after recording a secondary command buffer"*. On RADV / RX 9070 XT this produced wrong-view and camera-angle-dependent black output in City Sample composition passes. The engine-side cause is upscaler-independent (see validation).

## The change

[`UE-5.6.1-Vulkan-secondary-state.patch`](UE-5.6.1-Vulkan-secondary-state.patch), two files, 15 added lines (13 non-blank):

- `VulkanContext.cpp`: after a non-empty `vkCmdExecuteCommands`, clear the parent's `bHasPipeline`, `bHasViewport`, `bHasScissor`, `bHasStencilRef`, set `bNeedsDynamicStateSet`, and mark vertex streams dirty. The desired logical state is kept; the next draw records it again.
- `VulkanPendingState.h`: add `FVulkanPendingGfxState::InvalidateVertexStreams()`.

No barriers, waits or scheduling changes. Parallel render passes, parallel RDG execution, parallel RHI translation and async compute remain enabled.

## Install

`apply_vulkan_secondary_state.py` checks `Build.version`, the exact input digests of both files and the patch SHA-256 before changing anything. `--check` is read-only.

```bash
UE_ROOT=/path/to/Linux_Unreal_Engine_5.6.1
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --check
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --apply
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --check-applied
```

Back up `Engine/Binaries/Linux/libUnrealEditor-VulkanRHI.{so,debug,sym}` first. Then rebuild VulkanRHI:

**Source-built engine** (no `Engine/Build/InstalledBuild.txt`):

```bash
"$UE_ROOT/Engine/Build/BatchFiles/Linux/Build.sh" UnrealEditor Linux Development -Module=VulkanRHI
```

**Epic's installed Linux distribution** (has `Engine/Build/InstalledBuild.txt`): UBT only builds precompiled engine modules there when the module opts out of precompiled binaries and the tree is temporarily treated as a source build. Add `bUsePrecompiled = false;` to the constructor in `Engine/Source/Runtime/VulkanRHI/VulkanRHI.Build.cs`, then:

```bash
cd "$UE_ROOT"
mv Engine/Build/InstalledBuild.txt Engine/Build/InstalledBuild.txt.bak
Engine/Build/BatchFiles/Linux/Build.sh UnrealEditor Linux Development -Module=VulkanRHI \
  -ForceRulesCompile -NoUBTMakefiles -UsePrecompiled
mv Engine/Build/InstalledBuild.txt.bak Engine/Build/InstalledBuild.txt
```

Restore `InstalledBuild.txt` even if the build fails. Only `libUnrealEditor-VulkanRHI.so` and VulkanRHI intermediates change; the module `BuildId` (43139311) is unchanged, so existing project modules keep loading. Monolithic games must be rebuilt or relinked and repackaged; a source check cannot prove a running binary contains the fix. No Epic binaries are distributed here.

## Validate

[`validation/analyze_run.py`](validation/analyze_run.py) summarises a run log (target VUIDs, whether they cite `vkCmdExecuteCommands`, other VUIDs, device loss) and optional PNG captures (mean luminance, near-black fraction). Run the same scene and camera path on the stock and patched executable with `-vulkanvalidation=2` and the Khronos layer available (`VK_LAYER_PATH` may point at an unpacked `vulkan-validation-layers` package):

```bash
python3 validation/analyze_run.py stock/review.log stock/*.png
python3 validation/analyze_run.py patched/review.log patched/*.png
```

The stock trace must report the target VUIDs at the secondary-execution boundary; the patched trace must report none. Other validation messages are outside this repair.

### Results, 2026-12-07 (independent of FSR)

RX 9070 XT, Mesa RADV 27.0.0-devel (b30bc66ed2), Vulkan 1.4.368, Khronos layer 1.4.363. Same installed UE 5.6.1 tree before and after applying the patch. City Sample derived Big City map, eight fixed camera yaws known to fail with the earlier upscaler path, SDR offscreen PIE. **FSR plugin disabled, stock TSR**, `r.RDG.ParallelExecute=2`, native parallel render passes, `r.Vulkan.AllowAsyncCompute=1` (log: "Vulkan Async Compute has been ENABLED"), hardware RT off for the validation trace.

| Run | Target VUIDs (07831/07832) | Cite `vkCmdExecuteCommands` | Other VUID kinds | Device lost | Near-black, max of 8 views |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stock, validation | 4 | 4 | 5 | 0 | 4.50% |
| Patched, validation | **0** | 0 | 5 (same) | 0 | 4.51% |
| Stock, no validation | — | — | — | 0 | 4.52% |
| Patched, no validation | — | — | — | 0 | 4.51% |

With TSR the stock images at these yaws were not visibly black; the TSR evidence is the corrected command stream. The visible wrong-view / black composition was measured with the external-upscaler composition path, where stock produced 99.66% (fixture) and 88.82% / 89.74% (two City views) bad RGB samples and the patched engine 0% at all views — see [`VULKAN_RENDERING.md`](../../VULKAN_RENDERING.md).

## Reverse

```bash
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --check-applied
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --reverse
python3 apply_vulkan_secondary_state.py "$UE_ROOT" --check
```

Rebuild the same targets (or restore the backed-up VulkanRHI binaries) and remove `bUsePrecompiled = false` if you added it. The helper refuses to modify files that changed after applying.

## License

Unreal Engine is licensed by Epic Games under the Unreal Engine EULA. This directory contains only a contextual diff (two hunks; 12 lines of Engine Code context plus two hunk headers) and tooling that operates on a licensee's own engine source, as permitted for snippets "in connection with supporting patches and plug-ins" by EULA §5(a)(ii). It does not enable use of the engine without a license and contains no engine binaries. The added lines and the tooling are MIT licensed; see [`../LICENSE`](../LICENSE).
