#pragma once
#include <drivers/vulkan/lumen_vulkan.h>
#include <cstdint>
#include <string>
#include <vector>

namespace lumen::drivers {

enum class Upscaler : uint8_t { OFF, TAA, FSR3, FSR4, DLSS4, DLSS45, XESS, COUNT };
enum class UpscaleQuality : uint8_t { NATIVE_AA, QUALITY, BALANCED, PERFORMANCE, ULTRA_PERFORMANCE, COUNT };

inline constexpr const wchar_t* UPSCALER_DLLS[] = {
    L"sl.interposer.dll",
    L"sl.common.dll",
    L"sl.dlss.dll",
    L"sl.dlss_d.dll",
    L"sl.dlss_g.dll",
    L"sl.reflex.dll",
    L"sl.pcl.dll",
    L"nvngx_dlss.dll",
    L"nvngx_dlssd.dll",
    L"nvngx_dlssg.dll",
    L"NvLowLatencyVk.dll",
    L"libxess.dll",
    L"amd_fidelityfx_loader_vk.dll",
    L"amd_fidelityfx_upscaler_vk.dll",
};

struct UpscalerSupport
{
    bool fsr3 = false;
    bool fsr4 = false;
    bool dlss = false;
    bool dlss_ray_reconstruction = false;
    bool dlss_frame_gen = false;
    uint32_t dlss_max_generated_frames = 0;
    bool xess = false;
    bool reflex = false;
};

struct UpscalerSdks
{
    struct FeatureRequest {
        VkPhysicalDeviceFeatures core{};
        VkPhysicalDeviceVulkan11Features v11{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
        VkPhysicalDeviceVulkan12Features v12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
        VkPhysicalDeviceVulkan13Features v13{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
        VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT mutable_descriptor{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT };
    };

    struct DeviceInfo {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical_device = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        uint32_t graphics_family = 0;
        uint32_t graphics_index = 0;
        uint32_t compute_family = 0;
        uint32_t compute_index = 0;
        bool compute_derivatives = false;
    };

    struct Texture {
        VkImage image = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct Dispatch {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        Texture color;
        Texture depth;
        Texture motion;
        Texture output;
        float jitter_x = 0.0f;
        float jitter_y = 0.0f;
        float motion_scale_x = 1.0f;
        float motion_scale_y = 1.0f;
        float frame_dt_ms = 16.6f;
        float pre_exposure = 1.0f;
        float near_z = 0.1f;
        float far_z = 1000.0f;
        float fov_y = 1.0f;
        bool reset = false;
    };

    struct SizeCache {
        Upscaler upscaler = Upscaler::OFF;
        UpscaleQuality quality = UpscaleQuality::NATIVE_AA;
        uint32_t output_width = 0;
        uint32_t output_height = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    UpscalerSupport support;

    void* sl_module = nullptr;
    void* xess_module = nullptr;
    void* ffx_module = nullptr;
    void* ffx_query = nullptr;
    bool sl_initialized = false;
    std::wstring sl_plugin_dir;

    std::vector<std::string> sl_instance_extensions;
    std::vector<std::string> sl_device_extensions;
    std::vector<std::string> sl_features12;
    std::vector<std::string> sl_features13;
    uint32_t sl_graphics_queues = 0;
    uint32_t sl_compute_queues = 0;

    void* sl_dlss_get_optimal_settings = nullptr;
    void* xess_context = nullptr;
    uint64_t fsr3_version = 0;
    uint64_t fsr4_version = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    mutable SizeCache size_cache;
    void* fsr_context = nullptr;
    uint64_t fsr_context_version = 0;
    uint32_t fsr_context_width = 0;
    uint32_t fsr_context_height = 0;

    void _load_streamline(const std::wstring& p_dir);
    void _probe_fsr();
    bool _fsr_context_test(uint64_t p_version, uint64_t* r_provider = nullptr, std::string* r_name = nullptr) const;
    void _probe_xess(const DeviceInfo& p_info);
    void _probe_streamline(const DeviceInfo& p_info);
    bool _fsr_render_size(uint64_t p_version, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const;
    bool _dlss_render_size(Upscaler p_upscaler, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const;
    bool _fsr_context_ensure(uint64_t p_version, uint32_t p_width, uint32_t p_height);
    void _fsr_context_free();
    bool _xess_render_size(UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const;

    void load();
    void unload();
    void instance_extensions(std::vector<std::string>& r_extensions) const;
    void device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device, std::vector<std::string>& r_extensions) const;
    void device_features(VkInstance p_instance, VkPhysicalDevice p_physical_device, FeatureRequest& r_request) const;
    uint32_t extra_graphics_queues() const { return sl_graphics_queues; }
    uint32_t extra_compute_queues() const { return sl_compute_queues; }
    void device_created(const DeviceInfo& p_info);
    void device_destroying();
    bool available(Upscaler p_upscaler) const;
    static void merge_features(const FeatureRequest& p_request, const FeatureRequest& p_supported, VkPhysicalDeviceFeatures& r_core, VkPhysicalDeviceVulkan11Features& r_v11, VkPhysicalDeviceVulkan12Features& r_v12, VkPhysicalDeviceVulkan13Features& r_v13, VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT& r_mutable);
    bool render_size(Upscaler p_upscaler, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const;
    static void jitter(uint32_t p_index, uint32_t p_render_width, uint32_t p_display_width, float& r_x, float& r_y);
    bool dispatch(Upscaler p_upscaler, const Dispatch& p_dispatch);
};

}
