#include <drivers/upscalers/upscaler_sdks.h>
#include <core/base/error.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <sl.h>
#include <sl_helpers_vk.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_security.h>
#include <xess/xess_vk.h>
#include <ffx_api.h>
#include <vk/ffx_api_vk.h>
#include <ffx_upscale.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace lumen::drivers {

static constexpr const char* SL_PROJECT_ID = "6d3c1a52-8f0e-4b7a-9c25-31e4f0b8d7a1";
static constexpr float FALLBACK_RATIO[] = { 1.0f, 1.5f, 1.7f, 2.0f, 3.0f };
static constexpr uint32_t AMD_VENDOR_ID = 0x1002;
static constexpr uint32_t NVIDIA_VENDOR_ID = 0x10DE;

static void _ffx_message(uint32_t p_type, const wchar_t* p_message);

static uint32_t _vendor(VkPhysicalDevice p_physical_device)
{
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(p_physical_device, &props);
    return props.vendorID;
}

static bool _parse_version(const char* p_name, int& r_major, int& r_rank)
{
    if (!p_name) return false;
    const char* digits = std::strpbrk(p_name, "0123456789");
    int minor = 0, patch = 0;
    if (!digits || sscanf_s(digits, "%d.%d.%d", &r_major, &minor, &patch) < 1) return false;
    r_rank = minor * 10000 + patch + 1;
    return true;
}

static std::wstring _module_dir()
{
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return {};
    const std::wstring full(path, n);
    const size_t slash = full.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : full.substr(0, slash + 1);
}

