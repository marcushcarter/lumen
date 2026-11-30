#include <core/rendering/features/lighting/rt_reference_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/rendering/resources/material_cache.h>
#include <core/scene/components.h>

namespace lumen {

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void RtReferenceFeature::_create_trace_pass()
{
    trace_pass.name = "RtReference";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "RT_Reference";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("RT_Reference", ci);
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Albedo");
        if (b.graph->image_resource("G_Surface")) _read_compute(b, "G_Surface");
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("RtScene", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("RtSkinPositions")) b.read_buffer("RtSkinPositions", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("RtSkinNodes")) b.read_buffer("RtSkinNodes", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("RtTlas")) b.read_buffer("RtTlas", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.write_image("RT_History", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_image("RT_Reference", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* albedo = cl.graph->image("G_Albedo");
        auto* hist = cl.graph->image("RT_History");
        auto* out = cl.graph->image("RT_Reference");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* scene = cl.graph->buffer("RtScene");
        if (!depth || !normal || !albedo || !hist || !out || !camera || !light || !geometry || !scene) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? hardware_pipe : software_pipe;
        if (!pipe.pipeline) return;

        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t albedo_index;
            uint32_t history_slot;
            uint32_t out_slot;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t flags;
            uint32_t width;
            uint32_t height;
            uint32_t surface_index;
        } pc{};
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        auto* terrain = cl.graph->buffer("Terrain");
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.albedo_index = albedo->bindless_sampled;
        pc.history_slot = hist->bindless_storage;
        pc.out_slot = out->bindless_storage;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.flags = flags;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        auto* surface = cl.graph->image("G_Surface");
        pc.surface_index = surface ? surface->bindless_sampled : UINT32_MAX;

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT reference", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };
}

void RtReferenceFeature::_history_fit(RenderGraph& g)
{
    if (history.image && history.extent.width == g.width && history.extent.height == g.height) return;
    if (history.image) retired.emplace_back(g.epoch, std::move(history));
    history = {};
    history_valid = false;
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = "rt_reference_history";
    ci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = g.width;
    ci.fixed_height = g.height;
    ci.pool = ctx->dd->image_persistent_pool;
    history = ctx->dd->image_create_dedicated(ci, { g.width, g.height });
}

void RtReferenceFeature::_collect(uint64_t p_epoch, bool p_all)
{
    for (size_t i = 0; i < retired.size();) {
        if (p_all || p_epoch >= retired[i].first + ctx->graph->frame_count) {
            ctx->dd->image_free(retired[i].second);
            retired[i] = std::move(retired.back());
            retired.pop_back();
        } else {
            ++i;
        }
    }
}

Error RtReferenceFeature::create_resources()
{
    _create_trace_pass();
    return Error::OK;
}

Error RtReferenceFeature::create_pipelines()
{
    software_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFERENCE_SW_COMP", "raytracing/rt_reference_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) hardware_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFERENCE_HW_COMP", "raytracing/rt_reference_hw.comp");
    return Error::OK;
}

void RtReferenceFeature::destroy_resources()
{
    ctx->dd->pipeline_free(software_pipe);
    ctx->dd->pipeline_free(hardware_pipe);
    software_pipe = {};
    hardware_pipe = {};
    _collect(0, true);
    if (history.image) ctx->dd->image_free(history);
    history = {};
    history_valid = false;
}

static uint64_t _mix(uint64_t p_h, uint64_t p_v)
{
    p_h ^= p_v + 0x9e3779b97f4a7c15ull + (p_h << 6) + (p_h >> 2);
    return p_h;
}

static uint64_t _mix_bytes(uint64_t p_h, const void* p_data, size_t p_size)
{
    const uint8_t* b = (const uint8_t*)p_data;
    for (size_t i = 0; i < p_size; i++) p_h = (p_h ^ b[i]) * 0x100000001b3ull;
    return p_h;
}

uint64_t RtReferenceFeature::_scene_signature(const FrameData& p_frame) const
{
    uint64_t h = 0xcbf29ce484222325ull;
    h = _mix(h, p_frame.static_insts.version);
    if (ctx->materials) h = _mix(h, ctx->materials->version);
    h = _mix(h, p_frame.instances_scratch.size());
    for (const Instance& i : p_frame.instances_scratch) {
        h = _mix(h, ((uint64_t)i.mesh_id << 32) | i.entity_id);
        h = _mix(h, ((uint64_t)i.slot_base << 32) | i.tint);
    }
    for (const Transform& t : p_frame.transforms_scratch) h = _mix_bytes(h, &t.curr_mtx, sizeof(t.curr_mtx));
    for (const FrameData::SkinJob& j : p_frame.skin_jobs) {
        h = _mix(h, j.entity_index);
        if (j.pose) h = _mix(h, j.pose->skin_revision);
    }
    return h;
}

void RtReferenceFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !f->ray_view || !ctx->ray_tracing || !ctx->geometry || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Albedo") || g.width == 0 || g.height == 0) {
        history_valid = false;
        return;
    }
    _collect(g.epoch, false);

    RayTracingScene& rt = *ctx->ray_tracing;
    _history_fit(g);
    if (!history.image || !rt.ensure(*f, g)) return;

    const vec3 sun = f->direct_light.direction;
    const uint64_t signature = _scene_signature(*f);
    const bool moved = distance(f->camera.position, last_position) > MOVE_EPSILON || distance(f->camera.frustum_planes[4], last_planes[0]) > MOVE_EPSILON || distance(f->camera.frustum_planes[5], last_planes[1]) > MOVE_EPSILON || distance(sun, last_sun) > MOVE_EPSILON || rt.header.instance_count != last_instances || signature != last_scene;
    flags = (!history_valid || moved) ? FLAG_RESET : 0u;
    last_position = f->camera.position;
    last_planes[0] = f->camera.frustum_planes[4];
    last_planes[1] = f->camera.frustum_planes[5];
    last_sun = sun;
    last_instances = rt.header.instance_count;
    last_scene = signature;
    history_valid = true;
    frame++;

    g.import_image("RT_History", &history, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, true);
    g.add(&trace_pass);
}

}
