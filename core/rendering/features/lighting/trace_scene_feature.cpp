#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/scene_gpu.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/rendering/resources/material_cache.h>
#include <algorithm>

namespace lumen {

VkDeviceSize TraceSceneFeature::_node_bytes(uint32_t p_count)
{
    return (VkDeviceSize)std::max<uint32_t>(p_count, 2u) * sizeof(TlasNode);
}

VkDeviceSize TraceSceneFeature::_instance_bytes(uint32_t p_count)
{
    return (VkDeviceSize)std::max<uint32_t>(p_count, 1u) * sizeof(TraceInstance);
}

VkDeviceSize TraceSceneFeature::_scratch_bytes(uint32_t p_count)
{
    return (VkDeviceSize)tlas_scratch_words(std::max<uint32_t>(p_count, 1u)) * sizeof(uint32_t);
}

void TraceSceneFeature::_ensure_static(uint32_t p_count)
{
    if (static_capacity >= p_count && static_nodes.buffer && static_instances.buffer) return;
    const uint32_t capacity = std::max(p_count, static_capacity + static_capacity / 2);
    if (static_nodes.buffer || static_instances.buffer) ctx->dd->device_wait_idle();
    ctx->dd->buffer_free(static_nodes);
    ctx->dd->buffer_free(static_instances);
    static_nodes = ctx->dd->buffer_create({ .size = _node_bytes(capacity), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = true, .name = "tlas_static_nodes" });
    static_instances = ctx->dd->buffer_create({ .size = _instance_bytes(capacity), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = true, .name = "tlas_static_instances" });
    static_capacity = static_nodes.buffer && static_instances.buffer ? capacity : 0u;
    static_built = UINT64_MAX;
}

void TraceSceneFeature::_setup(RenderGraph::Builder& b, const char* p_nodes, const char* p_instances, const char* p_scratch)
{
    b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Instances", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    b.read_buffer("Transforms", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    b.write_buffer(p_scratch, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    b.write_buffer(p_nodes, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    b.write_buffer(p_instances, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static void _upload_chunks(RenderGraph::CommandList& cl, const char* p_name, const drivers::DeviceDriverVulkan::Buffer& p_buffer, const void* p_data, VkDeviceSize p_bytes);

static void _compute_barrier(RenderGraph::CommandList& cl, VkPipelineStageFlags2 p_src, VkAccessFlags2 p_src_access)
{
    VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = p_src;
    mb.srcAccessMask = p_src_access;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cl.cmd, &dep);
}

void TraceSceneFeature::_record(RenderGraph::CommandList& cl, uint32_t p_first, uint32_t p_count, const char* p_nodes, const char* p_instances, const char* p_scratch, VkDeviceAddress p_proxy_map, VkDeviceAddress p_remap)
{
    auto* nodes = cl.graph->buffer(p_nodes);
    auto* instances = cl.graph->buffer(p_instances);
    auto* scratch = cl.graph->buffer(p_scratch);
    if (!nodes || !instances || !scratch || p_count == 0) return;

    const uint32_t groups = tlas_groups(p_count);
    const VkDeviceSize flags_offset = (VkDeviceSize)(tlas_scratch_words(p_count) - p_count) * sizeof(uint32_t);
    cl.fill_buffer("TLAS bounds min", *scratch, 0xFFFFFFFFu, 0, 3 * sizeof(uint32_t));
    cl.fill_buffer("TLAS bounds max", *scratch, 0u, 3 * sizeof(uint32_t), 3 * sizeof(uint32_t));
    cl.fill_buffer("TLAS flags", *scratch, 0u, flags_offset, (VkDeviceSize)p_count * sizeof(uint32_t));
    _compute_barrier(cl, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    struct Push {
        VkDeviceAddress camera;
        VkDeviceAddress instances;
        VkDeviceAddress transforms;
        VkDeviceAddress geometry;
        VkDeviceAddress scratch;
        VkDeviceAddress nodes;
        VkDeviceAddress out_instances;
        VkDeviceAddress proxy_map;
        VkDeviceAddress remap;
        uint32_t first;
        uint32_t count;
        uint32_t mode;
        uint32_t shift;
    } pc{};
    pc.camera = cl.graph->buffer("Camera")->device_address;
    pc.instances = cl.graph->buffer("Instances")->device_address;
    pc.transforms = cl.graph->buffer("Transforms")->device_address;
    pc.geometry = cl.graph->buffer("Geometry")->device_address;
    pc.scratch = scratch->device_address;
    pc.nodes = nodes->device_address;
    pc.out_instances = instances->device_address;
    pc.proxy_map = p_proxy_map;
    pc.remap = p_remap;
    pc.first = p_first;
    pc.count = p_count;

    cl.dd->command_bind_pipeline(cl.cmd, build_pipe);
    auto step = [&](const char* p_name, uint32_t p_mode, uint32_t p_groups, uint32_t p_shift) {
        pc.mode = p_mode;
        pc.shift = p_shift;
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch(p_name, p_groups);
        _compute_barrier(cl, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    step("TLAS bounds", MODE_BOUNDS, groups, 0);
    step("TLAS morton", MODE_MORTON, groups, 0);
    for (uint32_t shift = 0; shift < TLAS_KEY_BITS; shift += TLAS_RADIX_BITS) {
        step("TLAS histogram", MODE_HISTOGRAM, groups, shift);
        step("TLAS scan", MODE_SCAN, 1, shift);
        step("TLAS scatter", MODE_SCATTER, groups, shift);
    }
    step("TLAS hierarchy", MODE_HIERARCHY, groups, 0);
    step("TLAS fit", MODE_FIT, groups, 0);
}

Error TraceSceneFeature::create_resources()
{
    material_pass.name = "ProxyMaterials";
    material_pass.category = PASS_CATEGORY_GI;
    material_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = (VkDeviceSize)std::max(material_count, 1u) * 4 * sizeof(uint32_t);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ci.device_local = true;
        b.create_buffer("ProxyMaterials", ci);
        b.read_buffer("Geometry", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer("ProxyMaterials", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    material_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress geometry;
            VkDeviceAddress out_materials;
            uint32_t count;
        } pc{};
        pc.geometry = cl.graph->buffer("Geometry")->device_address;
        pc.out_materials = cl.graph->buffer("ProxyMaterials")->device_address;
        pc.count = material_count;
        cl.dd->command_bind_pipeline(cl.cmd, material_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Proxy materials", (material_count + MATERIAL_GROUP - 1) / MATERIAL_GROUP);
    };

    static_pass.name = "TlasStatic";
    static_pass.category = PASS_CATEGORY_GI;
    static_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = _scratch_bytes(static_count);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ci.device_local = true;
        b.create_buffer("TlasStaticScratch", ci);
        _setup(b, "TraceStaticNodes", "TraceStaticInstances", "TlasStaticScratch");
    };
    static_pass.execute = [this](RenderGraph::CommandList& cl) {
        _record(cl, 0, static_count, "TraceStaticNodes", "TraceStaticInstances", "TlasStaticScratch", 0, 0);
        static_built = _static_version;
    };

    dynamic_pass.name = "TlasDynamic";
    dynamic_pass.category = PASS_CATEGORY_GI;
    dynamic_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ci.device_local = true;
        ci.size = _node_bytes(dynamic_count);
        b.create_buffer("TraceDynamicNodes", ci);
        ci.size = _instance_bytes(dynamic_count);
        b.create_buffer("TraceDynamicInstances", ci);
        ci.size = _scratch_bytes(dynamic_count);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        b.create_buffer("TlasDynamicScratch", ci);
        ci.size = (VkDeviceSize)std::max<uint32_t>(skinned_words, 4u) * sizeof(uint32_t);
        b.create_buffer("ProxySkinned", ci);
        ci.size = (VkDeviceSize)std::max<size_t>(refit_jobs.size(), 1) * sizeof(glm::uvec3);
        b.create_buffer("ProxySkinJobs", ci);
        ci.size = (VkDeviceSize)std::max<uint32_t>(dynamic_count, 1u) * sizeof(glm::uvec2);
        b.create_buffer("ProxyMap", ci);
        ci.size = (VkDeviceSize)std::max<uint32_t>(dynamic_count, 1u) * sizeof(uint32_t);
        b.create_buffer("TlasDynamicRemap", ci);
        const VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        const VkAccessFlags2 access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.write_buffer("ProxySkinned", stages, access);
        b.write_buffer("ProxySkinJobs", stages, access);
        b.write_buffer("ProxyMap", stages, access);
        b.write_buffer("TlasDynamicRemap", stages, access);
        _setup(b, "TraceDynamicNodes", "TraceDynamicInstances", "TlasDynamicScratch");
    };
    dynamic_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* remap = cl.graph->buffer("TlasDynamicRemap");
        if (remap) _upload_chunks(cl, "TLAS dynamic remap", *remap, dynamic_remap.data(), (VkDeviceSize)dynamic_remap.size() * sizeof(uint32_t));
        _refit(cl);
        auto* map = cl.graph->buffer("ProxyMap");
        _record(cl, 0, dynamic_count, "TraceDynamicNodes", "TraceDynamicInstances", "TlasDynamicScratch", map ? map->device_address : 0, remap ? remap->device_address : 0);
    };
    return Error::OK;
}

void TraceSceneFeature::_gather_dynamic(uint32_t p_dynamics)
{
    dynamic_remap.clear();
    refit_jobs.clear();
    proxy_map.clear();
    skinned_words = 0;
    _candidates.clear();
    FrameData& f = *ctx->frame;
    const vec3 camera = vec3(f.camera.position);
    const uint32_t statics = f.static_insts.count();
    const uint32_t count = std::min<uint32_t>(p_dynamics, (uint32_t)std::min(f.instances_scratch.size(), f.transforms_scratch.size()));
    for (uint32_t d = 0; d < count; d++) {
        const Instance& inst = f.instances_scratch[d];
        const GeometryPool::ProxyInfo* info = ctx->geometry->proxy_info(inst.mesh_id);
        const LMesh* mesh = ctx->geometry->get(inst.mesh_id);
        if (!info || info->nodes == 0 || !mesh) continue;
        const mat4& m = f.transforms_scratch[d].curr_mtx;
        const vec3 center = vec3(m * vec4(vec3(mesh->bounds_sphere), 1.0f));
        const float scale = std::max(glm::length(vec3(m[0])), std::max(glm::length(vec3(m[1])), glm::length(vec3(m[2]))));
        const float radius = mesh->bounds_sphere.w * scale;
        const float distance = glm::length(center - camera);
        if (distance > radius && radius < (distance - radius) * MIN_ANGULAR_SIZE) continue;
        const bool low = info->lod_offset && distance > radius && radius < (distance - radius) * LOD_ANGULAR_SIZE;
        const uint32_t proxy = mesh->proxy + (low ? info->lod_offset : 0u);
        const uint32_t nodes = low ? info->lod_nodes : info->nodes;
        const uint32_t vertices = low ? info->lod_vertices : info->vertices;
        const uint32_t compact = (uint32_t)dynamic_remap.size();
        dynamic_remap.push_back(statics + d);
        proxy_map.push_back(glm::uvec2(SKINNED_NONE, proxy));
        if (inst.skin_id != SKIN_NONE && info->skinned) _candidates.push_back({ distance, compact, nodes * (LMESH_PROXY_NODE_WORDS + LMESH_PROXY_BOX_WORDS) + vertices * LMESH_PROXY_VERTEX_WORDS, proxy });
    }
    dynamic_count = (uint32_t)dynamic_remap.size();
    std::sort(_candidates.begin(), _candidates.end(), [](const RefitCandidate& p_a, const RefitCandidate& p_b) { return p_a.distance < p_b.distance; });
    for (const RefitCandidate& c : _candidates) {
        if (skinned_words + c.words > SKINNED_BUDGET_WORDS) continue;
        proxy_map[c.dynamic_index].x = skinned_words;
        refit_jobs.push_back(glm::uvec3(dynamic_remap[c.dynamic_index], skinned_words, c.proxy));
        skinned_words += c.words;
    }
}

static void _upload_chunks(RenderGraph::CommandList& cl, const char* p_name, const drivers::DeviceDriverVulkan::Buffer& p_buffer, const void* p_data, VkDeviceSize p_bytes)
{
    const uint8_t* bytes = (const uint8_t*)p_data;
    for (VkDeviceSize at = 0; at < p_bytes; at += TraceSceneFeature::UPDATE_CHUNK_BYTES) {
        cl.update_buffer(p_name, p_buffer, bytes + at, std::min(TraceSceneFeature::UPDATE_CHUNK_BYTES, p_bytes - at), at);
    }
}

void TraceSceneFeature::_refit(RenderGraph::CommandList& cl)
{
    auto* skinned = cl.graph->buffer("ProxySkinned");
    auto* jobs = cl.graph->buffer("ProxySkinJobs");
    auto* map = cl.graph->buffer("ProxyMap");
    if (!skinned || !jobs || !map) return;
    _upload_chunks(cl, "Proxy map", *map, proxy_map.data(), (VkDeviceSize)proxy_map.size() * sizeof(glm::uvec2));
    _upload_chunks(cl, "Proxy skin jobs", *jobs, refit_jobs.data(), (VkDeviceSize)refit_jobs.size() * sizeof(glm::uvec3));
    _compute_barrier(cl, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (refit_jobs.empty()) return;

    struct Push {
        VkDeviceAddress camera;
        VkDeviceAddress geometry;
        VkDeviceAddress instances;
        VkDeviceAddress jobs;
        VkDeviceAddress skinned;
        uint32_t job_count;
    } pc{};
    pc.camera = cl.graph->buffer("Camera")->device_address;
    pc.geometry = cl.graph->buffer("Geometry")->device_address;
    pc.instances = cl.graph->buffer("Instances")->device_address;
    pc.jobs = jobs->device_address;
    pc.skinned = skinned->device_address;
    pc.job_count = (uint32_t)refit_jobs.size();
    cl.dd->command_bind_pipeline(cl.cmd, refit_pipe);
    cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
    cl.dispatch("Proxy refit", pc.job_count);
    _compute_barrier(cl, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

Error TraceSceneFeature::create_pipelines()
{
    build_pipe = _compute_pipeline(L"SHADERS_LIGHTING_TLAS_BUILD_COMP", "lighting/tlas_build.comp");
    refit_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PROXY_REFIT_COMP", "lighting/proxy_refit.comp");
    material_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PROXY_MATERIALS_COMP", "lighting/proxy_materials.comp");
    return Error::OK;
}

void TraceSceneFeature::destroy_resources()
{
    ctx->dd->pipeline_free(build_pipe);
    ctx->dd->pipeline_free(refit_pipe);
    ctx->dd->pipeline_free(material_pipe);
    ctx->dd->buffer_free(static_nodes);
    ctx->dd->buffer_free(static_instances);
    static_capacity = 0;
    static_built = UINT64_MAX;
}

void TraceSceneFeature::build(RenderGraph& g)
{
    static_count = 0;
    dynamic_count = 0;
    if (!enabled || !ctx->frame) return;
    FrameData& f = *ctx->frame;
    const uint32_t statics = f.static_insts.count();
    const uint32_t dynamics = f.instance_count > statics ? f.instance_count - statics : 0u;

    if (!f.ray_tracing && f.trace_view != TRACE_VIEW_PROXY) {
        material_count = ctx->materials ? (uint32_t)ctx->materials->materials.size() : 0u;
        if (material_count && statics) g.add(&material_pass);
        return;
    }
    if (statics) {
        _ensure_static(statics);
        if (static_capacity) {
            static_count = statics;
            g.import_buffer("TraceStaticNodes", &static_nodes, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
            g.import_buffer("TraceStaticInstances", &static_instances, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
            if (static_built != f.static_insts.version) {
                _static_version = f.static_insts.version;
                g.add(&static_pass);
            }
        }
    }
    if (dynamics) {
        _gather_dynamic(dynamics);
        if (dynamic_count) g.add(&dynamic_pass);
    }
    material_count = ctx->materials ? (uint32_t)ctx->materials->materials.size() : 0u;
    if (material_count && (statics || dynamics)) g.add(&material_pass);
}

}
