#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/features/lighting/radiance_cache_feature.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace lumen {

static std::vector<uint32_t> _blue_noise_ranks(uint32_t p_seed)
{
    constexpr int N = (int)DiffuseGIFeature::NOISE_SIZE;
    constexpr int R = 6;
    constexpr int K = 2 * R + 1;
    constexpr float SIGMA = 1.5f;
    float kernel[K * K];
    for (int y = -R; y <= R; y++) {
        for (int x = -R; x <= R; x++) kernel[(y + R) * K + x + R] = std::exp(-float(x * x + y * y) / (2.0f * SIGMA * SIGMA));
    }
    std::vector<uint8_t> bits(N * N, 0);
    std::vector<float> energy(N * N, 0.0f);
    auto splat = [&](int p_i, float p_sign) {
        const int px = p_i % N;
        const int py = p_i / N;
        for (int y = -R; y <= R; y++) {
            for (int x = -R; x <= R; x++) energy[((py + y) & (N - 1)) * N + ((px + x) & (N - 1))] += p_sign * kernel[(y + R) * K + x + R];
        }
    };
    auto tightest = [&]() {
        int best = 0;
        float e = -1.0f;
        for (int i = 0; i < N * N; i++) {
            if (bits[i] && energy[i] > e) {
                e = energy[i];
                best = i;
            }
        }
        return best;
    };
    auto largest_void = [&]() {
        int best = 0;
        float e = 1e30f;
        for (int i = 0; i < N * N; i++) {
            if (!bits[i] && energy[i] < e) {
                e = energy[i];
                best = i;
            }
        }
        return best;
    };
    uint32_t state = p_seed;
    const int initial = N * N / 10;
    for (int placed = 0; placed < initial;) {
        state = state * 1664525u + 1013904223u;
        const int i = int((state >> 8) % uint32_t(N * N));
        if (bits[i]) continue;
        bits[i] = 1;
        splat(i, 1.0f);
        placed++;
    }
    for (int guard = 0; guard < N * N; guard++) {
        const int cluster = tightest();
        bits[cluster] = 0;
        splat(cluster, -1.0f);
        const int hole = largest_void();
        bits[hole] = 1;
        splat(hole, 1.0f);
        if (hole == cluster) break;
    }
    const std::vector<uint8_t> proto_bits = bits;
    const std::vector<float> proto_energy = energy;
    std::vector<uint32_t> rank(N * N, 0);
    for (int r = initial - 1; r >= 0; r--) {
        const int cluster = tightest();
        bits[cluster] = 0;
        splat(cluster, -1.0f);
        rank[cluster] = uint32_t(r);
    }
    bits = proto_bits;
    energy = proto_energy;
    for (int r = initial; r < N * N; r++) {
        const int hole = largest_void();
        bits[hole] = 1;
        splat(hole, 1.0f);
        rank[hole] = uint32_t(r);
    }
    return rank;
}

