#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/rendering/resources/material_cache.h>
#include <core/rendering/resources/terrain_cache.h>
#include <algorithm>
#include <cmath>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkPipelineStageFlags2 COMPUTE_TRANSFER = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
static constexpr VkAccessFlags2 READ_UPLOAD = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;

static int32_t _floor_div(int32_t p_a, int32_t p_b)
{
    return p_a >= 0 ? p_a / p_b : -((-p_a + p_b - 1) / p_b);
}

static float _level_voxel(uint32_t p_level)
{
    return SDF_CLIPMAP_VOXELS[p_level];
}

static void _upload(RenderGraph::CommandList& cl, const char* p_name, const drivers::DeviceDriverVulkan::Buffer& p_buffer, const void* p_data, VkDeviceSize p_bytes, VkDeviceSize p_offset)
{
    const uint8_t* bytes = (const uint8_t*)p_data;
    for (VkDeviceSize at = 0; at < p_bytes; at += SdfFeature::UPLOAD_CHUNK_BYTES) {
        cl.update_buffer(p_name, p_buffer, bytes + at, std::min(SdfFeature::UPLOAD_CHUNK_BYTES, p_bytes - at), p_offset + at);
    }
}

static void _transfer_to_compute(RenderGraph::CommandList& cl)
{
    VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = COMPUTE;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cl.cmd, &dep);
}

void SdfFeature::read(RenderGraph::Builder& b, VkPipelineStageFlags2 p_stage)
{
    if (!b.graph->buffer_resource(CLIPMAP_NAME)) return;
    b.read_buffer(CLIPMAP_NAME, p_stage, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        for (const char* name : { DISTANCE_NAMES[l], MATERIAL_NAMES[l] }) {
            if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, p_stage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
    }
}

VkDeviceAddress SdfFeature::address(RenderGraph::CommandList& cl)
{
    auto* clipmap = cl.graph->buffer(CLIPMAP_NAME);
    return clipmap ? clipmap->device_address : 0;
}

bool SdfFeature::_ensure_images()
{
    if (distance[SDF_CLIPMAP_LEVELS - 1].image && material[SDF_CLIPMAP_LEVELS - 1].image) return true;
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = SDF_CLIPMAP_RESOLUTION;
        ci.fixed_height = SDF_CLIPMAP_RESOLUTION;
        ci.depth = SDF_CLIPMAP_RESOLUTION;
        if (!distance[l].image) {
            ci.format = VK_FORMAT_R16_SFLOAT;
            ci.name = "sdf_distance";
            distance[l] = ctx->dd->image_create_dedicated(ci, { SDF_CLIPMAP_RESOLUTION, SDF_CLIPMAP_RESOLUTION });
        }
        if (!material[l].image) {
            ci.format = VK_FORMAT_R32_UINT;
            ci.name = "sdf_material";
            material[l] = ctx->dd->image_create_dedicated(ci, { SDF_CLIPMAP_RESOLUTION, SDF_CLIPMAP_RESOLUTION });
        }
        if (!distance[l].image || !material[l].image) return false;
        levels[l] = {};
    }
    return true;
}

void SdfFeature::_ensure_instances(uint32_t p_count)
{
    const uint32_t count = std::max(p_count, 1u);
    if (instance_capacity >= count && instances.buffer) return;
    const uint32_t capacity = std::max(count, instance_capacity + instance_capacity / 2);
    if (instances.buffer) {
        ctx->dd->device_wait_idle();
        ctx->dd->buffer_free(instances);
    }
    instances = ctx->dd->buffer_create({ .size = (VkDeviceSize)capacity * sizeof(SdfInstance), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "sdf_instances" });
    instance_capacity = instances.buffer ? capacity : 0u;
    upload_static = true;
    upload_dynamic = true;
}

