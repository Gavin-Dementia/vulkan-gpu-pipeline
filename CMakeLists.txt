cmake_minimum_required(VERSION 3.20)
project(vulkan_gpu_pipeline)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# compile_commands.json for code_tograph (Ninja/Makefile generators only;
# the Visual Studio generator ignores this).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# =========================================================
# Output directory
# =========================================================
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# =========================================================
# Dependencies
# =========================================================

add_subdirectory(third_party/glfw)

add_library(glm INTERFACE)
target_include_directories(glm INTERFACE third_party/glm)

add_library(stb INTERFACE)
target_include_directories(stb INTERFACE third_party/stb)

add_library(tinyobjloader INTERFACE)
target_include_directories(tinyobjloader INTERFACE third_party/tinyobjloader)

find_package(Vulkan REQUIRED)

find_program(GLSLC_EXECUTABLE glslc REQUIRED)

# =========================================================
# ImGui core + backends
# =========================================================

set(IMGUI_DIR third_party/imgui)

add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

target_include_directories(imgui PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)

target_link_libraries(imgui PUBLIC glfw Vulkan::Vulkan)

# =========================================================
# Shader System (AUTO BUILD SPIR-V)
# =========================================================

set(SHADER_SRC
    ${CMAKE_SOURCE_DIR}/shaders/triangle.vert
    ${CMAKE_SOURCE_DIR}/shaders/triangle.frag
    ${CMAKE_SOURCE_DIR}/shaders/triangle_refractive.frag
    ${CMAKE_SOURCE_DIR}/shaders/culling.comp
    ${CMAKE_SOURCE_DIR}/shaders/cullingCoarse.comp
    ${CMAKE_SOURCE_DIR}/shaders/sortInstances.comp
    ${CMAKE_SOURCE_DIR}/shaders/shadow.vert
    ${CMAKE_SOURCE_DIR}/shaders/fullscreenTriangle.vert
    ${CMAKE_SOURCE_DIR}/shaders/envCapture.frag
    ${CMAKE_SOURCE_DIR}/shaders/skybox.frag
    ${CMAKE_SOURCE_DIR}/shaders/irradianceConvolve.frag
    ${CMAKE_SOURCE_DIR}/shaders/prefilterEnv.frag
    ${CMAKE_SOURCE_DIR}/shaders/brdfLUT.frag
    ${CMAKE_SOURCE_DIR}/shaders/rtDebug.rgen
    ${CMAKE_SOURCE_DIR}/shaders/rtDebug.rmiss
    ${CMAKE_SOURCE_DIR}/shaders/rtDebug.rchit
    ${CMAKE_SOURCE_DIR}/shaders/rtShadow.rgen
    ${CMAKE_SOURCE_DIR}/shaders/rtShadow.rmiss
    ${CMAKE_SOURCE_DIR}/shaders/rtShadowOcclusion.rmiss
    ${CMAKE_SOURCE_DIR}/shaders/rtGI.rgen
    ${CMAKE_SOURCE_DIR}/shaders/giTemporal.comp
    ${CMAKE_SOURCE_DIR}/shaders/giAtrous.comp
    ${CMAKE_SOURCE_DIR}/shaders/giResolve.comp
    ${CMAKE_SOURCE_DIR}/shaders/rtShadow.rchit
)

set(SHADER_OUT_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/compiled)

file(MAKE_DIRECTORY ${SHADER_OUT_DIR})

