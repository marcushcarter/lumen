#include <core/rendering/features/lighting/rt_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/resources/geometry_pool.h>
#include <algorithm>
#include <cstring>

namespace lumen {

static constexpr uint32_t TEMPORAL_HISTORY = 1u << 0;
static constexpr const char* ACCUM_NAMES[2] = { "GI_RtAccum", "GI_RtAccumPrev" };
static constexpr const char* GUIDE_NAMES[2] = { "GI_RtGuide", "GI_RtGuidePrev" };
static constexpr const char* FAST_NAMES[2] = { "GI_RtFast", "GI_RtFastPrev" };
static constexpr const char* RESERVOIR_NAMES[2] = { "GI_RtReservoir", "GI_RtReservoirPrev" };
static constexpr const char* FILTER_OUT[RtGiFeature::FILTER_PASSES] = { "GI_RtFinal" };
static constexpr const char* FILTER_IN[RtGiFeature::FILTER_PASSES] = { "GI_RtAccum" };
static constexpr const char* FILTER_PASS_NAMES[RtGiFeature::FILTER_PASSES] = { "RtGiFilter" };

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _quarter(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.25f;
    ci.height_scale = 0.25f;
    return ci;
}

static void _cache_access(RenderGraph::Builder& b)
{
    b.write_buffer("RtGiCache", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

void RtGiFeature::_create_passes()
{
    trace_pass.name = "RtGiTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Motion");
        _read_compute(b, "GI_RtGuidePrev");
        b.read_buffer("GI_RtReservoirPrev", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("GI_RtReservoir", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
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
        _cache_access(b);
        _write_compute(b, "GI_RtGuide");
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* res = cl.graph->buffer("GI_RtReservoir");
        auto* prev_res = cl.graph->buffer("GI_RtReservoirPrev");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* scene = cl.graph->buffer("RtScene");
        if (!depth || !normal || !motion || !guide_img || !prev_guide || !res || !prev_res || !camera || !light || !geometry || !scene) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? trace_hw_pipe : trace_sw_pipe;
        if (!pipe.pipeline) return;

        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress cache;
            VkDeviceAddress terrain;
            VkDeviceAddress reservoirs;
            VkDeviceAddress prev_reservoirs;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t guide_slot;
            uint32_t prev_guide_index;
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t flags;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.cache = cache.device_address;
        auto* terrain = cl.graph->buffer("Terrain");
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        pc.reservoirs = res->device_address;
        pc.prev_reservoirs = prev_res->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.guide_slot = guide_img->bindless_storage;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)depth->extent.width;
        pc.full_size[1] = (int32_t)depth->extent.height;
        pc.quarter_size[0] = (int32_t)guide_img->extent.width;
        pc.quarter_size[1] = (int32_t)guide_img->extent.height;

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI trace", (guide_img->extent.width + 7) / 8, (guide_img->extent.height + 7) / 8);
    };

    spatial_pass.name = "RtGiSpatial";
    spatial_pass.category = PASS_CATEGORY_GI;
    spatial_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtSample", _quarter("GI_RtSample"));
        _read_compute(b, "GI_RtGuide");
        b.read_buffer("GI_RtReservoir", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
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
        _write_compute(b, "GI_RtSample");
    };
    spatial_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_RtSample");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* res = cl.graph->buffer("GI_RtReservoir");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* scene = cl.graph->buffer("RtScene");
        if (!sample || !guide_img || !res || !camera || !light || !geometry || !scene) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? spatial_hw_pipe : spatial_sw_pipe;
        if (!pipe.pipeline) return;

        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress reservoirs;
            uint32_t guide_index;
            uint32_t out_slot;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t stride;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        auto* terrain = cl.graph->buffer("Terrain");
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        pc.reservoirs = res->device_address;
        pc.stride = guide_img->extent.width;
        pc.guide_index = guide_img->bindless_sampled;
        pc.out_slot = sample->bindless_storage;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.quarter_size[0] = (int32_t)std::min(sample->extent.width, guide_img->extent.width);
        pc.quarter_size[1] = (int32_t)std::min(sample->extent.height, guide_img->extent.height);

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI spatial", (sample->extent.width + 7) / 8, (sample->extent.height + 7) / 8);
    };

    resolve_pass.name = "RtGiCacheResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.setup = [](RenderGraph::Builder& b) { _cache_access(b); };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress cache;
            uint32_t cell_count;
        } pc{ cache.device_address, CACHE_CELLS };
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI cache resolve", (CACHE_CELLS + 63) / 64);
    };

    temporal_pass.name = "RtGiTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_RtSample", "GI_RtGuide", "GI_RtGuidePrev", "GI_RtAccumPrev", "GI_RtFastPrev", "G_Motion", "G_Depth" }) _read_compute(b, name);
        b.read_buffer("RtGiCache", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtAccum");
        _write_compute(b, "GI_RtFast");
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_RtSample");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* prev_accum = cl.graph->image("GI_RtAccumPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* depth = cl.graph->image("G_Depth");
        auto* out = cl.graph->image("GI_RtAccum");
        auto* prev_fast = cl.graph->image("GI_RtFastPrev");
        auto* fast_out = cl.graph->image("GI_RtFast");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_accum || !prev_fast || !fast_out || !motion || !depth || !out || !camera) return;

        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cache;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_accum_index;
            uint32_t motion_index;
            uint32_t depth_index;
            uint32_t prev_fast_index;
            uint32_t out_slot;
            uint32_t fast_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.camera = camera->device_address;
        pc.cache = cache.device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_accum_index = prev_accum->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.depth_index = depth->bindless_sampled;
        pc.prev_fast_index = prev_fast->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.fast_slot = fast_out->bindless_storage;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.quarter_size[0] = (int32_t)out->extent.width;
        pc.quarter_size[1] = (int32_t)out->extent.height;

        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI temporal", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
        written = true;
    };

    for (uint32_t i = 0; i < FILTER_PASSES; i++) {
        filter_pass[i].name = FILTER_PASS_NAMES[i];
        filter_pass[i].category = PASS_CATEGORY_GI;
        filter_pass[i].setup = [i](RenderGraph::Builder& b) {
            b.create_image(FILTER_OUT[i], _quarter(FILTER_OUT[i]));
            _read_compute(b, FILTER_IN[i]);
            _read_compute(b, "GI_RtGuide");
            b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
            _write_compute(b, FILTER_OUT[i]);
        };
        filter_pass[i].execute = [this, i](RenderGraph::CommandList& cl) {
            auto* in = cl.graph->image(FILTER_IN[i]);
            auto* guide_img = cl.graph->image("GI_RtGuide");
            auto* out = cl.graph->image(FILTER_OUT[i]);
            auto* camera = cl.graph->buffer("Camera");
            if (!in || !guide_img || !out || !camera) return;
            struct Push {
                VkDeviceAddress camera;
                uint32_t in_index;
                uint32_t guide_index;
                uint32_t out_slot;
                int32_t radius;
                int32_t quarter_size[2];
                int32_t full_size[2];
            } pc{ camera->device_address, in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, FILTER_RADIUS, { (int32_t)out->extent.width, (int32_t)out->extent.height }, { (int32_t)cl.graph->width, (int32_t)cl.graph->height } };
            cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("RT GI filter", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
        };
    }
}