static uint64_t _hash_bytes(const void* p_data, size_t p_size, uint64_t p_hash = 1469598103934665603ull)
{
    const uint8_t* bytes = (const uint8_t*)p_data;
    for (size_t i = 0; i < p_size; i++) p_hash = (p_hash ^ bytes[i]) * 1099511628211ull;
    return p_hash;
}

static uint64_t _hash_instance(const SdfInstance& p_s)
{
    return _hash_bytes(&p_s, sizeof(p_s));
}

uint32_t SdfFeature::_instance_levels(const SdfInstance& p_s, bool p_dynamic) const
{
    const vec3 e = p_s.box_max - p_s.box_min;
    const float extent = std::max({ e.x, e.y, e.z });
    uint32_t mask = 1u;
    for (uint32_t l = 1; l < SDF_CLIPMAP_LEVELS; l++) {
        if (extent >= _level_voxel(l) * MIN_INSTANCE_VOXELS) mask |= 1u << l;
    }
    if (p_dynamic) mask &= (1u << DYNAMIC_LEVELS) - 1u;
    return mask;
}

bool SdfFeature::_make_instance(const Instance& p_inst, const mat4& p_model, SdfInstance& r_s) const
{
    if (p_inst.skin_id != SKIN_NONE) return false;
    const LMesh* mesh = ctx->geometry->get(p_inst.mesh_id);
    if (!mesh || mesh->sdf == GeometryPool::SDF_NONE) return false;
    const float scale = std::min({ glm::length(vec3(p_model[0])), glm::length(vec3(p_model[1])), glm::length(vec3(p_model[2])) });
    if (!(scale > 0.0f)) return false;
    const mat4 inv = glm::inverse(p_model);
    r_s = {};
    for (int r = 0; r < 3; r++) r_s.world_to_local[r] = vec4(inv[0][r], inv[1][r], inv[2][r], inv[3][r]);
    const vec3 half = mesh->pos_extent * 0.5f;
    const vec3 center = vec3(p_model * vec4(mesh->pos_min + half, 1.0f));
    const vec3 radius = glm::abs(vec3(p_model[0])) * half.x + glm::abs(vec3(p_model[1])) * half.y + glm::abs(vec3(p_model[2])) * half.z;
    r_s.box_min = center - radius;
    r_s.box_max = center + radius;
    r_s.scale = scale;
    r_s.sdf = mesh->sdf;
    r_s.slot_base = p_inst.slot_base;
    r_s.tint = p_inst.tint;
    r_s.slot_count = mesh->slot_count;
    return true;
}

void SdfFeature::_gather_static()
{
    FrameData& f = *ctx->frame;
    const uint32_t count = std::min(f.static_insts.count(), (uint32_t)f.static_insts.transforms.size());
    cpu_instances.clear();
    instance_levels.clear();
    static_to_cpu.assign(count, UINT32_MAX);
    _scratch_tracked.clear();
    for (uint32_t i = 0; i < count; i++) {
        const Instance& inst = f.static_insts.instances[i];
        SdfInstance s;
        if (!_make_instance(inst, f.static_insts.transforms[i].curr_mtx, s)) continue;
        const uint32_t mask = _instance_levels(s, false);
        static_to_cpu[i] = (uint32_t)cpu_instances.size();
        cpu_instances.push_back(s);
        instance_levels.push_back(mask);
        _scratch_tracked[inst.entity_id] = { s.box_min, s.box_max, _hash_instance(s), mask };
    }
    static_count = (uint32_t)cpu_instances.size();
    uint32_t changes = 0;
    _diff(static_tracked, _scratch_tracked, changes);
    std::swap(static_tracked, _scratch_tracked);
    if (changes > STATIC_REGION_LIMIT) {
        for (Level& level : levels) level.dirty = true;
        regions.clear();
    }
    upload_static = true;
    upload_dynamic = true;
}

