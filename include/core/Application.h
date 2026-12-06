#pragma once

#include <memory>

class VulkanContext;
class FrameRenderer;

class Application
{
public:
    void run();

private:
    void init();
    void mainLoop();
    void cleanup();

    // RENDERER_SIM_SELFTEST=1: runs a fixed, input-free simulation
    // sequence instead of mainLoop() and prints a checksum (see
    // Application.cpp and tools/verify/README.md).
    void runSimSelfTest();

private:
    VulkanContext* context = nullptr;
    FrameRenderer* frameRenderer = nullptr;

    bool running = true;
    bool prevLeftMousePressed_ = false;
    bool prevRPressed_ = false;
    bool prevTPressed_ = false;
};

