file(GLOB_RECURSE APP_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
)

add_library(app_core STATIC ${APP_CORE_SOURCES})

target_include_directories(app_core
PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_BINARY_DIR}/generated
)

target_link_libraries(app_core
PUBLIC
    compiler_options
    app_drivers
    stb
    meshoptimizer
    entt
    Jolt
)