void SdfFeature::_dirty_move(uint32_t p_levels, vec3 p_old_lo, vec3 p_old_hi, vec3 p_lo, vec3 p_hi)
{
    const bool overlap = glm::all(glm::lessThanEqual(p_old_lo, p_hi)) && glm::all(glm::greaterThanEqual(p_old_hi, p_lo));
    if (overlap) {
        _dirty_world(p_levels, glm::min(p_old_lo, p_lo), glm::max(p_old_hi, p_hi));
    } else {
        _dirty_world(p_levels, p_old_lo, p_old_hi);
        _dirty_world(p_levels, p_lo, p_hi);
    }
}

bool SdfFeature::_moved(const mat4& p_baked, const mat4& p_model, float p_voxel)
{
    if (glm::length(vec3(p_model[3]) - vec3(p_baked[3])) > p_voxel * DYNAMIC_MOVE_VOXELS) return true;
    for (int a = 0; a < 3; a++) {
        const float lb = glm::length(vec3(p_baked[a]));
        const float lm = glm::length(vec3(p_model[a]));
        if (!(lb > 0.0f) || !(lm > 0.0f)) return true;
        if (std::abs(lm - lb) > lb * DYNAMIC_SCALE_TOLERANCE) return true;
        if (glm::dot(vec3(p_baked[a]) / lb, vec3(p_model[a]) / lm) < DYNAMIC_TURN_COS) return true;
    }
    return false;
}

void SdfFeature::_gather_dynamic()
{
    FrameData& f = *ctx->frame;
    cpu_instances.resize(static_count);
    instance_levels.resize(static_count);
    dynamic_frame++;
    uint64_t hash = _hash_bytes(&static_count, sizeof(static_count));
    const uint32_t count = std::min((uint32_t)f.instances_scratch.size(), (uint32_t)f.transforms_scratch.size());
    for (uint32_t i = 0; i < count; i++) {
        const Instance& inst = f.instances_scratch[i];
        const mat4& model = f.transforms_scratch[i].curr_mtx;
        SdfInstance s;
        if (!_make_instance(inst, model, s)) continue;
        const uint32_t mask = _instance_levels(s, true);
        cpu_instances.push_back(s);
        instance_levels.push_back(mask);
        hash = _hash_bytes(&s, sizeof(s), hash);
        const uint64_t content = _hash_bytes(&s.sdf, sizeof(uint32_t) * 4);
        auto [it, inserted] = dynamic_tracked.try_emplace(inst.entity_id);
        DynamicTracked& t = it->second;
        for (uint32_t l = 0; l < DYNAMIC_LEVELS; l++) {
            const uint32_t bit = 1u << l;
            const bool want = (mask & bit) != 0;
            const bool had = !inserted && (t.levels & bit) != 0;
            Baked& b = t.baked[l];
            if (!want) {
                if (had) _dirty_world(bit, b.lo, b.hi);
                continue;
            }
            if (!had) {
                _dirty_world(bit, s.box_min, s.box_max);
            } else if (content != t.content || _moved(b.model, model, _level_voxel(l))) {
                _dirty_move(bit, b.lo, b.hi, s.box_min, s.box_max);
            } else {
                continue;
            }
            b = { model, s.box_min, s.box_max };
        }
        t.content = content;
        t.levels = mask;
        t.seen = dynamic_frame;
    }
    for (auto it = dynamic_tracked.begin(); it != dynamic_tracked.end();) {
        if (it->second.seen == dynamic_frame) {
            ++it;
            continue;
        }
        for (uint32_t l = 0; l < DYNAMIC_LEVELS; l++) {
            if (it->second.levels & (1u << l)) _dirty_world(1u << l, it->second.baked[l].lo, it->second.baked[l].hi);
        }
        it = dynamic_tracked.erase(it);
    }
    if (hash != dynamic_hash) {
        dynamic_hash = hash;
        upload_dynamic = true;
    }
}

