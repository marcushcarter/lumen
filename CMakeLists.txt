cmake_minimum_required(VERSION 3.28)
project(Hammerhead VERSION 2.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(APP_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/bin/Debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/bin/Release)

set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} /I\"${CMAKE_SOURCE_DIR}\" /I\"${CMAKE_BINARY_DIR}/generated\"")

configure_file(
    ${CMAKE_SOURCE_DIR}/cmake/Version.gen.h.in
    ${CMAKE_BINARY_DIR}/generated/core/version_generated.gen.h
    @ONLY
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

include(CompilerOptions)
string(REPLACE "/Ob0" "/Ob1" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
include(Platform)
include(Dependencies)
include(EmbedAssets)

add_subdirectory(thirdparty)
add_subdirectory(drivers)
add_subdirectory(core)
add_subdirectory(game)
add_subdirectory(editor)

set(APP_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${APP_GENERATED_DIR})

app_generate_asset_rc(
    ${APP_GENERATED_DIR}/embedded_assets_shared.rc
    ${CMAKE_SOURCE_DIR}/assets/shared/shaders
    ${CMAKE_SOURCE_DIR}/assets/shared/images
)

app_generate_asset_rc(
    ${APP_GENERATED_DIR}/embedded_assets_editor.rc
    ${CMAKE_SOURCE_DIR}/assets/editor/logos
    ${CMAKE_SOURCE_DIR}/assets/editor/fonts
)

set(APP_SHARED_ASSETS ${APP_GENERATED_DIR}/embedded_assets_shared.rc)
set(APP_EDITOR_ASSETS ${APP_GENERATED_DIR}/embedded_assets_editor.rc)

add_subdirectory(platform)