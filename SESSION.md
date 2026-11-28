# Session — 2026-11-28

## Build stage

Working **FSR 4.1.2 FP8 temporal upscaling** on UE 5.6.1 Linux x86-64. Verified on Radeon RX 9070 XT / GFX1201 (RDNA 4), Mesa RADV 26.3.1, Vulkan 1.4.363. The UE application uses Vulkan 1.3 SM6. The vendor provider ID was `f5a5ca1e01001002` in the standalone test, UE `-game`, PIE, and the cooked Linux game. No changes to Scorched Mars, the original downloads or the engine source.

## Done

- Audited the original AMD plugin, SDK, UE Vulkan RHI and both community implementations in [AUDIT.md](AUDIT.md). Imported a source-only copy of the AMD upscaling modules in this Git repository.
- Patched the pinned Linux bridge for RADV FP8, using the same AMD SDK 2.4.0 signed Vulkan DLLs and the real GPU identity. Added a launch-time Vulkan layer to enable the missing device features on stock UE.
- Preserved AMD's scene-view and temporal integration, jitter, motion vectors, depth, history and quality/RCAS settings. The Linux path writes R32 depth alongside motion, takes external UE exposure, pins and verifies 4.1.2, and logs context, reset, dispatch and GPU timestamps. Other upscalers can be selected explicitly by disabling FSR for comparisons.
- Built and ran the independent moving test scene with checkerboard and thin geometry, an emissive object, translucency, a particle emitter, moving light and camera. Cooked and packaged it with `BuildCookRun`, ran the package, and captured a 1600×900 output frame. The exercise logged success for all five quality modes, a camera cut, and the viewport resize. Context destruction returned 0. `BuildPlugin` also succeeded for the Linux editor and Development/Shipping game configurations.

## Evidence

- Standalone: all three upstream CTest suites passed. Vulkan readback (128×72 → 256×144) passed on graphics and compute queues with zero validation errors. Outputs were byte-identical between queues. The three-frame accumulated output differed from a reset with the same input; gradient MAE was **0.002071** accumulated and **0.001726** reset. Warm dispatches were about **0.08–0.10 ms** by Vulkan timestamps. The upstream `ffxasync` workload reported **0.87 ms** at 1080p and **2.62 ms** at 4K in Quality mode (its own throughput metric).
- Unreal `-game`: 854×481 → 1280×720 Quality was **0.33 ms** for the FSR dispatch by GPU timestamps. In a single matched 720p scene run per mode, median GPU frame time over 65 warm CSV samples was **1.86 ms FSR Quality**, **2.16 ms TSR at 66.667%**, **2.62 ms native resolution with TSR AA at 100%**. The screenshots preserve the scene composition and thin geometry. The particles are stochastic; this is a visual check, not pixel-exact comparison or a general performance ranking.
- A 118-frame 960×540 capture with motion blur disabled shows the moving cube occluding the background detail, particles crossing the translucent sphere, and camera motion (`build/evidence/fsr4-motion.mp4`). A six-frame contact sheet was inspected for obvious trails or corrupted output.
- PIE: two offscreen sessions selected FSR 4.1.2, rendered and reset their contexts. The editor crashed during offscreen exit; the control with the FSR plugin disabled reproduced an exit failure in Slate/ICU. The standalone `-game` and packaged sessions exited successfully.
- Validation: fixed the FP8 feature/translation errors and enabled Vulkan memory-model device scope. The UE offscreen tests still reported stock descriptor, screenshot-backbuffer and device-shutdown errors that also occurred with FSR disabled. Clean standalone validation does not imply a warning-free engine run.
- The captures use UE's linear HDR scene color and reverse-Z depth, and show a tone-mapped PNG. HDR display output was not verified; the local Linux Vulkan RHI does not set `GRHISupportsHDROutput`. Long-sequence ghosting and motion-vector quality, additional GPUs/drivers, and public-release dependency packaging remain to be verified.

Local results are in `build/evidence/`; the cooked test is `build/package/Linux/FsrVulkanTest.sh` and the independently packaged plugin is in `build/plugin/`. Launch instructions are in [README.md](README.md). An early development startup crash invoked this UE installation's configured crash reporter; subsequent crash-prone tests disabled unattended reporting or used a debugger.

## Next

Run longer visual sequences for disocclusion, ghosting, rapid exposure changes and viewport workflows. Confirm shipping/release deployment and notices on a clean Linux machine before distributing the plugin or connecting it to Scorched Mars. Frame generation remains a separate milestone.
