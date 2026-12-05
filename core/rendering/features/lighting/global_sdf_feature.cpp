#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/scene/components.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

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

static int _mod(int p_v, int p_m)
{
    const int r = p_v % p_m;
    return r < 0 ? r + p_m : r;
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
        b.write_buffer("GlobalSdf", COMPUTE, STORAGE_RW);
    };
    clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* buffer = cl.graph->buffer("GlobalSdf");
        if (!buffer || clear_jobs.empty() || slot >= clear_job_buffers.size()) return;
        auto* terrain = cl.graph->buffer("Terrain");
        struct Push {
            VkDeviceAddress sdf;
            VkDeviceAddress info;
            VkDeviceAddress terrain;
            VkDeviceAddress jobs;
        } pc{ buffer->device_address, info_address(), terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, clear_job_buffers[slot].device_address };
        cl.dd->command_bind_pipeline(cl.cmd, clear_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Global SDF clear", (uint32_t)clear_jobs.size());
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
    groups.clear();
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
    std::vector<Item> joints;

    const size_t dynamic = std::min(f.instances_scratch.size(), f.transforms_scratch.size());
    for (size_t i = 0; i < dynamic; i++) {
        const Instance& inst = f.instances_scratch[i];
        const mat4& model = f.transforms_scratch[i].curr_mtx;
        if (inst.skin_id != SKIN_NONE) {
            const auto it = poses.find(inst.skin_id);
            const std::vector<GeometryPool::JointBox>* boxes = geo.joint_boxes(inst.mesh_id);
            if (it != poses.end() && it->second && boxes) {
                const std::vector<mat4>& skin = it->second->skin;
                for (size_t j = 0; j < boxes->size() && j < skin.size(); j++) {
                    const GeometryPool::JointBox& b = (*boxes)[j];
                    if (b.min.x > b.max.x) continue;
                    const vec3 extent = (b.max - b.min) * (0.5f * JOINT_BOX_SCALE);
                    if (std::max(extent.x, std::max(extent.y, extent.z)) < JOINT_BOX_MIN) continue;
                    const vec3 center = (b.min + b.max) * 0.5f;
                    const mat4 world = model * skin[j] * translate(mat4(1.0f), center);
                    Item box{};
                    _rows(inverse(world), box.job.world_to_local);
                    box.job.scale = _min_scale(world);
                    box.job.slot_base = inst.slot_base;
                    box.job.box_half = glm::max((b.max - b.min) * (0.5f * JOINT_BOX_SCALE), vec3(1e-3f));
                    box.job.kind = JOB_BOX;
                    box.tint = inst.tint;
                    box.owner = inst.entity_id;
                    _box_world(world, -box.job.box_half, box.job.box_half, box.bounds_min, box.bounds_max);
                    joints.push_back(box);
                }
            }
            continue;
        }
        const size_t first = items.size();
        uint64_t signature = _mix(_mix(0xcbf29ce484222325ull, inst.mesh_id), inst.slot_base);
        signature = _mix_bytes(signature, &model, sizeof(model));
        add_mesh(inst, model, false, vec3(0.0f), vec3(0.0f));
        if (items.size() == first) continue;
        Group g{};
        g.key = ((uint64_t)inst.entity_id << 32) | inst.mesh_id;
        g.signature = _mix(signature, items.size() - first);
        g.bounds_min = vec3(FLT_MAX);
        g.bounds_max = vec3(-FLT_MAX);
        for (size_t k = first; k < items.size(); k++) {
            g.bounds_min = glm::min(g.bounds_min, items[k].bounds_min);
            g.bounds_max = glm::max(g.bounds_max, items[k].bounds_max);
        }
        groups.push_back(g);
    }
    items.insert(items.end(), joints.begin(), joints.end());
}

void GlobalSdfFeature::_assign_items()
{
    gpu_items.clear();
    for (const Item& it : items) {
        if (gpu_items.size() >= MAX_ITEMS) break;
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
    }
    gpu_bounds.resize(gpu_items.size());
    for (size_t i = 0; i < gpu_items.size(); i++) {
        float owner;
        std::memcpy(&owner, &items[i].owner, sizeof(owner));
        gpu_bounds[i] = { vec4(gpu_items[i].bounds_min, gpu_items[i].expand), vec4(gpu_items[i].bounds_max, owner) };
    }
}

