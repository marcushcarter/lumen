#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/scene/components.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

static void _box_world(const mat4& p_m, const vec3& p_min, const vec3& p_max, vec3& r_min, vec3& r_max)
{
    const vec3 c = vec3(p_m * vec4((p_min + p_max) * 0.5f, 1.0f));
    const vec3 h = (p_max - p_min) * 0.5f;
    vec3 e(0.0f);
    for (int r = 0; r < 3; r++) e[r] = std::abs(p_m[0][r]) * h.x + std::abs(p_m[1][r]) * h.y + std::abs(p_m[2][r]) * h.z;
    r_min = c - e;
    r_max = c + e;
}

static float _min_scale(const mat4& p_m)
{
    return std::max(std::min(length(vec3(p_m[0])), std::min(length(vec3(p_m[1])), length(vec3(p_m[2])))), 1e-6f);
}

static void _rows(const mat4& p_world_to_local, vec4* r_rows)
{
    for (int r = 0; r < 3; r++) r_rows[r] = vec4(p_world_to_local[0][r], p_world_to_local[1][r], p_world_to_local[2][r], p_world_to_local[3][r]);
}

void GlobalSdfFeature::_create_passes()
{
    clear_pass.name = "GlobalSdfClear";
    clear_pass.category = PASS_CATEGORY_GI;
    clear_pass.setup = [](RenderGraph::Builder& b) {
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.write_buffer("GlobalSdf", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* buffer = cl.graph->buffer("GlobalSdf");
        if (!buffer) return;
        auto* terrain = cl.graph->buffer("Terrain");
        struct Push {
            VkDeviceAddress sdf;
            VkDeviceAddress info;
            VkDeviceAddress terrain;
            uint32_t total;
        } pc{ buffer->device_address, info_address(), terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, LEVELS * RES * RES * RES };
        cl.dd->command_bind_pipeline(cl.cmd, clear_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        const uint32_t groups = (pc.total + 63) / 64;
        cl.dispatch("Global SDF clear", std::min(groups, CLEAR_GROUPS_X), (groups + CLEAR_GROUPS_X - 1) / CLEAR_GROUPS_X);
    };

    stamp_pass.name = "GlobalSdfStamp";
    stamp_pass.category = PASS_CATEGORY_GI;
    stamp_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer("GlobalSdf", COMPUTE, STORAGE_RW);
    };
    stamp_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* buffer = cl.graph->buffer("GlobalSdf");
        auto* geometry = cl.graph->buffer("Geometry");
        if (!buffer || !geometry || jobs.empty() || slot >= job_buffers.size()) return;
        struct Push {
            VkDeviceAddress sdf;
            VkDeviceAddress info;
            VkDeviceAddress jobs;
            VkDeviceAddress geometry;
        } pc{ buffer->device_address, info_address(), job_buffers[slot].device_address, geometry->device_address };
        cl.dd->command_bind_pipeline(cl.cmd, stamp_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Global SDF stamp", (uint32_t)jobs.size());
    };
}

void GlobalSdfFeature::_gather_items()
{
    items.clear();
    const FrameData& f = *ctx->frame;
    const GeometryPool& geo = *ctx->geometry;

    auto add_mesh = [&](const Instance& p_instance, const mat4& p_model, bool p_static_bounds, const vec3& p_min, const vec3& p_max) {
        const MeshSdfPool::Mesh* m = geo.sdf.get(p_instance.mesh_id);
        if (!m) return;
        Item it{};
        _rows(inverse(p_model), it.job.world_to_local);
        it.job.data = m->buffer.device_address;
        it.job.dims = m->dims;
        it.job.voxel = m->voxel;
        it.job.origin = m->origin;
        it.job.scale = _min_scale(p_model);
        it.job.slot_base = p_instance.slot_base;
        it.job.kind = JOB_MESH;
        it.tint = p_instance.tint;
        if (p_static_bounds) {
            it.bounds_min = p_min;
            it.bounds_max = p_max;
        } else {
            _box_world(p_model, m->bounds_min, m->bounds_max, it.bounds_min, it.bounds_max);
        }
        items.push_back(it);
    };

    for (size_t i = 0; i < f.static_insts.instances.size(); i++) {
        const bool bounds = i < f.static_insts.bounds_min.size() && i < f.static_insts.bounds_max.size();
        add_mesh(f.static_insts.instances[i], f.static_insts.transforms[i].curr_mtx, bounds, bounds ? f.static_insts.bounds_min[i] : vec3(0.0f), bounds ? f.static_insts.bounds_max[i] : vec3(0.0f));
    }

    std::unordered_map<uint32_t, const PoseComponent*> poses;
    for (const FrameData::SkinJob& j : f.skin_jobs) poses[j.skin_id] = j.pose;

    const size_t dynamic = std::min(f.instances_scratch.size(), f.transforms_scratch.size());
    for (size_t i = 0; i < dynamic; i++) {
        const Instance& inst = f.instances_scratch[i];
        const mat4& model = f.transforms_scratch[i].curr_mtx;
        if (inst.skin_id == SKIN_NONE) {
            add_mesh(inst, model, false, vec3(0.0f), vec3(0.0f));
            continue;
        }
        const auto it = poses.find(inst.skin_id);
        const std::vector<GeometryPool::JointBox>* boxes = geo.joint_boxes(inst.mesh_id);
        if (it == poses.end() || !it->second || !boxes) continue;
        const std::vector<mat4>& skin = it->second->skin;
        for (size_t j = 0; j < boxes->size() && j < skin.size(); j++) {
            const GeometryPool::JointBox& b = (*boxes)[j];
            if (b.min.x > b.max.x) continue;
            const vec3 center = (b.min + b.max) * 0.5f;
            const mat4 world = model * skin[j] * translate(mat4(1.0f), center);
            Item box{};
            _rows(inverse(world), box.job.world_to_local);
            box.job.scale = _min_scale(world);
            box.job.slot_base = inst.slot_base;
            box.job.box_half = glm::max((b.max - b.min) * (0.5f * JOINT_BOX_SCALE), vec3(1e-3f));
            box.job.kind = JOB_BOX;
            box.tint = inst.tint;
            _box_world(world, -box.job.box_half, box.job.box_half, box.bounds_min, box.bounds_max);
            items.push_back(box);
        }
    }
}

void GlobalSdfFeature::_build_jobs()
{
    jobs.clear();
    gpu_items.clear();
    const vec3 camera = vec3(ctx->frame->camera.position);
    info = {};
    info.level_count = LEVELS;
    info.res = RES;
    info.band = BAND;
    for (uint32_t l = 0; l < LEVELS; l++) {
        const float voxel = BASE_VOXEL * float(1u << l);
        const vec3 origin = glm::floor(camera / voxel) * voxel - vec3(float(RES / 2) * voxel);
        info.level[l] = vec4(origin, voxel);
    }

    for (const Item& it : items) {
        if (gpu_items.size() >= MAX_ITEMS) break;
        const uint32_t item_index = (uint32_t)gpu_items.size();
        ItemGpu g{};
        for (int r = 0; r < 3; r++) g.world_to_local[r] = it.job.world_to_local[r];
        g.data = it.job.data;
        g.dims = it.job.dims;
        g.voxel = it.job.voxel;
        g.origin = it.job.origin;
        g.slot_base = it.job.slot_base;
        g.tint = it.tint;
        g.kind = it.job.kind;
        g.scale = it.job.scale;
        g.expand = it.job.kind == JOB_MESH ? MESH_EXPAND_VOXELS * it.job.voxel * it.job.scale : 0.0f;
        g.box_half = it.job.box_half;
        g.bounds_min = it.bounds_min;
        g.bounds_max = it.bounds_max;
        gpu_items.push_back(g);
        const vec3 size = it.bounds_max - it.bounds_min;
        const float longest = std::max(size.x, std::max(size.y, size.z));
        for (uint32_t l = 0; l < LEVELS; l++) {
            const float voxel = info.level[l].w;
            if (l > 0 && longest < voxel * SMALL_VOXELS) continue;
            const vec3 origin = vec3(info.level[l]);
            const float margin = BAND * voxel;
            const vec3 lo = (it.bounds_min - margin - origin) / voxel;
            const vec3 hi = (it.bounds_max + margin - origin) / voxel;
            ivec3 i0, i1;
            bool empty = false;
            for (int k = 0; k < 3; k++) {
                i0[k] = std::max((int)std::ceil(lo[k]), 0);
                i1[k] = std::min((int)std::floor(hi[k]), (int)RES - 1);
                if (i0[k] > i1[k]) empty = true;
            }
            if (empty) continue;
            for (int z = i0.z; z <= i1.z; z += (int)CHUNK) {
                for (int y = i0.y; y <= i1.y; y += (int)CHUNK) {
                    for (int x = i0.x; x <= i1.x; x += (int)CHUNK) {
                        if (jobs.size() >= MAX_JOBS) return;
                        JobGpu j = it.job;
                        j.item = item_index;
                        j.level = l;
                        j.base = ivec3(x, y, z);
                        j.count = uvec3(std::min(x + (int)CHUNK, i1.x + 1) - x, std::min(y + (int)CHUNK, i1.y + 1) - y, std::min(z + (int)CHUNK, i1.z + 1) - z);
                        jobs.push_back(j);
                    }
                }
            }
        }
    }
}

void GlobalSdfFeature::_build_near()
{
    const uint32_t cells = NEAR_RES * NEAR_RES * NEAR_RES;
    const vec3 camera = vec3(ctx->frame->camera.position);
    const vec3 origin = glm::floor(camera / NEAR_CELL) * NEAR_CELL - vec3(float(NEAR_RES / 2) * NEAR_CELL);
    info.near_origin = vec4(origin, NEAR_CELL);
    info.near_res = NEAR_RES;
    info.near_margin = NEAR_CELL;
    near_counts.assign(cells, 0u);
    near_offsets.assign(cells + 1, 0u);

    auto range = [&](const ItemGpu& p_item, ivec3& r_lo, ivec3& r_hi) {
        const float margin = NEAR_CELL + p_item.expand;
        const vec3 lo = (p_item.bounds_min - margin - origin) / NEAR_CELL;
        const vec3 hi = (p_item.bounds_max + margin - origin) / NEAR_CELL;
        for (int k = 0; k < 3; k++) {
            r_lo[k] = std::max((int)std::floor(lo[k]), 0);
            r_hi[k] = std::min((int)std::floor(hi[k]), (int)NEAR_RES - 1);
            if (r_lo[k] > r_hi[k]) return false;
        }
        return true;
    };
    auto cell_index = [&](int x, int y, int z) { return ((uint32_t)z * NEAR_RES + (uint32_t)y) * NEAR_RES + (uint32_t)x; };

    uint64_t total = 0;
    for (const ItemGpu& item : gpu_items) {
        ivec3 lo, hi;
        if (!range(item, lo, hi)) continue;
        for (int z = lo.z; z <= hi.z; z++)
            for (int y = lo.y; y <= hi.y; y++)
                for (int x = lo.x; x <= hi.x; x++) near_counts[cell_index(x, y, z)]++;
    }
    for (uint32_t c = 0; c < cells; c++) {
        total += near_counts[c];
        near_offsets[c + 1] = (uint32_t)std::min<uint64_t>(total, NEAR_MAX_ENTRIES);
    }
    near_entries.assign(near_offsets[cells], 0u);
    std::vector<uint32_t> cursor(near_offsets.begin(), near_offsets.end() - 1);
    for (uint32_t i = 0; i < (uint32_t)gpu_items.size(); i++) {
        ivec3 lo, hi;
        if (!range(gpu_items[i], lo, hi)) continue;
        for (int z = lo.z; z <= hi.z; z++) {
            for (int y = lo.y; y <= hi.y; y++) {
                for (int x = lo.x; x <= hi.x; x++) {
                    const uint32_t c = cell_index(x, y, z);
                    if (cursor[c] < near_offsets[c + 1]) near_entries[cursor[c]++] = i;
                }
            }
        }
    }
}

Error GlobalSdfFeature::create_resources()
{
    const uint32_t frames = std::max(ctx->graph->frame_count, 1u);
    sdf = ctx->dd->buffer_create({ .size = (VkDeviceSize)LEVELS * RES * RES * RES * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = true, .name = "global_sdf" });
    LUMEN_ERR_FAIL_COND_V(!sdf.buffer, Error::FAILED);
    info_buffers.resize(frames);
    job_buffers.resize(frames);
    item_buffers.resize(frames);
    near_offset_buffers.resize(frames);
    near_item_buffers.resize(frames);
    for (uint32_t i = 0; i < frames; i++) {
        info_buffers[i] = ctx->dd->buffer_create({ .size = sizeof(InfoGpu), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "global_sdf_info" });
        job_buffers[i] = ctx->dd->buffer_create({ .size = (VkDeviceSize)MAX_JOBS * sizeof(JobGpu), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "global_sdf_jobs" });
        item_buffers[i] = ctx->dd->buffer_create({ .size = (VkDeviceSize)MAX_ITEMS * sizeof(ItemGpu), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "global_sdf_items" });
        near_offset_buffers[i] = ctx->dd->buffer_create({ .size = (VkDeviceSize)(NEAR_RES * NEAR_RES * NEAR_RES + 1) * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "global_sdf_near_offsets" });
        near_item_buffers[i] = ctx->dd->buffer_create({ .size = (VkDeviceSize)NEAR_MAX_ENTRIES * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "global_sdf_near_items" });
        LUMEN_ERR_FAIL_COND_V(!info_buffers[i].mapped || !job_buffers[i].mapped || !item_buffers[i].mapped || !near_offset_buffers[i].mapped || !near_item_buffers[i].mapped, Error::FAILED);
    }
    _create_passes();
    return Error::OK;
}

Error GlobalSdfFeature::create_pipelines()
{
    clear_pipe = _compute_pipeline(L"SHADERS_SDF_GLOBAL_SDF_CLEAR_COMP", "sdf/global_sdf_clear.comp");
    stamp_pipe = _compute_pipeline(L"SHADERS_SDF_GLOBAL_SDF_STAMP_COMP", "sdf/global_sdf_stamp.comp");
    return Error::OK;
}

void GlobalSdfFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &clear_pipe, &stamp_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->buffer_free(sdf);
    for (drivers::DeviceDriverVulkan::Buffer& b : info_buffers) ctx->dd->buffer_free(b);
    for (drivers::DeviceDriverVulkan::Buffer& b : job_buffers) ctx->dd->buffer_free(b);
    for (drivers::DeviceDriverVulkan::Buffer& b : item_buffers) ctx->dd->buffer_free(b);
    for (drivers::DeviceDriverVulkan::Buffer& b : near_offset_buffers) ctx->dd->buffer_free(b);
    for (drivers::DeviceDriverVulkan::Buffer& b : near_item_buffers) ctx->dd->buffer_free(b);
    near_offset_buffers.clear();
    near_item_buffers.clear();
    info_buffers.clear();
    job_buffers.clear();
    item_buffers.clear();
    active = false;
}

void GlobalSdfFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->sdf_view || !ctx->geometry || !sdf.buffer || !clear_pipe.pipeline || !stamp_pipe.pipeline || info_buffers.empty()) return;
    slot = g.current_frame % (uint32_t)info_buffers.size();
    _gather_items();
    _build_jobs();
    _build_near();
    info.item_count = (uint32_t)gpu_items.size();
    info.items = item_buffers[slot].device_address;
    info.near_offsets = near_offset_buffers[slot].device_address;
    info.near_items = near_item_buffers[slot].device_address;
    std::memcpy(near_offset_buffers[slot].mapped, near_offsets.data(), near_offsets.size() * sizeof(uint32_t));
    if (!near_entries.empty()) std::memcpy(near_item_buffers[slot].mapped, near_entries.data(), near_entries.size() * sizeof(uint32_t));
    if (!gpu_items.empty()) std::memcpy(item_buffers[slot].mapped, gpu_items.data(), gpu_items.size() * sizeof(ItemGpu));
    std::memcpy(info_buffers[slot].mapped, &info, sizeof(info));
    if (!jobs.empty()) std::memcpy(job_buffers[slot].mapped, jobs.data(), jobs.size() * sizeof(JobGpu));
    g.import_buffer("GlobalSdf", &sdf, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    g.add(&clear_pass);
    g.add(&stamp_pass);
    active = true;
}

}
