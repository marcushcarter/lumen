#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/rendering/resources/terrain_cache.h>
#include <core/io/embedded_resource.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace lumen {

static constexpr const char* MAPS_NAME = "SunShadowMaps";
static constexpr const char* CASCADE_IMAGE_NAMES[SUN_CASCADE_COUNT] = { "SunCascade0", "SunCascade1", "SunCascade2", "SunCascade3", "SunCascade4", "SunCascade5" };

void SunShadowFeature::read(RenderGraph::Builder& b, VkPipelineStageFlags2 p_stage)
{
    if (!b.graph->buffer_resource(MAPS_NAME)) return;
    b.read_buffer(MAPS_NAME, p_stage, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    for (const char* name : CASCADE_IMAGE_NAMES) {
        if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, p_stage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
}

VkDeviceAddress SunShadowFeature::address(RenderGraph::CommandList& cl)
{
    auto* maps = cl.graph->buffer(MAPS_NAME);
    return maps ? maps->device_address : 0;
}

void SunShadowFeature::_create_maps_pass()
{
    maps_pass.name = "SunShadowMaps";
    maps_pass.category = PASS_CATEGORY_SHADOWS;
    maps_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = sizeof(SunShadowMapsGpu);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ci.device_local = true;
        b.create_buffer(MAPS_NAME, ci);
        b.write_buffer(MAPS_NAME, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    maps_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* maps = cl.graph->buffer(MAPS_NAME);
        if (!maps) return;
        SunShadowMapsGpu m{};
        for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
            auto* image = cl.graph->image(CASCADE_IMAGE_NAMES[c]);
            m.index[c] = image && ctx->frame->sun_cascade_history[c] ? image->bindless_sampled : SUN_SHADOW_NONE;
        }
        m.sampler_index = shadow_sampler.bindless_sampler;
        cl.update_buffer("Sun shadow maps", *maps, &m, sizeof(m));
    };
}

void SunShadowFeature::_create_cascade_passes(uint32_t p_cascade)
{
    const uint32_t c = p_cascade;
    const std::string index = std::to_string(c);
    cascade_names[c][NAME_LIST] = "SunCascadeList" + index;
    cascade_names[c][NAME_WORK] = "SunCascadeWork" + index;
    cascade_names[c][NAME_IMAGE] = "SunCascade" + index;
    cascade_names[c][NAME_INDICES] = "SunCascadeIndices" + index;
    cascade_names[c][NAME_MATERIALS] = "SunCascadeMaterials" + index;
    cascade_names[c][NAME_SPILL] = "SunCascadeSpill" + index;
    cascade_names[c][NAME_FEEDBACK] = "SunCascadeFeedback" + index;

    RenderGraph::Pass& reset = cascade_reset_pass[c];
    reset.name = "SunCascadeReset" + index;
    reset.category = PASS_CATEGORY_SHADOWS;
    reset.setup = [this, c](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo list_ci{};
        list_ci.size = CASCADE_LIST_SIZE;
        list_ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        list_ci.device_local = true;
        b.create_buffer(cascade_names[c][NAME_LIST], list_ci);
        drivers::DeviceDriverVulkan::BufferCreateInfo index_ci{};
        index_ci.size = _cascade_index_size(c);
        index_ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        index_ci.device_local = true;
        b.create_buffer(cascade_names[c][NAME_INDICES], index_ci);
        drivers::DeviceDriverVulkan::BufferCreateInfo material_ci{};
        material_ci.size = _cascade_material_size(c);
        material_ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        material_ci.device_local = true;
        b.create_buffer(cascade_names[c][NAME_MATERIALS], material_ci);
        drivers::DeviceDriverVulkan::BufferCreateInfo spill_ci{};
        spill_ci.size = CASCADE_SPILL_SIZE;
        spill_ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        spill_ci.device_local = true;
        b.create_buffer(cascade_names[c][NAME_SPILL], spill_ci);
        b.write_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    reset.execute = [this, c](RenderGraph::CommandList& cl) {
        auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
        if (!list) return;
        uint32_t header[CASCADE_HEADER_WORDS] = {};
        header[CASCADE_CAPACITY_WORD] = SUN_CASCADE_MAX_CLUSTERS;
        cl.update_buffer("Sun cascade reset", *list, header, sizeof(header));
    };

    RenderGraph::Pass& select = cascade_select_pass[c];
    select.name = "SunCascadeSelect" + index;
    select.category = PASS_CATEGORY_SHADOWS;
    select.setup = [this, c](RenderGraph::Builder& b) {
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Transforms", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer(cascade_names[c][NAME_WORK], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("SunReceivers")) b.read_buffer("SunReceivers", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    select.execute = [this, c](RenderGraph::CommandList& cl) {
        auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
        auto* work = cl.graph->buffer(cascade_names[c][NAME_WORK]);
        if (!list || !work || cascade_work_count[c] == 0) return;
        auto* receivers = cl.graph->buffer("SunReceivers");
        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress geometry_addr;
            VkDeviceAddress instances_addr;
            VkDeviceAddress transforms_addr;
            VkDeviceAddress light_addr;
            VkDeviceAddress work_addr;
            VkDeviceAddress list_addr;
            VkDeviceAddress receivers_addr;
            uint32_t cascade;
            uint32_t work_count;
            float density;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        pc.camera_addr = cl.graph->buffer("Camera")->device_address;
        pc.geometry_addr = cl.graph->buffer("Geometry")->device_address;
        pc.instances_addr = cl.graph->buffer("Instances")->device_address;
        pc.transforms_addr = cl.graph->buffer("Transforms")->device_address;
        pc.light_addr = cl.graph->buffer("DirectLight")->device_address;
        pc.work_addr = work->device_address;
        pc.list_addr = list->device_address;
        pc.receivers_addr = receivers && (c == SUN_DYNAMIC0 || c == SUN_DYNAMIC1) ? receivers->device_address : 0;
        pc.cascade = c;
        pc.work_count = cascade_work_count[c];
        pc.density = ctx->frame->px_per_unit / ctx->frame->shadow.caster_lod_distance[c];

        const uint32_t groups_x = std::min(pc.work_count, CASCADE_DISPATCH_MAX);
        const uint32_t groups_y = (pc.work_count + CASCADE_DISPATCH_MAX - 1) / CASCADE_DISPATCH_MAX;
        cl.dd->command_bind_pipeline(cl.cmd, cascade_select_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Sun cascade select", groups_x, groups_y);
    };

    auto args_pass = [this, c, &index](RenderGraph::Pass& r_pass, const char* p_name, uint32_t p_mode) {
        r_pass.name = std::string(p_name) + index;
        r_pass.category = PASS_CATEGORY_SHADOWS;
        r_pass.setup = [this, c](RenderGraph::Builder& b) {
            b.write_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        };
        r_pass.execute = [this, c, p_mode](RenderGraph::CommandList& cl) {
            auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
            if (!list) return;
            struct Push {
                VkDeviceAddress list_addr;
                uint32_t mode;
                uint32_t spill_vertices;
                uint32_t capacity[CASCADE_KINDS];
                uint32_t base[CASCADE_KINDS];
            } pc{};
            static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
            pc.list_addr = list->device_address;
            pc.mode = p_mode;
            pc.spill_vertices = std::max(ctx->geometry->max_cluster_tris, 1u) * 3u;
            for (uint32_t k = 0; k < CASCADE_KINDS; k++) pc.capacity[k] = cascade_capacity[c][k];
            _cascade_bases(c, pc.base);
            cl.dd->command_bind_pipeline(cl.cmd, cascade_args_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(p_mode == 0 ? "Sun cascade dispatch args" : "Sun cascade draw args", 1);
        };
    };
    args_pass(cascade_dispatch_args_pass[c], "SunCascadeDispatchArgs", 0);
    args_pass(cascade_draw_args_pass[c], "SunCascadeDrawArgs", 1);

    RenderGraph::Pass& compact = cascade_compact_pass[c];
    compact.name = "SunCascadeCompact" + index;
    compact.category = PASS_CATEGORY_SHADOWS;
    compact.setup = [this, c](RenderGraph::Builder& b) {
        b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_buffer(cascade_names[c][NAME_INDICES], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_buffer(cascade_names[c][NAME_MATERIALS], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_buffer(cascade_names[c][NAME_SPILL], VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    compact.execute = [this, c](RenderGraph::CommandList& cl) {
        auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
        auto* indices = cl.graph->buffer(cascade_names[c][NAME_INDICES]);
        auto* materials = cl.graph->buffer(cascade_names[c][NAME_MATERIALS]);
        auto* spill = cl.graph->buffer(cascade_names[c][NAME_SPILL]);
        if (!list || !indices || !materials || !spill) return;
        struct Push {
            VkDeviceAddress geometry_addr;
            VkDeviceAddress instances_addr;
            VkDeviceAddress list_addr;
            VkDeviceAddress indices_addr;
            VkDeviceAddress materials_addr;
            VkDeviceAddress spill_addr;
            uint32_t capacity[CASCADE_KINDS];
            uint32_t base[CASCADE_KINDS];
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        pc.geometry_addr = cl.graph->buffer("Geometry")->device_address;
        pc.instances_addr = cl.graph->buffer("Instances")->device_address;
        pc.list_addr = list->device_address;
        pc.indices_addr = indices->device_address;
        pc.materials_addr = materials->device_address;
        pc.spill_addr = spill->device_address;
        for (uint32_t k = 0; k < CASCADE_KINDS; k++) pc.capacity[k] = cascade_capacity[c][k];
        _cascade_bases(c, pc.base);
        cl.dd->command_bind_pipeline(cl.cmd, cascade_compact_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("Sun cascade compact", *list, CASCADE_COMPACT_DISPATCH_OFFSET);
    };

    RenderGraph::Pass& feedback = cascade_feedback_pass[c];
    feedback.name = "SunCascadeFeedback" + index;
    feedback.category = PASS_CATEGORY_SHADOWS;
    feedback.never_cull = true;
    feedback.setup = [this, c](RenderGraph::Builder& b) {
        b.read_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        b.write_buffer(cascade_names[c][NAME_FEEDBACK], VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    feedback.execute = [this, c](RenderGraph::CommandList& cl) {
        auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
        auto* dst = cl.graph->buffer(cascade_names[c][NAME_FEEDBACK]);
        if (!list || !dst) return;
        cl.dd->command_copy_buffer(cl.cmd, *list, *dst, CASCADE_FEEDBACK_WORDS * sizeof(uint32_t), CASCADE_FEEDBACK_OFFSET, 0);
        VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
    };

    RenderGraph::Pass& draw = cascade_draw_pass[c];
    draw.name = "SunCascade" + index;
    draw.category = PASS_CATEGORY_SHADOWS;
    draw.setup = [this, c](RenderGraph::Builder& b) {
        b.depth_attachment(cascade_names[c][NAME_IMAGE], VK_ATTACHMENT_LOAD_OP_CLEAR, [] { VkClearValue v{}; v.depthStencil = { 1.0f, 0 }; return v; }());
        if (cascade_terrain[c]) {
            b.read_buffer("Terrain", VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (!cascade_clusters[c]) return;
        b.read_buffer(cascade_names[c][NAME_LIST], VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer(cascade_names[c][NAME_INDICES], VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT);
        b.read_buffer(cascade_names[c][NAME_MATERIALS], VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer(cascade_names[c][NAME_SPILL], VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Transforms", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    };
    draw.execute = [this, c](RenderGraph::CommandList& cl) {
        auto* image = cl.graph->image(cascade_names[c][NAME_IMAGE]);
        auto* light = cl.graph->buffer("DirectLight");
        if (!image || !light) return;
        cl.dd->command_render_set_viewport(cl.cmd, {{ {0, 0}, image->extent }});
        cl.dd->command_render_set_scissor(cl.cmd, {{ {0, 0}, image->extent }});

        auto* terrain = cascade_terrain[c] ? cl.graph->buffer("Terrain") : nullptr;
        if (terrain && cl.graph->buffer("TerrainHeights") && cascade_terrain_pipe.pipeline) {
            struct TerrainPush {
                mat4 inv_view_proj;
                VkDeviceAddress light_addr;
                VkDeviceAddress terrain_addr;
                uint32_t cascade;
                uint32_t size;
            } tp{ inverse(ctx->frame->direct_light.cascade_view_proj[c]), light->device_address, terrain->device_address, c, image->extent.width };
            static_assert(sizeof(TerrainPush) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
            cl.dd->command_bind_pipeline(cl.cmd, cascade_terrain_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(tp), &tp);
            cl.draw("Sun cascade terrain", 3);
        }
        if (!cascade_clusters[c]) return;
        auto* list = cl.graph->buffer(cascade_names[c][NAME_LIST]);
        auto* indices = cl.graph->buffer(cascade_names[c][NAME_INDICES]);
        auto* materials = cl.graph->buffer(cascade_names[c][NAME_MATERIALS]);
        auto* spill = cl.graph->buffer(cascade_names[c][NAME_SPILL]);
        auto* camera = cl.graph->buffer("Camera");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        if (!list || !indices || !materials || !spill || !camera || !geometry || !instances || !transforms) return;

        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress geometry_addr;
            VkDeviceAddress instances_addr;
            VkDeviceAddress transforms_addr;
            VkDeviceAddress list_addr;
            VkDeviceAddress light_addr;
            VkDeviceAddress materials_addr;
            VkDeviceAddress spill_addr;
            uint32_t cascade;
            uint32_t sampler_index;
            float mip_bias;
            uint32_t kind;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        pc.camera_addr = camera->device_address;
        pc.geometry_addr = geometry->device_address;
        pc.instances_addr = instances->device_address;
        pc.transforms_addr = transforms->device_address;
        pc.list_addr = list->device_address;
        pc.light_addr = light->device_address;
        pc.materials_addr = materials->device_address;
        pc.spill_addr = spill->device_address;
        pc.cascade = c;
        pc.sampler_index = material_sampler.bindless_sampler;
        pc.mip_bias = CASCADE_MASK_MIP_BIAS[c];

        cl.dd->command_bind_index_buffer(cl.cmd, indices->buffer, 0, VK_INDEX_TYPE_UINT32);
        const drivers::DeviceDriverVulkan::Pipeline* pipes[CASCADE_KINDS] = { &cascade_opaque_pipe, &cascade_two_sided_pipe, &cascade_masked_pipe, &cascade_mixed_pipe };
        static const char* NAMES[CASCADE_KINDS] = { "Sun cascade opaque", "Sun cascade two-sided", "Sun cascade masked", "Sun cascade masked mixed" };
        for (uint32_t k = 0; k < CASCADE_KINDS; k++) {
            pc.kind = k;
            cl.dd->command_bind_pipeline(cl.cmd, *pipes[k]);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.draw_indexed_indirect(NAMES[k], *list, (uint64_t)k * CASCADE_DRAW_STRIDE, 1, CASCADE_DRAW_STRIDE);
        }

        const drivers::DeviceDriverVulkan::Pipeline* spill_pipes[CASCADE_KINDS] = { &cascade_spill_opaque_pipe, &cascade_spill_two_sided_pipe, &cascade_spill_masked_pipe, &cascade_spill_masked_pipe };
        static const char* SPILL_NAMES[CASCADE_KINDS] = { "Sun cascade spill opaque", "Sun cascade spill two-sided", "Sun cascade spill masked", "Sun cascade spill masked mixed" };
        for (uint32_t k = 0; k < CASCADE_KINDS; k++) {
            pc.kind = k;
            cl.dd->command_bind_pipeline(cl.cmd, *spill_pipes[k]);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.draw_indirect(SPILL_NAMES[k], *list, CASCADE_SPILL_DRAW_OFFSET + (uint64_t)k * CASCADE_SPILL_DRAW_STRIDE, 1, CASCADE_SPILL_DRAW_STRIDE);
        }
    };
}

void SunShadowFeature::_create_receiver_passes()
{
    receiver_clear_pass.name = "SunReceiverClear";
    receiver_clear_pass.category = PASS_CATEGORY_SHADOWS;
    receiver_clear_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = ((VkDeviceSize)SUN_CASCADE_COUNT * SUN_RECEIVER_CELLS + 4) * sizeof(uint32_t);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        ci.device_local = true;
        b.create_buffer("SunReceivers", ci);
        b.write_buffer("SunReceivers", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    receiver_clear_pass.execute = [](RenderGraph::CommandList& cl) {
        if (auto* receivers = cl.graph->buffer("SunReceivers")) cl.fill_buffer("Sun receiver clear", *receivers, 0);
    };

    receiver_mask_pass.name = "SunReceiverMask";
    receiver_mask_pass.category = PASS_CATEGORY_SHADOWS;
    receiver_mask_pass.setup = [](RenderGraph::Builder& b) {
        b.read_image("G_Depth", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer("SunReceivers", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    receiver_mask_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* receivers = cl.graph->buffer("SunReceivers");
        if (!depth || !receivers) return;
        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress light_addr;
            VkDeviceAddress receivers_addr;
            uint32_t depth_index;
            uint32_t width;
            uint32_t height;
        } pc{ cl.graph->buffer("Camera")->device_address, cl.graph->buffer("DirectLight")->device_address, receivers->device_address, depth->bindless_sampled, depth->extent.width, depth->extent.height };
        cl.dd->command_bind_pipeline(cl.cmd, receiver_mask_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Sun receiver mask", (depth->extent.width + 31) / 32, (depth->extent.height + 31) / 32);
    };

    receiver_pyramid_pass.name = "SunReceiverPyramid";
    receiver_pyramid_pass.category = PASS_CATEGORY_SHADOWS;
    receiver_pyramid_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("SunReceivers", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    receiver_pyramid_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* receivers = cl.graph->buffer("SunReceivers");
        if (!receivers) return;
        VkDeviceAddress addr = receivers->device_address;
        cl.dd->command_bind_pipeline(cl.cmd, receiver_pyramid_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(addr), &addr);
        cl.dispatch("Sun receiver pyramid", SUN_CASCADE_COUNT);
    };

    depth_feedback_pass.name = "SunDepthFeedback";
    depth_feedback_pass.category = PASS_CATEGORY_SHADOWS;
    depth_feedback_pass.never_cull = true;
    depth_feedback_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("SunReceivers", VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        b.write_buffer("SunDepthFeedback", VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    depth_feedback_pass.execute = [](RenderGraph::CommandList& cl) {
        auto* receivers = cl.graph->buffer("SunReceivers");
        auto* dst = cl.graph->buffer("SunDepthFeedback");
        if (!receivers || !dst) return;
        cl.dd->command_copy_buffer(cl.cmd, *receivers, *dst, sizeof(uint32_t), (VkDeviceSize)SUN_CASCADE_COUNT * SUN_RECEIVER_CELLS * sizeof(uint32_t), 0);
        VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
    };
}

void SunShadowFeature::_cascade_bases(uint32_t p_cascade, uint32_t* r_base) const
{
    uint32_t base = 0;
    for (uint32_t k = 0; k < CASCADE_KINDS; k++) {
        r_base[k] = base;
        base += cascade_capacity[p_cascade][k];
    }
}

VkDeviceSize SunShadowFeature::_cascade_index_size(uint32_t p_cascade) const
{
    VkDeviceSize tris = 0;
    for (uint32_t k = 0; k < CASCADE_KINDS; k++) tris += cascade_capacity[p_cascade][k];
    return std::max<VkDeviceSize>(tris, 1) * 3 * sizeof(uint32_t);
}

VkDeviceSize SunShadowFeature::_cascade_material_size(uint32_t p_cascade) const
{
    return (VkDeviceSize)std::max(cascade_capacity[p_cascade][CASCADE_KIND_MIXED], 1u) * sizeof(uint32_t);
}

void SunShadowFeature::_cascade_capacity_update(uint32_t p_cascade)
{
    const uint32_t slot = ctx->graph->current_frame % (uint32_t)cascade_feedback.size();
    CascadeFeedback& fb = cascade_feedback[slot][p_cascade];
    if (!fb.written || !fb.buffer.mapped) return;
    fb.written = false;
    uint32_t words[CASCADE_FEEDBACK_WORDS] = {};
    ctx->dd->buffer_invalidate(fb.buffer, 0, sizeof(words));
    std::memcpy(words, fb.buffer.mapped, sizeof(words));
    for (uint32_t k = 0; k < CASCADE_KINDS; k++) {
        const uint64_t demand = words[k];
        cascade_demand[p_cascade][k] = words[k];
        cascade_spilled[p_cascade][k] = words[CASCADE_KINDS + k];
        uint32_t& capacity = cascade_capacity[p_cascade][k];
        uint64_t target = capacity;
        if (demand > capacity) {
            target = demand + demand / 2;
            cascade_low_frames[p_cascade][k] = 0;
        } else if (demand * 4 < capacity && capacity > CASCADE_KIND_INITIAL[k]) {
            if (++cascade_low_frames[p_cascade][k] >= CASCADE_SHRINK_FRAMES) {
                target = demand + demand / 2;
                cascade_low_frames[p_cascade][k] = 0;
            }
        } else {
            cascade_low_frames[p_cascade][k] = 0;
        }
        target = std::max<uint64_t>(target, CASCADE_KIND_INITIAL[k]);
        target = (target + CASCADE_KIND_GRANULE - 1) / CASCADE_KIND_GRANULE * CASCADE_KIND_GRANULE;
        capacity = (uint32_t)std::min<uint64_t>(target, CASCADE_KIND_MAX);
    }
}

Error SunShadowFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_ci.name = "sun_cascade_material";
    material_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!material_sampler.sampler, Error::FAILED);
    drivers::DeviceDriverVulkan::SamplerCreateInfo compare_ci{};
    compare_ci.filter = VK_FILTER_LINEAR;
    compare_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    compare_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    compare_ci.compare = true;
    compare_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    compare_ci.name = "sun_shadow_compare";
    shadow_sampler = ctx->dd->sampler_create(compare_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);

    cascade_work.resize(ctx->graph->frame_count);
    cascade_feedback.resize(ctx->graph->frame_count);
    depth_feedback.resize(ctx->graph->frame_count);
    for (CascadeFeedback& fb : depth_feedback) {
        fb = {};
        fb.buffer = ctx->dd->buffer_create({ .size = sizeof(uint32_t), .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = false, .host_visible = true, .cpu_read = true, .pool = ctx->dd->readback_pool, .name = "sun_depth_feedback" });
        LUMEN_ERR_FAIL_COND_V(!fb.buffer.buffer, Error::FAILED);
    }
    for (auto& frame : cascade_feedback) {
        for (CascadeFeedback& fb : frame) {
            fb = {};
            fb.buffer = ctx->dd->buffer_create({ .size = CASCADE_FEEDBACK_WORDS * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = false, .host_visible = true, .cpu_read = true, .pool = ctx->dd->readback_pool, .name = "sun_cascade_feedback" });
            LUMEN_ERR_FAIL_COND_V(!fb.buffer.buffer, Error::FAILED);
        }
    }
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
        for (uint32_t k = 0; k < CASCADE_KINDS; k++) {
            cascade_capacity[c][k] = CASCADE_KIND_INITIAL[k];
            cascade_low_frames[c][k] = 0;
        }
    }
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
        _create_cascade_passes(c);
        const uint32_t size = ShadowTuning{}.cascade_size[c];
        if (!size) continue;
        const Error err = _create_cascade_image(c, size);
        LUMEN_ERR_FAIL_COND_V(err != Error::OK, err);
    }
    _create_receiver_passes();
    _create_maps_pass();
    return Error::OK;
}

Error SunShadowFeature::create_pipelines()
{
    using Stage = drivers::DeviceDriverVulkan::ShaderStage;
    auto shader = [&](const wchar_t* p_resource, Stage p_stage, const char* p_name) {
        EmbeddedResource::Blob blob = EmbeddedResource::load(p_resource);
        return ctx->dd->shader_create({ .stage = p_stage, .glsl = (const char*)blob.data, .glsl_size = blob.size, .name = p_name });
    };
    cascade_select_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SUN_CASCADE_SELECT_COMP", "lighting/sun_cascade_select.comp");
    cascade_args_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SUN_CASCADE_ARGS_COMP", "lighting/sun_cascade_args.comp");
    cascade_compact_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SUN_CASCADE_COMPACT_COMP", "lighting/sun_cascade_compact.comp");
    receiver_mask_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SUN_RECEIVER_MASK_COMP", "lighting/sun_receiver_mask.comp");
    receiver_pyramid_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SUN_RECEIVER_PYRAMID_COMP", "lighting/sun_receiver_pyramid.comp");
    VkShaderModule cascade_vs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_VERT", Stage::VERTEX, "lighting/sun_cascade.vert");
    VkShaderModule cascade_masked_vs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_MASKED_VERT", Stage::VERTEX, "lighting/sun_cascade_masked.vert");
    VkShaderModule cascade_fs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_FRAG", Stage::FRAGMENT, "lighting/sun_cascade.frag");
    VkShaderModule cascade_mixed_fs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_MIXED_FRAG", Stage::FRAGMENT, "lighting/sun_cascade_mixed.frag");
    VkShaderModule cascade_spill_vs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_SPILL_VERT", Stage::VERTEX, "lighting/sun_cascade_spill.vert");
    VkShaderModule cascade_spill_masked_vs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_SPILL_MASKED_VERT", Stage::VERTEX, "lighting/sun_cascade_spill_masked.vert");
    drivers::DeviceDriverVulkan::GraphicsPipelineCreateInfo cci{};
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) ctx->graph->declare_image_format(cascade_names[c][NAME_IMAGE], VK_FORMAT_D16_UNORM);
    cci.render_pass = ctx->graph->acquire_render_pass(cascade_draw_pass[0]);
    cci.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    cci.front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    cci.depth_test = true;
    cci.depth_write = true;
    cci.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    cci.vertex_shader = cascade_vs;
    cci.cull_mode = VK_CULL_MODE_FRONT_BIT;
    cci.name = "lighting/sun_cascade";
    cascade_opaque_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.cull_mode = VK_CULL_MODE_NONE;
    cci.name = "lighting/sun_cascade_two_sided";
    cascade_two_sided_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.vertex_shader = cascade_masked_vs;
    cci.fragment_shader = cascade_fs;
    cci.name = "lighting/sun_cascade_masked";
    cascade_masked_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.fragment_shader = cascade_mixed_fs;
    cci.name = "lighting/sun_cascade_masked_mixed";
    cascade_mixed_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.vertex_shader = cascade_spill_vs;
    cci.fragment_shader = VK_NULL_HANDLE;
    cci.cull_mode = VK_CULL_MODE_FRONT_BIT;
    cci.name = "lighting/sun_cascade_spill";
    cascade_spill_opaque_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.cull_mode = VK_CULL_MODE_NONE;
    cci.name = "lighting/sun_cascade_spill_two_sided";
    cascade_spill_two_sided_pipe = ctx->dd->graphics_pipeline_create(cci);
    cci.vertex_shader = cascade_spill_masked_vs;
    cci.fragment_shader = cascade_fs;
    cci.name = "lighting/sun_cascade_spill_masked";
    cascade_spill_masked_pipe = ctx->dd->graphics_pipeline_create(cci);
    ctx->dd->shader_free(cascade_spill_vs);
    ctx->dd->shader_free(cascade_spill_masked_vs);
    ctx->dd->shader_free(cascade_vs);
    ctx->dd->shader_free(cascade_masked_vs);
    ctx->dd->shader_free(cascade_fs);
    ctx->dd->shader_free(cascade_mixed_fs);
    VkShaderModule terrain_vs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_TERRAIN_VERT", Stage::VERTEX, "lighting/sun_cascade_terrain.vert");
    VkShaderModule terrain_fs = shader(L"SHADERS_LIGHTING_SUN_CASCADE_TERRAIN_FRAG", Stage::FRAGMENT, "lighting/sun_cascade_terrain.frag");
    drivers::DeviceDriverVulkan::GraphicsPipelineCreateInfo tci{};
    tci.render_pass = cci.render_pass;
    tci.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    tci.depth_test = true;
    tci.depth_write = true;
    tci.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    tci.cull_mode = VK_CULL_MODE_NONE;
    tci.vertex_shader = terrain_vs;
    tci.fragment_shader = terrain_fs;
    tci.name = "lighting/sun_cascade_terrain";
    cascade_terrain_pipe = ctx->dd->graphics_pipeline_create(tci);
    ctx->dd->shader_free(terrain_vs);
    ctx->dd->shader_free(terrain_fs);
    return Error::OK;
}

void SunShadowFeature::destroy_resources()
{
    ctx->dd->sampler_free(material_sampler);
    material_sampler = {};
    ctx->dd->sampler_free(shadow_sampler);
    shadow_sampler = {};
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &cascade_select_pipe, &cascade_args_pipe, &cascade_compact_pipe, &receiver_mask_pipe, &receiver_pyramid_pipe, &cascade_opaque_pipe, &cascade_masked_pipe, &cascade_two_sided_pipe, &cascade_mixed_pipe, &cascade_spill_opaque_pipe, &cascade_spill_two_sided_pipe, &cascade_spill_masked_pipe, &cascade_terrain_pipe }) {
        if (p->pipeline) ctx->dd->pipeline_free(*p);
        *p = {};
    }
    for (auto& frame : cascade_feedback) {
        for (CascadeFeedback& fb : frame) {
            if (fb.buffer.buffer) ctx->dd->buffer_free(fb.buffer);
            fb = {};
        }
    }
    cascade_feedback.clear();
    for (CascadeFeedback& fb : depth_feedback) {
        if (fb.buffer.buffer) ctx->dd->buffer_free(fb.buffer);
    }
    depth_feedback.clear();
    for (auto& frame : cascade_work) {
        for (CascadeWork& w : frame) {
            if (w.buffer.buffer) ctx->dd->buffer_free(w.buffer);
            w = {};
        }
    }
    cascade_work.clear();
    for (drivers::DeviceDriverVulkan::Image& image : cascade_images) {
        if (image.image) ctx->dd->image_free(image);
        image = {};
    }
}

static bool _box_outside(const vec4* p_planes, uint32_t p_count, const vec3& p_min, const vec3& p_max)
{
    const vec3 center = (p_min + p_max) * 0.5f;
    const vec3 half = (p_max - p_min) * 0.5f;
    for (uint32_t p = 0; p < p_count; p++) {
        const vec3 n = vec3(p_planes[p]);
        if (dot(n, center) + p_planes[p].w < -dot(abs(n), half)) return true;
    }
    return false;
}

static void _box_world(const vec3& p_min, const vec3& p_extent, const mat4& p_model, vec3& r_min, vec3& r_max)
{
    const vec3 half = p_extent * 0.5f;
    const vec3 center = vec3(p_model * vec4(p_min + half, 1.0f));
    vec3 extent(0.0f);
    for (int r = 0; r < 3; r++) extent[r] = std::abs(p_model[0][r]) * half.x + std::abs(p_model[1][r]) * half.y + std::abs(p_model[2][r]) * half.z;
    r_min = center - extent;
    r_max = center + extent;
}

void SunShadowFeature::_cascade_casters(uint32_t p_cascade)
{
    FrameData& f = *ctx->frame;
    const uint32_t c = p_cascade;
    const vec4* planes = f.direct_light.cascade_planes[c];
    const uint32_t plane_count = f.direct_light.cascade_plane_count[c];
    const float texel = 2.0f * f.sun_cascade_sphere[c].w / (float)std::max(f.shadow.cascade_size[c], 1u);
    const float min_radius = c == SUN_NEAR_FIELD || c == SUN_DYNAMIC0 ? 0.0f : texel * f.shadow.min_caster_texels;
    const bool statics = c != SUN_NEAR_FIELD;
    const bool dynamics = c == SUN_NEAR_FIELD || c == SUN_DYNAMIC0 || c == SUN_DYNAMIC1;
    work_scratch.clear();

    auto add = [&](uint32_t p_instance, uint32_t p_mesh) {
        const LMesh* mesh = ctx->geometry->get(p_mesh);
        if (!mesh) return;
        for (uint32_t o = 0; o < mesh->node_count; o += GROUP_SIZE) work_scratch.push_back(uvec2(p_instance, o));
    };

    const StaticInstances& st = f.static_insts;
    if (statics) {
        cull_scratch.clear();
        st.bvh.cull(planes, cull_scratch, plane_count);
        for (uint32_t i : cull_scratch) {
            if (length(st.bounds_max[i] - st.bounds_min[i]) * 0.5f < min_radius) continue;
            add(i, st.instances[i].mesh_id);
        }
    }
    if (!dynamics) return;

    const uint32_t base = (uint32_t)st.instances.size();
    for (uint32_t j = 0; j < (uint32_t)f.instances_scratch.size(); j++) {
        const Instance& inst = f.instances_scratch[j];
        const LMesh* mesh = ctx->geometry->get(inst.mesh_id);
        if (!mesh) continue;
        const bool skinned = inst.skin_id != SKIN_NONE && inst.skin_id < f.skins_scratch.size();
        if (c == SUN_NEAR_FIELD && base + j != f.player_instance) continue;
        vec3 lo, hi;
        if (skinned) {
            const SkinInstance& skin = f.skins_scratch[inst.skin_id];
            _box_world(skin.box_min, skin.box_extent, f.transforms_scratch[j].curr_mtx, lo, hi);
        } else {
            _box_world(mesh->pos_min, mesh->pos_extent, f.transforms_scratch[j].curr_mtx, lo, hi);
        }
        if (length(hi - lo) * 0.5f < min_radius || _box_outside(planes, plane_count, lo, hi)) continue;
        add(base + j, inst.mesh_id);
    }
}

bool SunShadowFeature::_cascade_upload(uint32_t p_cascade)
{
    CascadeWork& w = cascade_work[ctx->graph->current_frame % cascade_work.size()][p_cascade];
    const uint32_t count = (uint32_t)work_scratch.size();
    const VkDeviceSize bytes = (VkDeviceSize)std::max(count, 1u) * sizeof(uvec2);
    if (w.capacity < bytes) {
        if (w.buffer.buffer) ctx->dd->buffer_free(w.buffer);
        w.buffer = {};
        w.capacity = 0;
        const VkDeviceSize capacity = std::max<VkDeviceSize>(bytes + bytes / 2, 4096);
        w.buffer = ctx->dd->buffer_create({ .size = capacity, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "sun_cascade_work" });
        if (!w.buffer.buffer) return false;
        w.capacity = capacity;
    }
    if (count) {
        ctx->dd->buffer_update(w.buffer, work_scratch.data(), (VkDeviceSize)count * sizeof(uvec2));
        ctx->dd->buffer_flush(w.buffer, 0, (VkDeviceSize)count * sizeof(uvec2));
    }
    cascade_work_count[p_cascade] = count;
    return true;
}

Error SunShadowFeature::_create_cascade_image(uint32_t p_cascade, uint32_t p_size)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = cascade_names[p_cascade][NAME_IMAGE].c_str();
    ci.format = VK_FORMAT_D16_UNORM;
    ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = p_size;
    ci.fixed_height = p_size;
    ci.pool = ctx->dd->image_persistent_pool;
    cascade_images[p_cascade] = ctx->dd->image_create_dedicated(ci, { p_size, p_size });
    LUMEN_ERR_FAIL_COND_V(!cascade_images[p_cascade].image, Error::FAILED);
    return Error::OK;
}

void SunShadowFeature::_resize_cascades()
{
    const ShadowTuning& tuning = ctx->frame->shadow;
    bool changed = false;
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
        const uint32_t current = cascade_images[c].image ? cascade_images[c].extent.width : 0;
        if (current != tuning.cascade_size[c]) changed = true;
    }
    if (!changed) return;
    ctx->dd->device_wait_idle();
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
        const uint32_t size = tuning.cascade_size[c];
        const uint32_t current = cascade_images[c].image ? cascade_images[c].extent.width : 0;
        if (current == size) continue;
        if (cascade_images[c].image) ctx->dd->image_free(cascade_images[c]);
        cascade_images[c] = {};
        ctx->frame->sun_cascade_history[c] = false;
        ctx->frame->sun_cache[c].valid = false;
        if (size && _create_cascade_image(c, size) != Error::OK) log_write("Shadows: couldn't create a %ux%u cascade map.", size, size);
    }
    ctx->graph->framebuffers_flush();
}

void SunShadowFeature::_invalidate_static()
{
    FrameData& f = *ctx->frame;
    const uint64_t terrain = ctx->terrain ? ctx->terrain->signature : 0;
    if (static_version == f.static_insts.version && terrain_signature == terrain) return;
    const bool terrain_changed = terrain_signature != terrain;
    static_version = f.static_insts.version;
    terrain_signature = terrain;
    f.sun_cache[SUN_STATIC0].valid = false;
    f.sun_cache[SUN_STATIC1].valid = false;
    if (terrain_changed) f.sun_cache[SUN_TERRAIN].valid = false;
}

void SunShadowFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !ctx->geometry || cascade_work.empty()) return;
    if (!g.buffer_resource("Instances") || !g.buffer_resource("Geometry")) return;
    if (!f->lit) {
        for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) f->sun_cascade_history[c] = false;
        return;
    }
    _resize_cascades();
    _invalidate_static();
    const bool terrain = g.buffer_resource("Terrain") && g.buffer_resource("TerrainHeights");
    bool receivers = false;
    for (uint32_t c = SUN_DYNAMIC0; c <= SUN_DYNAMIC1; c++) receivers = receivers || (f->sun_cascade_render[c] && cascade_images[c].image);
    receivers = receivers && g.image_resource("G_Depth");
    if (!depth_feedback.empty()) {
        CascadeFeedback& fb = depth_feedback[g.current_frame % depth_feedback.size()];
        if (fb.written && fb.buffer.mapped) {
            uint32_t bits = 0;
            ctx->dd->buffer_invalidate(fb.buffer, 0, sizeof(bits));
            std::memcpy(&bits, fb.buffer.mapped, sizeof(bits));
            std::memcpy(&f->sun_depth_max, &bits, sizeof(bits));
        } else if (!receivers) {
            f->sun_depth_max = 0.0f;
        }
        fb.written = false;
    }
    if (receivers) {
        g.add(&receiver_clear_pass);
        g.add(&receiver_mask_pass);
        g.add(&receiver_pyramid_pass);
        if (!depth_feedback.empty()) {
            CascadeFeedback& fb = depth_feedback[g.current_frame % depth_feedback.size()];
            g.import_buffer("SunDepthFeedback", &fb.buffer, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT, true);
            g.add(&depth_feedback_pass);
            fb.written = true;
        }
    }
    bool any = false;
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
        cascade_terrain[c] = false;
        cascade_clusters[c] = false;
        if (f->direct_light.cascade_params[c].z == 0.0f || !cascade_images[c].image) {
            f->sun_cascade_history[c] = false;
            continue;
        }
        const bool render = f->sun_cascade_render[c];
        if (!render && !f->sun_cascade_history[c]) continue;
        g.import_image(cascade_names[c][NAME_IMAGE], &cascade_images[c], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        any = true;
        if (!render) continue;
        f->sun_cascade_history[c] = true;
        cascade_terrain[c] = terrain && (c == SUN_STATIC0 || c == SUN_STATIC1 || c == SUN_TERRAIN);
        if (c == SUN_TERRAIN) {
            g.add(&cascade_draw_pass[c]);
            continue;
        }
        _cascade_capacity_update(c);
        _cascade_casters(c);
        if (!_cascade_upload(c)) continue;
        cascade_clusters[c] = true;
        CascadeWork& w = cascade_work[g.current_frame % cascade_work.size()][c];
        g.import_buffer(cascade_names[c][NAME_WORK], &w.buffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        g.add(&cascade_reset_pass[c]);
        if (cascade_work_count[c]) g.add(&cascade_select_pass[c]);
        g.add(&cascade_dispatch_args_pass[c]);
        g.add(&cascade_compact_pass[c]);
        g.add(&cascade_draw_args_pass[c]);
        if (!cascade_feedback.empty()) {
            CascadeFeedback& fb = cascade_feedback[g.current_frame % cascade_feedback.size()][c];
            g.import_buffer(cascade_names[c][NAME_FEEDBACK], &fb.buffer, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT, true);
            g.add(&cascade_feedback_pass[c]);
            fb.written = true;
        }
        g.add(&cascade_draw_pass[c]);
    }
    if (any) g.add(&maps_pass);
}

}
