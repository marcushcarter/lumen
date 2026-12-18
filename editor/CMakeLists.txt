file(GLOB_RECURSE APP_EDITOR_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
)

add_library(app_editor STATIC ${APP_EDITOR_SOURCES})

target_include_directories(app_editor
PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_BINARY_DIR}/generated
)

target_link_libraries(app_editor
PUBLIC
    compiler_options
    app_core
    bc7enc
    assimp
    meshoptimizer
    ufbx
)