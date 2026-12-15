set(LUMEN_ENGINE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
set(CMAKE_CXX_FLAGS_DEBUG "/O2 /Ob2 /Oi")

add_library(stb INTERFACE)
target_include_directories(stb INTERFACE stb)

add_library(glm INTERFACE)
target_include_directories(glm INTERFACE glm)

add_library(entt INTERFACE)
target_include_directories(entt SYSTEM INTERFACE entt/src)

file(GLOB IMGUI_CORE imgui/*.cpp)
file(GLOB IMPLOT_CORE implot/*.cpp)
set(IMGUI_SRC ${IMGUI_CORE} imgui/backends/imgui_impl_win32.cpp imgui/backends/imgui_impl_vulkan.cpp ${IMPLOT_CORE})
add_library(imgui STATIC ${IMGUI_SRC})
target_include_directories(imgui PUBLIC imgui implot ${Vulkan_INCLUDE_DIRS})

add_library(IconFontCppHeaders INTERFACE)
target_include_directories(IconFontCppHeaders INTERFACE IconFontCppHeaders)

add_library(toml INTERFACE)
target_include_directories(toml INTERFACE toml/include)

add_library(bc7enc STATIC
    bc7enc_rdo/bc7enc.cpp
    bc7enc_rdo/bc7decomp.cpp
    bc7enc_rdo/bc7decomp_ref.cpp
    bc7enc_rdo/rgbcx.cpp
    bc7enc_rdo/rdo_bc_encoder.cpp
    bc7enc_rdo/ert.cpp
    bc7enc_rdo/utils.cpp
    bc7enc_rdo/lodepng.cpp
)
target_include_directories(bc7enc PUBLIC bc7enc_rdo)
target_compile_options(bc7enc PRIVATE /W1)

set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
set(LUMEN_THIRDPARTY_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
set(CMAKE_CXX_FLAGS_DEBUG "${LUMEN_ENGINE_CXX_FLAGS_DEBUG}")
add_subdirectory(assimp)
set(CMAKE_CXX_FLAGS_DEBUG "${LUMEN_THIRDPARTY_CXX_FLAGS_DEBUG}")

set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(mesh_opt)

set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC OFF CACHE BOOL "" FORCE)
set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
set(OBJECT_LAYER_BITS 16 CACHE STRING "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
add_subdirectory(jolt/Build)
add_library(ufbx STATIC ufbx/ufbx.c)
set_source_files_properties(ufbx/ufbx.c PROPERTIES LANGUAGE CXX)
target_include_directories(ufbx PUBLIC ufbx)
target_compile_options(ufbx PRIVATE /TP /W1)

add_library(upscaler_sdks INTERFACE)
target_include_directories(upscaler_sdks SYSTEM INTERFACE
    streamline/include
    xess/include
    fidelityfx/api/include
    fidelityfx/upscalers/include
)
