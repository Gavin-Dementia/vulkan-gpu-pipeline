#include "core/SceneSimulation.h"

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

// Moved verbatim from VulkanContext (split step 2, docs/TECHNICAL_NOTES.md
// section 51) - statement order and arithmetic are unchanged, so the floating-
// point results are bit-identical (checked by RENDERER_SIM_SELFTEST).

void SceneSimulation::init(const std::vector<glm::vec3>& restPositions, float boundingSphereRadius)
{
    restPositions_ = restPositions;
    instanceCurrentPositions_ = restPositions;
    instanceVelocities_.assign(restPositions.size(), glm::vec3(0.0f));
    boundingSphereRadius_ = boundingSphereRadius;
    // Collision volume starts equal to the render/culling bounds (a
    // sensible, mesh-derived default) but is a separate value - see the
    // accessor comment in SceneSimulation.h.
    collisionRadius_ = boundingSphereRadius;
}

void SceneSimulation::update(float deltaTime)
{
    const uint32_t objectCount = static_cast<uint32_t>(instanceCurrentPositions_.size());

    constexpr float kDampingPerSecond = 0.05f;   // fraction of velocity retained after 1 full second
    constexpr float kProjectileRadius = 0.3f;
    constexpr float kBlastRadius      = 6.0f;
    constexpr float kImpulseStrength  = 8.0f;

    float dampingFactor = std::pow(kDampingPerSecond, deltaTime);   // framerate-independent decay

    for (uint32_t i = 0; i < objectCount; i++)
    {
        instanceCurrentPositions_[i] += instanceVelocities_[i] * deltaTime;
        instanceVelocities_[i] *= dampingFactor;
    }

    if (projectile_.isActive())
    {
        // Swept (segment-vs-sphere), not a single end-of-frame point check
        // (see docs/TECHNICAL_NOTES.md section 41) - tests the whole path the
        // projectile moved this frame, [previousPosition(), position()],
        // against every instance's collision sphere, instead of only where
        // it ended up. A large enough deltaTime/speed could otherwise let
        // it move further in one frame than the hit radius, skipping clean
        // over an instance without the old point check ever registering
        // inside it.
        glm::vec3 segStart = projectile_.previousPosition();
        glm::vec3 segEnd   = projectile_.position();
        glm::vec3 segDir   = segEnd - segStart;
        float segLenSq = glm::dot(segDir, segDir);
        float hitDist = collisionRadius_ + kProjectileRadius;   // collision volume, not the render/culling radius

        // Find the *earliest* hit along the segment, not just the first
        // instance index that happens to overlap it - with a long enough
        // sweep, more than one instance can be within hitDist of the path,
        // and the projectile should stop at whichever it actually reaches
        // first, not an arbitrary later one.
        bool  hasHit = false;
        float bestT  = 2.0f;   // sentinel above the [0,1] clamp range below

        for (uint32_t i = 0; i < objectCount; i++)
        {
            glm::vec3 toInstance = instanceCurrentPositions_[i] - segStart;
            float t = segLenSq > 1e-8f
                ? glm::clamp(glm::dot(toInstance, segDir) / segLenSq, 0.0f, 1.0f)
                : 0.0f;
            glm::vec3 closest = segStart + segDir * t;
            if (glm::length(instanceCurrentPositions_[i] - closest) < hitDist && t < bestT)
            {
                hasHit = true;
                bestT  = t;
            }
        }

        if (hasHit)
        {
            // Blast: radial push falling off with distance from the actual
            // impact point along the sweep (not wherever the projectile
            // ended up this frame, which can be well past it for a fast-
            // moving/large-deltaTime frame), applied to every instance
            // within range - not just the one instance that was touched.
            glm::vec3 impactPoint = segStart + segDir * bestT;
            for (uint32_t j = 0; j < objectCount; j++)
            {
                glm::vec3 offset = instanceCurrentPositions_[j] - impactPoint;
                float dist = glm::length(offset);
                if (dist < kBlastRadius)
                {
                    glm::vec3 dir = (dist > 0.001f) ? (offset / dist) : glm::vec3(0.0f, 1.0f, 0.0f);
                    float falloff = 1.0f - (dist / kBlastRadius);
                    instanceVelocities_[j] += dir * kImpulseStrength * falloff;
                }
            }
            projectile_.stop();
        }
    }

    // Mutual collision: resolve overlaps between instances themselves,
    // not just projectile-vs-instance. Without this, scattered instances
    // that drift close to each other (or to still-resting neighbors -
    // grid spacing is only 3.0 against a ~1.49 bounding radius, so
    // resting instances already sit just 0.03 units apart at closest)
    // visibly clip through each other once their blast velocity settles.
    //
    // Hybrid response (section 30): a velocity impulse (equal-mass, restitution-
    // scaled, along the contact normal) handles the visible "bounce apart"
    // motion, applied only while a pair is actually approaching
    // (velAlongNormal < 0) - a separating or already-resting pair gets no
    // impulse, since an impulse can't push apart two objects with ~zero
    // relative velocity. That's exactly the case the positional-pushout
    // step below still exists for: it's now a much lighter safety net
    // (10% of the gap per side, not the pre-impulse 30%) whose only job is
    // guaranteeing eventual separation for resting overlap, not doing the
    // primary separating - the impulse does that dynamically now.
    // Deliberately tuned loose either way, not a strict non-overlap
    // constraint: minSeparation (1.5x radius, not the geometrically "just
    // touching" 2x) tolerates some visual overlap for a denser scatter
    // look. Both steps run every frame (not just on impact) in the same
    // O(n^2) unique-pair pass, so partial correction converges over a few
    // frames rather than needing a one-shot solver - same "converges over
    // frames" reasoning section 21 already established, just with the dynamic
    // part now handled by momentum instead of a bigger position snap.
    {
        float minSeparation = 1.5f * boundingSphereRadius_;
        constexpr float kPositionalCorrectionFactor = 0.1f;   // was 0.3f pre-impulse
        for (uint32_t i = 0; i < objectCount; i++)
        {
            for (uint32_t j = i + 1; j < objectCount; j++)
            {
                glm::vec3 delta = instanceCurrentPositions_[j] - instanceCurrentPositions_[i];
                float dist = glm::length(delta);
                if (dist < minSeparation)
                {
                    glm::vec3 n = (dist > 0.001f) ? (delta / dist) : glm::vec3(0.0f, 1.0f, 0.0f);

                    // Equal-mass impulse (every grid instance shares
                    // boundingSphereRadius_, so mass is implicitly 1:1):
                    // -(1+e)*velAlongNormal/2 along the normal, only when
                    // approaching.
                    glm::vec3 relVel = instanceVelocities_[j] - instanceVelocities_[i];
                    float velAlongNormal = glm::dot(relVel, n);
                    if (velAlongNormal < 0.0f)
                    {
                        glm::vec3 impulse = -(1.0f + restitution_) * velAlongNormal * 0.5f * n;
                        instanceVelocities_[i] -= impulse;
                        instanceVelocities_[j] += impulse;
                    }

                    float overlap = minSeparation - dist;
                    instanceCurrentPositions_[i] -= n * (overlap * kPositionalCorrectionFactor);
                    instanceCurrentPositions_[j] += n * (overlap * kPositionalCorrectionFactor);
                }
            }
        }
    }
}

uint64_t SceneSimulation::checksum() const
{
    uint64_t h = 0xcbf29ce484222325ull;
    auto mix = [&h](const void* data, size_t size)
    {
        const unsigned char* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; i++)
        {
            h ^= p[i];
            h *= 0x100000001b3ull;
        }
    };
    mix(instanceCurrentPositions_.data(), instanceCurrentPositions_.size() * sizeof(glm::vec3));
    mix(instanceVelocities_.data(), instanceVelocities_.size() * sizeof(glm::vec3));
    mix(&spinAngle_, sizeof(spinAngle_));
    unsigned char active = projectile_.isActive() ? 1 : 0;
    mix(&active, 1);
    glm::vec3 projPos = projectile_.position();
    mix(&projPos, sizeof(projPos));
    return h;
}

void SceneSimulation::resetInstanceFormation()
{
    instanceCurrentPositions_ = restPositions_;
    std::fill(instanceVelocities_.begin(), instanceVelocities_.end(), glm::vec3(0.0f));
    formationGeneration_++;
}