# shaders/common/*.glsl are #include'd (GL_GOOGLE_include_directive, glslc's
# native #include support), not compiled standalone - -I so relative include
# paths like "common/pbr.glsl" resolve, and listed as an extra DEPENDS below
# so editing a shared header rebuilds every shader that includes it, not
# just the one that happened to change on disk.
set(SHADER_COMMON_DIR ${CMAKE_SOURCE_DIR}/shaders)
file(GLOB SHADER_COMMON_HEADERS ${CMAKE_SOURCE_DIR}/shaders/common/*.glsl)

set(SPIRV_SHADERS)

foreach(SHADER ${SHADER_SRC})

    get_filename_component(FILE_NAME ${SHADER} NAME)
    get_filename_component(FILE_EXT ${SHADER} LAST_EXT)
    set(SPIRV_OUTPUT ${SHADER_OUT_DIR}/${FILE_NAME}.spv)

    # Ray tracing stages (GL_EXT_ray_tracing) need SPIR-V 1.4+, i.e. a
    # Vulkan 1.2+ target env. Scoped to RT stages only so every existing
    # shader keeps compiling to exactly the same SPIR-V as before.
    set(SHADER_TARGET_ENV)
    if(FILE_EXT STREQUAL ".rgen" OR FILE_EXT STREQUAL ".rmiss" OR FILE_EXT STREQUAL ".rchit")
        set(SHADER_TARGET_ENV --target-env=vulkan1.3)
    endif()

    add_custom_command(
        OUTPUT ${SPIRV_OUTPUT}
        COMMAND ${GLSLC_EXECUTABLE}
        ${SHADER}
        ${SHADER_TARGET_ENV}
        -I ${SHADER_COMMON_DIR}
        -o ${SPIRV_OUTPUT}
        DEPENDS ${SHADER} ${SHADER_COMMON_HEADERS}
        COMMENT "Compiling shader: ${FILE_NAME}"
        VERBATIM
    )

    list(APPEND SPIRV_SHADERS ${SPIRV_OUTPUT})

endforeach()

add_custom_target(Shaders ALL DEPENDS ${SPIRV_SHADERS})

# =========================================================
# App (top of the program: owns VulkanContext and FrameRenderer)
# =========================================================

set(APP_SRC
    src/app/Application.cpp
)

# =========================================================
# Core (Vulkan-free building blocks)
# =========================================================

set(CORE_SRC
    src/core/Camera.cpp
    src/core/Projectile.cpp
    src/core/SceneSimulation.cpp
)

set(UI_SRC
    src/ui/ImGuiLayer.cpp
    src/ui/DebugPanels.cpp
)

# =========================================================
# Vulkan modules
# =========================================================
set(VULKAN_BUFFER_SRC
    src/vulkan/buffer/VertexBuffer.cpp
    src/vulkan/buffer/VulkanBuffer.cpp
    src/vulkan/buffer/UniformBuffer.cpp
    src/vulkan/buffer/IndexBuffer.cpp
    src/vulkan/buffer/IndirectDrawBuffer.cpp
)

set(VULKAN_COMMAND_SRC
    src/vulkan/command/VulkanCommandPool.cpp
)

set(VULKAN_CORE_SRC
    src/vulkan/VulkanContext.cpp
    src/vulkan/core/VulkanInstance.cpp
    src/vulkan/platform/VulkanSurface.cpp
    src/vulkan/device/VulkanDevice.cpp
    src/vulkan/device/RayTracingFunctions.cpp
)

set(VULKAN_DESCRIPTOR_SRC
    src/vulkan/descriptor/VulkanDescriptor.cpp
    src/vulkan/descriptor/ComputeDescriptor.cpp
    src/vulkan/descriptor/CubeSamplerDescriptor.cpp
    src/vulkan/descriptor/IBLDescriptor.cpp
)

set(VULKAN_FRAME_SRC
    src/vulkan/frame/FrameContext.cpp
    src/vulkan/frame/FrameRenderer.cpp
    src/vulkan/frame/FrameGraph.cpp
)

set(VULKAN_PIPELINE_SRC
    src/vulkan/pipeline/VulkanPipeline.cpp
    src/vulkan/pipeline/VulkanComputePipeline.cpp
    src/vulkan/pipeline/VulkanShadowPipeline.cpp
    src/vulkan/pipeline/VulkanEnvCapturePipeline.cpp
    src/vulkan/pipeline/VulkanSkyboxPipeline.cpp
    src/vulkan/pipeline/VulkanIrradiancePipeline.cpp
    src/vulkan/pipeline/VulkanPrefilterPipeline.cpp
    src/vulkan/pipeline/VulkanBRDFLutPipeline.cpp
)

set(VULKAN_RESOURCE_SRC
    src/vulkan/resource/ShaderLoader.cpp
    src/vulkan/resource/ObjLoader.cpp
    src/vulkan/resource/GroundPlane.cpp
)

set(VULKAN_RENDERPASS_SRC
    src/vulkan/renderpass/VulkanDepthBuffer.cpp
    src/vulkan/renderpass/VulkanRenderPass.cpp
    src/vulkan/renderpass/VulkanFramebuffer.cpp
    src/vulkan/renderpass/VulkanShadowMap.cpp
    src/vulkan/renderpass/VulkanSceneColorTarget.cpp
)

set(VULKAN_SWAPCHAIN_SRC
    src/vulkan/swapchain/VulkanSwapchain.cpp
)

set(VULKAN_TEXTURE_SRC
    src/vulkan/texture/VulkanTexture.cpp
    src/vulkan/texture/Material.cpp
    src/vulkan/texture/VulkanCubemap.cpp
    src/vulkan/texture/VulkanBRDFLut.cpp
)

set(VULKAN_CONTEXT_SRC
    src/vulkan/context/ShadowResources.cpp
    src/vulkan/context/IblResources.cpp
    src/vulkan/context/CullingResources.cpp
    src/vulkan/context/RayTracingResources.cpp
)

set(VULKAN_RAYTRACING_SRC
    src/vulkan/raytracing/VulkanAccelerationStructure.cpp
    src/vulkan/raytracing/VulkanRtImage.cpp
    src/vulkan/raytracing/GiDenoiser.cpp
    src/vulkan/raytracing/RayTracingDescriptor.cpp
    src/vulkan/raytracing/VulkanRayTracingPipeline.cpp
)

# =========================================================
# Executable
# =========================================================

add_executable(app
    src/main.cpp
    ${APP_SRC}
    ${CORE_SRC}
    ${VULKAN_BUFFER_SRC}
    ${VULKAN_CORE_SRC}
    ${VULKAN_COMMAND_SRC}
    ${VULKAN_DESCRIPTOR_SRC}
    ${VULKAN_FRAME_SRC}
    ${VULKAN_PIPELINE_SRC}
    ${VULKAN_RENDERPASS_SRC}
    ${VULKAN_RESOURCE_SRC}
    ${VULKAN_SWAPCHAIN_SRC}
    ${VULKAN_TEXTURE_SRC}
    ${VULKAN_RAYTRACING_SRC}
    ${VULKAN_CONTEXT_SRC}
    ${UI_SRC} 
)

add_dependencies(app Shaders)

# app.exe goes straight into bin/, next to assets/ and shaders/, so it finds
# them when started from its own folder. The generator expression stops
# multi-config generators (Visual Studio) from appending a Debug/ or
# Release/ subfolder; those configs therefore overwrite each other's exe
# (docs/TECHNICAL_NOTES.md section 54). Set on the target only: the global
# variable is also used at configure time for the shader and asset paths.
set_target_properties(app PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_RUNTIME_OUTPUT_DIRECTORY}>"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
)

add_custom_command(TARGET app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/assets
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets
    COMMENT "Copying assets to output directory"
)

# =========================================================
# Include directories
# =========================================================

target_include_directories(app PRIVATE
    include
    src
)

# =========================================================
# Linking
# =========================================================

target_link_libraries(app PRIVATE
    glfw
    glm
    tinyobjloader
    imgui   
    stb
    Vulkan::Vulkan
)

