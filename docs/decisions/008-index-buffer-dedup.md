# §8. Index buffer with vertex deduplication

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§7](007-atomic-compaction.md) · next: [§9](009-instancing-input-rate.md)

**Decision:** `ObjLoader` deduplicates vertices via an
`unordered_map<Vertex, uint32_t>` keyed by a custom hash + equality
functor, rather than emitting tinyobjloader's per-face vertex stream
directly.

**Result:** 2904 face-vertex entries collapsed to 507 unique vertices for
Suzanne (~83% reduction) — expected for a closed mesh where most vertices
are shared across many adjacent faces.

**Known fragility (fixed):** The hash originally combined `position`/
`normal`/`uv` floats via plain XOR (`hash(x) ^ hash(y) ^ hash(z)`), a
textbook *bad* hash-combining strategy — XOR is commutative, so distinct
coordinate permutations could collide. It never caused an observed bug
here (Suzanne's vertex density didn't surface a collision — and
correctness was never actually at risk, since `unordered_map` always
falls back to the `VertexEqual` functor to resolve any hash collision;
a worse hash only means more collisions to resolve, not incorrect
merging). Replaced with a `boost::hash_combine`-style mix (golden-ratio
constant + bit shifts, order-dependent) so it degrades gracefully on
denser meshes instead of relying on this mesh's vertex layout happening
not to trigger a collision.

**Interview-relevant:** Worth volunteering proactively even before it's
fixed — *"I'm aware the current hash-combine is a known anti-pattern;
it didn't bite here but I'd fix it before trusting this on denser
meshes."* Identifying a latent bug nobody asked about is a stronger
signal than pretending the code is flawless — and precisely stating
*why* it was never actually unsafe (hash quality is a performance
concern for `unordered_map`, not a correctness one) is stronger still
than just calling it "a known anti-pattern."