void GlobalSdfFeature::_update_levels(bool p_full)
{
    const vec3 camera = vec3(ctx->frame->camera.position);
    info = {};
    info.level_count = LEVELS;
    info.res = RES;
    info.band = BAND;
    const int res = (int)RES;
    for (uint32_t l = 0; l < LEVELS; l++) {
        const float voxel = BASE_VOXEL * float(1u << l);
        const ivec3 origin = ivec3(glm::floor(camera / voxel)) - ivec3(res / 2);
        const ivec3 delta = origin - level_origin[l];
        level_origin[l] = origin;
        info.level[l] = vec4(vec3(origin) * voxel, voxel);
        info.wrap[l] = uvec4((uint32_t)_mod(origin.x, res), (uint32_t)_mod(origin.y, res), (uint32_t)_mod(origin.z, res), 0u);
        if (p_full || std::abs(delta.x) >= res || std::abs(delta.y) >= res || std::abs(delta.z) >= res) {
            updates.push_back({ l, ivec3(0), ivec3(res - 1) });
            continue;
        }
        for (int a = 0; a < 3; a++) {
            if (delta[a] == 0) continue;
            Box b{ l, ivec3(0), ivec3(res - 1) };
            if (delta[a] > 0) b.lo[a] = res - delta[a];
            else b.hi[a] = -delta[a] - 1;
            updates.push_back(b);
        }
    }
}

void GlobalSdfFeature::_dirty_world(const vec3& p_min, const vec3& p_max)
{
    for (uint32_t l = 0; l < LEVELS; l++) {
        const float voxel = info.level[l].w;
        const vec3 origin = vec3(info.level[l]);
        const float margin = (BAND + DIRTY_MARGIN_VOXELS) * voxel;
        Box b{ l, ivec3(0), ivec3(0) };
        bool empty = false;
        for (int k = 0; k < 3; k++) {
            b.lo[k] = std::max((int)std::floor((p_min[k] - margin - origin[k]) / voxel), 0);
            b.hi[k] = std::min((int)std::ceil((p_max[k] + margin - origin[k]) / voxel), (int)RES - 1);
            if (b.lo[k] > b.hi[k]) empty = true;
        }
        if (!empty) updates.push_back(b);
    }
}

void GlobalSdfFeature::_track_groups(bool p_all_dirty)
{
    std::unordered_map<uint64_t, Tracked> next;
    next.reserve(groups.size());
    for (const Group& g : groups) {
        const auto it = tracked.find(g.key);
        if (it == tracked.end()) {
            _dirty_world(g.bounds_min, g.bounds_max);
        } else {
            if (p_all_dirty || it->second.signature != g.signature) {
                _dirty_world(it->second.bounds_min, it->second.bounds_max);
                _dirty_world(g.bounds_min, g.bounds_max);
            }
            tracked.erase(it);
        }
        next[g.key] = { g.signature, g.bounds_min, g.bounds_max };
    }
    for (const auto& entry : tracked) _dirty_world(entry.second.bounds_min, entry.second.bounds_max);
    tracked = std::move(next);
}

