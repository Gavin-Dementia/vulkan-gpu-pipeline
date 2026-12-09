# §4. Compute and Graphics as separate FrameGraph stages

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§3](003-ubo-host-visible.md) · next: [§5](005-compute-to-graphics-barrier.md)

**Decision:** `RGPass` gained a `PassStage` field (`Compute` / `Graphics`).
`FrameGraph::execute()` was split into `executeCompute()` and
`executeGraphics()`. `FrameRenderer::drawFrame()` calls `executeCompute()`
*before* `vkCmdBeginRenderPass`, and `executeGraphics()` *inside* it.

**Why:** Compute dispatches are not bound to a `VkRenderPass` — they're a
distinct pipeline bind point (`VK_PIPELINE_BIND_POINT_COMPUTE`) with no
attachment concept. The original FrameGraph only had one `execute()`
called inside the render pass scope, which is structurally wrong for
compute work. Rather than special-case the culling pass outside the
graph entirely (which would have meant the DAG's dependency tracking no
longer covered it), the graph itself was extended to understand
heterogeneous pass types.

**What this bought:** `GeometryPass` can declare `{ cullingPass }` as a
read dependency, and the topological sort guarantees culling runs first
— a guarantee enforced by the scheduler, not by remembering to call
things in the right order in `drawFrame()`.

**Interview-relevant:** *"How do you keep a render graph from becoming a
graphics-only concept once you add compute work?"* — answered directly by
this change.
