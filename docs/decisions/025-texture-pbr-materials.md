# §25. Texture-based PBR materials: a `Material` class, and a NaN bug the placeholder assets made inevitable

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§24](024-dockable-viewport.md) · next: [§26](026-lod-distance-thresholds.md)

**Decision:** PBR milestone 1 (§19) proved the lighting math with flat
push-constant material params; this milestone adds real textures behind
them — a `Material` class (`include/vulkan/texture/Material.h`) bundling
albedo/normal/metallic-roughness/AO, `VulkanDescriptor` growing from 4 to
7 bindings, and `triangle.frag` sampling all four instead of just albedo.

**The blocking problem: Suzanne has zero real UV data.** `triangle.frag`
already sampled a texture for albedo and `Vertex::uv` was already wired
through the whole pipeline (§13's earlier isolated validation), but
`assets/suzanne.obj` (and both LOD variants) have no `vt` lines at all —
confirmed the same way §13's original gap was confirmed, by grepping the
source file rather than assuming. Asked the user how to unblock this;
directed to search GitHub rather than switch the demo mesh or hand-roll
triplanar projection. Found `opengl-tutorials/ogl`'s `suzanne.obj` — the
same base Blender monkey mesh, real `vt`/`vn` data, from the widely-used
opengl-tutorial.org series. **Provenance, stated plainly rather than
papered over:** no explicit LICENSE file exists in that source repo.
Suzanne itself is Blender's own bundled default primitive, and
unattributed re-exports of it are ubiquitous across the real-time
graphics tutorial ecosystem (LearnOpenGL, Sascha Willems' Vulkan
samples, this exact repo) — a strong convention, but not a documented
grant. Put to the user directly; the resolution chosen was clear
attribution rather than leaning on that convention silently — both
`assets/suzanne_pbr.obj`'s own header comment and `README.md`'s "Asset
Credits" section now name the exact source URL.

**Scoping decision: only LOD0 gets the new mesh.** Generating matching
UV-preserving LOD1/LOD2 decimations needs a 3D tool (Blender) not
available in this environment. LOD1/LOD2 keep sampling a constant
`uv = (0,0)` texel — the same flat-tinted look they already had, not a
regression, just an explicitly named gap (same treatment as every other
"good enough now" simplification this project tracks, e.g. the flat
ambient term standing in for real IBL).

**`VulkanTexture` gained a `VkFormat` parameter instead of a second
class.** Albedo is color data (`VK_FORMAT_R8G8B8A8_SRGB` — sampling
auto-converts sRGB→linear, same reasoning as §13's original format
choice); normal/metallic-roughness/AO are not color data and must be
read back as raw bytes (`VK_FORMAT_R8G8B8A8_UNORM`) or the values come
out wrong. One parameterized class, not a near-duplicate "non-color
texture" class, since the only real difference is which enum value gets
passed to `vkCreateImage`/`vkCreateImageView`.

**Metallic-roughness/AO are textures multiplying existing push-constant
factors, not textures replacing them.** `triangle.frag`'s
`finalAlbedo = material.albedo.rgb * texColor` pattern already
established "push constant is a per-draw factor, texture is the spatial
detail" — extended the same way to metallic/roughness (glTF's channel
convention: G=roughness, B=metallic, so any future swap to a real
authored/downloaded texture set drops in with no repack) and AO
(multiplies the ambient term only — the direct `Lo` term already has its
own separate occlusion signal, the shadow map, so AO touching it too
would double up two different occlusion sources for no reason; same
"don't touch the shadowed direct term" discipline §22's `calcShadow()`
already established).

**Normal mapping: derivative-based tangent frame, not a vertex
attribute — deliberately, and it exposed a real bug.** Adding a `tangent`
field to `Vertex` would mean recomputing it for all 3 LOD meshes and
touching `ObjLoader`; the alternative (reconstructing a per-pixel TBN
basis from `dFdx`/`dFdy` on the fragment's world position and UV —
Schuler's "normal mapping without precomputed tangents" technique) needs
zero vertex-format changes. Implemented it, and hit a NaN bug immediately
on first run that turned the *entire* scene solid black, not just the
newly-textured mesh:

```glsl
float invmax = inversesqrt(max(dot(T, T), dot(B, B)));
```

`T`/`B` (the reconstructed tangent/bitangent) are built from `dFdx(uv)`/
`dFdy(uv)`. For any mesh with **no real UV variation across a pixel** —
which is exactly what LOD1/LOD2 have, since `ObjLoader` falls back to a
constant `uv = (0,0)` when an OBJ has no texcoord data (confirmed in
`ObjLoader.cpp`: `index.texcoord_index >= 0` gates reading real UVs, an
`else` branch sets the constant) — `dFdx(uv)` and `dFdy(uv)` are exactly
`(0,0)` at every pixel, so `T = B = vec3(0)`, `dot(T,T) = dot(B,B) = 0`,
and `inversesqrt(0)` is `+Inf`. `vec3(0) * Inf` is `NaN` per IEEE 754 —
not zero — and that NaN propagates through the TBN matrix, the perturbed
normal, `NdotL`/`NdotV`, and finally `outColor` itself.

**Why this made the *whole scene* black, not just LOD1/LOD2:** the
default camera position (`(0,0,25)`, per `Camera.h`) is far enough from
the 7×7×7 grid (spacing 3.0, so the grid's near face is only at `z≈9`)
that no instance is ever within `LOD1_DIST = 12.0` at startup — the
default view shows *only* LOD1/LOD2. The newly-textured LOD0 mesh was
never actually on screen during the first test; every visible instance
was hitting the degenerate-UV-gradient path. This is a good example of
why "run it and look" beats reasoning about a shader change in the
abstract — the bug was invisible from reading the code (the math looks
correct for any mesh with real UV variation) and only showed up by
actually launching the app.

**Fix:** guard the degenerate case and fall back to the unperturbed
geometric normal — exactly the correct behavior for a mesh with no real
UV data to perturb against, and it costs one branch:

```glsl
float maxLenSq = max(dot(T, T), dot(B, B));
if (maxLenSq < EPS)
    return N;
```

**Interview-relevant:** *"Why does a normal-mapping shader change break
meshes that were never touched?"* — because the shader is shared by every
draw using this pipeline regardless of mesh, and a `0 * Inf = NaN` in
GLSL isn't a graceful "no effect," it's a poison value that propagates
through every subsequent operation touching it, including in a
draw call whose mesh was never the one being tested.