bool RtGiFeature::_create_cache()
{
    const VkDeviceSize header = 256;
    const VkDeviceSize faces = (VkDeviceSize)CACHE_CELLS * 6 * 16;
    const VkDeviceSize keys = (VkDeviceSize)CACHE_CELLS * 4;
    const VkDeviceSize faces_at = header;
    const VkDeviceSize keys_at = faces_at + faces;
    const VkDeviceSize accum_at = keys_at + keys;
    const VkDeviceSize accum_keys_at = accum_at + faces;
    const VkDeviceSize total = accum_keys_at + keys;
    cache = ctx->dd->buffer_create({ .size = total, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "rt_gi_cache" });
    if (!cache.buffer) return false;
    std::vector<uint8_t> init((size_t)total, 0);
    const VkDeviceAddress base = cache.device_address;
    const VkDeviceAddress addresses[4] = { base + faces_at, base + keys_at, base + accum_at, base + accum_keys_at };
    std::memcpy(init.data(), addresses, sizeof(addresses));
    const drivers::DeviceDriverVulkan::BufferUpload upload{ &cache, init.data(), total, 0 };
    return ctx->dd->buffer_upload_batch(&upload, 1) == Error::OK;
}

void RtGiFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 3) / 4;
    const uint32_t h = (g.height + 3) / 4;
    if (accum[0].image && accum[0].extent.width == w && accum[0].extent.height == h && reservoirs[0].buffer && reservoirs[1].buffer) return;
    for (uint32_t i = 0; i < 2; i++) {
        if (reservoirs[i].buffer) retired_buffers.emplace_back(g.epoch, reservoirs[i]);
        reservoirs[i] = ctx->dd->buffer_create({ .size = (VkDeviceSize)w * h * RESERVOIR_SIZE, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = true, .name = "rt_gi_reservoirs" });
    }
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &accum[i], &guide[i], &fast[i] }) {
            if (img->image) retired.emplace_back(g.epoch, std::move(*img));
            *img = {};
        }
    }
    written = valid = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &accum[i], &guide[i], &fast[i] }) {
            drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
            ci.name = img == &accum[i] ? "rt_gi_accum" : (img == &fast[i] ? "rt_gi_fast" : "rt_gi_guide");
            ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
            ci.fixed_width = w;
            ci.fixed_height = h;
            ci.pool = ctx->dd->image_persistent_pool;
            *img = ctx->dd->image_create_dedicated(ci, { w, h });
        }
    }
}