void DiffuseGIFeature::_create_passes()
{
    near_pass.name = "DiffuseGINear";
    near_pass.category = PASS_CATEGORY_GI;
    near_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(NEAR_NAME, gi_block_image(NEAR_NAME, b.graph->width, b.graph->height, GI_NEAR_BLOCK));
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", COLOR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, NEAR_NAME);
    };
    near_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(COLOR_NAME);
        auto* out = cl.graph->image(NEAR_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !motion || !color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            float color_scale;
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, cl.graph->width, cl.graph->height, color_scale };
        cl.dd->command_bind_pipeline(cl.cmd, near_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI near", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    trace_pass.name = "DiffuseGITrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [this](RenderGraph::Builder& b) {
        for (uint32_t k = 0; k < 2; k++) {
            b.create_image(SAMPLE_NAMES[k], gi_block_image(SAMPLE_NAMES[k], b.graph->width, b.graph->height, tile));
            b.create_image(HIT_NAMES[k], gi_block_image(HIT_NAMES[k], b.graph->width, b.graph->height, tile, VK_FORMAT_R32G32B32A32_UINT));
        }
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", COLOR_NAME, HISTORY_NAMES[1], HALF_GUIDE_NAMES[1] }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        SunShadowFeature::read(b);
        SdfFeature::read(b);
        if (b.graph->buffer_resource(SdfFeature::MATERIALS_NAME)) b.read_buffer(SdfFeature::MATERIALS_NAME, GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("TerrainHeights", GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        RadianceCacheFeature::write(b);
        for (uint32_t k = 0; k < 2; k++) {
            gi_write(b, SAMPLE_NAMES[k]);
            gi_write(b, HIT_NAMES[k]);
        }
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(COLOR_NAME);
        auto* out = cl.graph->image(SAMPLE_NAMES[0]);
        auto* hit = cl.graph->image(HIT_NAMES[0]);
        auto* out2 = cl.graph->image(SAMPLE_NAMES[1]);
        auto* hit2 = cl.graph->image(HIT_NAMES[1]);
        auto* prev_sh = cl.graph->image(HISTORY_NAMES[1]);
        auto* prev_guide = cl.graph->image(HALF_GUIDE_NAMES[1]);
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!depth || !normal || !motion || !color || !out || !hit || !out2 || !hit2 || !prev_sh || !prev_guide || !camera || !light) return;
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
            VkDeviceAddress noise;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot[2];
            uint32_t hit_slot[2];
            uint32_t prev_sh_index;
            uint32_t prev_guide_index;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t history;
            float color_scale;
        } pc{ camera->device_address, light->device_address, SunShadowFeature::address(cl), SdfFeature::address(cl), materials ? materials->device_address : 0, terrain ? terrain->device_address : 0, RadianceCacheFeature::address(cl), noise.device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, { out->bindless_storage, out2->bindless_storage }, { hit->bindless_storage, hit2->bindless_storage }, prev_sh->bindless_sampled, prev_guide->bindless_sampled, frame, cl.graph->width, cl.graph->height, history_valid ? 1u : 0u, color_scale };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe[dense]);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI trace", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    restir_temporal_pass.name = "DiffuseGIRestirTemporal";
    restir_temporal_pass.category = PASS_CATEGORY_GI;
    restir_temporal_pass.setup = [this](RenderGraph::Builder& b) {
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", SAMPLE_NAMES[0], HIT_NAMES[0], SAMPLE_NAMES[1], HIT_NAMES[1], COLOR_NAME }) gi_read(b, name);
        for (const char* name : RESERVOIR_NAMES[1]) gi_read(b, name);
        for (const char* name : RESERVOIR_NAMES[0]) gi_write(b, name);
        b.create_image(GRADIENT_NAME, gi_block_image(GRADIENT_NAME, b.graph->width, b.graph->height, tile));
        gi_write(b, GRADIENT_NAME);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    };
    restir_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* sample = cl.graph->image(SAMPLE_NAMES[0]);
        auto* hit = cl.graph->image(HIT_NAMES[0]);
        auto* sample2 = cl.graph->image(SAMPLE_NAMES[1]);
        auto* hit2 = cl.graph->image(HIT_NAMES[1]);
        auto* color = cl.graph->image(COLOR_NAME);
        auto* gradient = cl.graph->image(GRADIENT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !motion || !sample || !hit || !sample2 || !hit2 || !color || !gradient || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t sample_index;
            uint32_t hit_index;
            uint32_t prev_index[3];
            uint32_t out_slot[3];
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t history;
            uint32_t color_index;
            uint32_t sampler_index;
            float color_scale;
            uint32_t sample2_index;
            uint32_t hit2_index;
            uint32_t gradient_slot;
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, sample->bindless_sampled, hit->bindless_sampled, {}, {}, frame, cl.graph->width, cl.graph->height, reservoir_valid ? 1u : 0u, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, color_scale, sample2->bindless_sampled, hit2->bindless_sampled, gradient->bindless_storage };
        for (uint32_t k = 0; k < 3; k++) {
            auto* prev = cl.graph->image(RESERVOIR_NAMES[1][k]);
            auto* cur = cl.graph->image(RESERVOIR_NAMES[0][k]);
            if (!prev || !cur) return;
            pc.prev_index[k] = prev->bindless_sampled;
            pc.out_slot[k] = cur->bindless_storage;
        }
        cl.dd->command_bind_pipeline(cl.cmd, restir_temporal_pipe[dense]);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI ReSTIR temporal", gi_groups(sample->extent.width), gi_groups(sample->extent.height));
        reservoir_written = true;
    };

    restir_spatial_pass.name = "DiffuseGIRestirSpatial";
    restir_spatial_pass.category = PASS_CATEGORY_GI;
    restir_spatial_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_image(RESTIR_NAME, gi_block_image(RESTIR_NAME, b.graph->width, b.graph->height, tile));
        b.create_image(RESTIR_DIR_NAME, gi_block_image(RESTIR_DIR_NAME, b.graph->width, b.graph->height, tile));
        for (const char* name : RESERVOIR_NAMES[0]) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, RESTIR_NAME);
        gi_write(b, RESTIR_DIR_NAME);
    };
    restir_spatial_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* out = cl.graph->image(RESTIR_NAME);
        auto* dir = cl.graph->image(RESTIR_DIR_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!out || !dir || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t reservoir_index[3];
            uint32_t out_slot;
            uint32_t dir_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
        } pc{ camera->device_address, {}, out->bindless_storage, dir->bindless_storage, frame, cl.graph->width, cl.graph->height };
        for (uint32_t k = 0; k < 3; k++) {
            auto* cur = cl.graph->image(RESERVOIR_NAMES[0][k]);
            if (!cur) return;
            pc.reservoir_index[k] = cur->bindless_sampled;
        }
        cl.dd->command_bind_pipeline(cl.cmd, restir_spatial_pipe[dense]);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI ReSTIR spatial", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    resolve_pass.name = "DiffuseGIResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(CURRENT_NAME, gi_block_image(CURRENT_NAME, b.graph->width, b.graph->height, 2, SH_FORMAT));
        for (const char* name : { "G_Depth", "G_Normal", RESTIR_NAME, RESTIR_DIR_NAME, NEAR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, GUIDE_NAMES[0]);
        gi_write(b, HALF_GUIDE_NAMES[0]);
        gi_write(b, CURRENT_NAME);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* sample = cl.graph->image(RESTIR_NAME);
        auto* dir = cl.graph->image(RESTIR_DIR_NAME);
        auto* near_img = cl.graph->image(NEAR_NAME);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* half_guide_img = cl.graph->image(HALF_GUIDE_NAMES[0]);
        auto* sh = cl.graph->image(CURRENT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !sample || !dir || !near_img || !guide_img || !half_guide_img || !sh || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t dir_index;
            uint32_t near_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t guide_slot;
            uint32_t half_guide_slot;
            uint32_t sh_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
        } pc{ camera->device_address, sample->bindless_sampled, dir->bindless_sampled, near_img->bindless_sampled, depth->bindless_sampled, normal->bindless_sampled, guide_img->bindless_storage, half_guide_img->bindless_storage, sh->bindless_storage, frame, cl.graph->width, cl.graph->height };
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe[dense]);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI resolve", gi_groups(std::min(sh->extent.width, half_guide_img->extent.width)), gi_groups(std::min(sh->extent.height, half_guide_img->extent.height)));
        guide_written = true;
    };

    temporal_pass.name = "DiffuseGITemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(TEMPORAL_NAME, gi_block_image(TEMPORAL_NAME, b.graph->width, b.graph->height, 2, SH_FORMAT));
        for (const char* name : { CURRENT_NAME, HALF_GUIDE_NAMES[0], HALF_GUIDE_NAMES[1], HISTORY_NAMES[1], MOMENT_NAMES[1], GRADIENT_NAME, "G_Motion" }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        RadianceCacheFeature::write(b);
        gi_write(b, HISTORY_NAMES[0]);
        gi_write(b, MOMENT_NAMES[0]);
        gi_write(b, TEMPORAL_NAME);
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sh = cl.graph->image(CURRENT_NAME);
        auto* guide_img = cl.graph->image(HALF_GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(HALF_GUIDE_NAMES[1]);
        auto* prev_sh = cl.graph->image(HISTORY_NAMES[1]);
        auto* motion = cl.graph->image("G_Motion");
        auto* out_sh = cl.graph->image(HISTORY_NAMES[0]);
        auto* filtered = cl.graph->image(TEMPORAL_NAME);
        auto* prev_moments = cl.graph->image(MOMENT_NAMES[1]);
        auto* out_moments = cl.graph->image(MOMENT_NAMES[0]);
        auto* gradient = cl.graph->image(GRADIENT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!sh || !guide_img || !prev_guide || !prev_sh || !motion || !out_sh || !filtered || !prev_moments || !out_moments || !gradient || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cache;
            uint32_t sh_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_sh_index;
            uint32_t motion_index;
            uint32_t sh_slot;
            uint32_t out_slot;
            uint32_t history;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t prev_moments_index;
            uint32_t moments_slot;
            uint32_t gradient_index;
        } pc{ camera->device_address, RadianceCacheFeature::address(cl), sh->bindless_sampled, guide_img->bindless_sampled, prev_guide->bindless_sampled, prev_sh->bindless_sampled, motion->bindless_sampled, out_sh->bindless_storage, filtered->bindless_storage, history_valid ? 1u : 0u, frame, cl.graph->width, cl.graph->height, prev_moments->bindless_sampled, out_moments->bindless_storage, gradient->bindless_sampled };
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe[dense]);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI temporal", gi_groups(std::min(out_sh->extent.width, filtered->extent.width)), gi_groups(std::min(out_sh->extent.height, filtered->extent.height)));
        history_written = true;
    };

    for (uint32_t i = 0; i < ATROUS_PASSES; i++) {
        atrous_pass[i].name = i == 0 ? "DiffuseGIAtrous1" : "DiffuseGIAtrous2";
        atrous_pass[i].category = PASS_CATEGORY_GI;
        atrous_pass[i].setup = [i](RenderGraph::Builder& b) {
            b.create_image(ATROUS_NAMES[i], gi_block_image(ATROUS_NAMES[i], b.graph->width, b.graph->height, 2, SH_FORMAT));
            gi_read(b, i == 0 ? TEMPORAL_NAME : ATROUS_NAMES[i - 1]);
            gi_read(b, HALF_GUIDE_NAMES[0]);
            gi_read(b, MOMENT_NAMES[0]);
            gi_write(b, ATROUS_NAMES[i]);
        };
        atrous_pass[i].execute = [this, i](RenderGraph::CommandList& cl) {
            auto* in_sh = cl.graph->image(i == 0 ? TEMPORAL_NAME : ATROUS_NAMES[i - 1]);
            auto* guide_img = cl.graph->image(HALF_GUIDE_NAMES[0]);
            auto* out_sh = cl.graph->image(ATROUS_NAMES[i]);
            auto* moments_img = cl.graph->image(MOMENT_NAMES[0]);
            if (!in_sh || !guide_img || !out_sh || !moments_img) return;
            struct Push {
                uint32_t sh_index;
                uint32_t guide_index;
                uint32_t out_slot;
                uint32_t step;
                uint32_t moments_index;
            } pc{ in_sh->bindless_sampled, guide_img->bindless_sampled, out_sh->bindless_storage, 2u << i, moments_img->bindless_sampled };
            cl.dd->command_bind_pipeline(cl.cmd, atrous_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("Diffuse GI a-trous", gi_groups(out_sh->extent.width), gi_groups(out_sh->extent.height));
        };
    }
}

