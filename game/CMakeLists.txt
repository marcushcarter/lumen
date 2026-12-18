file(GLOB_RECURSE APP_GAME_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
)

add_library(app_game STATIC ${APP_GAME_SOURCES})

target_include_directories(app_game
PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_BINARY_DIR}/generated
)

target_link_libraries(app_game
PUBLIC
    compiler_options
    app_core
)

option(APP_DEV_TOOLS "In-game Dev Tools menu (Insert)" ON)
target_compile_definitions(app_game PUBLIC APP_DEV_TOOLS=$<BOOL:${APP_DEV_TOOLS}>)