static bool _file_exists(const std::wstring& p_path)
{
    return GetFileAttributesW(p_path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void* _load(const std::wstring& p_dir, const wchar_t* p_name)
{
    const std::wstring path = p_dir + p_name;
    if (!_file_exists(path)) return nullptr;
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

template <typename T>
static T* _proc(void* p_module, const char* p_name)
{
    if (!p_module) return nullptr;
    return reinterpret_cast<T*>(GetProcAddress(static_cast<HMODULE>(p_module), p_name));
}

template <typename T>
static void _merge_bools(T& r_dst, const T& p_request, const T* p_supported, size_t p_offset)
{
    const size_t count = (sizeof(T) - p_offset) / sizeof(VkBool32);
    VkBool32* dst = reinterpret_cast<VkBool32*>(reinterpret_cast<uint8_t*>(&r_dst) + p_offset);
    const VkBool32* req = reinterpret_cast<const VkBool32*>(reinterpret_cast<const uint8_t*>(&p_request) + p_offset);
    const VkBool32* sup = p_supported ? reinterpret_cast<const VkBool32*>(reinterpret_cast<const uint8_t*>(p_supported) + p_offset) : nullptr;
    for (size_t i = 0; i < count; i++) {
        if (req[i] && (!sup || sup[i])) dst[i] = VK_TRUE;
    }
}

static constexpr size_t V11_OFFSET = offsetof(VkPhysicalDeviceVulkan11Features, storageBuffer16BitAccess);
static constexpr size_t V12_OFFSET = offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge);
static constexpr size_t V13_OFFSET = offsetof(VkPhysicalDeviceVulkan13Features, robustImageAccess);

void UpscalerSdks::merge_features(const FeatureRequest& p_request, const FeatureRequest& p_supported, VkPhysicalDeviceFeatures& r_core, VkPhysicalDeviceVulkan11Features& r_v11, VkPhysicalDeviceVulkan12Features& r_v12, VkPhysicalDeviceVulkan13Features& r_v13, VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT& r_mutable)
{
    _merge_bools(r_core, p_request.core, &p_supported.core, 0);
    _merge_bools(r_v11, p_request.v11, &p_supported.v11, V11_OFFSET);
    _merge_bools(r_v12, p_request.v12, &p_supported.v12, V12_OFFSET);
    _merge_bools(r_v13, p_request.v13, &p_supported.v13, V13_OFFSET);
    r_mutable.mutableDescriptorType = p_request.mutable_descriptor.mutableDescriptorType && p_supported.mutable_descriptor.mutableDescriptorType;
}

static void _sl_log(sl::LogType p_type, const char* p_message)
{
    if (p_type == sl::LogType::eError) log_write("Streamline: %s", p_message);
}

/***************/
/**** LOAD *****/
/***************/

void UpscalerSdks::_load_streamline(const std::wstring& p_dir)
{
    const std::wstring path = p_dir + L"sl.interposer.dll";
    if (!_file_exists(path)) return;
    if (!sl::security::verifyEmbeddedSignature(path.c_str())) {
        log_write("Streamline: sl.interposer.dll failed the signature check, NVIDIA features disabled.");
        return;
    }
    sl_module = _load(p_dir, L"sl.interposer.dll");
    auto init = _proc<PFun_slInit>(sl_module, "slInit");
    auto requirements = _proc<PFun_slGetFeatureRequirements>(sl_module, "slGetFeatureRequirements");
    if (!init || !requirements) return;

    static const sl::Feature FEATURES[] = { sl::kFeatureDLSS, sl::kFeatureDLSS_RR, sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL };
    sl_plugin_dir = p_dir;
    const wchar_t* plugin_dirs[] = { sl_plugin_dir.c_str() };

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.logMessageCallback = _sl_log;
    pref.pathsToPlugins = plugin_dirs;
    pref.numPathsToPlugins = 1;
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking;
    pref.featuresToLoad = FEATURES;
    pref.numFeaturesToLoad = (uint32_t)std::size(FEATURES);
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "2.1";
    pref.projectId = SL_PROJECT_ID;
    pref.renderAPI = sl::RenderAPI::eVulkan;

    const sl::Result result = init(pref, sl::kSDKVersion);
    if (result != sl::Result::eOk) {
        log_write("Streamline: slInit failed (%d).", (int)result);
        return;
    }
    sl_initialized = true;

    for (sl::Feature feature : FEATURES) {
        sl::FeatureRequirements reqs{};
        if (requirements(feature, reqs) != sl::Result::eOk) continue;
        for (uint32_t i = 0; i < reqs.vkNumInstanceExtensions; i++) sl_instance_extensions.emplace_back(reqs.vkInstanceExtensions[i]);
        for (uint32_t i = 0; i < reqs.vkNumDeviceExtensions; i++) sl_device_extensions.emplace_back(reqs.vkDeviceExtensions[i]);
        for (uint32_t i = 0; i < reqs.vkNumFeatures12; i++) sl_features12.emplace_back(reqs.vkFeatures12[i]);
        for (uint32_t i = 0; i < reqs.vkNumFeatures13; i++) sl_features13.emplace_back(reqs.vkFeatures13[i]);
        sl_graphics_queues += reqs.vkNumGraphicsQueuesRequired;
        sl_compute_queues += reqs.vkNumComputeQueuesRequired;
    }
}

void UpscalerSdks::load()
{
    const std::wstring dir = _module_dir();
    ffx_module = _load(dir, L"amd_fidelityfx_loader_vk.dll");
    ffx_query = reinterpret_cast<void*>(_proc<std::remove_pointer_t<PfnFfxQuery>>(ffx_module, "ffxQuery"));
    xess_module = _load(dir, L"libxess.dll");
    _load_streamline(dir);
    log_write("Upscaler SDKs: AMD FSR %s, Intel XeSS %s, NVIDIA Streamline %s",
        ffx_query ? "loaded" : "missing",
        xess_module ? "loaded" : "missing",
        sl_initialized ? "loaded" : "missing");
}

void UpscalerSdks::unload()
{
    device_destroying();
    if (sl_initialized) {
        if (auto shutdown = _proc<PFun_slShutdown>(sl_module, "slShutdown")) shutdown();
        sl_initialized = false;
    }
    for (void** module : { &sl_module, &xess_module, &ffx_module }) {
        if (*module) FreeLibrary(static_cast<HMODULE>(*module));
        *module = nullptr;
    }
    ffx_query = nullptr;
    sl_instance_extensions.clear();
    sl_device_extensions.clear();
    sl_features12.clear();
    sl_features13.clear();
    sl_graphics_queues = 0;
    sl_compute_queues = 0;
}

/*********************/
/**** VULKAN SETUP ***/
/*********************/

void UpscalerSdks::instance_extensions(std::vector<std::string>& r_extensions) const
{
    if (auto get = _proc<decltype(xessVKGetRequiredInstanceExtensions)>(xess_module, "xessVKGetRequiredInstanceExtensions")) {
        uint32_t count = 0;
        const char* const* names = nullptr;
        uint32_t min_api = 0;
        if (get(&count, &names, &min_api) == XESS_RESULT_SUCCESS) {
            for (uint32_t i = 0; i < count; i++) r_extensions.emplace_back(names[i]);
        }
    }
    r_extensions.insert(r_extensions.end(), sl_instance_extensions.begin(), sl_instance_extensions.end());
}

void UpscalerSdks::device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device, std::vector<std::string>& r_extensions) const
{
    if (auto get = _proc<decltype(xessVKGetRequiredDeviceExtensions)>(xess_module, "xessVKGetRequiredDeviceExtensions")) {
        uint32_t count = 0;
        const char* const* names = nullptr;
        if (get(p_instance, p_physical_device, &count, &names) == XESS_RESULT_SUCCESS) {
            for (uint32_t i = 0; i < count; i++) r_extensions.emplace_back(names[i]);
        }
    }
    if (_vendor(p_physical_device) == NVIDIA_VENDOR_ID) r_extensions.insert(r_extensions.end(), sl_device_extensions.begin(), sl_device_extensions.end());
}

void UpscalerSdks::device_features(VkInstance p_instance, VkPhysicalDevice p_physical_device, FeatureRequest& r_request) const
{
    if ((!sl_features12.empty() || !sl_features13.empty()) && _vendor(p_physical_device) == NVIDIA_VENDOR_ID) {
        std::vector<const char*> names12, names13;
        for (const std::string& n : sl_features12) names12.push_back(n.c_str());
        for (const std::string& n : sl_features13) names13.push_back(n.c_str());
        const VkPhysicalDeviceVulkan12Features f12 = sl::getVkPhysicalDeviceVulkan12Features((uint32_t)names12.size(), names12.data());
        const VkPhysicalDeviceVulkan13Features f13 = sl::getVkPhysicalDeviceVulkan13Features((uint32_t)names13.size(), names13.data());
        _merge_bools(r_request.v12, f12, (const VkPhysicalDeviceVulkan12Features*)nullptr, V12_OFFSET);
        _merge_bools(r_request.v13, f13, (const VkPhysicalDeviceVulkan13Features*)nullptr, V13_OFFSET);
    }

    auto get = _proc<decltype(xessVKGetRequiredDeviceFeatures)>(xess_module, "xessVKGetRequiredDeviceFeatures");
    if (!get) return;
    void* chain = nullptr;
    if (get(p_instance, p_physical_device, &chain) != XESS_RESULT_SUCCESS) return;
    for (const VkBaseOutStructure* s = static_cast<const VkBaseOutStructure*>(chain); s; s = s->pNext) {
        switch (s->sType) {
            case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
                _merge_bools(r_request.core, reinterpret_cast<const VkPhysicalDeviceFeatures2*>(s)->features, (const VkPhysicalDeviceFeatures*)nullptr, 0);
                break;
            case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:
                _merge_bools(r_request.v11, *reinterpret_cast<const VkPhysicalDeviceVulkan11Features*>(s), (const VkPhysicalDeviceVulkan11Features*)nullptr, V11_OFFSET);
                break;
            case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
                _merge_bools(r_request.v12, *reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(s), (const VkPhysicalDeviceVulkan12Features*)nullptr, V12_OFFSET);
                break;
            case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES:
                _merge_bools(r_request.v13, *reinterpret_cast<const VkPhysicalDeviceVulkan13Features*>(s), (const VkPhysicalDeviceVulkan13Features*)nullptr, V13_OFFSET);
                break;
            case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT:
                if (reinterpret_cast<const VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT*>(s)->mutableDescriptorType) r_request.mutable_descriptor.mutableDescriptorType = VK_TRUE;
                break;
            default:
                log_write("XeSS: requested device feature struct %d is not merged.", (int)s->sType);
                break;
        }
    }
}

/***************/
/**** PROBE ****/
/***************/

bool UpscalerSdks::_fsr_context_test(uint64_t p_version, uint64_t* r_provider, std::string* r_name) const
{
    auto create = _proc<std::remove_pointer_t<PfnFfxCreateContext>>(ffx_module, "ffxCreateContext");
    auto destroy = _proc<std::remove_pointer_t<PfnFfxDestroyContext>>(ffx_module, "ffxDestroyContext");
    if (!create || !destroy) return false;

    ffxCreateContextDescUpscaleVersion version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    version.version = FFX_UPSCALER_VERSION;

    ffxOverrideVersion override_version{};
    override_version.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    override_version.header.pNext = &version.header;
    override_version.versionId = p_version;

    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.header.pNext = p_version ? &override_version.header : &version.header;
    backend.deviceContext = { device, physical_device, vkGetDeviceProcAddr };

    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &backend.header;
    desc.maxRenderSize = { 64, 64 };
    desc.maxUpscaleSize = { 128, 128 };
    desc.fpMessage = _ffx_message;

    ffxContext context = nullptr;
    const ffxReturnCode_t result = create(&context, &desc.header, nullptr);
    if (result != FFX_API_RETURN_OK) {
        log_write("AMD FSR: test context failed (%u).", result);
        return false;
    }
    if (r_provider || r_name) {
        ffxQueryGetProviderVersion provider{};
        provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (auto query = reinterpret_cast<PfnFfxQuery>(ffx_query); query && query(&context, &provider.header) == FFX_API_RETURN_OK) {
            if (r_provider) *r_provider = provider.versionId;
            if (r_name && provider.versionName) *r_name = provider.versionName;
        }
    }
    destroy(&context, nullptr);
    return true;
}

void UpscalerSdks::_probe_fsr()
{
    auto query = reinterpret_cast<PfnFfxQuery>(ffx_query);
    if (!query) return;

    VkDeviceContext context{ device, physical_device, vkGetDeviceProcAddr };
    ffxQueryDescGetVersions versions{};
    versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    versions.device = &context;
    uint64_t count = 0;
    versions.outputCount = &count;
    ffxReturnCode_t result = query(nullptr, &versions.header);
    log_write("AMD FSR: version query returned %u with %llu version(s).", result, (unsigned long long)count);

    int best3 = 0;
    int best4 = 0;
    if (result == FFX_API_RETURN_OK && count > 0) {
        std::vector<uint64_t> ids(count);
        std::vector<const char*> names(count);
        versions.versionIds = ids.data();
        versions.versionNames = names.data();
        result = query(nullptr, &versions.header);
        for (uint64_t i = 0; result == FFX_API_RETURN_OK && i < count; i++) {
            int major = 0, rank = 0;
            if (!_parse_version(names[i], major, rank)) continue;
            log_write("AMD FSR: found version %s", names[i]);
            if (major == 3 && rank > best3) { best3 = rank; fsr3_version = ids[i]; }
            if (major == 4 && rank > best4) { best4 = rank; fsr4_version = ids[i]; }
        }
    }

    if (best3 > 0) {
        support.fsr3 = _fsr_context_test(fsr3_version);
    } else {
        uint64_t provider = 0;
        std::string name;
        int major = 0, rank = 0;
        if (_fsr_context_test(0, &provider, &name) && _parse_version(name.c_str(), major, rank) && major == 3) {
            log_write("AMD FSR: default provider %s", name.c_str());
            fsr3_version = provider;
            support.fsr3 = true;
        }
    }
    support.fsr4 = best4 > 0 && _vendor(physical_device) == AMD_VENDOR_ID && _fsr_context_test(fsr4_version);
}

void UpscalerSdks::_probe_xess(const DeviceInfo& p_info)
{
    auto create = _proc<decltype(xessVKCreateContext)>(xess_module, "xessVKCreateContext");
    if (!create) return;
    xess_context_handle_t context = nullptr;
    const xess_result_t result = create(p_info.instance, p_info.physical_device, p_info.device, &context);
    if (result != XESS_RESULT_SUCCESS || !context) {
        log_write("Intel XeSS: not available on this GPU (%d).", (int)result);
        return;
    }
    xess_context = context;
    support.xess = true;
}

void UpscalerSdks::_probe_streamline(const DeviceInfo& p_info)
{
    if (!sl_initialized || _vendor(p_info.physical_device) != NVIDIA_VENDOR_ID) return;
    auto set_info = _proc<PFun_slSetVulkanInfo>(sl_module, "slSetVulkanInfo");
    auto is_supported = _proc<PFun_slIsFeatureSupported>(sl_module, "slIsFeatureSupported");
    auto get_function = _proc<PFun_slGetFeatureFunction>(sl_module, "slGetFeatureFunction");
    if (!set_info || !is_supported || !get_function) return;

    sl::VulkanInfo info{};
    info.device = p_info.device;
    info.instance = p_info.instance;
    info.physicalDevice = p_info.physical_device;
    info.computeQueueIndex = p_info.compute_index;
    info.computeQueueFamily = p_info.compute_family;
    info.graphicsQueueIndex = p_info.graphics_index;
    info.graphicsQueueFamily = p_info.graphics_family;
    const sl::Result result = set_info(info);
    if (result != sl::Result::eOk) {
        log_write("Streamline: slSetVulkanInfo failed (%d).", (int)result);
        return;
    }

    sl::AdapterInfo adapter{};
    adapter.vkPhysicalDevice = p_info.physical_device;
    const auto supported = [&](sl::Feature p_feature) { return is_supported(p_feature, adapter) == sl::Result::eOk; };

    support.dlss = supported(sl::kFeatureDLSS);
    support.dlss_ray_reconstruction = supported(sl::kFeatureDLSS_RR);
    support.dlss_frame_gen = supported(sl::kFeatureDLSS_G);
    support.reflex = supported(sl::kFeatureReflex);

    if (support.dlss && get_function(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", sl_dlss_get_optimal_settings) != sl::Result::eOk) sl_dlss_get_optimal_settings = nullptr;
    if (!sl_dlss_get_optimal_settings) support.dlss = false;

    if (support.dlss_frame_gen) {
        void* get_state = nullptr;
        sl::DLSSGState state{};
        if (get_function(sl::kFeatureDLSS_G, "slDLSSGGetState", get_state) == sl::Result::eOk && get_state &&
            reinterpret_cast<PFun_slDLSSGGetState*>(get_state)(sl::ViewportHandle(0u), state, nullptr) == sl::Result::eOk) {
            support.dlss_max_generated_frames = state.numFramesToGenerateMax;
        }
        support.dlss_max_generated_frames = std::max(support.dlss_max_generated_frames, 1u);
    }
}

void UpscalerSdks::device_created(const DeviceInfo& p_info)
{
    device = p_info.device;
    physical_device = p_info.physical_device;
    support = {};
    size_cache = {};
    if (p_info.compute_derivatives) _probe_fsr();
    else log_write("AMD FSR: disabled, GPU lacks compute shader derivatives.");
    _probe_xess(p_info);
    _probe_streamline(p_info);
    log_write("Upscalers: FSR 3 %s, FSR 4 %s, DLSS %s (RR %s, FG %s, max %u generated), XeSS %s, Reflex %s",
        support.fsr3 ? "yes" : "no",
        support.fsr4 ? "yes" : "no",
        support.dlss ? "yes" : "no",
        support.dlss_ray_reconstruction ? "yes" : "no",
        support.dlss_frame_gen ? "yes" : "no",
        support.dlss_max_generated_frames,
        support.xess ? "yes" : "no",
        support.reflex ? "yes" : "no");
}

void UpscalerSdks::device_destroying()
{
    _fsr_context_free();
    if (xess_context) {
        if (auto destroy = _proc<decltype(xessDestroyContext)>(xess_module, "xessDestroyContext")) destroy(static_cast<xess_context_handle_t>(xess_context));
        xess_context = nullptr;
    }
    if (sl_initialized && device) {
        if (auto shutdown = _proc<PFun_slShutdown>(sl_module, "slShutdown")) shutdown();
        sl_initialized = false;
    }
    sl_dlss_get_optimal_settings = nullptr;
    fsr3_version = 0;
    fsr4_version = 0;
    device = VK_NULL_HANDLE;
    physical_device = VK_NULL_HANDLE;
    support = {};
    size_cache = {};
}

/*********************/
/**** RESOLUTION *****/
/*********************/

bool UpscalerSdks::_fsr_render_size(uint64_t p_version, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const
{
    auto query = reinterpret_cast<PfnFfxQuery>(ffx_query);
    if (!query) return false;

    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.deviceContext = { device, physical_device, vkGetDeviceProcAddr };

    ffxOverrideVersion override_version{};
    override_version.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    override_version.header.pNext = &backend.header;
    override_version.versionId = p_version;

    ffxQueryDescUpscaleGetRenderResolutionFromQualityMode q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
    q.header.pNext = &override_version.header;
    q.displayWidth = p_width;
    q.displayHeight = p_height;
    q.qualityMode = (uint32_t)p_quality;
    q.pOutRenderWidth = &r_width;
    q.pOutRenderHeight = &r_height;
    return query(nullptr, &q.header) == FFX_API_RETURN_OK;
}

bool UpscalerSdks::_dlss_render_size(Upscaler p_upscaler, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const
{
    auto get = reinterpret_cast<PFun_slDLSSGetOptimalSettings*>(sl_dlss_get_optimal_settings);
    if (!get) return false;

    static constexpr sl::DLSSMode MODES[] = { sl::DLSSMode::eDLAA, sl::DLSSMode::eMaxQuality, sl::DLSSMode::eBalanced, sl::DLSSMode::eMaxPerformance, sl::DLSSMode::eUltraPerformance };
    const bool latest = p_upscaler == Upscaler::DLSS45;
    const sl::DLSSPreset preset = latest ? sl::DLSSPreset::ePresetM : sl::DLSSPreset::ePresetK;

    sl::DLSSOptions options{};
    options.mode = MODES[(size_t)p_quality];
    options.outputWidth = p_width;
    options.outputHeight = p_height;
    options.dlaaPreset = preset;
    options.qualityPreset = preset;
    options.balancedPreset = preset;
    options.performancePreset = preset;
    options.ultraQualityPreset = preset;
    options.ultraPerformancePreset = latest ? sl::DLSSPreset::ePresetL : sl::DLSSPreset::ePresetK;

    sl::DLSSOptimalSettings settings{};
    if (get(options, settings) != sl::Result::eOk) return false;
    r_width = settings.optimalRenderWidth;
    r_height = settings.optimalRenderHeight;
    return true;
}

bool UpscalerSdks::_xess_render_size(UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const
{
    auto get = _proc<decltype(xessGetOptimalInputResolution)>(xess_module, "xessGetOptimalInputResolution");
    if (!get || !xess_context) return false;

    static constexpr xess_quality_settings_t QUALITIES[] = { XESS_QUALITY_SETTING_AA, XESS_QUALITY_SETTING_QUALITY, XESS_QUALITY_SETTING_BALANCED, XESS_QUALITY_SETTING_PERFORMANCE, XESS_QUALITY_SETTING_ULTRA_PERFORMANCE };
    const xess_2d_t output{ p_width, p_height };
    xess_2d_t optimal{}, min_size{}, max_size{};
    if (get(static_cast<xess_context_handle_t>(xess_context), &output, QUALITIES[(size_t)p_quality], &optimal, &min_size, &max_size) != XESS_RESULT_SUCCESS) return false;
    r_width = optimal.x;
    r_height = optimal.y;
    return true;
}

bool UpscalerSdks::available(Upscaler p_upscaler) const
{
    switch (p_upscaler) {
        case Upscaler::OFF:
        case Upscaler::TAA: return true;
        case Upscaler::FSR3: return support.fsr3;
        case Upscaler::FSR4: return support.fsr4;
        case Upscaler::DLSS4:
        case Upscaler::DLSS45: return support.dlss;
        case Upscaler::XESS: return support.xess;
        default: return false;
    }
}

bool UpscalerSdks::render_size(Upscaler p_upscaler, UpscaleQuality p_quality, uint32_t p_width, uint32_t p_height, uint32_t& r_width, uint32_t& r_height) const
{
    if (p_upscaler == Upscaler::OFF || !available(p_upscaler) || p_quality >= UpscaleQuality::COUNT) return false;
    if (p_width == 0 || p_height == 0) return false;

    const SizeCache& c = size_cache;
    if (c.upscaler == p_upscaler && c.quality == p_quality && c.output_width == p_width && c.output_height == p_height) {
        r_width = c.width;
        r_height = c.height;
        return true;
    }

    uint32_t w = 0, h = 0;
    bool ok = false;
    switch (p_upscaler) {
        case Upscaler::FSR3: ok = _fsr_render_size(fsr3_version, p_quality, p_width, p_height, w, h); break;
        case Upscaler::FSR4: ok = _fsr_render_size(fsr4_version, p_quality, p_width, p_height, w, h); break;
        case Upscaler::DLSS4:
        case Upscaler::DLSS45: ok = _dlss_render_size(p_upscaler, p_quality, p_width, p_height, w, h); break;
        case Upscaler::XESS: ok = _xess_render_size(p_quality, p_width, p_height, w, h); break;
        default: break;
    }
    if (!ok || w == 0 || h == 0) {
        const float ratio = FALLBACK_RATIO[(size_t)p_quality];
        w = (uint32_t)std::lround((float)p_width / ratio);
        h = (uint32_t)std::lround((float)p_height / ratio);
    }
    w = std::clamp(w, 1u, p_width);
    h = std::clamp(h, 1u, p_height);

    size_cache = { p_upscaler, p_quality, p_width, p_height, w, h };
    r_width = w;
    r_height = h;
    return true;
}


/******************/
/**** DISPATCH ****/
/******************/

static float _halton(uint32_t p_index, uint32_t p_base)
{
    float f = 1.0f;
    float r = 0.0f;
    while (p_index > 0) {
        f /= (float)p_base;
        r += f * (float)(p_index % p_base);
        p_index /= p_base;
    }
    return r;
}

void UpscalerSdks::jitter(uint32_t p_index, uint32_t p_render_width, uint32_t p_display_width, float& r_x, float& r_y)
{
    const float ratio = p_render_width ? (float)p_display_width / (float)p_render_width : 1.0f;
    const uint32_t phases = std::max(1u, (uint32_t)(8.0f * ratio * ratio));
    const uint32_t i = (p_index % phases) + 1;
    r_x = _halton(i, 2) - 0.5f;
    r_y = _halton(i, 3) - 0.5f;
}

static void _ffx_message(uint32_t p_type, const wchar_t* p_message)
{
    log_write("AMD FSR %s: %ls", p_type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", p_message);
}

static FfxApiResource _ffx_texture(const UpscalerSdks::Texture& p_texture, uint32_t p_state, bool p_uav)
{
    FfxApiResource r{};
    if (!p_texture.image) return r;
    r.resource = p_texture.image;
    r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = ffxApiGetSurfaceFormatVK(p_texture.format);
    r.description.width = p_texture.width;
    r.description.height = p_texture.height;
    r.description.depth = 1;
    r.description.mipCount = 1;
    r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
    r.description.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
    if (p_uav) r.description.usage |= FFX_API_RESOURCE_USAGE_UAV;
    if (ffxApiIsDepthFormat(p_texture.format)) r.description.usage |= FFX_API_RESOURCE_USAGE_DEPTHTARGET;
    r.state = p_state;
    return r;
}

void UpscalerSdks::_fsr_context_free()
{
    if (!fsr_context) return;
    if (device) vkDeviceWaitIdle(device);
    if (auto destroy = _proc<std::remove_pointer_t<PfnFfxDestroyContext>>(ffx_module, "ffxDestroyContext")) destroy(&fsr_context, nullptr);
    fsr_context = nullptr;
    fsr_context_version = 0;
    fsr_context_width = 0;
    fsr_context_height = 0;
}

bool UpscalerSdks::_fsr_context_ensure(uint64_t p_version, uint32_t p_width, uint32_t p_height)
{
    if (fsr_context && fsr_context_version == p_version && fsr_context_width == p_width && fsr_context_height == p_height) return true;
    _fsr_context_free();

    auto create = _proc<std::remove_pointer_t<PfnFfxCreateContext>>(ffx_module, "ffxCreateContext");
    if (!create || !device) return false;

    ffxCreateContextDescUpscaleVersion version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    version.version = FFX_UPSCALER_VERSION;

    ffxOverrideVersion override_version{};
    override_version.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    override_version.header.pNext = &version.header;
    override_version.versionId = p_version;

    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.header.pNext = &override_version.header;
    backend.deviceContext = { device, physical_device, vkGetDeviceProcAddr };

    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &backend.header;
    desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    desc.maxRenderSize = { p_width, p_height };
    desc.maxUpscaleSize = { p_width, p_height };
    desc.fpMessage = _ffx_message;

    const ffxReturnCode_t result = create(&fsr_context, &desc.header, nullptr);
    if (result != FFX_API_RETURN_OK) {
        log_write("AMD FSR: context creation failed (%u).", result);
        fsr_context = nullptr;
        return false;
    }
    fsr_context_version = p_version;
    fsr_context_width = p_width;
    fsr_context_height = p_height;
    return true;
}

bool UpscalerSdks::dispatch(Upscaler p_upscaler, const Dispatch& p_dispatch)
{
    if (p_upscaler != Upscaler::FSR3 && p_upscaler != Upscaler::FSR4) return false;
    if (!available(p_upscaler) || !p_dispatch.cmd || !p_dispatch.color.image || !p_dispatch.output.image) return false;
    const uint64_t version = p_upscaler == Upscaler::FSR4 ? fsr4_version : fsr3_version;
    if (!_fsr_context_ensure(version, p_dispatch.output.width, p_dispatch.output.height)) return false;
    auto run = _proc<std::remove_pointer_t<PfnFfxDispatch>>(ffx_module, "ffxDispatch");
    if (!run) return false;

    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = p_dispatch.cmd;
    d.color = _ffx_texture(p_dispatch.color, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    d.depth = _ffx_texture(p_dispatch.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    d.motionVectors = _ffx_texture(p_dispatch.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    d.output = _ffx_texture(p_dispatch.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, true);
    d.jitterOffset = { -p_dispatch.jitter_x, -p_dispatch.jitter_y };
    d.motionVectorScale = { p_dispatch.motion_scale_x, p_dispatch.motion_scale_y };
    d.renderSize = { p_dispatch.color.width, p_dispatch.color.height };
    d.upscaleSize = { p_dispatch.output.width, p_dispatch.output.height };
    d.enableSharpening = false;
    d.sharpness = 0.0f;
    d.frameTimeDelta = p_dispatch.frame_dt_ms;
    d.preExposure = p_dispatch.pre_exposure > 0.0f ? p_dispatch.pre_exposure : 1.0f;
    d.reset = p_dispatch.reset;
    d.cameraNear = p_dispatch.near_z;
    d.cameraFar = p_dispatch.far_z;
    d.cameraFovAngleVertical = p_dispatch.fov_y;
    d.viewSpaceToMetersFactor = 1.0f;
    d.flags = 0;

    const ffxReturnCode_t result = run(&fsr_context, &d.header);
    if (result != FFX_API_RETURN_OK) {
        log_write("AMD FSR: dispatch failed (%u).", result);
        return false;
    }
    return true;
}

}
