# RADV: fetches from 64-bit integer sampled images (needed for FSR 4 ML frame generation)

AMD's FSR frame generation 4.0.2 (ML) creates a compute pipeline that fetches from an `R64_UINT` image bound as a
*sampled* image (`OpImageFetch`, `SPV_EXT_shader_image_int64`). Stock RADV cannot compile it: Mesa's SPIR-V translator
fails with `SPIR-V parsing FAILED: glsl_type_is_texture(type->glsl_image)` and the driver then crashes in
`radv_shader_spirv_to_nir` (`radv_shader.c`, no NULL check). FSR 3.1.6 frame generation and both upscalers are not
affected and run on stock Mesa. AMDVLK can compile the pipeline but has no `VK_EXT_shader_float8`, so it offers no
FSR 4 at all; RADV is the only Linux driver that can run ML frame generation.

Reproduced with our own SPIR-V (no AMD code): an 8×8 `R64_UINT` sampled-image fetch. Stock RADV crashes; patched RADV
returns bit-exact results.

## What the patch changes

- Adds the missing 64-bit integer texture types (`i64texture*` / `u64texture*`) and their `glsl_texture_type()` cases.
- Lowers a 64-bit texel fetch to two 32-bit fetches plus a pack in RADV (the same 2×32 addressing RADV already uses
  for 64-bit storage images).
- Advertises `SAMPLED_IMAGE` (fetch only, no linear filtering) for `R64_UINT` / `R64_SINT`.
- Keeps a 64-bit destination in the SPIR-V translator for 64-bit texel results (it widened a 32-bit result and lost the
  upper half).

Not included: `radv_shader_spirv_to_nir()` still does not handle a failed translation, so any other SPIR-V that Mesa
rejects still crashes there instead of returning an error.

## Install

The patch was written against Mesa main (`b30bc66ed2a`) and applies with `patch -Np1` to Mesa 26.3.1. On Arch-based
systems, add it to the `source=()` array of your distribution's `mesa` PKGBUILD (it applies every `*.patch`), bump
`pkgrel`, build, install the resulting `vulkan-radeon`, and add `IgnorePkg = vulkan-radeon` to `/etc/pacman.conf` so an
update does not replace it. Tested here as `vulkan-radeon 3:26.3.1-5.1` (CachyOS) on an RX 9070 XT.

Without the patch, select FSR 3 frame generation explicitly (`r.FidelityFX.FG.Mode=3`). Automatic chooses ML on any
device with the FSR 4 feature set, and the plugin does not yet check for this driver fix, so on stock RADV `1`
(Automatic) and `4` (FSR 4 ML) crash the driver when the frame generation context is created.

Not yet submitted upstream. Mesa's MIT license applies to the patch. The `Generated-by: LLM` trailer follows Mesa's
contribution rules.
