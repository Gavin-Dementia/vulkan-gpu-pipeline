# §35. Image-Based Lighting, Milestone 3: specular prefilter + BRDF LUT

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§34](034-ibl-diffuse-irradiance.md) · next: [§36](036-live-resize-viewport.md)

The final IBL milestone. §33 built cubemap infrastructure + a
procedural-sky skybox; §34 added diffuse irradiance convolution but
explicitly left the specular half of the ambient term uncomputed. This
milestone closes it with Karis's split-sum approximation (2013, "Real
Shading in Unreal Engine 4") — two new baked assets: `prefilteredCubemap_`
(a mip-chain cubemap, each mip storing the environment convolved with a
GGX-importance-sampled specular lobe for that mip's roughness) and
`brdfLut_` (a 2D texture, not a cubemap, storing the precomputed second
half of the split-sum integral, indexed by `(NdotV, roughness)`). This
closes the roadmap's IBL gap entirely — nothing IBL-specific stays open
after this milestone except the pre-existing, unrelated no-live-rebake
limitation (§33).

**The split-sum approximation, briefly.** The full specular IBL integral
(pre-integrating the environment against the specular BRDF, per pixel,
per frame) is infeasible in real time. Karis's insight splits it into two
independently-precomputable pieces multiplied together at shading time:
(1) a *prefiltered* environment — the radiance you'd see reflected off a
surface of a given roughness, baked once into a mip chain (sharper mips
for smoother surfaces, blurrier mips for rougher ones); (2) a BRDF
integration LUT — a per-(NdotV,roughness) `(scale, bias)` pair,
independent of any environment content, baked once and reused forever.
`triangle.frag` combines them at shading time:
`specularIBL = prefilteredColor * (F * envBRDF.x + envBRDF.y)`. Neither
piece alone is the answer; the product approximates the true integral
closely enough to be the standard real-time technique, not an ad hoc
shortcut invented here — same "reuse a trusted formula" discipline §33/
§34 already established for the capture table and the cosine-weighted
convolution.

**The `minLod`/`maxLod` sampler fix — a real, silent bug caught before
it shipped.** `VulkanCubemap`'s sampler never set `minLod`/`maxLod`;
`VkSamplerCreateInfo{}` zero-initializes both to `0.0`, which per spec
clamps every sampled LOD into `[0,0]`. Harmless at `mipLevels=1` (M1/M2's
`environmentCubemap_`/`irradianceCubemap_`), but would have silently
forced every `textureLod()` sample of the new 5-mip
`prefilteredCubemap_` back to mip 0 regardless of the roughness-derived
level `triangle.frag` requests — no validation-layer complaint, just a
renderer that looks like it has zero roughness variation in its
reflections. Fixed by `minLod=0.0f, maxLod=mipLevels-1` in
`VulkanCubemap::create()`. Worth naming as its own decision: `mipmapMode`
was already `VK_SAMPLER_MIPMAP_MODE_LINEAR` from M1, silently inert at 1
mip, and only became load-bearing (enabling trilinear roughness
blending between adjacent mips) once this milestone gave it something to
interpolate.

**`VulkanCubemap` gains mip-chain support, kept backward-compatible.**
`create()` grew a defaulted `mipLevels = 1` parameter rather than a
required one, so `environmentCubemap_`/`irradianceCubemap_`'s existing
call sites needed zero changes. `faceView(int i)` became
`faceView(uint32_t face, uint32_t mip = 0)` for the same reason — the
defaulted second parameter keeps every existing single-argument call
site compiling. `faceViews_` internally became `[mip][face]`-indexed
(`std::vector<std::array<VkImageView,6>>`).

**`k_IBL` vs `k_direct` — a footgun called out explicitly, not left for
a future reader to trip over.** Karis's paper uses two *different*
remappings of the Schlick-GGX geometry term's `k` parameter: `k_direct =
(roughness+1)²/8` (tuned for analytic direct lights — already in
`triangle.frag`'s `geometrySchlickGGX`, used only by the direct `Lo`
term, untouched by this milestone) and `k_IBL = roughness²/2` (for the
Monte-Carlo-integrated ambient case). `shaders/brdfLUT.frag` gets its own
local `GeometrySchlickGGX_IBL`/`GeometrySmith_IBL` using `k_IBL`,
duplicated rather than shared (no cross-shader include mechanism in this
build) with a comment explicitly contrasting it against the direct-light
version. Using the wrong `k` here would have been a real, silent
correctness bug — plausible-looking but measurably wrong (too dark at
grazing angles) values, not a crash or validation error.

**Five static-viewport pipelines, not one dynamic-viewport pipeline.**
`grep -r VK_DYNAMIC_STATE` across this codebase's own source returns zero
hits — every pipeline class here bakes a static `VkViewport` at creation
time. Rather than introduce the first use of dynamic viewport state for
this one bake, `VulkanPrefilterPipeline` gets 5 short-lived instances,
one per mip level (each viewport-sized to that mip's face size:
128/64/32/16/8), created, used, and destroyed within `initEnvironment()`
— the same "locally-scoped bake resource" discipline M1/M2 already
established, just five of them instead of one.

**`IBLDescriptor` replaces `irradianceDescriptor_` as the main
pipeline's set 1 — 3 bindings, not 1.** `CubeSamplerDescriptor` (M2's
rename of `SkyboxDescriptor`) is deliberately fixed at exactly 1 binding
— making it variable-arity for this one 3-binding caller would have
complicated every existing call site (skybox draw, irradiance-bake
input, and now also the prefilter-bake input — all still 1-binding uses)
for no shared benefit. `IBLDescriptor` is a new class instead, bundling
irradiance + prefiltered + BRDF LUT into one set — `irradianceDescriptor_`
is fully removed, not kept alongside it.

**The roughness-aware Fresnel upgrade — fulfilling what §34 already
predicted, not scope creep.** M2's ambient term used plain
`fresnelSchlick(NdotV, F0)` as a deliberate staged simplification; §34's
own text named *"the roughness-aware Fresnel refinement affecting both
terms"* as still-open work. This milestone adds `fresnelSchlickRoughness`
(the standard `F0 + (max(vec3(1-roughness),F0)-F0) * pow(...)` variant)
and uses it for `kS_ambient`, reused by both the diffuse and the new
specular ambient term — a documented, intentional change to M2's
existing diffuse term's exact numeric look, not a regression.

**Interview-relevant:** *"Why does the BRDF LUT need no descriptor set
or push constant at all, when every other bake in this codebase needs at
least a push constant?"* — because `IntegrateBRDF(NdotV, roughness)` is
a pure function of its two inputs, both of which the fullscreen
triangle's own UV already encodes directly (`uv.x = NdotV, uv.y =
roughness`) — no direction reconstruction, no environment sampling, no
per-frame external state at all. Every *other* bake needs at least
`invViewProj`/`cameraPos` because it's evaluating a function of *world
direction*, which has to be reconstructed from a 2D fullscreen triangle;
the BRDF LUT sidesteps that reconstruction entirely by being indexed in
a space (`NdotV`, `roughness`) that's already flat 2D.

**Honest cost note — flagged more assertively than §34's hedge.**
Prefilter: 5 mips × 6 faces × `SAMPLE_COUNT=1024`, face sizes
128/64/32/16/8 → **≈134.1M texture samples** (mip 0 alone: 128²×6×1024 ≈
100.7M). BRDF LUT: 512×512×1024 ≈ 268M loop iterations — but *zero*
texture fetches, pure ALU (NDF/geometry-term math only). Combined with
§34's already-baked 97.5M irradiance samples, this milestone roughly
quadruples the texture-sampling work alone and adds a comparable-
magnitude ALU-bound pass on top of that — plausibly **low hundreds of
milliseconds** of total startup bake time (all four bakes: environment,
irradiance, prefilter, BRDF LUT — one combined command buffer, one
`vkQueueWaitIdle`). Unlike §34's "not profiled, probably fine" framing,
this crosses into "worth actually measuring" territory; it has not been
empirically profiled as part of this milestone either, but should be
treated as a known, real startup cost rather than assumed negligible.

**Remaining limitations, honestly stated.** No live re-bake on a
light-direction change — the skybox, irradiance, prefiltered specular,
and BRDF LUT (though the LUT itself doesn't depend on light direction at
all — see above) are all baked once from whatever `lightDirection_` is
at startup. `environmentCubemap_`/`irradianceCubemap_` remain single-mip;
only `prefilteredCubemap_` uses the mip-chain support this milestone
added to `VulkanCubemap`. `N=V=R` in the prefilter shader is a standard,
widely-shipped simplifying assumption (see `shaders/prefilterEnv.frag`'s
own comment for the reasoning), not a from-scratch shortcut, but it is
an approximation — grazing-angle reflections on rough surfaces are the
place it's most visibly imperfect.
