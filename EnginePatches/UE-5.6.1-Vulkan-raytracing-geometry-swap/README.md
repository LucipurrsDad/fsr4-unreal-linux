# UE 5.6.1 Vulkan: ray tracing geometry destroyed with a null device after RHIReplaceResources

`FVulkanDynamicRHI::RHIReplaceResources` moves a streamed-in acceleration structure into the live
`FVulkanRayTracingGeometry` through a deletion proxy made with `FVulkanRayTracingGeometry(NoInit)`. That constructor
left `Device` null, and `Swap` copied the acceleration-structure buffer and initializer instead of exchanging them, so
the proxy's destructor ran `ReleaseBindlessHandles()` -> `FVulkanDevice::GetBindlessDescriptorManager()` on a null
device, and the handle moved without its backing buffer:

    FVulkanRayTracingGeometry::~FVulkanRayTracingGeometry -> ReleaseBindlessHandles -> GetBindlessDescriptorManager

Seen in ASSMAN with hardware ray traced Lumen when streaming replaced geometry (returning to an area).

The patch gives the proxy the device, exchanges every owning field in `Swap` (buffer, initializer, hit-group
parameters and views), removes pending compaction requests on both sides, and only counts BLAS triangles for a live
handle. Rebuild VulkanRHI (see `../UE-5.6.1-Vulkan-secondary-state/README.md`).

Written against a separate engine copy on 2026-12-05; applied to the installed engine on 2026-12-09. Check after it:
ASSMAN standalone, `-ForceDPCVars=r.Vulkan.RayTracing=1,r.Lumen.HardwareRayTracing=1`, twelve far camera jumps and two
routes across Big City (`SourceAssets/Tools/FSRBench/hwrt_stress.py`): no assertion, no ensure.
