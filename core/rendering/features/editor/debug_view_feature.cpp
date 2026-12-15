#include <core/rendering/features/editor/debug_view_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/editor/debug_view.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <string_view>
#include <core/rendering/frame_data.h>
#include <core/rendering/scene_gpu.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/io/embedded_resource.h>
#include <core/rendering/features/water/water_feature.h>
#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <cmath>
#include <cstring>

namespace lumen {

static constexpr uint32_t INVALID_OP = 0xFFFFFFFFu;
static constexpr uint32_t TRACE_MODE_SDF = 0x100u;

void DebugViewFeature::_create_viewport(RenderGraph::Builder& b, const char* p_size_from)
{
    if (b.graph->image_resource("Viewport")) return;
    drivers::DeviceDriverVulkan::ImageCreateInfo vp_ci{};
    if (const RenderGraph::ImageResource* src = p_size_from ? b.graph->image_resource(p_size_from) : nullptr) {
        if (src->kind == RenderGraph::ResourceKind::IMPORTED && src->image) {
            vp_ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
            vp_ci.fixed_width = src->image->extent.width;
            vp_ci.fixed_height = src->image->extent.height;
        } else {
            vp_ci.sizing = src->image_create_info.sizing;
            vp_ci.width_scale = src->image_create_info.width_scale;
            vp_ci.height_scale = src->image_create_info.height_scale;
            vp_ci.fixed_width = src->image_create_info.fixed_width;
            vp_ci.fixed_height = src->image_create_info.fixed_height;
        }
    }
    vp_ci.name = "Viewport";
    vp_ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    vp_ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    b.create_image("Viewport", vp_ci);
}

void DebugViewFeature::_overdraw_raster_setup(RenderGraph::Builder& b, uint32_t phase)
{
    const VkAttachmentLoadOp load = phase == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    _create_viewport(b, nullptr);
    b.color_attachment("Viewport", load, VkClearValue{.color = {.float32 = {0.0f, 0.0f, 0.0f, 0.0f}}});
    b.read_buffer("Camera", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Instances", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    b.read_buffer("Transforms", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    b.read_buffer("ClusterRefs", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    b.read_buffer("CompactIndices", VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT);
    b.read_buffer("CompactDrawArgs", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    b.read_buffer(phase == 0 ? "VisibleClusters" : "VisibleClusters2", VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

void DebugViewFeature::_overdraw_raster_execute(RenderGraph::CommandList& cl, uint32_t phase)
{
    auto out = cl.graph->image("Viewport");
    auto* indices = cl.graph->buffer("CompactIndices");
    auto* args = cl.graph->buffer("CompactDrawArgs");
    struct Push {
        VkDeviceAddress camera_addr;
        VkDeviceAddress geometry_addr;
        VkDeviceAddress instances_addr;
        VkDeviceAddress transforms_addr;
        VkDeviceAddress cluster_refs_addr;
        VkDeviceAddress visible_addr;
        VkDeviceAddress prims_addr;
        VkDeviceAddress args_addr;
        VkDeviceAddress materials_addr;
        VkDeviceAddress skin_cache_addr;
        uint32_t phase;
        uint32_t bin;
        uint32_t sampler_index;
        uint32_t material_base;
    } pc{};
    pc.camera_addr = cl.graph->buffer("Camera")->device_address;
    pc.geometry_addr = cl.graph->buffer("Geometry")->device_address;
    pc.instances_addr = cl.graph->buffer("Instances")->device_address;
    pc.transforms_addr = cl.graph->buffer("Transforms")->device_address;
    pc.cluster_refs_addr = cl.graph->buffer("ClusterRefs")->device_address;
    pc.visible_addr = cl.graph->buffer(phase == 0 ? "VisibleClusters" : "VisibleClusters2")->device_address;
    pc.args_addr = args->device_address;
    pc.phase = phase;

    cl.dd->command_render_set_viewport(cl.cmd, {{ {0,0}, out->extent }});
    cl.dd->command_render_set_scissor(cl.cmd, {{ {0,0}, out->extent }});
    cl.dd->command_bind_index_buffer(cl.cmd, indices->buffer, 0, VK_INDEX_TYPE_UINT32);
    for (uint32_t b = 0; b < RASTER_BIN_COUNT; b++) {
        pc.bin = b;
        cl.dd->command_bind_pipeline(cl.cmd, (b & RASTER_BIN_TWO_SIDED) ? overdraw_two_sided_pipe : overdraw_compact_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.draw_indexed_indirect(phase == 0 ? "Overdraw raster 1" : "Overdraw raster 2", *args, (phase * RASTER_BIN_COUNT + b) * sizeof(VkDrawIndexedIndirectCommand), 1, sizeof(VkDrawIndexedIndirectCommand));
    }
}

void DebugViewFeature::_create_overdraw_raster_passes()
{
    overdraw_raster_pass.name = "OverdrawRaster1";
    overdraw_raster_pass.category = PASS_CATEGORY_EDITOR;
    overdraw_raster_pass.setup = [this](RenderGraph::Builder& b) { _overdraw_raster_setup(b, 0); };
    overdraw_raster_pass.execute = [this](RenderGraph::CommandList& cl) { _overdraw_raster_execute(cl, 0); };

    overdraw_raster_pass_2.name = "OverdrawRaster2";
    overdraw_raster_pass_2.category = PASS_CATEGORY_EDITOR;
    overdraw_raster_pass_2.setup = [this](RenderGraph::Builder& b) { _overdraw_raster_setup(b, 1); };
    overdraw_raster_pass_2.execute = [this](RenderGraph::CommandList& cl) { _overdraw_raster_execute(cl, 1); };
}

void DebugViewFeature::_create_viewport_resolve_pass()
{
    viewport_resolve_pass.name = "ViewportResolve";
    viewport_resolve_pass.category = PASS_CATEGORY_EDITOR;
    viewport_resolve_pass.setup = [this](RenderGraph::Builder& b) {
        const DebugView& d = DEBUG_VIEWS[pass_view];

        _create_viewport(b, d.op == DebugViewOp::COPY ? d.image : nullptr);

        if (d.inputs & DebugViewInputs::SOURCE)
            b.read_image(d.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        if (d.inputs & (DebugViewInputs::VISBUF | DebugViewInputs::DEPTH))
            b.read_image("G_Depth", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        if (d.inputs & DebugViewInputs::VISBUF) {
            b.read_image("G_Visibility", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            b.read_buffer("ClusterRefs", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("Instances", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }

        if (d.inputs & DebugViewInputs::GEOMETRY) {
            b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("Transforms", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }

        if ((d.inputs & DebugViewInputs::TERRAIN) && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("TerrainHeights", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }

        if (d.inputs & (DebugViewInputs::TRACE | DebugViewInputs::SDF)) {
            b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        if (d.inputs & DebugViewInputs::SDF) {
            SdfFeature::read(b);
            if (b.graph->buffer_resource("ProxyMaterials")) b.read_buffer("ProxyMaterials", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        if (d.inputs & DebugViewInputs::TRACE) {
            for (const char* name : { "TraceStaticNodes", "TraceStaticInstances", "TraceDynamicNodes", "TraceDynamicInstances", "ProxySkinned", "ProxyMaterials" }) {
                if (b.graph->buffer_resource(name)) b.read_buffer(name, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            }
        }

        if (d.inputs & DebugViewInputs::SHADOWS) {
            SunShadowFeature::read(b);
            b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        }

        if (d.inputs & DebugViewInputs::VOLUMETRICS) {
            b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            for (const char* name : { "CloudColor", "CloudDepth", "CloudShadow", "FogVolume", "VolWeather" }) {
                if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        }

        if (accum_active) b.write_image("ProxyAccum", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        if (d.inputs & DebugViewInputs::GBUFFER) {
            for (const char* name : { "G_Normal", "G_Albedo", "G_Surface", "G_Emissive" }) {
                if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        }

        VkAccessFlags2 vp_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        if (overdraw_active) vp_access |= VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        b.write_image("Viewport", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, vp_access);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
    };
    viewport_resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        const DebugView& d = DEBUG_VIEWS[pass_view];
        auto out = cl.graph->image("Viewport");
        if (!out) return;

        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress cluster_refs_addr;
            VkDeviceAddress instances_addr;
            VkDeviceAddress geometry_addr;
            VkDeviceAddress transforms_addr;
            VkDeviceAddress terrain_addr;
            uint32_t vis_index;
            uint32_t depth_index;
            uint32_t src_index;
            uint32_t out_slot;
            uint32_t op, width, height;
            float px_per_unit;
        } pc{};
        pc.out_slot = out->bindless_storage;
        pc.op = (uint32_t)d.op;
        if (d.op == DebugViewOp::OVERDRAW && !overdraw_active) pc.op = INVALID_OP;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        pc.px_per_unit = ctx->frame->px_per_unit;

        pc.camera_addr = cl.graph->buffer("Camera")->device_address;

        if (d.inputs & DebugViewInputs::SOURCE) {
            if (auto* s = cl.graph->image(d.image)) pc.src_index = s->bindless_sampled; else pc.op = INVALID_OP;
        }
        if (d.inputs & (DebugViewInputs::VISBUF | DebugViewInputs::DEPTH)) {
            if (auto* s = cl.graph->image("G_Depth")) pc.depth_index = s->bindless_sampled; else pc.op = INVALID_OP;
        }
        if (d.inputs & DebugViewInputs::VISBUF) {
            if (auto* s = cl.graph->image("G_Visibility")) pc.vis_index = s->bindless_sampled; else pc.op = INVALID_OP;
            if (auto* r = cl.graph->buffer("ClusterRefs")) pc.cluster_refs_addr = r->device_address; else pc.op = INVALID_OP;
            if (auto* r = cl.graph->buffer("Instances")) pc.instances_addr = r->device_address; else pc.op = INVALID_OP;
        }
        if (d.inputs & DebugViewInputs::GEOMETRY) {
            if (auto* r = cl.graph->buffer("Geometry")) pc.geometry_addr = r->device_address; else pc.op = INVALID_OP;
            if (auto* r = cl.graph->buffer("Transforms")) pc.transforms_addr = r->device_address; else pc.op = INVALID_OP;
        }
        if ((d.inputs & DebugViewInputs::TERRAIN) && cl.graph->buffer("TerrainHeights")) {
            if (auto* r = cl.graph->buffer("Terrain")) pc.terrain_addr = r->device_address;
        }
        uint32_t gx = (out->extent.width + 7) / 8;
        uint32_t gy = (out->extent.height + 7) / 8;

        const bool sdf_op = pc.op == (uint32_t)DebugViewOp::SDF_TRACE || pc.op == (uint32_t)DebugViewOp::SDF_LIT || pc.op == (uint32_t)DebugViewOp::SDF_LIT_ACCUM;
        const bool lit_op = pc.op == (uint32_t)DebugViewOp::PROXY_LIT || pc.op == (uint32_t)DebugViewOp::SDF_LIT;
        const bool accum_op = pc.op == (uint32_t)DebugViewOp::PROXY_LIT_ACCUM || pc.op == (uint32_t)DebugViewOp::SDF_LIT_ACCUM;
        if (sdf_op || lit_op || accum_op || pc.op == (uint32_t)DebugViewOp::PROXY_TRACE) {
            auto* s_nodes = cl.graph->buffer("TraceStaticNodes");
            auto* s_instances = cl.graph->buffer("TraceStaticInstances");
            auto* d_nodes = cl.graph->buffer("TraceDynamicNodes");
            auto* d_instances = cl.graph->buffer("TraceDynamicInstances");
            struct {
                VkDeviceAddress camera_addr;
                VkDeviceAddress geometry_addr;
                VkDeviceAddress static_nodes;
                VkDeviceAddress static_instances;
                VkDeviceAddress dynamic_nodes;
                VkDeviceAddress dynamic_instances;
                VkDeviceAddress skinned;
                VkDeviceAddress materials;
                VkDeviceAddress light_addr;
                VkDeviceAddress terrain;
                VkDeviceAddress sdf;
                uint32_t static_count;
                uint32_t dynamic_count;
                uint32_t out_slot;
                uint32_t mode;
                uint32_t seed;
                uint32_t depth_index;
                uint32_t normal_emissive;
                uint32_t albedo_surface;
                uint32_t accum_count;
            } trace_pc{};
            static_assert(sizeof(trace_pc) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
            trace_pc.camera_addr = pc.camera_addr;
            trace_pc.geometry_addr = cl.graph->buffer("Geometry")->device_address;
            trace_pc.light_addr = cl.graph->buffer("DirectLight")->device_address;
            if (cl.graph->buffer_resource("TerrainHeights")) trace_pc.terrain = cl.graph->buffer("Terrain")->device_address;
            if (trace && s_nodes && s_instances) {
                trace_pc.static_nodes = s_nodes->device_address;
                trace_pc.static_instances = s_instances->device_address;
                trace_pc.static_count = trace->static_count;
            }
            if (trace && d_nodes && d_instances) {
                trace_pc.dynamic_nodes = d_nodes->device_address;
                trace_pc.dynamic_instances = d_instances->device_address;
                trace_pc.dynamic_count = trace->dynamic_count;
                if (auto* skinned = cl.graph->buffer("ProxySkinned")) trace_pc.skinned = skinned->device_address;
            }
            if (auto* materials = cl.graph->buffer("ProxyMaterials")) {
                trace_pc.materials = materials->device_address;
            }
            trace_pc.out_slot = pc.out_slot;
            trace_pc.seed = proxy_seed++;
            trace_pc.sdf = sdf_op ? SdfFeature::address(cl) : 0;
            if (lit_op || accum_op) {
                auto* normal = cl.graph->image("G_Normal");
                auto* albedo = cl.graph->image("G_Albedo");
                auto* surface = cl.graph->image("G_Surface");
                auto* emissive = cl.graph->image("G_Emissive");
                if (!normal || !albedo || !surface) return;
                trace_pc.mode = 1u;
                trace_pc.depth_index = pc.depth_index;
                trace_pc.normal_emissive = (normal->bindless_sampled & 0xFFFFu) | ((emissive ? emissive->bindless_sampled : 0xFFFFu) << 16);
                trace_pc.albedo_surface = (albedo->bindless_sampled & 0xFFFFu) | (surface->bindless_sampled << 16);
                if (accum_op) {
                    auto* acc = cl.graph->image("ProxyAccum");
                    if (!acc) return;
                    trace_pc.mode = 2u | (acc->bindless_storage << 16);
                    trace_pc.accum_count = accum_count;
                }
            }
            if (sdf_op) trace_pc.mode |= TRACE_MODE_SDF;
            cl.dd->command_bind_pipeline(cl.cmd, proxy_trace_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(trace_pc), &trace_pc);
            cl.dispatch("Proxy trace", gx, gy);
            return;
        }

        if (pc.op == (uint32_t)DebugViewOp::SUN_SHADOW || pc.op == (uint32_t)DebugViewOp::SHADOW_CASCADES || pc.op == (uint32_t)DebugViewOp::CONTACT_SHADOW) {
            struct {
                VkDeviceAddress camera;
                VkDeviceAddress light;
                VkDeviceAddress shadows;
                uint32_t depth_index;
                uint32_t normal_index;
                uint32_t out_slot;
                uint32_t op;
                uint32_t width;
                uint32_t height;
                uint32_t frame;
            } shadow_pc{};
            auto* light = cl.graph->buffer("DirectLight");
            auto* depth = cl.graph->image("G_Depth");
            auto* normal = cl.graph->image("G_Normal");
            if (!light || !depth || !normal) return;
            shadow_pc.camera = pc.camera_addr;
            shadow_pc.light = light->device_address;
            shadow_pc.shadows = SunShadowFeature::address(cl);
            shadow_pc.depth_index = depth->bindless_sampled;
            shadow_pc.normal_index = normal->bindless_sampled;
            shadow_pc.out_slot = pc.out_slot;
            shadow_pc.op = pc.op;
            shadow_pc.width = pc.width;
            shadow_pc.height = pc.height;
            shadow_pc.frame = (uint32_t)cl.graph->epoch;
            cl.dd->command_bind_pipeline(cl.cmd, shadow_debug_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(shadow_pc), &shadow_pc);
            cl.dispatch("Shadow debug", gx, gy);
            return;
        }

        if (d.inputs & DebugViewInputs::VOLUMETRICS) {
            auto* light = cl.graph->buffer("DirectLight");
            if (!light || pc.op == INVALID_OP) return;
            struct {
                VkDeviceAddress camera;
                VkDeviceAddress light;
                uint32_t depth_index;
                uint32_t out_slot;
                uint32_t op;
                uint32_t width;
                uint32_t height;
            } vol_pc{ pc.camera_addr, light->device_address, pc.depth_index, pc.out_slot, pc.op, pc.width, pc.height };
            cl.dd->command_bind_pipeline(cl.cmd, volumetrics_debug_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(vol_pc), &vol_pc);
            cl.dispatch("Volumetrics debug", gx, gy);
            return;
        }

        if (pc.op == (uint32_t)DebugViewOp::COPY) {
            struct {
                uint32_t src_index;
                uint32_t out_slot;
                uint32_t width;
                uint32_t height;
            } copy_pc{ pc.src_index, pc.out_slot, pc.width, pc.height };
            cl.dd->command_bind_pipeline(cl.cmd, viewport_copy_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(copy_pc), &copy_pc);
            cl.dispatch("Viewport copy", gx, gy);
            return;
        }

        cl.dd->command_bind_pipeline(cl.cmd, viewport_resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Viewport resolve", gx, gy);
    };
}

Error DebugViewFeature::create_resources()
{
    _create_overdraw_raster_passes();
    _create_viewport_resolve_pass();
    return Error::OK;
};

Error DebugViewFeature::create_pipelines()
{
    viewport_resolve_pipe = _compute_pipeline(L"SHADERS_EDITOR_DEBUG_VIEW_COMP", "editor/debug_view.comp");
    viewport_copy_pipe = _compute_pipeline(L"SHADERS_EDITOR_VIEWPORT_COPY_COMP", "editor/viewport_copy.comp");
    proxy_trace_pipe = _compute_pipeline(L"SHADERS_EDITOR_PROXY_TRACE_COMP", "editor/proxy_trace.comp");
    shadow_debug_pipe = _compute_pipeline(L"SHADERS_EDITOR_SHADOW_DEBUG_COMP", "editor/shadow_debug.comp");
    volumetrics_debug_pipe = _compute_pipeline(L"SHADERS_EDITOR_VOLUMETRICS_DEBUG_COMP", "editor/volumetrics_debug.comp");

    {
    VkRenderPass rp = ctx->graph->acquire_render_pass(overdraw_raster_pass);
    EmbeddedResource::Blob vs_blob = EmbeddedResource::load(L"SHADERS_RASTER_VISBUFFER_COMPACT_VERT");
    EmbeddedResource::Blob fs_blob = EmbeddedResource::load(L"SHADERS_EDITOR_OVERDRAW_FRAG");
    VkShaderModule vs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::VERTEX, .glsl = (const char*)vs_blob.data, .glsl_size = vs_blob.size, .name = "raster/visbuffer_compact.vert" });
    VkShaderModule fs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::FRAGMENT, .glsl = (const char*)fs_blob.data, .glsl_size = fs_blob.size, .name = "editor/overdraw.frag" });
    drivers::DeviceDriverVulkan::GraphicsPipelineCreateInfo pipeline_ci{};
    pipeline_ci.vertex_shader = vs; pipeline_ci.fragment_shader = fs; pipeline_ci.render_pass = rp;
    pipeline_ci.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    pipeline_ci.cull_mode = VK_CULL_MODE_FRONT_BIT;
    pipeline_ci.front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pipeline_ci.depth_test = false;
    pipeline_ci.depth_write = false;
    pipeline_ci.blend_modes = { drivers::DeviceDriverVulkan::BlendMode::ADDITIVE };
    pipeline_ci.name = "editor/overdraw_raster";
    overdraw_compact_pipe = ctx->dd->graphics_pipeline_create(pipeline_ci);
    pipeline_ci.cull_mode = VK_CULL_MODE_NONE;
    pipeline_ci.name = "editor/overdraw_raster_two_sided";
    overdraw_two_sided_pipe = ctx->dd->graphics_pipeline_create(pipeline_ci);
    ctx->dd->shader_free(vs);
    ctx->dd->shader_free(fs);
    }

    return Error::OK;
}

void DebugViewFeature::destroy_resources()
{
    ctx->dd->pipeline_free(overdraw_compact_pipe);
    ctx->dd->pipeline_free(overdraw_two_sided_pipe);
    ctx->dd->pipeline_free(viewport_resolve_pipe);
    ctx->dd->pipeline_free(viewport_copy_pipe);
    ctx->dd->pipeline_free(proxy_trace_pipe);
    ctx->dd->pipeline_free(shadow_debug_pipe);
    ctx->dd->pipeline_free(volumetrics_debug_pipe);
    _accum_collect(0, true);
    if (accum.image) ctx->dd->image_free(accum);
    accum = {};
}

void DebugViewFeature::_accum_fit(RenderGraph& g)
{
    float key[28];
    const CameraUniform& cam = ctx->frame->camera;
    std::memcpy(key, &cam.position, sizeof(float) * 4);
    std::memcpy(key + 4, cam.frustum_planes, sizeof(float) * 24);
    bool same = accum.image && accum.extent.width == g.width && accum.extent.height == g.height;
    for (uint32_t i = 0; same && i < 28; i++) same = std::fabs(key[i] - accum_key[i]) <= 1e-5f;
    std::memcpy(accum_key, key, sizeof(key));
    if (accum.image && (accum.extent.width != g.width || accum.extent.height != g.height)) {
        accum_retired.emplace_back(g.epoch, std::move(accum));
        accum = {};
    }
    if (!accum.image) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "proxy_accum";
        ci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = g.width;
        ci.fixed_height = g.height;
        ci.pool = ctx->dd->image_persistent_pool;
        accum = ctx->dd->image_create_dedicated(ci, { g.width, g.height });
    }
    accum_count = same ? accum_count + 1 : 0;
}

void DebugViewFeature::_accum_collect(uint64_t p_epoch, bool p_all)
{
    for (size_t i = 0; i < accum_retired.size();) {
        if (p_all || p_epoch >= accum_retired[i].first + ctx->graph->frame_count) {
            ctx->dd->image_free(accum_retired[i].second);
            accum_retired[i] = std::move(accum_retired.back());
            accum_retired.pop_back();
        } else {
            ++i;
        }
    }
}

void DebugViewFeature::build(RenderGraph& g)
{
    if (!enabled) return;
    pass_view = view < (uint32_t)DEBUG_VIEW_COUNT ? view : 0;
    overdraw_active = DEBUG_VIEWS[pass_view].op == DebugViewOp::OVERDRAW && g.buffer_resource("CompactDrawArgs");
    if (overdraw_active) {
        g.add(&overdraw_raster_pass);
        g.add(&overdraw_raster_pass_2);
    }
    const DebugView& d = DEBUG_VIEWS[pass_view];
    _accum_collect(g.epoch, false);
    accum_active = false;
    if ((d.op == DebugViewOp::PROXY_LIT_ACCUM || d.op == DebugViewOp::SDF_LIT_ACCUM) && ctx->frame && g.width && g.height) {
        _accum_fit(g);
        if (accum_op != (uint32_t)d.op) accum_count = 0;
        accum_op = (uint32_t)d.op;
        if (accum.image) {
            g.import_image("ProxyAccum", &accum, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, true);
            accum_active = true;
        }
    } else {
        accum_count = 0;
    }
    if (d.op == DebugViewOp::COPY && d.image && std::string_view(d.image) == "DisplayColor") return;
    g.add(&viewport_resolve_pass);
    if (water && d.water) water->add_debug(g, d.water);
};

}
