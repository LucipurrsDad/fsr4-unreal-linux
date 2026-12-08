# Reply to “UE 5.7.3 - Vulkan Parallel Rendering is broken on AMD gpus”

**Draft for approval.**

I found a confirmed VulkanRHI state-cache bug in **UE 5.6.1 CL 44394996 on Linux**, on an RX 9070 XT with RADV/Mesa 26.3.1. Khronos validation reported `07831` and `07832`: the draw used a viewport and scissor invalidated by `vkCmdExecuteCommands`. UE’s `RHIEndParallelRenderPass()` executes secondary command buffers but leaves the primary’s cached state valid. In this case, invalidating that cache restored correct rendering without disabling parallel raster passes, shadows, RDG, or RHI translation.

The City Sample fixture measured 99.66% mismatched RGB samples in Lit and 99.63% with only `r.ParallelShadows=0`. The engine patch reduced that to 0% with both tested upscaler providers and passed all eight matched HDR10 City views. Replacing the SDK dispatch with an ordinary RDG clear still reproduced the original issue, so the SDK was not needed to trigger it.

The observation about the shadow-map viewport/scissor may be related. I haven’t verified that this is the same issue in 5.7.3 or on Windows. If someone with that branch can reproduce either VUID, the relevant source boundary to inspect is `FVulkanCommandListContext::RHIEndParallelRenderPass()`.

Separately, a user reported apparent camera rubberbanding at some angles with experimental FSR in a level editor viewport, even after the VulkanRHI change. Gameplay rendered correctly. Scripted editor sweeps submitted the correct poses, and a stepped viewport readback matched all 16 poses under TSR, TAAU, and FSR. That test did not reproduce the user’s continuous-navigation symptom, so the editor report remains a separate investigation.