void GlobalSdfFeature::_build_jobs()
{
    jobs.clear();
    clear_jobs.clear();
    for (const Box& b : updates) {
        for (int z = b.lo.z; z <= b.hi.z; z += (int)CHUNK) {
            for (int y = b.lo.y; y <= b.hi.y; y += (int)CHUNK) {
                for (int x = b.lo.x; x <= b.hi.x; x += (int)CHUNK) {
                    if (clear_jobs.size() >= MAX_JOBS) break;
                    ClearJobGpu c{};
                    c.base = ivec3(x, y, z);
                    c.level = b.level;
                    c.count = uvec3(std::min(x + (int)CHUNK, b.hi.x + 1) - x, std::min(y + (int)CHUNK, b.hi.y + 1) - y, std::min(z + (int)CHUNK, b.hi.z + 1) - z);
                    clear_jobs.push_back(c);
                }
            }
        }
    }

    for (uint32_t i = 0; i < (uint32_t)gpu_items.size(); i++) {
        const Item& it = items[i];
        if (it.job.kind == JOB_BOX) continue;
        const vec3 size = it.bounds_max - it.bounds_min;
        const float longest = std::max(size.x, std::max(size.y, size.z));
        for (const Box& b : updates) {
            const uint32_t l = b.level;
            const float voxel = info.level[l].w;
            if (l > 0 && longest < voxel * SMALL_VOXELS) continue;
            const vec3 origin = vec3(info.level[l]);
            const float margin = BAND * voxel;
            ivec3 i0, i1;
            bool empty = false;
            for (int k = 0; k < 3; k++) {
                i0[k] = std::max((int)std::ceil((it.bounds_min[k] - margin - origin[k]) / voxel), b.lo[k]);
                i1[k] = std::min((int)std::floor((it.bounds_max[k] + margin - origin[k]) / voxel), b.hi[k]);
                if (i0[k] > i1[k]) empty = true;
            }
            if (empty) continue;
            for (int z = i0.z; z <= i1.z; z += (int)CHUNK) {
                for (int y = i0.y; y <= i1.y; y += (int)CHUNK) {
                    for (int x = i0.x; x <= i1.x; x += (int)CHUNK) {
                        if (jobs.size() >= MAX_JOBS) return;
                        JobGpu j = it.job;
                        j.item = i;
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

    for (const ItemGpu& item : gpu_items) {
        ivec3 lo, hi;
        if (!range(item, lo, hi)) continue;
        for (int z = lo.z; z <= hi.z; z++)
            for (int y = lo.y; y <= hi.y; y++)
                for (int x = lo.x; x <= hi.x; x++) near_counts[cell_index(x, y, z)]++;
    }
    uint64_t total = 0;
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
    auto host = [&](VkDeviceSize p_size, const char* p_name) {
        return ctx->dd->buffer_create({ .size = p_size, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = p_name });
    };
    for (uint32_t i = 0; i < frames; i++) {
        info_buffers.push_back(host(sizeof(InfoGpu), "global_sdf_info"));
        job_buffers.push_back(host((VkDeviceSize)MAX_JOBS * sizeof(JobGpu), "global_sdf_jobs"));
        clear_job_buffers.push_back(host((VkDeviceSize)MAX_JOBS * sizeof(ClearJobGpu), "global_sdf_clear_jobs"));
        item_buffers.push_back(host((VkDeviceSize)MAX_ITEMS * sizeof(ItemGpu), "global_sdf_items"));
        bounds_buffers.push_back(host((VkDeviceSize)MAX_ITEMS * sizeof(ItemBoundsGpu), "global_sdf_item_bounds"));
        near_offset_buffers.push_back(host((VkDeviceSize)(NEAR_RES * NEAR_RES * NEAR_RES + 1) * sizeof(uint32_t), "global_sdf_near_offsets"));
        near_item_buffers.push_back(host((VkDeviceSize)NEAR_MAX_ENTRIES * sizeof(uint32_t), "global_sdf_near_items"));
        LUMEN_ERR_FAIL_COND_V(!info_buffers[i].mapped || !job_buffers[i].mapped || !clear_job_buffers[i].mapped || !item_buffers[i].mapped || !bounds_buffers[i].mapped || !near_offset_buffers[i].mapped || !near_item_buffers[i].mapped, Error::FAILED);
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
    for (std::vector<drivers::DeviceDriverVulkan::Buffer>* list : { &info_buffers, &job_buffers, &clear_job_buffers, &item_buffers, &bounds_buffers, &near_offset_buffers, &near_item_buffers }) {
        for (drivers::DeviceDriverVulkan::Buffer& b : *list) ctx->dd->buffer_free(b);
        list->clear();
    }
    tracked.clear();
    valid = false;
    active = false;
}

void GlobalSdfFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !(f->sdf_view || f->lit) || !ctx->geometry || !sdf.buffer || !clear_pipe.pipeline || !stamp_pipe.pipeline || info_buffers.empty()) {
        valid = false;
        return;
    }
    slot = g.current_frame % (uint32_t)info_buffers.size();
    _gather_items();
    _assign_items();

    const bool terrain = g.buffer_resource("Terrain") && g.buffer_resource("TerrainHeights");
    const bool full = !valid || f->static_insts.version != last_static_version || ctx->geometry->sdf.version != last_sdf_version || terrain != last_terrain;
    uint64_t order = 0xcbf29ce484222325ull;
    for (const Group& gr : groups) order = _mix(order, gr.key);
    const bool reordered = order != last_group_order;
    last_static_version = f->static_insts.version;
    last_sdf_version = ctx->geometry->sdf.version;
    last_terrain = terrain;
    last_group_order = order;

    updates.clear();
    _update_levels(full);
    if (full) tracked.clear();
    _track_groups(reordered);
    if (full) updates.resize(LEVELS);
    _build_jobs();
    _build_near();
    info.item_count = (uint32_t)gpu_items.size();
    info.items = item_buffers[slot].device_address;
    info.near_offsets = near_offset_buffers[slot].device_address;
    info.near_items = near_item_buffers[slot].device_address;
    info.item_bounds = bounds_buffers[slot].device_address;
    if (!gpu_bounds.empty()) std::memcpy(bounds_buffers[slot].mapped, gpu_bounds.data(), gpu_bounds.size() * sizeof(ItemBoundsGpu));

    std::memcpy(info_buffers[slot].mapped, &info, sizeof(info));
    if (!gpu_items.empty()) std::memcpy(item_buffers[slot].mapped, gpu_items.data(), gpu_items.size() * sizeof(ItemGpu));
    if (!jobs.empty()) std::memcpy(job_buffers[slot].mapped, jobs.data(), jobs.size() * sizeof(JobGpu));
    if (!clear_jobs.empty()) std::memcpy(clear_job_buffers[slot].mapped, clear_jobs.data(), clear_jobs.size() * sizeof(ClearJobGpu));
    std::memcpy(near_offset_buffers[slot].mapped, near_offsets.data(), near_offsets.size() * sizeof(uint32_t));
    if (!near_entries.empty()) std::memcpy(near_item_buffers[slot].mapped, near_entries.data(), near_entries.size() * sizeof(uint32_t));

    g.import_buffer("GlobalSdf", &sdf, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (!clear_jobs.empty()) g.add(&clear_pass);
    if (!jobs.empty()) g.add(&stamp_pass);
    valid = true;
    active = true;
}

}
