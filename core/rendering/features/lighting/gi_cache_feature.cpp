#include <core/rendering/features/lighting/gi_cache_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <cmath>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
static constexpr const char* CACHE_NAME = "GiCache";
static constexpr const char* DEBUG_NAME = "GiCache_Debug";

void GiCacheFeature::_create_passes()
{
    clear_pass.name = "GiCacheClear";
    clear_pass.category = PASS_CATEGORY_GI;
    clear_pass.never_cull = true;
    clear_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer(CACHE_NAME, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        cl.fill_buffer("GI cache clear", cache, 0, 0, BUFFER_SIZE);
    };

    resolve_pass.name = "GiCacheResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.never_cull = true;
    resolve_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer(CACHE_NAME, COMPUTE, STORAGE_RW);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress cache;
            uint32_t frame;
            float history_frames;
            uint32_t evict_frames;
        } pc{ cache.device_address, frame, HISTORY_SECONDS / frame_seconds, (uint32_t)std::ceil(EVICT_SECONDS / frame_seconds) };
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI cache resolve", CAPACITY / 64);
    };

    debug_pass.name = "GiCacheDebug";
    debug_pass.category = PASS_CATEGORY_GI;
    debug_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = DEBUG_NAME;
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image(DEBUG_NAME, ci);
        for (const char* name : { "G_Depth", "G_Normal" }) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer(CACHE_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_image(DEBUG_NAME, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    debug_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image(DEBUG_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cache;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t size[2];
            uint32_t mode;
        } pc{ camera->device_address, cache.device_address, depth->bindless_sampled, normal->bindless_sampled, out->bindless_storage, { std::min(depth->extent.width, out->extent.width), std::min(depth->extent.height, out->extent.height) }, ctx->frame->cache_view };
        cl.dd->command_bind_pipeline(cl.cmd, debug_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI cache debug", (pc.size[0] + 7) / 8, (pc.size[1] + 7) / 8);
    };
}

Error GiCacheFeature::create_resources()
{
    drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
    ci.size = BUFFER_SIZE;
    ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ci.device_local = true;
    ci.name = CACHE_NAME;
    cache = ctx->dd->buffer_create(ci);
    LUMEN_ERR_FAIL_COND_V(!cache.buffer, Error::FAILED);
    reset = true;
    _create_passes();
    return Error::OK;
}

Error GiCacheFeature::create_pipelines()
{
    resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_CACHE_RESOLVE_COMP", "lighting/gi_cache_resolve.comp");
    debug_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_CACHE_DEBUG_COMP", "lighting/gi_cache_debug.comp");
    return Error::OK;
}

void GiCacheFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &resolve_pipe, &debug_pipe }) {
        if (p->pipeline) ctx->dd->pipeline_free(*p);
        *p = {};
    }
    if (cache.buffer) ctx->dd->buffer_free(cache);
    cache = {};
}

void GiCacheFeature::build(RenderGraph& g)
{
    running = false;
    const FrameData* f = ctx->frame;
    if (!f || !f->lit || f->dev || !cache.buffer || !resolve_pipe.pipeline || !debug_pipe.pipeline) return;
    const auto now = std::chrono::steady_clock::now();
    if (frame_clock_valid) frame_seconds = std::clamp(std::chrono::duration<float>(now - frame_clock).count(), FRAME_SECONDS_MIN, FRAME_SECONDS_MAX);
    frame_clock = now;
    frame_clock_valid = true;
    frame++;
    g.import_buffer(CACHE_NAME, &cache, COMPUTE, STORAGE_RW);
    if (reset) {
        g.add(&clear_pass);
        reset = false;
    }
    running = true;
}

void GiCacheFeature::build_resolve(RenderGraph& g)
{
    if (running) g.add(&resolve_pass);
}

void GiCacheFeature::build_debug(RenderGraph& g)
{
    if (running && ctx->frame->cache_view) g.add(&debug_pass);
}

}
