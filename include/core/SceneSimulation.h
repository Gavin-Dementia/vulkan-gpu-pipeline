#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
#include "core/Projectile.h"

// CPU scene simulation (VulkanContext split step 2 - see
// docs/TECHNICAL_NOTES.md section 51): the grid instances' rest formation,
// live positions and blast velocities, the shared spin, the collision
// parameters, the deltaTime clamp and the mouse-fired projectile. No
// Vulkan: VulkanContext owns one (VulkanContext::scene()) and uploads
// positions() to the GPU after each update() - see
// VulkanContext::updateInstanceSimulation().
class SceneSimulation
{
public:
    // Stores the rest formation, resets live positions to it with zero
    // velocity, and seeds collisionRadius_ from the render/culling
    // bounding sphere radius (a sensible, mesh-derived default).
    void init(const std::vector<glm::vec3>& restPositions, float boundingSphereRadius);

    // Grid collision + scatter (Phase 7 milestone 2): integration +
    // damping, the projectile's swept hit + blast, and mutual
    // instance-vs-instance collision. CPU only.
    void update(float deltaTime);
    void resetInstanceFormation();

    const std::vector<glm::vec3>& positions() const { return instanceCurrentPositions_; }

    // Restitution (bounciness) for mutual instance-vs-instance collision
    // response - 0 = fully inelastic (no bounce), 1 = fully elastic.
    // Runtime-tunable via the "GPU Culling Stats" ImGui window, same
    // "easier to find the right feel by eye than to compute" reasoning as
    // RenderSettings' shadowBias()/lod1ScreenSize()/lod2ScreenSize(). Only
    // used by update()'s mutual-collision impulse (see
    // TECHNICAL_NOTES.md section 30); clamped since values outside [0,1] are
    // physically meaningless.
    float restitution() const { return restitution_; }
    void  setRestitution(float e) { restitution_ = glm::clamp(e, 0.0f, 1.0f); }

    // Interactive deltaTime clamp (see docs/TECHNICAL_NOTES.md section 37) -
    // off by default, preserving this project's original uncapped-
    // deltaTime behavior. When enabled, Application::mainLoop() caps
    // deltaTime at maxDeltaTime_ before any consumer (Camera::processInput,
    // Projectile::update, updateInstanceSimulation, updateSpin) ever sees
    // it - the single authoritative "prevent spiral of death" clamp
    // point, same "a public setter clamps its own invariant" convention
    // as setRestitution() above. Runtime-tunable via the "GPU Culling
    // Stats" ImGui window, doubling as an interactive demonstration of
    // section 37's diagnosis - toggle it live at high restitution to see the
    // difference a resize-triggered deltaTime spike makes with and
    // without the clamp.
    bool  clampDeltaTimeEnabled() const { return clampDeltaTimeEnabled_; }
    void  setClampDeltaTimeEnabled(bool enabled) { clampDeltaTimeEnabled_ = enabled; }
    float maxDeltaTime() const { return maxDeltaTime_; }
    void  setMaxDeltaTime(float d) { maxDeltaTime_ = glm::clamp(d, 1.0f / 240.0f, 1.0f); }

    // Manual pause/resume for the grid's shared spin - independent of
    // the scatter system above, only affects the rotation model matrix.
    float spinAngle() const { return spinAngle_; }
    void updateSpin(float deltaTime) { if (!spinPaused_) spinAngle_ += deltaTime; }
    void toggleSpinPaused() { spinPaused_ = !spinPaused_; }
    // RENDERER_START_PAUSED=1 (VulkanContext::init()) - pause from frame 1.
    void setSpinPaused(bool paused) { spinPaused_ = paused; }

    // Phase 27 - bumped by resetInstanceFormation() (R key), so the RT GI
    // denoiser can drop its history. Not part of checksum().
    uint32_t formationGeneration() const { return formationGeneration_; }

    Projectile&       projectile()       { return projectile_; }
    const Projectile& projectile() const { return projectile_; }

    // FNV-1a 64-bit hash of the whole simulation state (positions,
    // velocities, spin angle, projectile active flag + position) - used
    // by Application's RENDERER_SIM_SELFTEST run to prove a refactor of
    // the simulation leaves its floating-point results bit-identical.
    uint64_t checksum() const;

private:
    // Grid's rest formation (7x7x7 grid positions computed in
    // VulkanContext::initSceneData()) - kept for the app's lifetime as
    // the reference resetInstanceFormation() restores.
    std::vector<glm::vec3> restPositions_;
    std::vector<glm::vec3> instanceCurrentPositions_;  // live simulated position, size OBJECT_COUNT
    std::vector<glm::vec3> instanceVelocities_;        // per-instance blast velocity, size OBJECT_COUNT

    // Copy of VulkanContext's mesh-derived render/culling radius (it
    // also feeds the GPU object buffer there) - sets the mutual-collision
    // minimum separation here.
    float boundingSphereRadius_ = 0.0f;
    // Projectile hit volume, kept separate from the render/culling radius
    // above (TECHNICAL_NOTES.md section 21) so it could become a more
    // forgiving hit radius than the visual mesh. Seeded equal to it by
    // init(); only update()'s hit test reads it. culling.comp is
    // unaffected. Its accessors were never called and were removed
    // (section 52 U2); add a setter back if it ever gets a UI control.
    float collisionRadius_      = 0.0f;
    float restitution_          = 0.3f;   // mutual-collision bounciness, see accessor comment above

    bool  clampDeltaTimeEnabled_ = false;      // off by default - see accessor comment above
    float maxDeltaTime_          = 1.0f / 15.0f;   // standard real-time-loop "spiral of death" ceiling

    float spinAngle_    = 0.0f;   // accumulated grid rotation angle, replaces raw glfwGetTime()
    bool  spinPaused_   = false;
    uint32_t formationGeneration_ = 0;   // Phase 27, see formationGeneration()

    Projectile projectile_;
};