bool DiffuseGIFeature::_fit(RenderGraph& g)
{
    bool fresh = false;
    for (uint32_t i = 0; i < 2; i++) {
        fresh |= persistent.fit(ctx, g.epoch, guide[i], "gi_guide", g.width, g.height, VK_FORMAT_R32_UINT);
        fresh |= persistent.fit(ctx, g.epoch, half_guide[i], "gi_diffuse_guide", (g.width + 1) / 2, (g.height + 1) / 2, VK_FORMAT_R32_UINT);
        fresh |= persistent.fit(ctx, g.epoch, history[i], "gi_diffuse_history", (g.width + 1) / 2, (g.height + 1) / 2, SH_FORMAT);
        fresh |= persistent.fit(ctx, g.epoch, moments[i], "gi_diffuse_moments", (g.width + 1) / 2, (g.height + 1) / 2, VK_FORMAT_R16G16B16A16_SFLOAT);
    }
    if (fresh) guide_written = history_written = false;
    bool reservoir_fresh = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) reservoir_fresh |= persistent.fit(ctx, g.epoch, reservoir[i][k], "gi_reservoir", (g.width + tile - 1) / tile, (g.height + tile - 1) / tile, VK_FORMAT_R32G32B32A32_UINT);
    }
    if (reservoir_fresh) reservoir_written = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            if (!reservoir[i][k].image) return false;
        }
    }
    bool color_fresh = false;
    for (uint32_t i = 0; i < 2; i++) color_fresh |= persistent.fit(ctx, g.epoch, color[i], "scene_color", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (color_fresh) color_written = false;
    return guide[0].image && guide[1].image && half_guide[0].image && half_guide[1].image && history[0].image && history[1].image && moments[0].image && moments[1].image && color[0].image && color[1].image;
}

