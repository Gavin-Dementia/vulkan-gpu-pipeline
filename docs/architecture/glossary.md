# Glossary (for quick interview recall)

> Moved out of the single-file `TECHNICAL_NOTES.md` (now an [index](../TECHNICAL_NOTES.md)).

- **Staging buffer:** `HOST_VISIBLE` buffer used as a one-time CPU→GPU
  transfer relay; destroyed after copying into a `DEVICE_LOCAL` buffer.
- **SSBO (Shader Storage Buffer Object):** A buffer a compute (or
  fragment/vertex) shader can read *and write*, unlike a uniform buffer
  which is read-only from the shader's side.
- **Indirect draw:** A draw call whose parameters (instance count, index
  count, etc.) are read from a GPU buffer at execution time, rather than
  passed as immediate CPU-side arguments — the precondition for letting
  the GPU decide "how many to draw."
- **Compaction:** Using an atomic counter to pack only the elements that
  pass a filter into a contiguous output array, with each passing thread
  claiming a unique output slot via `atomicAdd`.
- **Kahn's algorithm:** A topological sort using indegree tracking and a
  queue of zero-indegree nodes — used here to resolve FrameGraph pass
  execution order from declared dependencies.
- **Gribb-Hartmann method:** Extracting the 6 frustum planes directly
  from the rows of a combined view-projection matrix, rather than
  deriving them geometrically from camera vectors.
