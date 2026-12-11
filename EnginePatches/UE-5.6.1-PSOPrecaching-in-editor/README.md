# UE 5.6.1: PSO precaching in editor builds (opt-in)

Stock UE 5.6.1 compiles PSO precaching out of every editor binary:
`PipelineStateCache::IsPSOPrecachingEnabled()` returns `false` under `WITH_EDITOR`, so in PIE and `-game` no pipeline
is ever compiled ahead of its first draw and every first use is a hitch.

`UE-5.6.1-PSOPrecaching-in-editor.patch` adds one read-only console variable to the RHI module:

| `r.PSOPrecaching.Editor` | Effect |
|---|---|
| `0` (default) | stock behaviour: precaching disabled in editor builds |
| `1` | `r.PSOPrecaching` also applies to editor builds |

It also adds `r.PSOPrecaching.RequestOnMiss` (default 0, any build type). With 1, `PipelineStateCache::CheckPipelineStateInCache`
starts a background precache for a PSO that was never requested and reports it as Active. Together with the stock
`r.SkipDrawOnPSOPrecaching=1` the renderer (mesh draw commands, Nanite raster, Nanite shading) skips that draw until
the PSO is ready, instead of creating it synchronously and stalling the frame. `r.PSOPrecaching.RequestOnMiss.Stats`
logs how many were requested that way.

Set `r.PSOPrecaching.Editor` at startup (`[ConsoleVariables]` in an engine ini, or `-ini:`). Non-editor builds are unaffected.

The engine's per-component precaching stays off in the editor (`!GIsEditor` checks in the Engine module, not touched).
A game requests pipelines itself through the public API (`UPrimitiveComponent::CollectPSOPrecacheData`,
`PrecacheMaterialPSOs`), as ASSMAN's loading screen does.

## Apply to Epic's installed Linux build

```bash
cd "$UE_ROOT"
patch -p1 < UE-5.6.1-PSOPrecaching-in-editor.patch
# RHI.Build.cs: add `bUsePrecompiled = false;` to the constructor
mv Engine/Build/InstalledBuild.txt Engine/Build/InstalledBuild.txt.bak
Engine/Build/BatchFiles/Linux/Build.sh UnrealEditor Linux Development -Module=RHI \
  -ForceRulesCompile -NoUBTMakefiles -UsePrecompiled
mv Engine/Build/InstalledBuild.txt.bak Engine/Build/InstalledBuild.txt
```

Only `libUnrealEditor-RHI.so` (+ `.debug`, `.sym`) and RHI intermediates change; the module `BuildId` is unchanged.
Back up the stock files first. To revert, restore them (and the two source files).

`r.PSOPrecache.KeepInMemoryUntilUsed=2` (same patch): stock UE keeps precached PSO objects alive until first use only on
NVIDIA GPUs (value 1). 2 applies it to any vendor; bound it with `r.PSOPrecache.KeepInMemoryGraphicsMaxNum` /
`ComputeMaxNum`.
