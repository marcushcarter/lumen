#include <core/rendering/features/lighting/rt_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/resources/geometry_pool.h>
#include <algorithm>

namespace lumen {

static constexpr uint32_t TEMPORAL_HISTORY = 1u << 0;
static constexpr const char* SLOW_NAMES[2] = { "GI_RtAccum", "GI_RtAccumPrev" };
static constexpr const char* FAST_NAMES[2] = { "GI_RtFast", "GI_RtFastPrev" };
static constexpr const char* GUIDE_NAMES[2] = { "GI_RtGuide", "GI_RtGuidePrev" };
static constexpr const char* MOMENT_NAMES[2] = { "GI_RtMoments", "GI_RtMomentsPrev" };
static constexpr const char* CASCADE_IMAGES[2] = { "SunCascade0", "SunCascade1" };
static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
static constexpr uint32_t SURFEL_CAPACITY = 1u << 17;
static constexpr uint32_t SURFEL_CELL_CAPACITY = 1u << 18;
static constexpr uint32_t SURFEL_CELL_BUCKET = 8;
static constexpr VkDeviceSize SURFEL_STRIDE = 216;
static constexpr uint32_t SURFEL_ENTITY_CAPACITY = 1u << 16;
static constexpr VkDeviceSize SURFEL_CELL_STRIDE = 80;
static constexpr uint32_t SURFEL_SPAWN_TILE = 16;
static constexpr VkDeviceSize SURFEL_HEADER = 256;
static constexpr VkDeviceSize SURFEL_STATS_OFFSET = 128;
static constexpr VkDeviceSize SURFEL_KEYS_OFFSET = SURFEL_HEADER;
static constexpr VkDeviceSize SURFEL_CELLS_OFFSET = SURFEL_KEYS_OFFSET + (VkDeviceSize)SURFEL_CELL_CAPACITY * sizeof(uint32_t);
static constexpr VkDeviceSize SURFEL_ENTRIES_OFFSET = SURFEL_CELLS_OFFSET + (VkDeviceSize)SURFEL_CELL_CAPACITY * SURFEL_CELL_STRIDE;
static constexpr VkDeviceSize SURFEL_FREE_OFFSET = SURFEL_ENTRIES_OFFSET + (VkDeviceSize)SURFEL_CAPACITY * SURFEL_STRIDE;
static constexpr VkDeviceSize SURFEL_ENTITY_OFFSET = (SURFEL_FREE_OFFSET + (1 + (VkDeviceSize)SURFEL_CAPACITY) * sizeof(uint32_t) + 15) & ~(VkDeviceSize)15;
static constexpr VkDeviceSize SURFEL_ENTITY_SIZE = (VkDeviceSize)SURFEL_ENTITY_CAPACITY * 4 * sizeof(uint32_t);
static constexpr VkDeviceSize SURFEL_CACHE_SIZE = SURFEL_ENTITY_OFFSET + SURFEL_ENTITY_SIZE;
static constexpr VkDeviceSize SURFEL_LIST_SIZE = (4 + (VkDeviceSize)SURFEL_CAPACITY) * sizeof(uint32_t);
static constexpr uint32_t SURFEL_MAINTAIN_INIT = 0;
static constexpr uint32_t SURFEL_MAINTAIN_SURFELS = 1;
static constexpr uint32_t SURFEL_MAINTAIN_CELLS = 2;

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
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

static uint32_t _groups(int32_t p_count)
{
    return ((uint32_t)p_count + 7) / 8;
}

static void _read_scene(RenderGraph::Builder& b)
{
    b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("RtScene", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtSkinPositions")) b.read_buffer("RtSkinPositions", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtSkinNodes")) b.read_buffer("RtSkinNodes", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtTlas")) b.read_buffer("RtTlas", COMPUTE, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
        b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }
}

static VkDeviceAddress _terrain(RenderGraph::CommandList& cl)
{
    auto* terrain = cl.graph->buffer("Terrain");
    return terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
}

