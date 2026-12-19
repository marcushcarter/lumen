#include <editor/assets/import/terrain_cooker.h>
#include <core/assets/asset_common.h>
#include <core/assets/terrain.h>
#include <core/terrain/terrain_source.h>
#include <core/base/jobs.h>
#include <core/io/file_io.h>
#include <core/project/project.h>
#include <editor/application/editor_context.h>
#include <stb_image.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <vector>

namespace hh {

struct HeightGrid
{
    const uint16_t* data = nullptr;
    int64_t width = 0;
    int64_t height = 0;

    uint16_t at(int64_t p_x, int64_t p_y) const
    {
        const int64_t x = std::clamp<int64_t>(p_x, 0, width - 1);
        const int64_t y = std::clamp<int64_t>(p_y, 0, height - 1);
        return data[y * width + x];
    }
};

static uint32_t _morton(uint32_t p_x, uint32_t p_y)
{
    uint32_t m = 0;
    for (uint32_t b = 0; b < 16; b++) m |= ((p_x >> b) & 1u) << (2 * b) | ((p_y >> b) & 1u) << (2 * b + 1);
    return m;
}

static uint64_t _align(uint64_t p_value, uint64_t p_align)
{
    return (p_value + p_align - 1) / p_align * p_align;
}

static void _tile_bounds(const HeightGrid& p_grid, int64_t p_ox, int64_t p_oy, uint16_t* r_bounds)
{
    uint32_t level_base[TERRAIN_LOD_COUNT];
    uint32_t base = 0;
    for (uint32_t l = 0; l < TERRAIN_LOD_COUNT; l++) {
        level_base[l] = base;
        base += (1u << l) * (1u << l);
    }

    const uint32_t leaf = TERRAIN_LOD_COUNT - 1;
    const uint32_t leaf_n = 1u << leaf;
    const int64_t leaf_q = TERRAIN_TILE_QUADS >> leaf;
    for (uint32_t j = 0; j < leaf_n; j++) {
        for (uint32_t i = 0; i < leaf_n; i++) {
            uint16_t lo = UINT16_MAX;
            uint16_t hi = 0;
            for (int64_t y = 0; y <= leaf_q; y++) {
                for (int64_t x = 0; x <= leaf_q; x++) {
                    const uint16_t h = p_grid.at(p_ox + (int64_t)i * leaf_q + x, p_oy + (int64_t)j * leaf_q + y);
                    lo = std::min(lo, h);
                    hi = std::max(hi, h);
                }
            }
            uint16_t* node = r_bounds + 2 * (level_base[leaf] + j * leaf_n + i);
            node[0] = lo;
            node[1] = hi;
        }
    }

    for (uint32_t l = leaf; l-- > 0;) {
        const uint32_t n = 1u << l;
        const uint32_t cn = n * 2;
        for (uint32_t j = 0; j < n; j++) {
            for (uint32_t i = 0; i < n; i++) {
                uint16_t lo = UINT16_MAX;
                uint16_t hi = 0;
                for (uint32_t c = 0; c < 4; c++) {
                    const uint16_t* child = r_bounds + 2 * (level_base[l + 1] + (j * 2 + (c >> 1)) * cn + i * 2 + (c & 1));
                    lo = std::min(lo, child[0]);
                    hi = std::max(hi, child[1]);
                }
                uint16_t* node = r_bounds + 2 * (level_base[l] + j * n + i);
                node[0] = lo;
                node[1] = hi;
            }
        }
    }
}

Error TerrainCooker::write_cooked(const std::filesystem::path& p_bin, Guid p_guid, const uint16_t* p_samples, uint32_t p_w, uint32_t p_h, float p_spacing, float p_height_min, float p_height_max, const ImportStep* p_step, uint32_t& r_tiles_x, uint32_t& r_tiles_y)
{
    using enum Error;
    const HeightGrid grid{ p_samples, (int64_t)p_w, (int64_t)p_h };
    const uint32_t w = p_w;
    const uint32_t h = p_h;
    const uint32_t tiles_x = std::max(1u, (w - 1 + TERRAIN_TILE_QUADS - 1) / TERRAIN_TILE_QUADS);
    const uint32_t tiles_y = std::max(1u, (h - 1 + TERRAIN_TILE_QUADS - 1) / TERRAIN_TILE_QUADS);
    const uint32_t tile_count = tiles_x * tiles_y;
    const uint32_t coarse_w = tiles_x * TERRAIN_TILE_QUADS / TERRAIN_COARSE_STEP + 1;
    const uint32_t coarse_h = tiles_y * TERRAIN_TILE_QUADS / TERRAIN_COARSE_STEP + 1;
    const uint32_t bounds_nodes = terrain_bounds_nodes();

    uint64_t lod_samples = 0;
    for (uint32_t l = 0; l < TERRAIN_LOD_COUNT; l++) lod_samples += (uint64_t)terrain_lod_samples(l) * terrain_lod_samples(l);
    const uint32_t height_size = (uint32_t)(lod_samples * sizeof(uint16_t));
    const uint64_t tile_stride = _align(height_size, TERRAIN_PAGE_ALIGN);

    TerrainPayloadHeader ph{};
    ph.format_version = TERRAIN_FORMAT_VERSION;
    ph.tile_quads = TERRAIN_TILE_QUADS;
    ph.apron = TERRAIN_APRON;
    ph.lod_count = TERRAIN_LOD_COUNT;
    ph.tiles_x = tiles_x;
    ph.tiles_y = tiles_y;
    ph.samples_x = w;
    ph.samples_y = h;
    ph.spacing = p_spacing;
    ph.height_min = p_height_min;
    ph.height_max = p_height_max;
    ph.layer_count = 0;
    ph.coarse_step = TERRAIN_COARSE_STEP;
    ph.coarse_w = coarse_w;
    ph.coarse_h = coarse_h;
    ph.bounds_nodes = bounds_nodes;
    ph.bounds_offset = sizeof(AssetHeader) + sizeof(TerrainPayloadHeader);
    ph.bounds_size = (uint64_t)tile_count * bounds_nodes * 2 * sizeof(uint16_t);
    ph.coarse_offset = ph.bounds_offset + ph.bounds_size;
    ph.coarse_size = (uint64_t)coarse_w * coarse_h * sizeof(uint16_t);
    ph.directory_offset = ph.coarse_offset + ph.coarse_size;
    ph.directory_size = (uint64_t)tile_count * sizeof(TerrainTileEntry);
    const uint64_t tiles_offset = _align(ph.directory_offset + ph.directory_size, TERRAIN_PAGE_ALIGN);
    const uint64_t total = tiles_offset + tile_stride * tile_count;
    if (total - sizeof(AssetHeader) > UINT32_MAX) {
        log_write("Terrain: '%s' is too large for one terrain file.", p_bin.string().c_str());
        return FAILED;
    }

    std::vector<uint8_t> bin((size_t)total, 0);
    AssetHeader ah{};
    ah.magic = BCON_MAGIC;
    ah.version = ASSET_VERSION;
    ah.guid = p_guid;
    ah.type = AssetType::TERRAIN;
    ah.payload_size = (uint32_t)(total - sizeof(AssetHeader));
    std::memcpy(bin.data(), &ah, sizeof(ah));
    std::memcpy(bin.data() + sizeof(ah), &ph, sizeof(ph));

    uint16_t* coarse = reinterpret_cast<uint16_t*>(bin.data() + ph.coarse_offset);
    for (uint32_t j = 0; j < coarse_h; j++) {
        for (uint32_t i = 0; i < coarse_w; i++) coarse[j * coarse_w + i] = grid.at((int64_t)i * TERRAIN_COARSE_STEP, (int64_t)j * TERRAIN_COARSE_STEP);
    }

    std::vector<uint32_t> order(tile_count);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return _morton(a % tiles_x, a / tiles_x) < _morton(b % tiles_x, b / tiles_x); });

    TerrainTileEntry* directory = reinterpret_cast<TerrainTileEntry*>(bin.data() + ph.directory_offset);
    uint16_t* bounds = reinterpret_cast<uint16_t*>(bin.data() + ph.bounds_offset);
    for (uint32_t slot = 0; slot < tile_count; slot++) {
        const uint32_t t = order[slot];
        const int64_t ox = (int64_t)(t % tiles_x) * TERRAIN_TILE_QUADS;
        const int64_t oy = (int64_t)(t / tiles_x) * TERRAIN_TILE_QUADS;
        const uint64_t offset = tiles_offset + tile_stride * slot;
        directory[t] = { offset, height_size, 0u, 0u, 0u };

        uint16_t* out = reinterpret_cast<uint16_t*>(bin.data() + offset);
        for (uint32_t l = 0; l < TERRAIN_LOD_COUNT; l++) {
            const int64_t stride = (int64_t)1 << l;
            const uint32_t s = terrain_lod_samples(l);
            for (uint32_t j = 0; j < s; j++) {
                for (uint32_t i = 0; i < s; i++) *out++ = grid.at(ox + ((int64_t)i - (int64_t)TERRAIN_APRON) * stride, oy + ((int64_t)j - (int64_t)TERRAIN_APRON) * stride);
            }
        }
        _tile_bounds(grid, ox, oy, bounds + (size_t)t * bounds_nodes * 2);

        if (p_step) {
            p_step->report((float)(slot + 1) / (float)tile_count);
            if (p_step->cancelled()) return CANCELED;
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(p_bin.parent_path(), ec);
    if (!write_file_atomic(p_bin, bin.data(), bin.size())) return FAILED;
    r_tiles_x = tiles_x;
    r_tiles_y = tiles_y;
    return OK;


}

Error TerrainCooker::_load_image(const std::filesystem::path& p_image, TerrainBase& r_base)
{
    using enum Error;
    FILE* file = nullptr;
    if (_wfopen_s(&file, p_image.wstring().c_str(), L"rb") != 0 || !file) return FAILED;
    const bool sixteen = stbi_is_16_bit_from_file(file) != 0;
    int w = 0, h = 0, channels = 0;
    stbi_us* pixels = stbi_load_from_file_16(file, &w, &h, &channels, 1);
    std::fclose(file);
    if (!pixels) return FAILED;
    if (w < 2 || h < 2) {
        stbi_image_free(pixels);
        return FAILED;
    }
    if (!sixteen) log_write("Terrain import: '%s' is 8-bit. Heights will show visible steps; export 16-bit for smooth terrain.", p_image.string().c_str());
    r_base.width = (uint32_t)w;
    r_base.height = (uint32_t)h;
    r_base.bits = sixteen ? 16u : 8u;
    r_base.samples.assign(pixels, pixels + (size_t)w * h);
    stbi_image_free(pixels);
    return OK;
}

void TerrainCooker::flat_base(const TerrainSettings& p_settings, TerrainBase& r_base)
{
    const uint32_t size = std::clamp(p_settings.size, 2u, MAX_SIZE);
    const float range = p_settings.height_max - p_settings.height_min;
    const float t = range > 0.0f ? std::clamp((p_settings.base_height - p_settings.height_min) / range, 0.0f, 1.0f) : 0.0f;
    r_base.width = size;
    r_base.height = size;
    r_base.bits = 16;
    r_base.samples.assign((size_t)size * size, (uint16_t)std::lround(t * 65535.0f));
}

void TerrainCooker::evaluate(const TerrainBase& p_base, std::vector<uint16_t>& r_heights)
{
    r_heights = p_base.samples;
}

Error TerrainCooker::_cook(const Job& p_job)
{
    using enum Error;
    const ImportStep& step = p_job.step;

    TerrainBase base;
    if (!p_job.image.empty()) {
        if (_load_image(p_job.image, base) != OK) return FAILED;
        if (base.save(p_job.staged_base, p_job.scene) != OK) return FAILED;
    } else if (p_job.flat) {
        flat_base(p_job.settings, base);
    } else if (base.load(p_job.base) != OK) {
        log_write("Terrain: couldn't read the base heightmap '%s'.", p_job.base.string().c_str());
        return FAILED;
    }
    step.report(LOAD_SHARE);
    if (step.cancelled()) return CANCELED;

    std::vector<uint16_t> heights;
    evaluate(base, heights);
    uint32_t tiles_x = 0, tiles_y = 0;
    const ImportStep tile_step = step.sub(LOAD_SHARE, TILES_END);
    const Error err = write_cooked(p_job.staged_bin, p_job.scene, heights.data(), base.width, base.height, p_job.settings.spacing, p_job.settings.height_min, p_job.settings.height_max, &tile_step, tiles_x, tiles_y);
    if (err != OK) return err;
    step.report(1.0f);
    return OK;
}

bool TerrainCooker::_start(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const std::filesystem::path& p_image, const TerrainSettings& p_settings)
{
    if (!ctx.project || !ctx.imports || !p_scene.valid()) return false;
    if (p_settings.height_max <= p_settings.height_min || p_settings.spacing <= 0.0f) {
        log_write("Terrain: height max must be above height min and spacing above zero.");
        return false;
    }
    const Project& project = *ctx.project;
    Job job;
    job.image = p_image;
    job.scene = p_scene;
    job.settings = p_settings;
    job.base = project.source_path(p_scene);
    std::error_code ec;
    job.flat = p_image.empty() && !std::filesystem::exists(job.base, ec);
    std::shared_ptr<ImportSession> session = ctx.imports->begin(project, p_scene_path);
    if (!session) return false;
    job.staged_bin = session->stage_content(project.content_path(p_scene), p_scene, true);
    if (!p_image.empty()) job.staged_base = session->stage_content(job.base, p_scene, false);
    job.step = session->step();
    job_system().run_background_owned([job, session]{
        session->finish(TerrainCooker::_cook(job));
    }, nullptr, "Terrain Generate");
    return true;
}

bool TerrainCooker::import_heightmap(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const std::filesystem::path& p_image, const TerrainSettings& p_settings)
{
    return !p_image.empty() && _start(ctx, p_scene, p_scene_path, p_image, p_settings);
}

bool TerrainCooker::generate(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const TerrainSettings& p_settings)
{
    return _start(ctx, p_scene, p_scene_path, {}, p_settings);
}

Error TerrainCooker::migrate_legacy(const Project& p_project, Guid p_legacy, Guid p_scene, TerrainSettings& r_settings)
{
    using enum Error;
    TerrainSource legacy;
    if (legacy.open(p_legacy, p_project.content_path(p_legacy)) != OK) return FAILED;
    const TerrainPayloadHeader& h = legacy.header;
    TerrainBase base;
    base.width = h.samples_x;
    base.height = h.samples_y;
    base.samples.assign((size_t)base.width * base.height, 0);
    const uint32_t row = terrain_lod_samples(0);
    std::vector<uint16_t> tile((size_t)row * row);
    for (uint32_t ty = 0; ty < h.tiles_y; ty++) {
        for (uint32_t tx = 0; tx < h.tiles_x; tx++) {
            if (!legacy.read_lod(legacy.tile_index(tx, ty), 0, tile.data())) return FAILED;
            for (uint32_t j = 0; j <= TERRAIN_TILE_QUADS; j++) {
                const uint32_t y = ty * TERRAIN_TILE_QUADS + j;
                if (y >= base.height) break;
                for (uint32_t i = 0; i <= TERRAIN_TILE_QUADS; i++) {
                    const uint32_t x = tx * TERRAIN_TILE_QUADS + i;
                    if (x >= base.width) break;
                    base.samples[(size_t)y * base.width + x] = tile[(size_t)(j + TERRAIN_APRON) * row + i + TERRAIN_APRON];
                }
            }
        }
    }
    legacy.close();
    r_settings.spacing = h.spacing;
    r_settings.height_min = h.height_min;
    r_settings.height_max = h.height_max;
    if (base.save(p_project.source_path(p_scene), p_scene) != OK) return FAILED;
    std::vector<uint16_t> heights;
    evaluate(base, heights);
    uint32_t tiles_x = 0, tiles_y = 0;
    return write_cooked(p_project.content_path(p_scene), p_scene, heights.data(), base.width, base.height, r_settings.spacing, r_settings.height_min, r_settings.height_max, nullptr, tiles_x, tiles_y);
}

}
