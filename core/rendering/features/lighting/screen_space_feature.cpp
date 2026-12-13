#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/features/lighting/gi_cache_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <algorithm>

namespace lumen {

static constexpr uint32_t FLAG_HISTORY = 1u << 0;
static constexpr uint32_t FLAG_REFLECTION = 1u << 1;
static constexpr const char* GUIDE_NAMES[2] = { "SS_Guide", "SS_GuidePrev" };
static constexpr const char* RF_HISTORY_NAMES[2] = { "SS_RfHistory", "SS_RfHistoryPrev" };
static constexpr const char* RF_GUIDE_NAMES[2] = { "SS_RfGuide", "SS_RfGuidePrev" };
static constexpr const char* AO_HISTORY_NAMES[2] = { "SS_AoHistory", "SS_AoHistoryPrev" };
static constexpr uint32_t SS_SCALE = 2;
static constexpr uint32_t RF_SCALE = 4;
static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _half(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 1.0f / (float)SS_SCALE;
    ci.height_scale = 1.0f / (float)SS_SCALE;
    return ci;
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _quarter(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci = _half(p_name);
    ci.width_scale = 1.0f / (float)RF_SCALE;
    ci.height_scale = 1.0f / (float)RF_SCALE;
    return ci;
}

static uint32_t _groups(int32_t p_count)
{
    return ((uint32_t)p_count + 7) / 8;
}

static int32_t _min_width(std::initializer_list<const drivers::DeviceDriverVulkan::Image*> p_images)
{
    uint32_t w = UINT32_MAX;
    for (const auto* img : p_images) w = std::min(w, img->extent.width);
    return (int32_t)w;
}

static int32_t _min_height(std::initializer_list<const drivers::DeviceDriverVulkan::Image*> p_images)
{
    uint32_t h = UINT32_MAX;
    for (const auto* img : p_images) h = std::min(h, img->extent.height);
    return (int32_t)h;
}

void ScreenSpaceFeature::_create_passes()
{
    guide_pass.name = "SsGuide";
    guide_pass.category = PASS_CATEGORY_GI;
    guide_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        if (b.graph->image_resource("G_Surface")) _read_compute(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, GUIDE_NAMES[0]);
    };
    guide_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* out = cl.graph->image(GUIDE_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, surface ? surface->bindless_sampled : UINT32_MAX, out->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { (int32_t)out->extent.width, (int32_t)out->extent.height } };
        cl.dd->command_bind_pipeline(cl.cmd, guide_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SS guide", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        guide_written = true;
    };

    rf_guide_pass.name = "SsRfGuide";
    rf_guide_pass.category = PASS_CATEGORY_GI;
    rf_guide_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, RF_GUIDE_NAMES[0]);
    };
    rf_guide_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* out = cl.graph->image(RF_GUIDE_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !surface || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, out->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { (int32_t)out->extent.width, (int32_t)out->extent.height } };
        cl.dd->command_bind_pipeline(cl.cmd, rf_guide_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSR guide", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
    };

    rf_trace_pass.name = "SsRfTrace";
    rf_trace_pass.category = PASS_CATEGORY_GI;
    rf_trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("SS_RfSample", _quarter("SS_RfSample"));
        for (const char* name : { RF_GUIDE_NAMES[0], "G_Depth", "G_Normal", "G_Surface", "G_Motion", "PrevSceneColor" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        for (const char* name : { "TraceStaticNodes", "TraceStaticInstances", "TraceDynamicNodes", "TraceDynamicInstances", "ProxySkinned", "ProxyMaterials" }) {
            if (b.graph->buffer_resource(name)) b.read_buffer(name, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        SunShadowFeature::read(b);
        SdfFeature::read(b);
        if (b.graph->buffer_resource("GiCache")) b.write_buffer("GiCache", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        _write_compute(b, "SS_RfSample");
    };
    rf_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide_img = cl.graph->image(RF_GUIDE_NAMES[0]);
        auto* depth = cl.graph->image("G_Depth");
        auto* surface = cl.graph->image("G_Surface");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image("PrevSceneColor");
        auto* out = cl.graph->image("SS_RfSample");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* normal = cl.graph->image("G_Normal");
        if (!guide_img || !depth || !surface || !motion || !color || !out || !camera || !light || !geometry || !normal) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress static_nodes;
            VkDeviceAddress static_instances;
            VkDeviceAddress dynamic_nodes;
            VkDeviceAddress dynamic_instances;
            VkDeviceAddress skinned;
            VkDeviceAddress materials;
            VkDeviceAddress shadows;
            VkDeviceAddress sdf;
            VkDeviceAddress cache;
            uint32_t guide_depth;
            uint32_t surface_color;
            uint32_t motion_sampler;
            uint32_t out_normal;
            uint32_t frame;
            uint32_t counts;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        const int32_t half_w = _min_width({ guide_img, out });
        const int32_t half_h = _min_height({ guide_img, out });
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        auto* terrain = cl.graph->buffer("Terrain");
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        auto* s_nodes = cl.graph->buffer("TraceStaticNodes");
        auto* s_instances = cl.graph->buffer("TraceStaticInstances");
        auto* d_nodes = cl.graph->buffer("TraceDynamicNodes");
        auto* d_instances = cl.graph->buffer("TraceDynamicInstances");
        if (trace && s_nodes && s_instances) {
            pc.static_nodes = s_nodes->device_address;
            pc.static_instances = s_instances->device_address;
            pc.counts |= std::min(trace->static_count, 0xFFFFu);
        }
        if (trace && d_nodes && d_instances) {
            pc.dynamic_nodes = d_nodes->device_address;
            pc.dynamic_instances = d_instances->device_address;
            pc.counts |= std::min(trace->dynamic_count, 0xFFFFu) << 16;
            if (auto* skinned = cl.graph->buffer("ProxySkinned")) pc.skinned = skinned->device_address;
        }
        if (auto* materials = cl.graph->buffer("ProxyMaterials")) pc.materials = materials->device_address;
        pc.shadows = SunShadowFeature::address(cl);
        pc.guide_depth = (guide_img->bindless_sampled & 0xFFFFu) | (depth->bindless_sampled << 16);
        pc.surface_color = (surface->bindless_sampled & 0xFFFFu) | ((color_ready ? color->bindless_sampled : 0xFFFFu) << 16);
        pc.motion_sampler = (motion->bindless_sampled & 0xFFFFu) | (cl.dd->default_sampler.bindless_sampler << 16);
        pc.out_normal = (out->bindless_storage & 0xFFFFu) | (normal->bindless_sampled << 16);
        const bool cached = cache && cache->running && cl.graph->buffer("GiCache");
        if (cached) pc.cache = cache->cache.device_address;
        rf_frame = (cached ? cache->frame : frame) & 0x7FFFFFFFu;
        pc.frame = rf_frame | (ctx->frame->reflection_path ? 0x80000000u : 0u);
        pc.sdf = SdfFeature::address(cl);
        cl.dd->command_bind_pipeline(cl.cmd, rf_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSR trace", _groups(half_w), _groups(half_h));
    };

    rf_temporal_pass.name = "SsRfTemporal";
    rf_temporal_pass.category = PASS_CATEGORY_GI;
    rf_temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "SS_RfFiltered", "SS_RfSample", RF_GUIDE_NAMES[0], RF_GUIDE_NAMES[1], RF_HISTORY_NAMES[1], "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, RF_HISTORY_NAMES[0]);
    };
    rf_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("SS_RfFiltered");
        auto* guide_img = cl.graph->image(RF_GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(RF_GUIDE_NAMES[1]);
        auto* prev_history = cl.graph->image(RF_HISTORY_NAMES[1]);
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(RF_HISTORY_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_history || !motion || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t history_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
            uint32_t raw_index;
        } pc{};
        auto* raw = cl.graph->image("SS_RfSample");
        pc.raw_index = raw ? raw->bindless_sampled : sample->bindless_sampled;
        pc.camera = camera->device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_history_index = prev_history->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.history_slot = out->bindless_storage;
        pc.flags = ((rf_valid && ctx->frame->hiz_history_valid) ? FLAG_HISTORY : 0u) | FLAG_REFLECTION;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.half_size[0] = _min_width({ sample, guide_img, out });
        pc.half_size[1] = _min_height({ sample, guide_img, out });
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSR temporal", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        rf_written = true;
    };

    rf_filter_pass.name = "SsRfFilter";
    rf_filter_pass.category = PASS_CATEGORY_GI;
    rf_filter_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("SS_RfFiltered", _quarter("SS_RfFiltered"));
        _read_compute(b, "SS_RfSample");
        _read_compute(b, RF_GUIDE_NAMES[0]);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "SS_RfFiltered");
    };
    rf_filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image("SS_RfSample");
        auto* guide_img = cl.graph->image(RF_GUIDE_NAMES[0]);
        auto* out = cl.graph->image("SS_RfFiltered");
        auto* camera = cl.graph->buffer("Camera");
        if (!in || !guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t out_slot;
            int32_t full_size[2];
            int32_t size[2];
        } pc{ camera->device_address, in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { _min_width({ in, guide_img, out }), _min_height({ in, guide_img, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSR spatial", _groups(pc.size[0]), _groups(pc.size[1]));
    };

    ao_trace_pass.name = "SsAoTrace";
    ao_trace_pass.category = PASS_CATEGORY_GI;
    ao_trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("SS_AoSample", _half("SS_AoSample"));
        _read_compute(b, GUIDE_NAMES[0]);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "SS_AoSample");
    };
    ao_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* out = cl.graph->image("SS_AoSample");
        auto* camera = cl.graph->buffer("Camera");
        if (!guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t guide_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
            uint32_t slices;
            uint32_t steps;
        } pc{ camera->device_address, guide_img->bindless_sampled, out->bindless_storage, frame, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { _min_width({ guide_img, out }), _min_height({ guide_img, out }) }, std::clamp(ao_slices, 1u, 4u), std::clamp(ao_steps, 1u, 8u) };
        cl.dd->command_bind_pipeline(cl.cmd, ao_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSAO trace", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
    };

    ao_temporal_pass.name = "SsAoTemporal";
    ao_temporal_pass.category = PASS_CATEGORY_GI;
    ao_temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "SS_AoSample", GUIDE_NAMES[0], GUIDE_NAMES[1], AO_HISTORY_NAMES[1], "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, AO_HISTORY_NAMES[0]);
    };
    ao_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("SS_AoSample");
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(GUIDE_NAMES[1]);
        auto* prev_history = cl.graph->image(AO_HISTORY_NAMES[1]);
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(AO_HISTORY_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_history || !motion || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t history_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, sample->bindless_sampled, guide_img->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, ((ao_valid && guide_valid && ctx->frame->hiz_history_valid) ? FLAG_HISTORY : 0u), { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { _min_width({ sample, guide_img, out }), _min_height({ sample, guide_img, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, ao_temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSAO temporal", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        ao_written = true;
    };

    capture_pass.name = "SsCapture";
    capture_pass.category = PASS_CATEGORY_GI;
    capture_pass.never_cull = true;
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
        } pc{ camera->device_address, color->bindless_sampled, out->bindless_storage, { _min_width({ color, out }), _min_height({ color, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, capture_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SS capture", _groups(pc.size[0]), _groups(pc.size[1]));
        captured = true;
    };
}

void ScreenSpaceFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + SS_SCALE - 1) / SS_SCALE;
    const uint32_t h = (g.height + SS_SCALE - 1) / SS_SCALE;
    const uint32_t qw = (g.width + RF_SCALE - 1) / RF_SCALE;
    const uint32_t qh = (g.height + RF_SCALE - 1) / RF_SCALE;
    const bool half_ok = guide[0].image && guide[0].extent.width == w && guide[0].extent.height == h;
    const bool quarter_ok = rf_guide[0].image && rf_guide[0].extent.width == qw && rf_guide[0].extent.height == qh;
    const bool full_ok = prev_color.image && prev_color.extent.width == g.width && prev_color.extent.height == g.height;
    if (half_ok && quarter_ok && full_ok) return;
    auto make = [&](drivers::DeviceDriverVulkan::Image& r_img, const char* p_name, uint32_t p_w, uint32_t p_h) {
        if (r_img.image) retired.emplace_back(g.epoch, std::move(r_img));
        r_img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = p_name;
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = p_w;
        ci.fixed_height = p_h;
        ci.pool = ctx->dd->image_persistent_pool;
        r_img = ctx->dd->image_create_dedicated(ci, { p_w, p_h });
    };
    if (!half_ok) {
        for (uint32_t i = 0; i < 2; i++) {
            make(guide[i], "ss_guide", w, h);
            make(ao_history[i], "ss_ao_history", w, h);
        }
        guide_written = ao_written = ao_valid = false;
    }
    if (!quarter_ok) {
        for (uint32_t i = 0; i < 2; i++) {
            make(rf_guide[i], "ss_rf_guide", qw, qh);
            make(rf_history[i], "ss_rf_history", qw, qh);
        }
        rf_written = rf_valid = false;
    }
    if (!full_ok) {
        make(prev_color, "ss_prev_color", g.width, g.height);
        captured = color_ready = false;
    }
}

void ScreenSpaceFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error ScreenSpaceFeature::create_resources()
{
    _create_passes();
    return Error::OK;
}

Error ScreenSpaceFeature::create_pipelines()
{
    guide_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_GUIDE_COMP", "lighting/ss_guide.comp");
    rf_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_RF_TRACE_COMP", "lighting/ss_rf_trace.comp");
    rf_guide_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_RF_GUIDE_COMP", "lighting/ss_rf_guide.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_TEMPORAL_COMP", "lighting/ss_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_FILTER_COMP", "lighting/ss_filter.comp");
    capture_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_CAPTURE_COMP", "lighting/ss_capture.comp");
    ao_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_AO_TRACE_COMP", "lighting/ss_ao_trace.comp");
    ao_temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_AO_TEMPORAL_COMP", "lighting/ss_ao_temporal.comp");
    return Error::OK;
}

void ScreenSpaceFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &guide_pipe, &rf_trace_pipe, &rf_guide_pipe, &temporal_pipe, &filter_pipe, &capture_pipe, &ao_trace_pipe, &ao_temporal_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &guide[i], &rf_guide[i], &rf_history[i], &ao_history[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    if (prev_color.image) ctx->dd->image_free(prev_color);
    prev_color = {};
    rf_written = rf_valid = guide_written = captured = color_ready = active = ao_written = ao_valid = false;
}

void ScreenSpaceFeature::build(RenderGraph& g)
{
    active = false;
    rf_active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !(rf_enabled || gi_guide || ao_enabled) || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || !g.image_resource("G_Surface") || g.width == 0 || g.height == 0) {
        rf_written = guide_written = captured = ao_written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!guide[0].image || !rf_guide[0].image || !rf_history[0].image || !ao_history[0].image || !prev_color.image || !guide_pipe.pipeline || !rf_trace_pipe.pipeline || !rf_guide_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline || !capture_pipe.pipeline || !ao_trace_pipe.pipeline || !ao_temporal_pipe.pipeline) {
        rf_written = guide_written = captured = ao_written = false;
        return;
    }

    rf_valid = rf_written;
    guide_valid = guide_written;
    ao_valid = ao_written && guide_written;
    rf_written = guide_written = ao_written = false;
    color_ready = captured;
    captured = false;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        if (ao_enabled) g.import_image(AO_HISTORY_NAMES[i], &ao_history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image("PrevSceneColor", &prev_color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.add(&guide_pass);
    if (ao_enabled) {
        g.add(&ao_trace_pass);
        g.add(&ao_temporal_pass);
    }
    if (!rf_enabled) {
        captured = color_ready = false;
        return;
    }
    rf_active = true;
    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(RF_GUIDE_NAMES[i], &rf_guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(RF_HISTORY_NAMES[i], &rf_history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.add(&rf_guide_pass);
    g.add(&rf_trace_pass);
    g.add(&rf_filter_pass);
    g.add(&rf_temporal_pass);
}

void ScreenSpaceCaptureFeature::build(RenderGraph& g)
{
    if (!owner || !owner->active || !owner->rf_active || !g.image_resource("SceneColor")) return;
    g.add(&owner->capture_pass);
}

}
