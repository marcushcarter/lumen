#include <core/rendering/features/lighting/surfel_feature.h>
#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <cstring>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
static constexpr VkPipelineStageFlags2 COMPUTE_INDIRECT = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
static constexpr VkAccessFlags2 STORAGE_RW_INDIRECT = STORAGE_RW | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
static constexpr const char* SHADOW_IMAGES[] = { "SunCascade0", "SunCascade1", "PlayerShadow", "SunHeightfield0", "SunHeightfield1", "SunHeightfieldOld0", "SunHeightfieldOld1" };
static constexpr uint32_t ENTRY_CAPACITY = 131072;
static constexpr VkDeviceSize ALIGN = 256;

static constexpr uint32_t GI_FLAG_HISTORY = 1u << 0;
static constexpr uint32_t GI_FLAG_SHORT_ONLY = 1u << 2;

struct TracePush {
    VkDeviceAddress camera;
    VkDeviceAddress light;
    VkDeviceAddress sdf;
    VkDeviceAddress info;
    VkDeviceAddress geometry;
    VkDeviceAddress terrain;
    VkDeviceAddress heightfield;
    VkDeviceAddress receivers;
    VkDeviceAddress surfels;
    uint32_t sampler_index;
    uint32_t frame;
    uint32_t player_shadow_index;
    uint32_t shadow_sampler_index;
    uint32_t cascade_index[2];
    uint32_t point_sampler_index;
    uint32_t guide_index;
    uint32_t irradiance_index;
    uint32_t depth_index;
    uint32_t normal_index;
    uint32_t out_slot;
    uint32_t surface_index;
};
static_assert(sizeof(TracePush) == 128 && sizeof(TracePush) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);

static drivers::DeviceDriverVulkan::ImageCreateInfo _half(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.5f;
    ci.height_scale = 0.5f;
    return ci;
}