void RtGiFeature::_create_surfel_passes()
{
    surfel_clear_pass.name = "RtGiSurfelClear";
    surfel_clear_pass.category = PASS_CATEGORY_GI;
    surfel_clear_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("RtGiSurfels", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        b.write_buffer("RtGiSurfelList", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    surfel_clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        const uint32_t stats[2] = { 0u, 0u };
        cl.update_buffer("Surfel stats clear", surfel_cache, stats, sizeof(stats), SURFEL_STATS_OFFSET);
        if (surfel_reset) {
            const uint32_t args[4] = { 0u, 1u, 1u, 0u };
            cl.fill_buffer("Surfel keys clear", surfel_cache, 0u, SURFEL_KEYS_OFFSET, SURFEL_CELLS_OFFSET - SURFEL_KEYS_OFFSET);
            cl.fill_buffer("Surfel cells clear", surfel_cache, 0xFFFFFFFFu, SURFEL_CELLS_OFFSET, SURFEL_ENTRIES_OFFSET - SURFEL_CELLS_OFFSET);
            cl.fill_buffer("Surfel pool clear", surfel_cache, 0u, SURFEL_ENTRIES_OFFSET, SURFEL_FREE_OFFSET - SURFEL_ENTRIES_OFFSET);
            cl.fill_buffer("Surfel entity map clear", surfel_cache, 0u, SURFEL_ENTITY_OFFSET, SURFEL_ENTITY_SIZE);
            cl.update_buffer("Surfel list clear", surfel_list, args, sizeof(args), 0);
            surfel_reset = false;
            surfel_header = true;
        }
        if (!surfel_header) return;
        struct Header {
            VkDeviceAddress keys;
            VkDeviceAddress cells;
            VkDeviceAddress entries;
            VkDeviceAddress free;
            VkDeviceAddress list;
            VkDeviceAddress stats;
            VkDeviceAddress entity_map;
            uint32_t cell_mask;
            uint32_t capacity;
            uint32_t budget;
            uint32_t entity_capacity;
        } header{ surfel_cache.device_address + SURFEL_KEYS_OFFSET, surfel_cache.device_address + SURFEL_CELLS_OFFSET, surfel_cache.device_address + SURFEL_ENTRIES_OFFSET, surfel_cache.device_address + SURFEL_FREE_OFFSET, surfel_list.device_address, surfel_cache.device_address + SURFEL_STATS_OFFSET, surfel_cache.device_address + SURFEL_ENTITY_OFFSET, SURFEL_CELL_CAPACITY / SURFEL_CELL_BUCKET - 1, SURFEL_CAPACITY, surfel_budget, SURFEL_ENTITY_CAPACITY };
        static_assert(sizeof(Header) <= SURFEL_STATS_OFFSET);
        cl.update_buffer("Surfel cache header", surfel_cache, &header, sizeof(header), 0);
        surfel_header = false;
    };

    auto maintain = [this](RenderGraph::Pass& r_pass, const char* p_name, uint32_t p_mode) {
        r_pass.name = p_name;
        r_pass.category = PASS_CATEGORY_GI;
        r_pass.setup = [](RenderGraph::Builder& b) {
            b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            if (b.graph->buffer_resource("Transforms")) b.read_buffer("Transforms", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
        };
        r_pass.execute = [this, p_name, p_mode](RenderGraph::CommandList& cl) {
            auto* camera = cl.graph->buffer("Camera");
            if (!camera) return;
            if (p_mode == SURFEL_MAINTAIN_INIT) {
                if (!surfel_init) return;
                surfel_init = false;
            }
            auto* transforms = cl.graph->buffer("Transforms");
            struct Push {
                VkDeviceAddress camera;
                VkDeviceAddress surfel_cache;
                VkDeviceAddress transforms;
                uint32_t frame;
                uint32_t mode;
            } pc{ camera->device_address, surfel_cache.device_address, transforms ? transforms->device_address : 0, frame, p_mode };
            const uint32_t count = p_mode == SURFEL_MAINTAIN_CELLS ? SURFEL_CELL_CAPACITY : SURFEL_CAPACITY;
            cl.dd->command_bind_pipeline(cl.cmd, surfel_maintain_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(p_name, (count + 63) / 64);
        };
    };
    maintain(surfel_init_pass, "RtGiSurfelInit", SURFEL_MAINTAIN_INIT);
    maintain(surfel_evict_pass, "RtGiSurfelEvict", SURFEL_MAINTAIN_SURFELS);
    maintain(surfel_cell_evict_pass, "RtGiSurfelCellEvict", SURFEL_MAINTAIN_CELLS);

    surfel_list_reset_pass.name = "RtGiSurfelListReset";
    surfel_list_reset_pass.category = PASS_CATEGORY_GI;
    surfel_list_reset_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("RtGiSurfelList", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    surfel_list_reset_pass.execute = [this](RenderGraph::CommandList& cl) {
        const uint32_t args[4] = { 0u, 1u, 1u, 0u };
        cl.update_buffer("Surfel list reset", surfel_list, args, sizeof(args), 0);
    };

    surfel_spawn_pass.name = "RtGiSurfelSpawn";
    surfel_spawn_pass.category = PASS_CATEGORY_GI;
    surfel_spawn_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Visibility");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        for (const char* name : { "ClusterRefs", "Instances", "Transforms" }) {
            if (b.graph->buffer_resource(name)) b.read_buffer(name, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
        b.write_buffer("RtGiSurfelList", COMPUTE, STORAGE_RW);
    };
    surfel_spawn_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* vis = cl.graph->image("G_Visibility");
        auto* camera = cl.graph->buffer("Camera");
        auto* refs = cl.graph->buffer("ClusterRefs");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        auto* geometry = cl.graph->buffer("Geometry");
        if (!depth || !normal || !vis || !camera || !refs || !instances || !transforms || !geometry) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfel_cache;
            VkDeviceAddress cluster_refs;
            VkDeviceAddress instances;
            VkDeviceAddress transforms;
            VkDeviceAddress geometry;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t vis_index;
            uint32_t frame;
            uint32_t static_count;
            int32_t size[2];
        } pc{ camera->device_address, surfel_cache.device_address, refs->device_address, instances->device_address, transforms->device_address, geometry->device_address, depth->bindless_sampled, normal->bindless_sampled, vis->bindless_sampled, frame, surfel_static_count, { (int32_t)depth->extent.width, (int32_t)depth->extent.height } };
        cl.dd->command_bind_pipeline(cl.cmd, surfel_spawn_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI surfel spawn", (depth->extent.width + SURFEL_SPAWN_TILE - 1) / SURFEL_SPAWN_TILE, (depth->extent.height + SURFEL_SPAWN_TILE - 1) / SURFEL_SPAWN_TILE);
    };

    surfel_entities_pass.name = "RtGiSurfelEntities";
    surfel_entities_pass.category = PASS_CATEGORY_GI;
    surfel_entities_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->buffer_resource("Instances")) b.read_buffer("Instances", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
    };
    surfel_entities_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* instances = cl.graph->buffer("Instances");
        if (!camera || !instances || surfel_dynamic_count == 0) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress instances;
            VkDeviceAddress surfel_cache;
            uint32_t first;
            uint32_t count;
            uint32_t frame;
        } pc{ camera->device_address, instances->device_address, surfel_cache.device_address, surfel_static_count, surfel_dynamic_count, frame };
        cl.dd->command_bind_pipeline(cl.cmd, surfel_entities_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI surfel entities", (surfel_dynamic_count + 63) / 64);
    };

    surfel_update_pass.name = "RtGiSurfelUpdate";
    surfel_update_pass.category = PASS_CATEGORY_GI;
    surfel_update_pass.setup = [](RenderGraph::Builder& b) {
        _read_scene(b);
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_compute(b, name);
        }
        if (b.graph->buffer_resource("SunReceivers")) b.read_buffer("SunReceivers", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->image_resource("PlayerShadow")) _read_compute(b, "PlayerShadow");
        b.read_buffer("RtGiSurfelList", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | COMPUTE, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
    };
    surfel_update_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* scene = cl.graph->buffer("RtScene");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        if (!scene || !camera || !light || !geometry) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? surfel_update_hw_pipe : surfel_update_sw_pipe;
        if (!pipe.pipeline) return;
        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress receivers;
            VkDeviceAddress surfel_cache;
            uint32_t cascade_index[2];
            uint32_t shadow_sampler_index;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t player_shadow_index;
        } pc{};
        auto* player_shadow = cl.graph->image("PlayerShadow");
        pc.player_shadow_index = player_shadow ? player_shadow->bindless_sampled : UINT32_MAX;
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.terrain = _terrain(cl);
        auto* receivers = cl.graph->buffer("SunReceivers");
        pc.receivers = receivers ? receivers->device_address : 0;
        pc.surfel_cache = surfel_cache.device_address;
        for (uint32_t c = 0; c < 2; c++) {
            auto* cascade = cl.graph->image(CASCADE_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("RT GI surfel update", surfel_list, 0);
    };
}

void RtGiFeature::_create_passes()
{
    _create_surfel_passes();

    trace_pass.name = "RtGiTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtSample", _quarter("GI_RtSample"));
        b.create_image("GI_RtFallback", _quarter("GI_RtFallback"));
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Motion");
        _read_compute(b, "GI_RtGuidePrev");
        _read_compute(b, "GI_RtAccumPrev");
        _read_compute(b, "PrevSceneColor");
        _read_scene(b);
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_compute(b, name);
        }
        if (b.graph->buffer_resource("SunReceivers")) b.read_buffer("SunReceivers", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->image_resource("PlayerShadow")) _read_compute(b, "PlayerShadow");
        b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
        b.write_buffer("RtGiSurfelList", COMPUTE, STORAGE_RW);
        _write_compute(b, "GI_RtGuide");
        _write_compute(b, "GI_RtSample");
        _write_compute(b, "GI_RtFallback");
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* prev_slow = cl.graph->image("GI_RtAccumPrev");
        auto* sample = cl.graph->image("GI_RtSample");
        auto* fallback = cl.graph->image("GI_RtFallback");
        auto* scene = cl.graph->buffer("RtScene");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        if (!depth || !normal || !motion || !guide_img || !prev_guide || !prev_slow || !sample || !fallback || !scene || !camera || !light || !geometry) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? trace_hw_pipe : trace_sw_pipe;
        if (!pipe.pipeline) return;
        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress receivers;
            VkDeviceAddress surfel_cache;
            uint32_t cascade_index[2];
            uint32_t shadow_sampler_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t guide_slot;
            uint32_t sample_slot;
            uint32_t prev_guide_index;
            uint32_t prev_slow_index;
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t fallback_slot;
            uint32_t frame;
            uint32_t flags;
            int32_t full_size[2];
            uint32_t prev_color_index;
            uint32_t player_shadow_index;
        } pc{};
        auto* player_shadow = cl.graph->image("PlayerShadow");
        pc.player_shadow_index = player_shadow ? player_shadow->bindless_sampled : UINT32_MAX;
        auto* prev_color_img = cl.graph->image("PrevSceneColor");
        pc.prev_color_index = color_ready && prev_color_img ? prev_color_img->bindless_sampled : UINT32_MAX;
        pc.fallback_slot = fallback->bindless_storage;
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.terrain = _terrain(cl);
        auto* receivers = cl.graph->buffer("SunReceivers");
        pc.receivers = receivers ? receivers->device_address : 0;
        pc.surfel_cache = surfel_cache.device_address;
        for (uint32_t c = 0; c < 2; c++) {
            auto* cascade = cl.graph->image(CASCADE_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.guide_slot = guide_img->bindless_storage;
        pc.sample_slot = sample->bindless_storage;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_slow_index = prev_slow->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)depth->extent.width;
        pc.full_size[1] = (int32_t)depth->extent.height;
        const int32_t quarter_w = (int32_t)std::min(guide_img->extent.width, sample->extent.width);
        const int32_t quarter_h = (int32_t)std::min(guide_img->extent.height, sample->extent.height);
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI trace", _groups(quarter_w), _groups(quarter_h));
    };

    temporal_pass.name = "RtGiTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtTemporal", _quarter("GI_RtTemporal"));
        for (const char* name : { "GI_RtSample", "GI_RtGuide", "GI_RtGuidePrev", "GI_RtAccumPrev", "GI_RtFastPrev", "GI_RtMomentsPrev", "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtTemporal");
        _write_compute(b, "GI_RtFast");
        _write_compute(b, "GI_RtMoments");
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_RtSample");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* prev_slow = cl.graph->image("GI_RtAccumPrev");
        auto* prev_fast = cl.graph->image("GI_RtFastPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* slow_out = cl.graph->image("GI_RtTemporal");
        auto* fast_out = cl.graph->image("GI_RtFast");
        auto* prev_moments = cl.graph->image("GI_RtMomentsPrev");
        auto* moments_out = cl.graph->image("GI_RtMoments");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_slow || !prev_fast || !motion || !slow_out || !fast_out || !prev_moments || !moments_out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_slow_index;
            uint32_t prev_fast_index;
            uint32_t motion_index;
            uint32_t slow_slot;
            uint32_t fast_slot;
            uint32_t prev_moments_index;
            uint32_t moments_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.prev_moments_index = prev_moments->bindless_sampled;
        pc.moments_slot = moments_out->bindless_storage;
        pc.camera = camera->device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_slow_index = prev_slow->bindless_sampled;
        pc.prev_fast_index = prev_fast->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.slow_slot = slow_out->bindless_storage;
        pc.fast_slot = fast_out->bindless_storage;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.quarter_size[0] = (int32_t)std::min(fast_out->extent.width, sample->extent.width);
        pc.quarter_size[1] = (int32_t)std::min(fast_out->extent.height, sample->extent.height);
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI temporal", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
    };

    clamp_pass.name = "RtGiClamp";
    clamp_pass.category = PASS_CATEGORY_GI;
    clamp_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_RtTemporal", "GI_RtFast", "GI_RtGuide" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtAccum");
    };
    clamp_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* slow_in = cl.graph->image("GI_RtTemporal");
        auto* fast_in = cl.graph->image("GI_RtFast");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* out = cl.graph->image("GI_RtAccum");
        auto* camera = cl.graph->buffer("Camera");
        if (!slow_in || !fast_in || !guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t slow_index;
            uint32_t fast_index;
            uint32_t guide_index;
            uint32_t out_slot;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{ camera->device_address, slow_in->bindless_sampled, fast_in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min(out->extent.width, slow_in->extent.width), (int32_t)std::min(out->extent.height, slow_in->extent.height) } };
        cl.dd->command_bind_pipeline(cl.cmd, clamp_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI clamp", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
        written = true;
    };

    filter_pass.name = "RtGiFilter";
    filter_pass.category = PASS_CATEGORY_GI;
    filter_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtFinal", _quarter("GI_RtFinal"));
        _read_compute(b, "GI_RtAccum");
        _read_compute(b, "GI_RtGuide");
        _read_compute(b, "GI_RtMoments");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtFinal");
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image("GI_RtAccum");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* out = cl.graph->image("GI_RtFinal");
        auto* moments_img = cl.graph->image("GI_RtMoments");
        auto* camera = cl.graph->buffer("Camera");
        if (!in || !guide_img || !out || !moments_img || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t in_index;
            uint32_t guide_index;
            uint32_t moments_index;
            uint32_t out_slot;
            int32_t quarter_size[2];
            int32_t full_size[2];
        } pc{ camera->device_address, in->bindless_sampled, guide_img->bindless_sampled, moments_img->bindless_sampled, out->bindless_storage, { (int32_t)std::min(out->extent.width, in->extent.width), (int32_t)std::min(out->extent.height, in->extent.height) }, { (int32_t)cl.graph->width, (int32_t)cl.graph->height } };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI filter", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
    };

    capture_pass.name = "RtGiCapture";
    capture_pass.category = PASS_CATEGORY_GI;
    capture_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "SceneColor");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "PrevSceneColor");
    };
    capture_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* color = cl.graph->image("SceneColor");
        auto* out = cl.graph->image("PrevSceneColor");
        auto* camera = cl.graph->buffer("Camera");
        if (!color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t color_index;
            uint32_t out_slot;
            int32_t size[2];
        } pc{ camera->device_address, color->bindless_sampled, out->bindless_storage, { (int32_t)std::min(color->extent.width, out->extent.width), (int32_t)std::min(color->extent.height, out->extent.height) } };
        cl.dd->command_bind_pipeline(cl.cmd, capture_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI capture", _groups(pc.size[0]), _groups(pc.size[1]));
        captured = true;
    };
}

void RtGiFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 3) / 4;
    const uint32_t h = (g.height + 3) / 4;
    if (slow[0].image && slow[0].extent.width == w && slow[0].extent.height == h) return;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i], &moments[i] }) {
            if (img->image) retired.emplace_back(g.epoch, std::move(*img));
            *img = {};
        }
    }
    written = valid = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i], &moments[i] }) {
            drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
            ci.name = img == &slow[i] ? "rt_gi_slow" : (img == &fast[i] ? "rt_gi_fast" : (img == &guide[i] ? "rt_gi_guide" : "rt_gi_moments"));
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

void RtGiFeature::_prev_color_fit(RenderGraph& g)
{
    const uint32_t w = g.width;
    const uint32_t h = g.height;
    if (prev_color.image && prev_color.extent.width == w && prev_color.extent.height == h) return;
    if (prev_color.image) retired.emplace_back(g.epoch, std::move(prev_color));
    prev_color = {};
    captured = color_ready = false;
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = "rt_gi_prev_color";
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = w;
    ci.fixed_height = h;
    ci.pool = ctx->dd->image_persistent_pool;
    prev_color = ctx->dd->image_create_dedicated(ci, { w, h });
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
}

Error RtGiFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_ci.compare = true;
    sampler_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_ci.name = "rt_gi_shadow";
    shadow_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    surfel_cache = ctx->dd->buffer_create({ .size = SURFEL_CACHE_SIZE, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "rt_gi_surfels" });
    surfel_list = ctx->dd->buffer_create({ .size = SURFEL_LIST_SIZE, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "rt_gi_surfel_list" });
    LUMEN_ERR_FAIL_COND_V(!surfel_cache.buffer || !surfel_list.buffer, Error::FAILED);
    surfel_reset = true;
    _create_passes();
    return Error::OK;
}

