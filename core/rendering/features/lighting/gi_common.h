#pragma once
#include <core/rendering/render_context.h>
#include <core/rendering/render_graph.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <algorithm>
#include <utility>
#include <vector>

namespace lumen {

static constexpr uint32_t GI_TILE = 4;
static constexpr uint32_t GI_DENSE_TILE = 2;
static constexpr uint32_t GI_TILE_CONSTANT_ID = 40;
static constexpr uint32_t GI_NEAR_BLOCK = 2;
static constexpr VkPipelineStageFlags2 GI_COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

inline uint32_t gi_tiles(uint32_t p_size) { return (p_size + GI_TILE - 1) / GI_TILE; }
inline uint32_t gi_groups(uint32_t p_count) { return (p_count + 7) / 8; }

inline void gi_read(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

inline void gi_write(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

inline drivers::DeviceDriverVulkan::ImageCreateInfo gi_image(const char* p_name, VkFormat p_format = VK_FORMAT_R16G16B16A16_SFLOAT)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = p_format;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return ci;
}

inline drivers::DeviceDriverVulkan::ImageCreateInfo gi_block_image(const char* p_name, uint32_t p_width, uint32_t p_height, uint32_t p_block, VkFormat p_format = VK_FORMAT_R16G16B16A16_SFLOAT)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci = gi_image(p_name, p_format);
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = std::max((p_width + p_block - 1) / p_block, 1u);
    ci.fixed_height = std::max((p_height + p_block - 1) / p_block, 1u);
    return ci;
}

inline drivers::DeviceDriverVulkan::ImageCreateInfo gi_tile_image(const char* p_name, uint32_t p_width, uint32_t p_height, VkFormat p_format = VK_FORMAT_R16G16B16A16_SFLOAT)
{
    return gi_block_image(p_name, p_width, p_height, GI_TILE, p_format);
}

struct GiPersistent
{
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;

    bool fit(const RenderContext* p_ctx, uint64_t p_epoch, drivers::DeviceDriverVulkan::Image& r_img, const char* p_name, uint32_t p_w, uint32_t p_h, VkFormat p_format, VkImageUsageFlags p_extra = 0)
    {
        if (r_img.image && r_img.extent.width == p_w && r_img.extent.height == p_h) return false;
        if (r_img.image) retired.emplace_back(p_epoch, std::move(r_img));
        r_img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = p_name;
        ci.format = p_format;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | p_extra;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = p_w;
        ci.fixed_height = p_h;
        ci.pool = p_ctx->dd->image_persistent_pool;
        r_img = p_ctx->dd->image_create_dedicated(ci, { p_w, p_h });
        return true;
    }

    void collect(const RenderContext* p_ctx, uint64_t p_epoch, bool p_all)
    {
        for (size_t i = 0; i < retired.size();) {
            if (p_all || p_epoch >= retired[i].first + p_ctx->graph->frame_count) {
                p_ctx->dd->image_free(retired[i].second);
                retired[i] = std::move(retired.back());
                retired.pop_back();
            } else {
                ++i;
            }
        }
    }

    static void release(const RenderContext* p_ctx, drivers::DeviceDriverVulkan::Image& r_img)
    {
        if (r_img.image) p_ctx->dd->image_free(r_img);
        r_img = {};
    }
};

}
