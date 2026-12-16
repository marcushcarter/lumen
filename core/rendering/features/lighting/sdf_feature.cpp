#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/rendering/resources/material_cache.h>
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
    return SDF_CLIPMAP_VOXEL * (float)(1u << p_level);
}

static void _upload(RenderGraph::CommandList& cl, const char* p_name, const drivers::DeviceDriverVulkan::Buffer& p_buffer, const void* p_data, VkDeviceSize p_bytes)
{
    const uint8_t* bytes = (const uint8_t*)p_data;
    for (VkDeviceSize at = 0; at < p_bytes; at += SdfFeature::UPLOAD_CHUNK_BYTES) {
        cl.update_buffer(p_name, p_buffer, bytes + at, std::min(SdfFeature::UPLOAD_CHUNK_BYTES, p_bytes - at), at);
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
}

void SdfFeature::_gather_instances()
{
    cpu_instances.clear();
    FrameData& f = *ctx->frame;
    const uint32_t count = std::min({ f.static_insts.count(), (uint32_t)f.static_insts.transforms.size(), (uint32_t)f.static_insts.bounds_min.size(), (uint32_t)f.static_insts.bounds_max.size() });
    for (uint32_t i = 0; i < count; i++) {
        const Instance& inst = f.static_insts.instances[i];
        const LMesh* mesh = ctx->geometry->get(inst.mesh_id);
        if (!mesh || mesh->sdf == GeometryPool::SDF_NONE) continue;
        const mat4& m = f.static_insts.transforms[i].curr_mtx;
        const float scale = std::min({ glm::length(vec3(m[0])), glm::length(vec3(m[1])), glm::length(vec3(m[2])) });
        if (!(scale > 0.0f)) continue;
        const mat4 inv = glm::inverse(m);
        SdfInstance s{};
        for (int r = 0; r < 3; r++) s.world_to_local[r] = vec4(inv[0][r], inv[1][r], inv[2][r], inv[3][r]);
        s.scale = scale;
        s.box_min = f.static_insts.bounds_min[i];
        s.box_max = f.static_insts.bounds_max[i];
        s.sdf = mesh->sdf;
        s.slot_base = inst.slot_base;
        s.tint = inst.tint;
        s.slot_count = mesh->slot_count;
        cpu_instances.push_back(s);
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
}

void SdfFeature::_add_box(uint32_t p_level, glm::ivec3 p_min, glm::uvec3 p_size)
{
    const float voxel = _level_voxel(p_level);
    const float band = voxel * SDF_CLIPMAP_BAND_VOXELS;
    const vec3 lo = vec3(p_min) * voxel - band;
    const vec3 hi = vec3(p_min + glm::ivec3(p_size)) * voxel + band;
    const float min_extent = p_level == 0 ? 0.0f : voxel * MIN_INSTANCE_VOXELS;
    Box box{ p_level, p_min, p_size, (uint32_t)list.size(), 0u };
    for (uint32_t i = 0; i < (uint32_t)cpu_instances.size(); i++) {
        const SdfInstance& s = cpu_instances[i];
        if (glm::any(glm::greaterThan(s.box_min, hi)) || glm::any(glm::lessThan(s.box_max, lo))) continue;
        const vec3 e = s.box_max - s.box_min;
        if (std::max({ e.x, e.y, e.z }) < min_extent) continue;
        list.push_back(i);
    }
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
        if (upload_instances) b.write_buffer(INSTANCES_NAME, COMPUTE_TRANSFER, READ_UPLOAD);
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
        auto* geometry = cl.graph->buffer("Geometry");
        auto* instance_buffer = cl.graph->buffer(INSTANCES_NAME);
        if (!list_buffer || !geometry || !instance_buffer) return;
        if (upload_instances) {
            _upload(cl, "Sdf instances", *instance_buffer, cpu_instances.data(), (VkDeviceSize)cpu_instances.size() * sizeof(SdfInstance));
            upload_instances = false;
        }
        _upload(cl, "Sdf update list", *list_buffer, list.data(), (VkDeviceSize)list.size() * sizeof(uint32_t));
        _transfer_to_compute(cl);

        struct Push {
            VkDeviceAddress geometry;
            VkDeviceAddress instances;
            VkDeviceAddress list;
            int32_t box_min[3];
            uint32_t list_first;
            uint32_t box_size[3];
            uint32_t list_count;
            float voxel;
            float band;
            uint32_t distance_slot;
            uint32_t material_slot;
            uint32_t resolution;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        pc.geometry = geometry->device_address;
        pc.instances = instance_buffer->device_address;
        pc.list = list_buffer->device_address;
        pc.resolution = SDF_CLIPMAP_RESOLUTION;
        cl.dd->command_bind_pipeline(cl.cmd, update_pipe);
        for (const Box& box : boxes) {
            for (int a = 0; a < 3; a++) {
                pc.box_min[a] = box.min[a];
                pc.box_size[a] = box.size[a];
            }
            pc.list_first = box.list_first;
            pc.list_count = box.list_count;
            pc.voxel = _level_voxel(box.level);
            pc.band = pc.voxel * SDF_CLIPMAP_BAND_VOXELS;
            pc.distance_slot = distance[box.level].bindless_storage;
            pc.material_slot = material[box.level].bindless_storage;
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("Sdf clipmap update", (box.size.x + SDF_UPDATE_TILE - 1) / SDF_UPDATE_TILE, (box.size.y + SDF_UPDATE_TILE - 1) / SDF_UPDATE_TILE, (box.size.z + SDF_UPDATE_TILE - 1) / SDF_UPDATE_TILE);
        }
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
    upload_instances = false;
    _invalidate();
}

void SdfFeature::build(RenderGraph& g)
{
    active = false;
    const FrameData* f = ctx->frame;
    if (!enabled || !f || f->dev || !f->lit || f->ray_tracing || !update_pipe.pipeline || !ctx->geometry || !sampler.sampler) {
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
        _gather_instances();
        _ensure_instances((uint32_t)cpu_instances.size());
        upload_instances = true;
        for (Level& level : levels) level.dirty = true;
    }
    if (!instances.buffer) {
        _invalidate();
        return;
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
