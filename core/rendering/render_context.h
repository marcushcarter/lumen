#pragma once

namespace lumen {

struct RenderGraph;
struct FrameData;
struct TextureCache;
struct GeometryPool;
struct TerrainCache;
struct RayTracingScene;
struct MaterialCache;
struct ProfilingSettings;
namespace drivers { struct DeviceDriverVulkan; struct ImGuiDriver; }

struct RenderContext
{
    drivers::DeviceDriverVulkan* dd = nullptr;
    drivers::ImGuiDriver* imgui = nullptr;
    RenderGraph* graph = nullptr;
    TextureCache* textures = nullptr;
    GeometryPool* geometry = nullptr;
    TerrainCache* terrain = nullptr;
    FrameData* frame = nullptr;
    RayTracingScene* ray_tracing = nullptr;
    const MaterialCache* materials = nullptr;
    const ProfilingSettings* profiling = nullptr;
};

}
