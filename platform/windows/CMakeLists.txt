function(app_common_target target)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_BINARY_DIR}/generated
    )
    target_link_options(${target} PRIVATE /MANIFEST:NO)
endfunction()

file(GLOB APP_UPSCALER_DLLS CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/thirdparty/streamline/bin/*.dll
    ${CMAKE_SOURCE_DIR}/thirdparty/xess/bin/*.dll
    ${CMAKE_SOURCE_DIR}/thirdparty/fidelityfx/bin/*.dll
)

function(app_copy_upscaler_dlls target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${APP_UPSCALER_DLLS} $<TARGET_FILE_DIR:${target}>
        VERBATIM
    )
endfunction()

set(APP_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp)
set(APP_CONSOLE_MAIN ${CMAKE_CURRENT_SOURCE_DIR}/console_main.cpp)

set(APP_RUNTIME_DIR ${CMAKE_BINARY_DIR}/runtime)
set(APP_RUNTIME_EXE ${APP_RUNTIME_DIR}/hammerhead_runtime.exe)
set(APP_RUNTIME_RC ${CMAKE_BINARY_DIR}/generated/embedded_runtime.rc)

set_source_files_properties(hammerhead.rc hammerhead_console.rc hammerhead_runtime.rc PROPERTIES OBJECT_DEPENDS ${APP_ICON_ICO})

# RUNTIME
add_executable(hammerhead_runtime WIN32
    hammerhead_runtime.rc
    ${APP_SHARED_ASSETS}
    ${APP_MAIN}
)
target_link_libraries(hammerhead_runtime PRIVATE app_core app_game)
target_compile_definitions(hammerhead_runtime PRIVATE APP_GAME)
set_target_properties(hammerhead_runtime PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${APP_RUNTIME_DIR})
foreach(config ${CMAKE_CONFIGURATION_TYPES} ${CMAKE_BUILD_TYPE})
    string(TOUPPER ${config} config_upper)
    set_target_properties(hammerhead_runtime PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${config_upper} ${APP_RUNTIME_DIR})
endforeach()
app_common_target(hammerhead_runtime)
app_copy_upscaler_dlls(hammerhead_runtime)

# EDITOR
file(WRITE ${APP_RUNTIME_RC} "APP_RUNTIME RCDATA \"${APP_RUNTIME_EXE}\"\n")
set_source_files_properties(${APP_RUNTIME_RC} PROPERTIES OBJECT_DEPENDS ${APP_RUNTIME_EXE})
add_executable(hammerhead WIN32
    hammerhead.rc
    ${APP_SHARED_ASSETS}
    ${APP_EDITOR_ASSETS}
    ${APP_RUNTIME_RC}
    ${APP_MAIN}
)
target_link_libraries(hammerhead PRIVATE app_core app_editor app_game)
target_compile_definitions(hammerhead PRIVATE APP_EDITOR APP_DEV_TOOLS)
add_dependencies(hammerhead hammerhead_runtime)
app_common_target(hammerhead)
app_copy_upscaler_dlls(hammerhead)

# CONSOLE WRAPPER
add_executable(hammerhead_console
    hammerhead_console.rc
    ${APP_CONSOLE_MAIN}
)
target_compile_definitions(hammerhead_console PRIVATE "APP_WRAPPER_TARGET=L\"hammerhead.exe\"")
app_common_target(hammerhead_console)