void DiffuseGIFeature::_reset()
{
    guide_written = guide_valid = history_written = history_valid = color_written = color_ready = reservoir_written = reservoir_valid = active = false;
}

Error DiffuseGIFeature::create_resources()
{
    _create_passes();
    constexpr uint32_t COUNT = NOISE_SIZE * NOISE_SIZE;
    const std::vector<uint32_t> a = _blue_noise_ranks(0x9E3779B9u);
    const std::vector<uint32_t> b = _blue_noise_ranks(0x85EBCA6Bu);
    std::vector<uint32_t> packed(COUNT);
    for (uint32_t i = 0; i < COUNT; i++) packed[i] = a[i] | (b[i] << 16);
    noise = ctx->dd->buffer_create({ .size = COUNT * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, .device_local = true, .name = "gi_blue_noise" });
    const drivers::DeviceDriverVulkan::BufferUpload upload{ &noise, packed.data(), COUNT * sizeof(uint32_t), 0 };
    return ctx->dd->buffer_upload_batch(&upload, 1);
}

Error DiffuseGIFeature::create_pipelines()
{
    near_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_NEAR_COMP", "lighting/gi_diffuse_near.comp");
    const VkSpecializationMapEntry entry{ GI_TILE_CONSTANT_ID, 0, sizeof(int32_t) };
    for (uint32_t d = 0; d < 2; d++) {
        const int32_t size = d ? (int32_t)GI_DENSE_TILE : (int32_t)GI_TILE;
        const VkSpecializationInfo spec{ 1, &entry, sizeof(size), &size };
        trace_pipe[d] = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_TRACE_COMP", "lighting/gi_diffuse_trace.comp", &spec);
        restir_temporal_pipe[d] = _compute_pipeline(L"SHADERS_LIGHTING_GI_RESTIR_TEMPORAL_COMP", "lighting/gi_restir_temporal.comp", &spec);
        restir_spatial_pipe[d] = _compute_pipeline(L"SHADERS_LIGHTING_GI_RESTIR_SPATIAL_COMP", "lighting/gi_restir_spatial.comp", &spec);
        resolve_pipe[d] = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_RESOLVE_COMP", "lighting/gi_diffuse_resolve.comp", &spec);
        temporal_pipe[d] = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_TEMPORAL_COMP", "lighting/gi_diffuse_temporal.comp", &spec);
    }
    atrous_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_ATROUS_COMP", "lighting/gi_diffuse_atrous.comp");
    return Error::OK;
}

void DiffuseGIFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &near_pipe, &trace_pipe[0], &trace_pipe[1], &restir_temporal_pipe[0], &restir_temporal_pipe[1], &restir_spatial_pipe[0], &restir_spatial_pipe[1], &resolve_pipe[0], &resolve_pipe[1], &temporal_pipe[0], &temporal_pipe[1], &atrous_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    persistent.collect(ctx, 0, true);
    for (uint32_t i = 0; i < 2; i++) {
        GiPersistent::release(ctx, guide[i]);
        GiPersistent::release(ctx, half_guide[i]);
        GiPersistent::release(ctx, history[i]);
        GiPersistent::release(ctx, moments[i]);
    }
    for (uint32_t i = 0; i < 2; i++) GiPersistent::release(ctx, color[i]);
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) GiPersistent::release(ctx, reservoir[i][k]);
    }
    if (noise.buffer) ctx->dd->buffer_free(noise);
    _reset();
}

void DiffuseGIFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->lit || f->dev || !f->ray_tracing || g.width == 0 || g.height == 0 || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || !g.image_resource("G_Surface")) {
        _reset();
        return;
    }
    persistent.collect(ctx, g.epoch, false);
    dense = f->gi_dense ? 1u : 0u;
    tile = dense ? GI_DENSE_TILE : GI_TILE;
    if (!noise.buffer || !_fit(g) || !near_pipe.pipeline || !trace_pipe[dense].pipeline || !restir_temporal_pipe[dense].pipeline || !restir_spatial_pipe[dense].pipeline || !resolve_pipe[dense].pipeline || !temporal_pipe[dense].pipeline || !atrous_pipe.pipeline) {
        _reset();
        return;
    }

    guide_valid = guide_written;
    history_valid = history_written && guide_written && f->hiz_history_valid;
    reservoir_valid = reservoir_written && f->hiz_history_valid;
    guide_written = history_written = reservoir_written = false;
    color_ready = color_written;
    color_written = true;
    color_scale = 1.0f / std::max(exposure, 1e-8f);
    exposure = f->camera.pre_exposure;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(HALF_GUIDE_NAMES[i], &half_guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(HISTORY_NAMES[i], &history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(MOMENT_NAMES[i], &moments[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) g.import_image(RESERVOIR_NAMES[i][k], &reservoir[parity ^ i][k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image(SCENE_NAME, &color[parity], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.import_image(COLOR_NAME, &color[parity ^ 1u], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);

    if (cache && cache->active) g.add(&cache->update_pass);
    g.add(&near_pass);
    if (f->ray_tracing) {
        g.add(&trace_pass);
    } else {
        g.add(&trace_pass);
    }
    g.add(&restir_temporal_pass);
    g.add(&restir_spatial_pass);
    g.add(&resolve_pass);
    g.add(&temporal_pass);
    for (RenderGraph::Pass& pass : atrous_pass) g.add(&pass);
}

}