void SdfFeature::_diff(std::unordered_map<uint32_t, Tracked>& r_old, std::unordered_map<uint32_t, Tracked>& r_new, uint32_t& r_changes)
{
    for (const auto& [key, n] : r_new) {
        auto it = r_old.find(key);
        if (it == r_old.end()) {
            _dirty_world(n.levels, n.lo, n.hi);
            r_changes++;
            continue;
        }
        const Tracked& o = it->second;
        if (o.hash == n.hash) continue;
        r_changes++;
        _dirty_move(o.levels | n.levels, o.lo, o.hi, n.lo, n.hi);
    }
    for (const auto& [key, o] : r_old) {
        if (r_new.find(key) != r_new.end()) continue;
        _dirty_world(o.levels, o.lo, o.hi);
        r_changes++;
    }
}

void SdfFeature::_dirty_world(uint32_t p_levels, vec3 p_lo, vec3 p_hi)
{
    const int32_t n = (int32_t)SDF_CLIPMAP_RESOLUTION;
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        if (!(p_levels & (1u << l))) continue;
        const Level& level = levels[l];
        if (!level.valid || level.dirty) continue;
        const float voxel = _level_voxel(l);
        const float pad = voxel * (SDF_CLIPMAP_BAND_VOXELS + SDF_CLIPMAP_THICKEN_VOXELS[l] + REGION_PAD_VOXELS);
        const glm::ivec3 lo = glm::ivec3(glm::floor((p_lo - pad) / voxel));
        const glm::ivec3 hi = glm::ivec3(glm::ceil((p_hi + pad) / voxel));
        if (glm::any(glm::greaterThanEqual(lo, level.origin + n)) || glm::any(glm::lessThanEqual(hi, level.origin))) continue;
        regions.push_back({ l, lo, hi });
    }
}

void SdfFeature::_invalidate()
{
    for (Level& level : levels) {
        level.valid = false;
        level.dirty = true;
    }
    boxes.clear();
    list.clear();
    regions.clear();
}

void SdfFeature::_add_box(uint32_t p_level, glm::ivec3 p_min, glm::uvec3 p_size)
{
    const float voxel = _level_voxel(p_level);
    const float band = voxel * SDF_CLIPMAP_BAND_VOXELS;
    const vec3 lo = vec3(p_min) * voxel - band;
    const vec3 hi = vec3(p_min + glm::ivec3(p_size)) * voxel + band;
    Box box{ p_level, p_min, p_size, (uint32_t)list.size(), 0u };
    const uint32_t bit = 1u << p_level;
    auto test = [&](uint32_t p_index) {
        if (!(instance_levels[p_index] & bit)) return;
        const SdfInstance& s = cpu_instances[p_index];
        if (glm::any(glm::greaterThan(s.box_min, hi)) || glm::any(glm::lessThan(s.box_max, lo))) return;
        list.push_back(p_index);
    };
    if (static_count) {
        const vec4 planes[6] = {
            vec4(1.0f, 0.0f, 0.0f, -lo.x), vec4(-1.0f, 0.0f, 0.0f, hi.x),
            vec4(0.0f, 1.0f, 0.0f, -lo.y), vec4(0.0f, -1.0f, 0.0f, hi.y),
            vec4(0.0f, 0.0f, 1.0f, -lo.z), vec4(0.0f, 0.0f, -1.0f, hi.z),
        };
        _candidates.clear();
        ctx->frame->static_insts.bvh.cull(planes, _candidates);
        for (uint32_t c : _candidates) {
            if (c < static_to_cpu.size() && static_to_cpu[c] != UINT32_MAX) test(static_to_cpu[c]);
        }
    }
    for (uint32_t i = static_count; i < (uint32_t)cpu_instances.size(); i++) test(i);
    box.list_count = (uint32_t)list.size() - box.list_first;
    boxes.push_back(box);
}

