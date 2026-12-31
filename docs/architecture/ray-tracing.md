# Ray tracing

> Detail page of [`overview.md`](overview.md), topic "Ray tracing". The rules
> that must not be broken are in the overview's
> [Ray tracing](overview.md#ray-tracing) section; read those first.

First step of the ray-traced GI direction (`docs/planning/roadmap.md`, "Next
direction"; design in
`docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md`). Phase 24
builds the plumbing and a debug view; Phase 25 adds ray-traced hard
shadows as a runtime alternative to the shadow map; Phase 26 adds
one-bounce ray-traced diffuse GI as a runtime alternative to the
irradiance cubemap, plus an optional ground plane.

- **Device selection** (`VulkanDevice`): physical devices are scored
  (discrete +1000, full RT support +500) instead of taking the first
  suitable one. With RT, `VK_KHR_acceleration_structure` /
  `VK_KHR_ray_tracing_pipeline` / `VK_KHR_deferred_host_operations` plus
  `bufferDeviceAddress` are enabled through a `VkPhysicalDeviceFeatures2`
  chain, and the KHR entry points are loaded into `RayTracingFunctions`
  (`VulkanDevice::rt()`). `rayTracingSupported()` gates every RT object.
  `RENDERER_DISABLE_RT=1` forces the non-RT path for fallback testing.
- **Buffers**: `VulkanBuffer::create()` chains
  `VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT` whenever the usage includes
  `SHADER_DEVICE_ADDRESS`; `deviceAddress()` returns it. Vertex/index
  buffers take an `extraUsage` (AS build input + device address +
  storage) only on the RT path.
- **Acceleration structures** (`VulkanAccelerationStructure.h`): one
  `VulkanBlas` per LOD mesh, built once in `initSceneData()`. `VulkanTlas`
  holds a TLAS + persistently mapped instance buffer + scratch buffer
  **per frame-in-flight slot** (`kSlots = 2`), sized for
  `OBJECT_COUNT + 2` (projectile + ground plane), fully rebuilt every
  frame (`PREFER_FAST_BUILD`).
  `VulkanContext::buildRtInstances()` produces the instance list from the
  same CPU state that feeds `objectBuffer_`: every grid instance uses
  **LOD0's** BLAS with `translate(scene_.positions()[i]) *
  rotateY(scene_.spinAngle())`; the projectile (while active) uses LOD2's BLAS;
  the ground plane (while enabled, Phase 26) uses its own BLAS with
  `translate(0, kGroundY, 0)`. `instanceCustomIndex` bits 0–15 = object
  index (grid 0..342, projectile `OBJECT_COUNT` = 343, ground plane 344),
  bits 16–17 = geometry-table entry (Phase 25), which Phase 26 also uses
  as the material slot (0 grid, 2 projectile, 3 ground plane).
- **Pipeline** (`VulkanRayTracingPipeline`): one raygen, N miss shaders,
  one closest-hit group, with an SBT (each record padded to
  `shaderGroupBaseAlignment`; the miss region is N records at that
  stride). Set 0 is `RayTracingDescriptor` (binding 0 TLAS, binding 1
  RT storage image, binding 2 geometry table, Phase 26: binding 3 raw GI
  storage image (`GiDenoiser::raw()` since Phase 27), 4 environment cubemap,
  5 irradiance cubemap, Phase 27: 6 motion data, 7 surface image, 8 motion
  image), one set
  per frame slot, written by `RayTracingResources::writeDescriptors()`
  (via `VulkanContext::writeRtDescriptors()`) from
  an `RtDescriptorResources` struct. The push range is RAYGEN-only and
  sized per pipeline: `RtCameraPush {invView, invProj}` (128 B, RT
  Debug), `RtShadowPush {invView, invProj, lightDir}` (144 B, RT
  shadows) or `RtGiPush` (192 B, RT GI: + sun radiance, ground albedo,
  frame index, rays per pixel).
- **Geometry table** (`RayTracingResources::geometryTable_`, Phase 25): `kRtGeometryEntries`
  (4) × `RtGeometryEntry {vertexAddr, indexAddr}` — one per LOD, plus the
  ground plane (Phase 26) — HOST_VISIBLE | HOST_COHERENT, written once. Closest-hit picks the entry by the LOD in
  `instanceCustomIndex` and reads triangle vertices through
  `GL_EXT_buffer_reference` (addresses as `uvec2`, so no `shaderInt64`).
- **Output** (`VulkanRtImage`): RGBA16F, always sized to
  `sceneColorTarget_` (recreated in `resizeSceneTarget()`). Since Phase
  25 it is created **unconditionally** in `initEnvironment()` — even
  without RT — because it is also `IBLDescriptor`'s set 1 binding 3
  (`rtShadowImage` in `pbr.glsl`), which every lit fragment shader binds.
  `resizeSceneTarget()` recreates it and rewrites that binding. Created
  cleared and in `SHADER_READ_ONLY_OPTIMAL`, so it's valid to sample even
  on frames where the RT pass doesn't run. Phase 26's GI image
  (`rt().giImage()`)
  follows the same rules as IBL set binding 4 (`rtGiImage` in
  `pbr.glsl`); `IBLDescriptor::updateRtImages()` rewrites both bindings
  on resize.
- **Frame**: `FrameRenderer::recordRayTracingPass()` runs between
  Compute and Shadow: TLAS build → AS barrier → image to `GENERAL` →
  `RayTracingPass` (bind, push, `vkCmdTraceRaysKHR`) → image back to
  `SHADER_READ_ONLY_OPTIMAL`. It records nothing unless `rt().ready() &&
  (rtDebugEnabled() || rtShadowsActive() || rtGiActive())` (all default
  off), so by default rendering is unchanged. With RT shadows active the
  shadow pipeline writes the RT image (it takes precedence over RT
  Debug). With RT GI active, the GI pipeline additionally traces into the
  denoiser's raw, surface and motion images (disjoint from the RT image, no
  barrier between the two traces); the denoiser then writes the GI image,
  which has its own layout transitions (see "RT GI denoiser" below).
- **RT shadows** (Phase 25, `shaders/rtShadow*.r*`): raygen traces a
  primary ray (closest-hit returns hit distance, world-space smooth
  normal and a shadow-terminator-corrected origin; miss 0 returns
  t = −1), then one hard shadow ray toward
  `-lightDir` (`TERMINATE_ON_FIRST_HIT | SKIP_CLOSEST_HIT`, miss 1 marks
  it lit). Image: R = visibility (1 lit / 0 occluded), G = primary hit
  distance. `SceneData.shadowParams.w = 1` tells `pbr.glsl`'s
  `sceneShadow()` to `texelFetch` it at `gl_FragCoord` and use R only
  where G agrees with the fragment's own camera distance (tolerance
  `0.02·d + 0.05`); otherwise — LOD1/LOD2 silhouettes the LOD0 TLAS
  doesn't match, sky pixels — it falls back to `calcShadow()`. Created
  only when `maxPushConstantsSize >= 144` (`rt().shadowsAvailable()`).
- **RT GI** (Phase 26, `shaders/rtGI.rgen` + the RT-shadow closest-hit
  and miss shaders): primary ray as above, then N cosine-weighted bounce
  rays (`rtGiRaysPerPixel()`, 1–16, default 4). Miss → environment
  cubemap; hit → `albedo_slot · (sun · NdotL · shadow-ray visibility / π
  + irradianceMap(n))`. Image: rgb = mean (same convention as
  `irradianceMap`), a = primary hit distance. `SceneData.lightDirection.w
  = 1` tells `pbr.glsl`'s `sceneIrradiance()` to use it where
  `rtDistanceAgrees()` (the shared test `sceneShadow()` also uses), and
  the irradiance cubemap elsewhere. Created only when
  `maxPushConstantsSize >= 192` (`rt().giAvailable()`). Since Phase 27
  `rtGI.rgen` writes into `GiDenoiser`'s images, not into the GI image
  directly; see the next bullet.
- **RT GI denoiser** (Phase 27, §53, `GiDenoiser` in
  `vulkan/raytracing/`, owned by `RayTracingResources`, RT only).
  `rtGI.rgen` writes:
  - `raw` (RT binding 3);
  - `surface`: oct normal, t, instance id (binding 7);
  - `motion`: previous pixel and distance (binding 8). It is computed
    from the hit's object-space point and last frame's per-instance
    transforms in `RtMotionData` (binding 6, one HOST_COHERENT buffer
    per frame slot, filled by `FrameRenderer::updateGiDenoiseInputs()`,
    which also decides history resets).

  Right after the trace, still inside `recordRayTracingPass()`,
  `GiDenoiser::record()` runs these compute passes:
  - `giTemporal.comp`: reprojection, history ≤ 32, moments, variance;
  - `giAtrous.comp` × 1–5: steps 1–16; iteration 0 also writes this
    frame's history half;
  - `giResolve.comp`: writes the GI image (IBL binding 4) with the
    Phase 26 contract.

  With Denoise off, only the resolve runs (a raw copy). History,
  moments and the surface copy alternate by `frameCounter_ & 1`, not by
  frame slot. Every denoise image is a GENERAL storage image at the
  scene-target size, recreated with it. The GI image's final transition
  to `SHADER_READ_ONLY` now waits on the COMPUTE stage.
- **Ground plane** (Phase 26, `GroundPlane`): static quad at y = −11,
  own vertex/index/instance buffers, UBO + descriptor (projectile
  pattern) and BLAS. Drawn in GeometryPass with the opaque `pipeline_`
  right after the skybox when `groundPlaneEnabled()` (default off); not
  culled, not drawn into the shadow map.
- **UI**: "Lighting" window "Shadows" combo (Shadow map / Ray traced;
  greyed out with a reason when RT shadows are unavailable). While RT
  shadows are active it also shows "Show shadow-map fallback (magenta)"
  (`shadowParams.w = 2`, `pbr.glsl applyRtShadowDebug()`) and a note
  under "Shadow Bias". Phase 26 adds an "Indirect diffuse" combo (IBL
  irradiance / Ray traced (1 bounce)), with "GI rays/pixel" and "Show GI
  fallback (cyan)" (`lightDirection.w = 2`) while active, and a "Ground
  plane" checkbox with a "Ground albedo" picker. Phase 27 adds
  "Denoise", "Denoise view" (Final / Temporal only / Raw / History length
  / Variance; the two heatmaps go to `GiDenoiser::debugImage()`, shown
  in the RT Debug window only), "A-trous iterations" and "Reset history"
  under the GI controls. "RT Debug"
  window (docked with the other debug tabs) — toggle, TLAS instance
  count, and the RT image at the Viewport's aspect ratio. Debug shaders
  (`shaders/rtDebug.*`) color each instance by a hash of the object index
  (`gl_InstanceCustomIndexEXT & 0xFFFF`), projectile white; with RT
  shadows on it shows the shadow buffer instead (captioned); with RT GI
  on it also shows the GI buffer (raw HDR rgb) underneath; the ground
  plane is flat grey.

See `TECHNICAL_NOTES.md` §48 (infrastructure), §49 (RT shadows) and §50
(RT GI + ground plane) for
the reasoning behind these choices.
