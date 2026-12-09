# §15. LOD pivot: from a single culling output to 3 parallel per-LOD compaction sets

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§14](014-imgui-descriptor-pool.md) · next: [§16](016-mesh-recentering-bounds.md)

**Decision:** The culling pipeline described in §7 originally had exactly
one `(VisibleInstanceBuffer, IndirectDrawBuffer)` pair, fed by one mesh.
This was extended to 3 parallel pairs — `VisibleLOD0/1/2` +
`IndirectLOD0/1/2` — with `culling.comp` bucketing each passing instance
into one of the three based on camera distance (`LOD1_DIST = 12.0`,
`LOD2_DIST = 20.0`, hardcoded in-shader at the time - made runtime-tunable
in §26) before doing the same
`atomicAdd`-based compaction into that bucket's own buffer. `ObjectBuffer`
itself stayed a single shared 343-entry array — LOD is a per-frame
*selection* over one set of instances, not a duplicated object per LOD.

**Why 3 full parallel sets instead of 1 buffer with a per-instance LOD
tag:** A single `VisibleInstanceBuffer` can only feed one
`vkCmdDrawIndexedIndirect` call, which binds exactly one vertex/index
buffer pair — but each LOD is a *different mesh* (different vertex/index
buffer, e.g. Suzanne: 507 vertices at LOD0, 165 at LOD1, 34 at LOD2).
There's no way to draw "some instances with mesh A, others with mesh B"
in a single indirect draw call, so 3 draw calls — one per LOD mesh —
were unavoidable, and each needs its own instance-count/instance-data
pair to know how many and which instances to draw with that mesh.

**Structural consequences:**
- `ComputeDescriptor` grew from 4 bindings (object / visible / indirect /
  frustum) to 8 (object / 3×visible / 3×indirect / frustum) —
  `ComputeDescriptor::create()`'s signature took `std::array<VkBuffer,3>`
  for both the visible-instance and indirect-draw buffers.
- `VulkanContext::LODMesh` groups `{VertexBuffer, IndexBuffer,
  VisibleInstanceBuffer, IndirectDrawBuffer}` per LOD, replacing the
  single top-level members those used to be.
- `FrameRenderer::drawFrame()`'s per-frame reset (§7's "must reset every
  frame" rule) now loops 3 times, and `GeometryPass` issues 3
  `vkCmdDrawIndexedIndirect` calls instead of 1 — one full bind+draw per
  LOD, every frame, regardless of how many instances actually land in
  that LOD's bucket that frame (an empty bucket still costs a draw call
  with `instanceCount = 0`).

**Known simplification carried over from this pivot:** The LOD distance
thresholds are constants baked into `culling.comp`, not derived from
each mesh's actual detail level, screen-space size, or exposed as a
tunable.

**Interview-relevant:** *"Why not just add an `lod` field to the
instance and branch in the vertex shader?"* — because indirect draw
parameters (which vertex/index buffer, how many instances) are decided
at `vkCmdDrawIndexedIndirect` record/dispatch time, not per-vertex in the
shader; the mesh itself differs per LOD, so the branch has to happen
before the draw call is issued, not inside one.
