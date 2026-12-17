#include <core/rendering/features/lighting/radiance_cache_feature.h>
#include <core/rendering/features/lighting/gi_common.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

static constexpr VkAccessFlags2 CACHE_ACCESS = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

void RadianceCacheFeature::write(RenderGraph::Builder& b)
{
    if (b.graph->buffer_resource(CACHE_NAME)) b.write_buffer(CACHE_NAME, GI_COMPUTE, CACHE_ACCESS);
}

VkDeviceAddress RadianceCacheFeature::address(RenderGraph::CommandList& cl)
{
    auto* buffer = cl.graph->buffer(CACHE_NAME);
    return buffer ? buffer->device_address : 0;
}

Error RadianceCacheFeature::create_resources()
{
    resolve_pass.name = "RadianceCacheResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.never_cull = true;
    resolve_pass.setup = [this](RenderGraph::Builder& b) {
        if (clear) b.write_buffer(CACHE_NAME, VK_PIPELINE_STAGE_2_TRANSFER_BIT | GI_COMPUTE, CACHE_ACCESS | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        else b.write_buffer(CACHE_NAME, GI_COMPUTE, CACHE_ACCESS);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* buffer = cl.graph->buffer(CACHE_NAME);
        if (!buffer) return;
        if (clear) {
            cl.fill_buffer("Radiance cache clear", *buffer, 0u);
            VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
            mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            mb.dstStageMask = GI_COMPUTE;
            mb.dstAccessMask = CACHE_ACCESS;
            VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            dep.memoryBarrierCount = 1;
            dep.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(cl.cmd, &dep);
            clear = false;
            return;
        }
        struct Push {
            VkDeviceAddress cache;
            float boost;
        } pc{ buffer->device_address, boost };
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Radiance cache resolve", CAPACITY / RESOLVE_GROUP);
    };

    update_pass.name = "RadianceCacheUpdate";
    update_pass.category = PASS_CATEGORY_GI;
    update_pass.never_cull = true;
    update_pass.setup = [](RenderGraph::Builder& b) {
        gi_read(b, "G_Depth");
        gi_read(b, "G_Normal");
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        SunShadowFeature::read(b);
        SdfFeature::read(b);
        if (b.graph->buffer_resource(SdfFeature::MATERIALS_NAME)) b.read_buffer(SdfFeature::MATERIALS_NAME, GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("TerrainHeights", GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        write(b);
    };
    update_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* buffer = cl.graph->buffer(CACHE_NAME);
        if (!depth || !normal || !camera || !light || !buffer) return;
        auto* materials = cl.graph->buffer(SdfFeature::MATERIALS_NAME);
        auto* terrain = cl.graph->buffer("TerrainHeights") ? cl.graph->buffer("Terrain") : nullptr;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress shadows;
            VkDeviceAddress clipmap;
            VkDeviceAddress materials;
            VkDeviceAddress terrain;
            VkDeviceAddress cache;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t blocks_x;
        } pc{ camera->device_address, light->device_address, SunShadowFeature::address(cl), SdfFeature::address(cl), materials ? materials->device_address : 0, terrain ? terrain->device_address : 0, buffer->device_address, depth->bindless_sampled, normal->bindless_sampled, frame, cl.graph->width, cl.graph->height, (cl.graph->width + UPDATE_BLOCK - 1) / UPDATE_BLOCK };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        const uint32_t blocks_x = (pc.blocks_x + 1) / 2;
        const uint32_t blocks_y = (cl.graph->height + UPDATE_BLOCK - 1) / UPDATE_BLOCK;
        cl.dd->command_bind_pipeline(cl.cmd, update_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Radiance cache update", gi_groups(blocks_x), gi_groups(blocks_y));
    };
    return Error::OK;
}

Error RadianceCacheFeature::create_pipelines()
{
    resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_RESOLVE_COMP", "lighting/radiance_cache_resolve.comp");
    update_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_UPDATE_COMP", "lighting/radiance_cache_update.comp");
    return Error::OK;
}

void RadianceCacheFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &resolve_pipe, &update_pipe }) {
        if (p->pipeline) ctx->dd->pipeline_free(*p);
        *p = {};
    }
    if (cache.buffer) ctx->dd->buffer_free(cache);
    cache = {};
    clear = true;
    active = false;
    last_light = -1.0f;
}

void RadianceCacheFeature::build(RenderGraph& g)
{
    active = false;
    const FrameData* f = ctx->frame;
    if (!enabled || !f || !f->lit || f->dev || g.width == 0 || g.height == 0 || !g.image_resource("G_Depth") || !g.image_resource("G_Normal")) return;
    if (!resolve_pipe.pipeline || !update_pipe.pipeline) return;
    if (!f->ray_tracing) {
        clear = true;
        last_light = -1.0f;
        return;
    }
    if (!cache.buffer) {
        cache = ctx->dd->buffer_create({ .size = BYTES, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "radiance_cache" });
        if (!cache.buffer) return;
        clear = true;
    }

    const glm::vec3 sun = f->direct_light.direction;
    const float light = glm::dot(f->direct_light.illuminance, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    boost = 0.0f;
    if (last_light >= 0.0f) {
        const float ratio = std::max(light, 1e-6f) / std::max(last_light, 1e-6f);
        if (glm::dot(sun, last_sun) < BOOST_SUN_COS || ratio > BOOST_LIGHT_RATIO || ratio < 1.0f / BOOST_LIGHT_RATIO) boost = BOOST;
    }
    last_sun = sun;
    last_light = light;
    frame++;

    g.import_buffer(CACHE_NAME, &cache, GI_COMPUTE, CACHE_ACCESS);
    g.add(&resolve_pass);
    active = true;
}

}
