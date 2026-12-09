# §48. Ray tracing infrastructure (Phase 24): scored device selection, LOD0-only BLAS, per-slot TLAS

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§47](047-projectile-transparent-order.md) · next: [§49](049-rt-shadows.md)

First step of the ray-traced GI arc (`docs/planning/roadmap.md` "Next direction";
`docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md`). The design
chose a full `VK_KHR_ray_tracing_pipeline` (raygen/miss/hit + SBT) over
inline `rayQuery` in the existing raster shaders. The full pipeline costs
more up-front infrastructure, but it is the architecture that scales to
multi-bounce GI and per-material hit shaders. Phase 24 builds only that
infrastructure plus a debug view that proves the TLAS matches the raster
scene.

**Device scoring, not first-suitable.** This development machine has an
RTX 5070 Ti *and* an AMD iGPU. `pickPhysicalDevice()` used to take the
first device that passed `isDeviceSuitable()`, and enumeration order is
not a preference order. It now scores discrete +1000 and full RT support
+500, so a discrete RT GPU always wins and a discrete non-RT GPU still
beats an RT-capable iGPU. "Full RT support" means all three extensions
*and* the `accelerationStructure` / `rayTracingPipeline` /
`bufferDeviceAddress` features reported true. `RENDERER_DISABLE_RT=1`
treats every device as non-RT, which is the only way to exercise the
fallback path on a machine that has RT hardware. On the non-RT path,
device creation is exactly what it was before (swapchain extension only,
`pEnabledFeatures` all-false). With RT, `pEnabledFeatures` is replaced by
a `VkPhysicalDeviceFeatures2` chain, because the two are mutually
exclusive.

**Device addresses are opt-in per buffer.** `VulkanBuffer::create()` adds
`VkMemoryAllocateFlagsInfo{DEVICE_ADDRESS}` only when the usage includes
`SHADER_DEVICE_ADDRESS_BIT`, so no call site needed a new parameter.
Vertex/index buffers take an `extraUsage` that is 0 on the non-RT path:
those usage bits are illegal without the `bufferDeviceAddress` feature,
so they can't be set unconditionally. `STORAGE_BUFFER_BIT` is included
for vertex fetch from closest-hit (first used by Phase 25's
`rtShadow.rchit`, §49).

**LOD0 BLAS for every grid instance.** Raster LOD is chosen on the GPU
(`culling.comp`), and the CPU never learns each instance's LOD. Matching
it in the TLAS would need a GPU→CPU readback (a frame late) or a GPU-side
TLAS instance write. At 343 × 968 triangles, tracing LOD0 everywhere is
cheap. The accepted cost is a small silhouette mismatch where raster drew
LOD1/LOD2. The projectile uses LOD2's BLAS, the same mesh raster already
draws it with.

**Transform layout trap.** `VkTransformMatrixKHR` is a 3×4 **row-major**
matrix; GLM's `mat4` is column-major (`m[col][row]`). A straight memcpy
would transpose the rotation and put the translation in the wrong place.
`toVkTransform()` copies element-wise (`t.matrix[row][col] =
m[col][row]`). The instance transform is `translate(position) *
rotateY(spinAngle)`, which is exactly what `triangle.vert` computes as
`ubo.model * pos + instancePos`.

**Per-frame-slot TLAS, instance buffer, and scratch.** With 2 frames in
flight, the CPU writes slot N+1's instance data and records its build
while the GPU may still be tracing against slot N's TLAS. Sharing any of
the three would be a race, so `VulkanTlas` keeps one of each per slot
(`kSlots = 2`, which must match `FrameRenderer`'s local `MAX_FRAMES`;
there's no shared constant). The TLAS is sized once for
`OBJECT_COUNT + 1`, so the projectile appearing and expiring (343 ↔ 344
instances) never needs a reallocation. The build is a full rebuild with
`PREFER_FAST_BUILD` every frame, since every instance can move (blast
scatter) and refit quality would degrade over time anyway.

**RT output image always valid to sample.** `VulkanRtImage` is created
cleared to black and transitioned to `SHADER_READ_ONLY_OPTIMAL` with a
one-shot command buffer. ImGui can therefore draw it on frames where the
RT pass is off without ever seeing an `UNDEFINED`-layout image. Each
frame it does run, the pass transitions `UNDEFINED → GENERAL` (every
pixel is overwritten, so old contents can be discarded) and back. The
first barrier's source stage is `FRAGMENT_SHADER`, because the image is
shared by both frame slots and the previous frame's ImGui read must
finish before this frame's write (a WAR hazard, so an execution
dependency alone is enough).

**`--target-env` scoped to RT stages only.** `GL_EXT_ray_tracing` needs
SPIR-V 1.4+, which `glslc`'s default `vulkan1.0` target can't emit.
Applying `--target-env=vulkan1.3` to every shader would have changed the
SPIR-V of all existing shaders for no benefit. The CMake rule adds it
only for `.rgen`/`.rmiss`/`.rchit`.

**Timing.** A 5th timestamp now closes a "Ray Tracing" interval between
Culling and Shadow (§23's markers shift by one). Without it, RT cost
would have been silently counted as shadow time. Measured: ~0.145 ms for
the RT Debug pass (TLAS rebuild + 1 ray/pixel) at the default viewport
size.