void SdfFeature::_schedule()
{
    boxes.clear();
    list.clear();
    const vec3 camera = vec3(ctx->frame->camera.position);
    const int32_t n = (int32_t)SDF_CLIPMAP_RESOLUTION;
    uint32_t rebuilds = 0;
    bool rebuilt[SDF_CLIPMAP_LEVELS] = {};
    gpu.level_count = SDF_CLIPMAP_LEVELS;
    gpu.resolution = SDF_CLIPMAP_RESOLUTION;
    gpu.sampler_index = sampler.bindless_sampler;
    gpu.valid_mask = 0;
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        const float voxel = _level_voxel(l);
        const glm::ivec3 cell = glm::ivec3(glm::floor(camera / voxel));
        const glm::ivec3 want = glm::ivec3(_floor_div(cell.x, SNAP_VOXELS), _floor_div(cell.y, SNAP_VOXELS), _floor_div(cell.z, SNAP_VOXELS)) * SNAP_VOXELS - n / 2;
        Level& level = levels[l];
        const glm::ivec3 delta = want - level.origin;
        const bool jumped = glm::any(glm::greaterThanEqual(glm::abs(delta), glm::ivec3(n)));
        if ((level.dirty || !level.valid || jumped) && rebuilds < REBUILDS_PER_FRAME) {
            rebuilds++;
            rebuilt[l] = true;
            level.origin = want;
            level.dirty = false;
            level.valid = true;
            _add_box(l, want, glm::uvec3(n));
        } else if (jumped || !level.valid) {
            level.valid = false;
            level.dirty = true;
        } else if (delta != glm::ivec3(0)) {
            for (int a = 0; a < 3; a++) {
                if (delta[a] == 0) continue;
                glm::ivec3 box_min = want;
                glm::uvec3 box_size = glm::uvec3(n);
                if (delta[a] > 0) {
                    box_min[a] = level.origin[a] + n;
                    box_size[a] = (uint32_t)delta[a];
                } else {
                    box_size[a] = (uint32_t)-delta[a];
                }
                _add_box(l, box_min, box_size);
            }
            level.origin = want;
        }
        SdfLevelGpu& g = gpu.levels[l];
        g.voxel = voxel;
        g.band = voxel * SDF_CLIPMAP_BAND_VOXELS;
        g.min = vec3(level.origin + 1) * voxel;
        g.max = vec3(level.origin + n - 1) * voxel;
        g.distance_index = distance[l].bindless_sampled;
        g.material_index = material[l].bindless_sampled;
        if (level.valid) gpu.valid_mask |= 1u << l;
    }

    uint64_t used = 0;
    size_t keep = 0;
    for (size_t i = 0; i < regions.size(); i++) {
        const Region r = regions[i];
        const Level& level = levels[r.level];
        if (!level.valid || level.dirty || rebuilt[r.level]) continue;
        const glm::ivec3 lo = glm::max(r.min, level.origin);
        const glm::ivec3 hi = glm::min(r.max, level.origin + n);
        if (glm::any(glm::lessThanEqual(hi, lo))) continue;
        const glm::uvec3 size = glm::uvec3(hi - lo);
        const uint64_t voxels = (uint64_t)size.x * size.y * size.z;
        if (used > 0 && used + voxels > REGION_VOXEL_BUDGET) {
            regions[keep++] = r;
            continue;
        }
        used += voxels;
        _add_box(r.level, lo, size);
    }
    regions.resize(keep);

    gpu_boxes.clear();
    group_count = 0;
    for (const Box& box : boxes) {
        const glm::uvec3 groups = (box.size + SDF_UPDATE_TILE - 1u) / SDF_UPDATE_TILE;
        const float voxel = _level_voxel(box.level);
        gpu_boxes.push_back({ box.min, box.list_first, box.size, box.list_count, voxel, voxel * SDF_CLIPMAP_BAND_VOXELS, SDF_CLIPMAP_THICKEN_VOXELS[box.level], group_count, distance[box.level].bindless_storage, material[box.level].bindless_storage, groups.x, groups.y });
        group_count += groups.x * groups.y * groups.z;
    }
}