static void _trace_reads(RenderGraph::Builder& b)
{
    b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("GlobalSdf", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    GlobalSdfFeature::read_levels(b);
    for (const char* name : SHADOW_IMAGES) {
        if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (const char* name : { "SunHeightfieldInfo", "SunReceivers" }) {
        if (b.graph->buffer_resource(name)) b.read_buffer(name, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }
    if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
        b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }
    b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

static uint32_t _groups(uint32_t p_count, uint32_t p_size)
{
    return (p_count + p_size - 1) / p_size;
}

static uint32_t _entry_hash(uint32_t p_entity, uint32_t p_mesh)
{
    return (p_entity * 0x9E3779B1u) ^ (p_mesh * 0x85EBCA77u);
}

static void _read_image(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void SurfelFeature::_create_passes()
{
    init_pass.name = "SurfelInit";
    init_pass.category = PASS_CATEGORY_GI;
    init_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
    };
    init_pass.execute = [this](RenderGraph::CommandList& cl) {
        VkDeviceAddress header = _header_address();
        cl.dd->command_bind_pipeline(cl.cmd, init_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(header), &header);
        cl.dispatch("Surfel init", _groups(CAPACITY, 64));
        initialized = true;
    };

    clear_pass.name = "SurfelClear";
    clear_pass.category = PASS_CATEGORY_GI;
    clear_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("Surfels", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        cl.fill_buffer("Surfel grid clear", data, 0, offsets.cell_count, (VkDeviceSize)CELLS * sizeof(uint32_t));
    };

    begin_pass.name = "SurfelBegin";
    begin_pass.category = PASS_CATEGORY_GI;
    begin_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
    };
    begin_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress surfels;
            VkDeviceAddress args;
        } pc{ _header_address(), data.device_address + offsets.args };
        cl.dd->command_bind_pipeline(cl.cmd, begin_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel begin", 1);
    };

    transform_pass.name = "SurfelTransform";
    transform_pass.category = PASS_CATEGORY_GI;
    transform_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Transforms", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("Surfels", COMPUTE_INDIRECT, STORAGE_RW_INDIRECT);
    };
    transform_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        if (!camera || !instances || !transforms) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress instances;
            VkDeviceAddress transforms;
            VkDeviceAddress surfels;
        } pc{ camera->device_address, instances->device_address, transforms->device_address, _header_address() };
        cl.dd->command_bind_pipeline(cl.cmd, transform_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("Surfel transform", data, offsets.args);
    };

    auto header_pass = [this](RenderGraph::Pass& p_pass, const char* p_name, const drivers::DeviceDriverVulkan::Pipeline* p_pipe, uint32_t p_groups) {
        p_pass.name = p_name;
        p_pass.category = PASS_CATEGORY_GI;
        p_pass.setup = [p_groups](RenderGraph::Builder& b) {
            b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            if (p_groups == 0) b.write_buffer("Surfels", COMPUTE_INDIRECT, STORAGE_RW_INDIRECT);
            else b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
        };
        p_pass.execute = [this, p_name, p_pipe, p_groups](RenderGraph::CommandList& cl) {
            VkDeviceAddress header = _header_address();
            cl.dd->command_bind_pipeline(cl.cmd, *p_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(header), &header);
            if (p_groups == 0) cl.dispatch_indirect(p_name, data, offsets.args);
            else cl.dispatch(p_name, p_groups);
        };
    };
    header_pass(scan_pass, "SurfelScan", &scan_pipe, SCAN_BLOCKS);
    header_pass(scan_blocks_pass, "SurfelScanBlocks", &scan_blocks_pipe, 1);
    header_pass(insert_pass, "SurfelInsert", &insert_pipe, 0);
    header_pass(integrate_pass, "SurfelIntegrate", &integrate_pipe, 0);

    spawn_pass.name = "SurfelSpawn";
    spawn_pass.category = PASS_CATEGORY_GI;
    spawn_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "G_Visibility", "G_Depth", "G_Normal" }) _read_image(b, name);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Transforms", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("ClusterRefs", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
    };
    spawn_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* vis = cl.graph->image("G_Visibility");
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* camera = cl.graph->buffer("Camera");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        auto* refs = cl.graph->buffer("ClusterRefs");
        if (!vis || !depth || !normal || !camera || !geometry || !instances || !transforms || !refs) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress geometry;
            VkDeviceAddress instances;
            VkDeviceAddress transforms;
            VkDeviceAddress cluster_refs;
            VkDeviceAddress surfels;
            uint32_t vis_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t width;
            uint32_t height;
            uint32_t frame;
            uint32_t surface_index;
        } pc{ camera->device_address, geometry->device_address, instances->device_address, transforms->device_address, refs->device_address, _header_address(), vis->bindless_sampled, depth->bindless_sampled, normal->bindless_sampled, depth->extent.width, depth->extent.height, frame, UINT32_MAX };
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, spawn_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel spawn", (_groups(pc.width, SPAWN_TILE) + 1) / 2, _groups(pc.height, SPAWN_TILE));
    };

    visibility_pass.name = "SurfelVisibility";
    visibility_pass.category = PASS_CATEGORY_GI;
    visibility_pass.setup = [](RenderGraph::Builder& b) {
        _trace_reads(b);
        b.write_buffer("Surfels", COMPUTE_INDIRECT, STORAGE_RW_INDIRECT);
    };
    auto fill_trace = [this](RenderGraph::CommandList& cl, TracePush& pc) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* global = cl.graph->buffer("GlobalSdf");
        auto* terrain = cl.graph->buffer("Terrain");
        if (!camera || !light || !geometry || !global || !sdf) return false;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.sdf = global->device_address;
        pc.info = sdf->info_address();
        pc.geometry = geometry->device_address;
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        if (auto* info = cl.graph->buffer("SunHeightfieldInfo")) pc.heightfield = info->device_address;
        if (auto* receivers = cl.graph->buffer("SunReceivers")) pc.receivers = receivers->device_address;
        pc.surfels = _header_address();
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.player_shadow_index = UINT32_MAX;
        if (auto* player = cl.graph->image("PlayerShadow")) pc.player_shadow_index = player->bindless_sampled;
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        for (uint32_t c = 0; c < 2; c++) {
            auto* cascade = cl.graph->image(SHADOW_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.point_sampler_index = point_sampler.bindless_sampler;
        pc.guide_index = UINT32_MAX;
        pc.irradiance_index = UINT32_MAX;
        pc.depth_index = UINT32_MAX;
        pc.normal_index = UINT32_MAX;
        pc.out_slot = UINT32_MAX;
        pc.surface_index = UINT32_MAX;
        return true;
    };
    visibility_pass.execute = [this, fill_trace](RenderGraph::CommandList& cl) {
        TracePush pc{};
        if (!fill_trace(cl, pc)) return;
        cl.dd->command_bind_pipeline(cl.cmd, visibility_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("Surfel visibility", data, offsets.args);
    };

    resolve_pass.name = "SurfelResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "Surfel_Irradiance";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.width_scale = 0.125f;
        ci.height_scale = 0.125f;
        b.create_image("Surfel_Irradiance", ci);
        _read_image(b, "G_Depth");
        _read_image(b, "G_Normal");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_image("Surfel_Irradiance", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image("Surfel_Irradiance");
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            int32_t full_size[2];
            int32_t out_size[2];
        } pc{ camera->device_address, _header_address(), depth->bindless_sampled, normal->bindless_sampled, out->bindless_storage, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { (int32_t)out->extent.width, (int32_t)out->extent.height } };
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel resolve", _groups(out->extent.width, 8), _groups(out->extent.height, 8));
    };

    debug_pass.name = "SurfelDebug";
    debug_pass.category = PASS_CATEGORY_GI;
    debug_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "Surfel_Debug";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("Surfel_Debug", ci);
        _read_image(b, "G_Depth");
        _read_image(b, "G_Normal");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("SurfelHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_image("Surfel_Debug", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    debug_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image("Surfel_Debug");
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t width;
            uint32_t height;
            uint32_t mode;
        } pc{ camera->device_address, _header_address(), depth->bindless_sampled, normal->bindless_sampled, out->bindless_storage, std::min(out->extent.width, depth->extent.width), std::min(out->extent.height, depth->extent.height), view };
        cl.dd->command_bind_pipeline(cl.cmd, debug_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel debug", _groups(pc.width, 8), _groups(pc.height, 8));
    };
    pixel_trace_pass.name = "PixelGiTrace";
    pixel_trace_pass.category = PASS_CATEGORY_GI;
    pixel_trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_Sample", _half("GI_Sample"));
        for (const char* name : { "SS_Guide", "G_Depth", "G_Normal", "Surfel_Irradiance" }) _read_image(b, name);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        _trace_reads(b);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
        b.write_image("GI_Sample", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    pixel_trace_pass.execute = [this, fill_trace](RenderGraph::CommandList& cl) {
        auto* guide = cl.graph->image("SS_Guide");
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* irradiance = cl.graph->image("Surfel_Irradiance");
        auto* out = cl.graph->image("GI_Sample");
        if (!guide || !depth || !normal || !irradiance || !out) return;
        TracePush pc{};
        if (!fill_trace(cl, pc)) return;
        pc.guide_index = guide->bindless_sampled;
        pc.irradiance_index = irradiance->bindless_sampled;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        cl.dd->command_bind_pipeline(cl.cmd, pixel_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI trace", _groups(guide->extent.width, 8), _groups(guide->extent.height, 8));
    };

    pixel_temporal_pass.name = "PixelGiTemporal";
    pixel_temporal_pass.category = PASS_CATEGORY_GI;
    pixel_temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_Sample", "SS_Guide", "SS_GuidePrev", "GI_HistoryPrev", "G_Motion" }) _read_image(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_image("GI_History", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    pixel_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_Sample");
        auto* guide = cl.graph->image("SS_Guide");
        auto* prev_guide = cl.graph->image("SS_GuidePrev");
        auto* prev_history = cl.graph->image("GI_HistoryPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image("GI_History");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide || !prev_guide || !prev_history || !motion || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t history_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, sample->bindless_sampled, guide->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, (gi_valid && ctx->frame->hiz_history_valid) ? GI_FLAG_HISTORY : 0u, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min({ sample->extent.width, guide->extent.width, out->extent.width }), (int32_t)std::min({ sample->extent.height, guide->extent.height, out->extent.height }) } };
        cl.dd->command_bind_pipeline(cl.cmd, pixel_temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI temporal", _groups(pc.half_size[0], 8), _groups(pc.half_size[1], 8));
        gi_written = true;
    };

    static constexpr const char* FILTER_IN[3] = { "GI_History", "GI_Filter", "GI_Filter2" };
    static constexpr const char* FILTER_OUT[3] = { "GI_Filter", "GI_Filter2", "GI_Final" };
    static constexpr const char* FILTER_NAMES[3] = { "PixelGiFilter0", "PixelGiFilter1", "PixelGiFilter2" };
    for (uint32_t i = 0; i < 3; i++) {
        RenderGraph::Pass& pass = pixel_filter_pass[i];
        pass.name = FILTER_NAMES[i];
        pass.category = PASS_CATEGORY_GI;
        pass.setup = [i](RenderGraph::Builder& b) {
            b.create_image(FILTER_OUT[i], _half(FILTER_OUT[i]));
            _read_image(b, FILTER_IN[i]);
            _read_image(b, "SS_Guide");
            b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.write_image(FILTER_OUT[i], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        };
        pass.execute = [this, i](RenderGraph::CommandList& cl) {
            auto* in = cl.graph->image(FILTER_IN[i]);
            auto* guide = cl.graph->image("SS_Guide");
            auto* out = cl.graph->image(FILTER_OUT[i]);
            auto* camera = cl.graph->buffer("Camera");
            if (!in || !guide || !out || !camera) return;
            struct Push {
                VkDeviceAddress camera;
                uint32_t history_index;
                uint32_t guide_index;
                uint32_t out_slot;
                uint32_t flags;
                uint32_t step;
                int32_t full_size[2];
                int32_t half_size[2];
            } pc{ camera->device_address, in->bindless_sampled, guide->bindless_sampled, out->bindless_storage, i == 2 ? GI_FLAG_SHORT_ONLY : 0u, 1u << i, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min({ in->extent.width, guide->extent.width, out->extent.width }), (int32_t)std::min({ in->extent.height, guide->extent.height, out->extent.height }) } };
            cl.dd->command_bind_pipeline(cl.cmd, pixel_filter_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(FILTER_NAMES[i], _groups(pc.half_size[0], 8), _groups(pc.half_size[1], 8));
        };
    }

    pixel_stabilize_pass.name = "PixelGiStabilize";
    pixel_stabilize_pass.category = PASS_CATEGORY_GI;
    pixel_stabilize_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_Final", "SS_Guide", "SS_GuidePrev", "GI_StablePrev", "G_Motion" }) _read_image(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_image("GI_Stable", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    pixel_stabilize_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* current = cl.graph->image("GI_Final");
        auto* guide = cl.graph->image("SS_Guide");
        auto* prev_guide = cl.graph->image("SS_GuidePrev");
        auto* prev = cl.graph->image("GI_StablePrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image("GI_Stable");
        auto* camera = cl.graph->buffer("Camera");
        if (!current || !guide || !prev_guide || !prev || !motion || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t current_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_index;
            uint32_t motion_index;
            uint32_t out_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, current->bindless_sampled, guide->bindless_sampled, prev_guide->bindless_sampled, prev->bindless_sampled, motion->bindless_sampled, out->bindless_storage, (gi_valid && ctx->frame->hiz_history_valid) ? GI_FLAG_HISTORY : 0u, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min({ current->extent.width, guide->extent.width, out->extent.width }), (int32_t)std::min({ current->extent.height, guide->extent.height, out->extent.height }) } };
        cl.dd->command_bind_pipeline(cl.cmd, pixel_stabilize_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI stabilize", _groups(pc.half_size[0], 8), _groups(pc.half_size[1], 8));
    };
}

void SurfelFeature::_gi_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    if (gi_history[0].image && gi_history[0].extent.width == w && gi_history[0].extent.height == h) return;
    for (drivers::DeviceDriverVulkan::Image* p : { &gi_history[0], &gi_history[1], &gi_stable[0], &gi_stable[1] }) {
        drivers::DeviceDriverVulkan::Image& img = *p;
        if (img.image) retired.emplace_back(g.epoch, std::move(img));
        img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "gi_history";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = w;
        ci.fixed_height = h;
        ci.pool = ctx->dd->image_persistent_pool;
        img = ctx->dd->image_create_dedicated(ci, { w, h });
    }
    gi_written = gi_valid = false;
}

void SurfelFeature::_collect(uint64_t p_epoch, bool p_all)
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

void SurfelFeature::build_pixel(RenderGraph& g)
{
    if (!enabled || !active || !screen_space || !screen_space->active || !g.image_resource("SS_Guide") || !g.image_resource("SS_GuidePrev") || !g.image_resource("G_Motion") || !g.image_resource("Surfel_Irradiance") || !pixel_trace_pipe.pipeline || !pixel_temporal_pipe.pipeline || !pixel_filter_pipe.pipeline) {
        gi_written = false;
        return;
    }
    _collect(g.epoch, false);
    _gi_histories_fit(g);
    if (!gi_history[0].image || !gi_history[1].image || !gi_stable[0].image || !gi_stable[1].image || !pixel_stabilize_pipe.pipeline) {
        gi_written = false;
        return;
    }
    gi_valid = gi_written && screen_space->guide_valid;
    gi_written = false;
    gi_parity ^= 1u;
    static constexpr const char* HISTORY_NAMES[2] = { "GI_History", "GI_HistoryPrev" };
    static constexpr const char* STABLE_NAMES[2] = { "GI_Stable", "GI_StablePrev" };
    for (uint32_t i = 0; i < 2; i++) {
        g.import_image(HISTORY_NAMES[i], &gi_history[gi_parity ^ i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(STABLE_NAMES[i], &gi_stable[gi_parity ^ i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.add(&pixel_trace_pass);
    g.add(&pixel_temporal_pass);
    g.add(&pixel_filter_pass[0]);
    g.add(&pixel_filter_pass[1]);
    g.add(&pixel_filter_pass[2]);
    g.add(&pixel_stabilize_pass);
}

void SurfelFeature::_build_entries()
{
    const FrameData& f = *ctx->frame;
    const uint32_t base = (uint32_t)f.static_insts.instances.size();
    const uint32_t count = std::min(f.instance_count, ENTRY_CAPACITY / 2);
    uint32_t size = 64;
    while (size < count * 2) size <<= 1;
    entry_capacity = size;
    entries.assign(size, uvec4(ENTRY_EMPTY, ENTRY_EMPTY, ENTRY_EMPTY, 0u));
    const uint32_t mask = size - 1;
    for (uint32_t i = 0; i < count; i++) {
        const Instance& inst = i < base ? f.static_insts.instances[i] : f.instances_scratch[i - base];
        uint32_t h = _entry_hash(inst.entity_id, inst.mesh_id) & mask;
        while (entries[h].x != ENTRY_EMPTY && !(entries[h].x == inst.entity_id && entries[h].y == inst.mesh_id)) h = (h + 1) & mask;
        if (entries[h].x == ENTRY_EMPTY) entries[h] = uvec4(inst.entity_id, inst.mesh_id, i, 0u);
    }
}

Error SurfelFeature::create_resources()
{
    VkDeviceSize at = 0;
    auto take = [&](VkDeviceSize p_size) {
        const VkDeviceSize o = at;
        at = (at + p_size + ALIGN - 1) / ALIGN * ALIGN;
        return o;
    };
    offsets.counters = take(48);
    offsets.args = take(32);
    offsets.free_list = take((VkDeviceSize)CAPACITY * 4);
    offsets.surfels = take((VkDeviceSize)CAPACITY * 32);
    offsets.world = take((VkDeviceSize)CAPACITY * 24);
    offsets.light = take((VkDeviceSize)CAPACITY * 32);
    offsets.meta = take((VkDeviceSize)CAPACITY * 8);
    offsets.accum = take((VkDeviceSize)CAPACITY * 16);
    offsets.alive[0] = take((VkDeviceSize)CAPACITY * 4);
    offsets.alive[1] = take((VkDeviceSize)CAPACITY * 4);
    offsets.vis = take((VkDeviceSize)CAPACITY * VIS_BINS * 8);
    offsets.cell_count = take((VkDeviceSize)CELLS * 4);
    offsets.cell_offset = take((VkDeviceSize)(CELLS + 1) * 4);
    offsets.block_offset = take((VkDeviceSize)(SCAN_BLOCKS + 1) * 4);
    offsets.cell_items = take((VkDeviceSize)ITEM_CAPACITY * 4);
    offsets.total = at;
    data = ctx->dd->buffer_create({ .size = offsets.total, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "surfels" });
    LUMEN_ERR_FAIL_COND_V(!data.buffer, Error::FAILED);
    const uint32_t frames = std::max(ctx->graph->frame_count, 1u);
    for (uint32_t i = 0; i < frames; i++) {
        headers.push_back(ctx->dd->buffer_create({ .size = ENTRY_OFFSET + (VkDeviceSize)ENTRY_CAPACITY * sizeof(uvec4), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "surfel_header" }));
        LUMEN_ERR_FAIL_COND_V(!headers.back().mapped, Error::FAILED);
    }
    drivers::DeviceDriverVulkan::SamplerCreateInfo shadow_ci{};
    shadow_ci.filter = VK_FILTER_LINEAR;
    shadow_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    shadow_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    shadow_ci.compare = true;
    shadow_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    shadow_ci.name = "surfel_shadow";
    shadow_sampler = ctx->dd->sampler_create(shadow_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    drivers::DeviceDriverVulkan::SamplerCreateInfo point_ci{};
    point_ci.filter = VK_FILTER_NEAREST;
    point_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    point_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    point_ci.name = "surfel_point";
    point_sampler = ctx->dd->sampler_create(point_ci);
    LUMEN_ERR_FAIL_COND_V(!point_sampler.sampler, Error::FAILED);
    initialized = false;
    _create_passes();
    return Error::OK;
}

Error SurfelFeature::create_pipelines()
{
    init_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_INIT_COMP", "lighting/surfel_init.comp");
    begin_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_BEGIN_COMP", "lighting/surfel_begin.comp");
    transform_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_TRANSFORM_COMP", "lighting/surfel_transform.comp");
    scan_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SCAN_COMP", "lighting/surfel_scan.comp");
    scan_blocks_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SCAN_BLOCKS_COMP", "lighting/surfel_scan_blocks.comp");
    insert_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_INSERT_COMP", "lighting/surfel_insert.comp");
    spawn_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SPAWN_COMP", "lighting/surfel_spawn.comp");
    visibility_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_VISIBILITY_COMP", "lighting/surfel_visibility.comp");
    integrate_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_INTEGRATE_COMP", "lighting/surfel_integrate.comp");
    resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_RESOLVE_COMP", "lighting/surfel_resolve.comp");
    debug_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_DEBUG_COMP", "lighting/surfel_debug.comp");
    pixel_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PIXEL_GI_TRACE_COMP", "lighting/pixel_gi_trace.comp");
    pixel_temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_TEMPORAL_COMP", "lighting/ss_temporal.comp");
    pixel_filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_FILTER_COMP", "lighting/ss_filter.comp");
    pixel_stabilize_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PIXEL_GI_STABILIZE_COMP", "lighting/pixel_gi_stabilize.comp");
    return Error::OK;
}

void SurfelFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &init_pipe, &begin_pipe, &transform_pipe, &scan_pipe, &scan_blocks_pipe, &insert_pipe, &spawn_pipe, &visibility_pipe, &integrate_pipe, &resolve_pipe, &debug_pipe, &pixel_trace_pipe, &pixel_temporal_pipe, &pixel_filter_pipe, &pixel_stabilize_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(shadow_sampler);
    ctx->dd->sampler_free(point_sampler);
    shadow_sampler = {};
    point_sampler = {};
    if (data.buffer) ctx->dd->buffer_free(data);
    data = {};
    for (drivers::DeviceDriverVulkan::Buffer& b : headers) ctx->dd->buffer_free(b);
    headers.clear();
    _collect(0, true);
    for (drivers::DeviceDriverVulkan::Image* p : { &gi_history[0], &gi_history[1], &gi_stable[0], &gi_stable[1] }) {
        drivers::DeviceDriverVulkan::Image& img = *p;
        if (img.image) ctx->dd->image_free(img);
        img = {};
    }
    gi_written = gi_valid = active = false;
    initialized = false;
}

void SurfelFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !sdf || !sdf->active || !data.buffer || headers.empty() || g.width == 0 || g.height == 0) return;
    if (!g.image_resource("G_Visibility") || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.buffer_resource("ClusterRefs")) return;
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &init_pipe, &begin_pipe, &transform_pipe, &scan_pipe, &scan_blocks_pipe, &insert_pipe, &spawn_pipe, &visibility_pipe, &integrate_pipe, &resolve_pipe, &debug_pipe }) {
        if (!p->pipeline) return;
    }

    slot = g.current_frame % (uint32_t)headers.size();
    frame++;
    view = f->surfel_view;
    _build_entries();

    const VkDeviceAddress base = data.device_address;
    HeaderGpu h{};
    h.counters = base + offsets.counters;
    h.free_list = base + offsets.free_list;
    h.surfels = base + offsets.surfels;
    h.world = base + offsets.world;
    h.light = base + offsets.light;
    h.meta = base + offsets.meta;
    h.accum = base + offsets.accum;
    h.alive = base + offsets.alive[frame & 1u];
    h.alive_prev = base + offsets.alive[(frame + 1u) & 1u];
    h.cell_count = base + offsets.cell_count;
    h.cell_offset = base + offsets.cell_offset;
    h.block_offset = base + offsets.block_offset;
    h.cell_items = base + offsets.cell_items;
    h.vis = base + offsets.vis;
    h.entries = headers[slot].device_address + ENTRY_OFFSET;
    const vec3 cam = vec3(f->camera.position);
    for (uint32_t c = 0; c < CASCADES; c++) {
        const float cell = BASE_CELL * (float)(1u << c);
        h.cascade[c] = vec4(floor(cam / cell) * cell - cell * (float)(GRID / 2), cell);
    }
    h.entry_mask = entry_capacity - 1;
    h.frame = frame;
    h.capacity = CAPACITY;
    h.item_capacity = ITEM_CAPACITY;
    h.static_instances = (uint32_t)f->static_insts.instances.size();
    h.radius_scale = 2.0f * f->camera.tan_half_fov_y / (float)g.height * RADIUS_PIXELS;
    h.radius_min = RADIUS_MIN;
    h.radius_max = RADIUS_MAX;
    h.stale_frames = STALE_FRAMES;
    std::memcpy(headers[slot].mapped, &h, sizeof(h));
    std::memcpy((uint8_t*)headers[slot].mapped + ENTRY_OFFSET, entries.data(), entries.size() * sizeof(uvec4));

    g.import_buffer("Surfels", &data, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT, true);
    g.import_buffer("SurfelHeader", &headers[slot], COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (!initialized) g.add(&init_pass);
    g.add(&clear_pass);
    g.add(&begin_pass);
    g.add(&transform_pass);
    g.add(&scan_pass);
    g.add(&scan_blocks_pass);
    g.add(&insert_pass);
    g.add(&spawn_pass);
    g.add(&visibility_pass);
    g.add(&integrate_pass);
    g.add(&resolve_pass);
    if (view != 0) g.add(&debug_pass);
    active = true;
}

}
