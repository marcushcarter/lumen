#include <core/rendering/features/lighting/sdf_reference_feature.h>
#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/material_cache.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/scene/components.h>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

void SdfReferenceFeature::_create_trace_pass()
{
    trace_pass.name = "SdfReference";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "SDF_Reference";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("SDF_Reference", ci);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("GlobalSdf", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.write_image("SDF_History", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_image("SDF_Reference", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* hist = cl.graph->image("SDF_History");
        auto* out = cl.graph->image("SDF_Reference");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* global = cl.graph->buffer("GlobalSdf");
        auto* terrain = cl.graph->buffer("Terrain");
        if (!hist || !out || !camera || !light || !geometry || !global || !sdf || !pipe.pipeline) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress sdf;
            VkDeviceAddress info;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            uint32_t history_slot;
            uint32_t out_slot;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t flags;
            uint32_t width;
            uint32_t height;
        } pc{ camera->device_address, light->device_address, global->device_address, sdf->info_address(), geometry->device_address, terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, hist->bindless_storage, out->bindless_storage, cl.dd->default_sampler.bindless_sampler, frame, flags, out->extent.width, out->extent.height };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SDF reference", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };
}

void SdfReferenceFeature::_history_fit(RenderGraph& g)
{
    if (history.image && history.extent.width == g.width && history.extent.height == g.height) return;
    if (history.image) retired.emplace_back(g.epoch, std::move(history));
    history = {};
    history_valid = false;
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = "sdf_reference_history";
    ci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = g.width;
    ci.fixed_height = g.height;
    ci.pool = ctx->dd->image_persistent_pool;
    history = ctx->dd->image_create_dedicated(ci, { g.width, g.height });
}

void SdfReferenceFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error SdfReferenceFeature::create_resources()
{
    _create_trace_pass();
    return Error::OK;
}

Error SdfReferenceFeature::create_pipelines()
{
    pipe = _compute_pipeline(L"SHADERS_SDF_SDF_REFERENCE_COMP", "sdf/sdf_reference.comp");
    return Error::OK;
}

void SdfReferenceFeature::destroy_resources()
{
    ctx->dd->pipeline_free(pipe);
    pipe = {};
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

uint64_t SdfReferenceFeature::_scene_signature(const FrameData& p_frame) const
{
    uint64_t h = 0xcbf29ce484222325ull;
    h = _mix(h, p_frame.static_insts.version);
    if (ctx->materials) h = _mix(h, ctx->materials->version);
    if (ctx->geometry) h = _mix(h, ctx->geometry->sdf.version);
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

void SdfReferenceFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !f->sdf_view || !sdf || !sdf->active || g.width == 0 || g.height == 0) {
        history_valid = false;
        return;
    }
    _collect(g.epoch, false);
    _history_fit(g);
    if (!history.image) return;

    const vec3 sun = f->direct_light.direction;
    const uint64_t signature = _scene_signature(*f);
    const bool moved = distance(f->camera.position, last_position) > MOVE_EPSILON || distance(f->camera.frustum_planes[4], last_planes[0]) > MOVE_EPSILON || distance(f->camera.frustum_planes[5], last_planes[1]) > MOVE_EPSILON || distance(sun, last_sun) > MOVE_EPSILON || signature != last_scene || f->sdf_view != last_mode;
    flags = ((!history_valid || moved) ? FLAG_RESET : 0u) | (f->sdf_view == MODE_ALBEDO ? FLAG_ALBEDO : 0u);
    last_mode = f->sdf_view;
    last_position = f->camera.position;
    last_planes[0] = f->camera.frustum_planes[4];
    last_planes[1] = f->camera.frustum_planes[5];
    last_sun = sun;
    last_scene = signature;
    history_valid = true;
    frame++;

    g.import_image("SDF_History", &history, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, true);
    g.add(&trace_pass);
}

}