Error RtGiFeature::create_pipelines()
{
    trace_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_SW_COMP", "raytracing/rt_gi_trace_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) trace_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_HW_COMP", "raytracing/rt_gi_trace_hw.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TEMPORAL_COMP", "raytracing/rt_gi_temporal.comp");
    clamp_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_CLAMP_COMP", "raytracing/rt_gi_clamp.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_FILTER_COMP", "raytracing/rt_gi_filter.comp");
    capture_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_CAPTURE_COMP", "raytracing/rt_gi_capture.comp");
    surfel_maintain_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SURFEL_MAINTAIN_COMP", "raytracing/rt_gi_surfel_maintain.comp");
    surfel_spawn_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SURFEL_SPAWN_COMP", "raytracing/rt_gi_surfel_spawn.comp");
    surfel_entities_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SURFEL_ENTITIES_COMP", "raytracing/rt_gi_surfel_entities.comp");
    surfel_update_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SURFEL_UPDATE_SW_COMP", "raytracing/rt_gi_surfel_update_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) surfel_update_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_SURFEL_UPDATE_HW_COMP", "raytracing/rt_gi_surfel_update_hw.comp");
    return Error::OK;
}

void RtGiFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &trace_sw_pipe, &trace_hw_pipe, &temporal_pipe, &clamp_pipe, &filter_pipe, &capture_pipe, &surfel_maintain_pipe, &surfel_spawn_pipe, &surfel_entities_pipe, &surfel_update_sw_pipe, &surfel_update_hw_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(shadow_sampler);
    shadow_sampler = {};
    for (drivers::DeviceDriverVulkan::Buffer* b : { &surfel_cache, &surfel_list }) {
        if (b->buffer) ctx->dd->buffer_free(*b);
        *b = {};
    }
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i], &moments[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    if (prev_color.image) ctx->dd->image_free(prev_color);
    prev_color = {};
    written = valid = captured = color_ready = active = false;
}

void RtGiFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !ctx->ray_tracing || !ctx->geometry || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || g.width == 0 || g.height == 0) {
        written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    _prev_color_fit(g);
    if (!prev_color.image || !moments[0].image || !capture_pipe.pipeline || !slow[0].image || !fast[0].image || !guide[0].image || !surfel_cache.buffer || !surfel_list.buffer || !surfel_maintain_pipe.pipeline || !ctx->ray_tracing->ensure(*f, g)) {
        written = false;
        return;
    }

    valid = written;
    written = false;
    color_ready = captured;
    captured = false;
    active = true;
    const uint32_t budget = std::max(((g.width + 3) / 4) * ((g.height + 3) / 4) / 2, 64u) & ~63u;
    if (budget != surfel_budget) surfel_header = true;
    if (surfel_reset) surfel_init = true;
    surfel_budget = budget;
    surfel_static_count = std::min(f->static_insts.count(), f->instance_count);
    surfel_dynamic_count = f->instance_count - surfel_static_count;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(SLOW_NAMES[i], &slow[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(FAST_NAMES[i], &fast[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(MOMENT_NAMES[i], &moments[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image("PrevSceneColor", &prev_color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.import_buffer("RtGiSurfels", &surfel_cache, COMPUTE, STORAGE_RW, true);
    g.import_buffer("RtGiSurfelList", &surfel_list, COMPUTE, STORAGE_RW, true);
    g.add(&surfel_clear_pass);
    g.add(&surfel_init_pass);
    g.add(&surfel_entities_pass);
    g.add(&surfel_evict_pass);
    g.add(&surfel_cell_evict_pass);
    g.add(&surfel_spawn_pass);
    g.add(&surfel_update_pass);
    g.add(&surfel_list_reset_pass);
    g.add(&trace_pass);
    g.add(&temporal_pass);
    g.add(&clamp_pass);
    g.add(&filter_pass);
}

void RtGiCaptureFeature::build(RenderGraph& g)
{
    if (!owner || !owner->active || !g.image_resource("SceneColor")) return;
    g.add(&owner->capture_pass);
}

}