Error SdfFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.name = "sdf_clipmap_sampler";
    sampler = ctx->dd->sampler_create(sci);

    material_pass.name = "SurfaceMaterials";
    material_pass.category = PASS_CATEGORY_GI;
    material_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = (VkDeviceSize)std::max(material_count, 1u) * 4 * sizeof(uint32_t);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ci.device_local = true;
        b.create_buffer(MATERIALS_NAME, ci);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer(MATERIALS_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    material_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress geometry;
            VkDeviceAddress out_materials;
            uint32_t count;
        } pc{};
        pc.geometry = cl.graph->buffer("Geometry")->device_address;
        pc.out_materials = cl.graph->buffer(MATERIALS_NAME)->device_address;
        pc.count = material_count;
        cl.dd->command_bind_pipeline(cl.cmd, material_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surface materials", (material_count + MATERIAL_GROUP - 1) / MATERIAL_GROUP);
    };

    update_pass.name = "SdfClipmapUpdate";
    update_pass.category = PASS_CATEGORY_GI;
    update_pass.never_cull = true;
    update_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = sizeof(SdfClipmapGpu);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ci.device_local = true;
        b.create_buffer(CLIPMAP_NAME, ci);
        b.write_buffer(CLIPMAP_NAME, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        if (boxes.empty()) return;
        ci.size = (VkDeviceSize)std::max<size_t>(list.size(), 1) * sizeof(uint32_t);
        b.create_buffer(LIST_NAME, ci);
        b.write_buffer(LIST_NAME, COMPUTE_TRANSFER, READ_UPLOAD);
        ci.size = (VkDeviceSize)std::max<size_t>(gpu_boxes.size(), 1) * sizeof(UpdateBox);
        b.create_buffer(BOXES_NAME, ci);
        b.write_buffer(BOXES_NAME, COMPUTE_TRANSFER, READ_UPLOAD);
        if (b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        if (upload_static || upload_dynamic) b.write_buffer(INSTANCES_NAME, COMPUTE_TRANSFER, READ_UPLOAD);
        else b.read_buffer(INSTANCES_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        uint32_t written = 0;
        for (const Box& box : boxes) written |= 1u << box.level;
        for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
            if (!(written & (1u << l))) continue;
            b.write_image(DISTANCE_NAMES[l], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            b.write_image(MATERIAL_NAMES[l], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        }
    };
    update_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* clipmap = cl.graph->buffer(CLIPMAP_NAME);
        if (!clipmap) return;
        cl.update_buffer("Sdf clipmap", *clipmap, &gpu, sizeof(gpu));
        if (boxes.empty()) return;
        auto* list_buffer = cl.graph->buffer(LIST_NAME);
        auto* box_buffer = cl.graph->buffer(BOXES_NAME);
        auto* geometry = cl.graph->buffer("Geometry");
        auto* instance_buffer = cl.graph->buffer(INSTANCES_NAME);
        if (!list_buffer || !box_buffer || !geometry || !instance_buffer || !group_count) return;
        if (upload_static && static_count) _upload(cl, "Sdf static instances", *instance_buffer, cpu_instances.data(), (VkDeviceSize)static_count * sizeof(SdfInstance), 0);
        if (upload_dynamic && cpu_instances.size() > static_count) _upload(cl, "Sdf dynamic instances", *instance_buffer, cpu_instances.data() + static_count, (VkDeviceSize)(cpu_instances.size() - static_count) * sizeof(SdfInstance), (VkDeviceSize)static_count * sizeof(SdfInstance));
        upload_static = false;
        upload_dynamic = false;
        if (!list.empty()) _upload(cl, "Sdf update list", *list_buffer, list.data(), (VkDeviceSize)list.size() * sizeof(uint32_t), 0);
        _upload(cl, "Sdf update boxes", *box_buffer, gpu_boxes.data(), (VkDeviceSize)gpu_boxes.size() * sizeof(UpdateBox), 0);
        _transfer_to_compute(cl);

        struct Push {
            VkDeviceAddress geometry;
            VkDeviceAddress instances;
            VkDeviceAddress list;
            VkDeviceAddress terrain;
            VkDeviceAddress boxes;
            uint32_t box_count;
            uint32_t group_count;
            uint32_t resolution;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        pc.geometry = geometry->device_address;
        pc.instances = instance_buffer->device_address;
        pc.list = list_buffer->device_address;
        auto* terrain = cl.graph->buffer("TerrainHeights") ? cl.graph->buffer("Terrain") : nullptr;
        pc.terrain = terrain ? terrain->device_address : 0;
        pc.boxes = box_buffer->device_address;
        pc.box_count = (uint32_t)gpu_boxes.size();
        pc.group_count = group_count;
        pc.resolution = SDF_CLIPMAP_RESOLUTION;
        cl.dd->command_bind_pipeline(cl.cmd, update_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Sdf clipmap update", std::min(group_count, DISPATCH_WIDTH), (group_count + DISPATCH_WIDTH - 1) / DISPATCH_WIDTH);
    };
    return Error::OK;
}

Error SdfFeature::create_pipelines()
{
    update_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SDF_CLIPMAP_UPDATE_COMP", "lighting/sdf_clipmap_update.comp");
    material_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFACE_MATERIALS_COMP", "lighting/surface_materials.comp");
    return Error::OK;
}

void SdfFeature::destroy_resources()
{
    if (update_pipe.pipeline) ctx->dd->pipeline_free(update_pipe);
    update_pipe = {};
    if (material_pipe.pipeline) ctx->dd->pipeline_free(material_pipe);
    material_pipe = {};
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        if (distance[l].image) ctx->dd->image_free(distance[l]);
        if (material[l].image) ctx->dd->image_free(material[l]);
        distance[l] = {};
        material[l] = {};
    }
    ctx->dd->buffer_free(instances);
    instance_capacity = 0;
    if (sampler.sampler) ctx->dd->sampler_free(sampler);
    sampler = {};
    static_version = UINT64_MAX;
    geometry_version = UINT64_MAX;
    terrain_signature = UINT64_MAX;
    upload_static = false;
    upload_dynamic = false;
    static_count = 0;
    dynamic_hash = 0;
    cpu_instances.clear();
    instance_levels.clear();
    static_to_cpu.clear();
    static_tracked.clear();
    dynamic_tracked.clear();
    _invalidate();
}

void SdfFeature::build(RenderGraph& g)
{
    active = false;
    const FrameData* f = ctx->frame;
    if (!enabled || !f || f->dev || !(f->world_sdf || (f->lit && !f->ray_tracing))) return;
    if (!update_pipe.pipeline || !ctx->geometry || !sampler.sampler) {
        _invalidate();
        return;
    }
    if (!_ensure_images()) {
        _invalidate();
        return;
    }
    FrameData& frame = *ctx->frame;
    if (frame.static_insts.version != static_version || ctx->geometry->version != geometry_version) {
        static_version = frame.static_insts.version;
        geometry_version = ctx->geometry->version;
        _gather_static();
    }
    _gather_dynamic();
    _ensure_instances((uint32_t)cpu_instances.size());
    const uint64_t terrain = ctx->terrain ? ctx->terrain->signature : 0;
    if (terrain != terrain_signature) {
        terrain_signature = terrain;
        for (Level& level : levels) level.dirty = true;
    }
    if (!instances.buffer) {
        _invalidate();
        return;
    }
    if (regions.size() > REGION_LIMIT) {
        for (Level& level : levels) level.dirty = true;
        regions.clear();
    }
    _schedule();
    for (uint32_t l = 0; l < SDF_CLIPMAP_LEVELS; l++) {
        g.import_image(DISTANCE_NAMES[l], &distance[l], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(MATERIAL_NAMES[l], &material[l], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_buffer(INSTANCES_NAME, &instances, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    g.add(&update_pass);
    material_count = ctx->materials ? (uint32_t)ctx->materials->materials.size() : 0u;
    if (material_count) g.add(&material_pass);
    active = true;
}

}