void RtGiFeature::_collect(uint64_t p_epoch, bool p_all)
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
    for (size_t i = 0; i < retired_buffers.size();) {
        if (p_all || p_epoch >= retired_buffers[i].first + ctx->graph->frame_count) {
            ctx->dd->buffer_free(retired_buffers[i].second);
            retired_buffers[i] = retired_buffers.back();
            retired_buffers.pop_back();
        } else {
            ++i;
        }
    }
}

Error RtGiFeature::create_resources()
{
    _create_passes();
    if (!_create_cache()) return Error::FAILED;
    return Error::OK;
}

Error RtGiFeature::create_pipelines()
{
    trace_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_SW_COMP", "raytracing/rt_gi_trace_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) trace_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_HW_COMP", "raytracing/rt_gi_trace_hw.comp");
    spatial_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SPATIAL_SW_COMP", "raytracing/rt_gi_spatial_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) spatial_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SPATIAL_HW_COMP", "raytracing/rt_gi_spatial_hw.comp");
    resolve_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_CACHE_RESOLVE_COMP", "raytracing/rt_gi_cache_resolve.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TEMPORAL_COMP", "raytracing/rt_gi_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_FILTER_COMP", "raytracing/rt_gi_filter.comp");
    return Error::OK;
}

void RtGiFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &trace_sw_pipe, &trace_hw_pipe, &spatial_sw_pipe, &spatial_hw_pipe, &resolve_pipe, &temporal_pipe, &filter_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &accum[i], &guide[i], &fast[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    ctx->dd->buffer_free(cache);
    for (drivers::DeviceDriverVulkan::Buffer& b : reservoirs) {
        if (b.buffer) ctx->dd->buffer_free(b);
        b = {};
    }
    written = valid = false;
}

void RtGiFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !ctx->ray_tracing || !ctx->geometry || !cache.buffer || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || g.width == 0 || g.height == 0) {
        written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!accum[0].image || !guide[0].image || !fast[0].image || !reservoirs[0].buffer || !reservoirs[1].buffer || !ctx->ray_tracing->ensure(*f, g)) {
        written = false;
        return;
    }

    valid = written;
    written = false;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(ACCUM_NAMES[i], &accum[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(FAST_NAMES[i], &fast[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_buffer(RESERVOIR_NAMES[i], &reservoirs[slot], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
    g.import_buffer("RtGiCache", &cache, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    g.add(&trace_pass);
    g.add(&resolve_pass);
    g.add(&spatial_pass);
    g.add(&temporal_pass);
    for (RenderGraph::Pass& p : filter_pass) g.add(&p);
}

}
