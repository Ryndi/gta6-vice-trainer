cmake_minimum_required(VERSION 3.24)
project(victory_mod_sdk LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
    GIT_SHALLOW TRUE
)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(minhook imgui)

set(host_support_sources
    src/menu.cpp
    src/game/core.cpp
    src/game/focus.cpp
    src/game/wallet.cpp
    src/game/god_mode.cpp
    src/game/ammo.cpp
    src/game/wanted.cpp
    src/game/weapons.cpp
    src/game/vehicles.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
)
add_library(victory_mod_host SHARED src/host.cpp ${host_support_sources})
target_include_directories(victory_mod_host PRIVATE
    include
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION.txt" trainer_version LIMIT_COUNT 1)
set(update_script "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/Update.ps1")
set(update_public_key "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/ReleasePublicKey.xml")
configure_file(src/trainer_update.rc.in trainer_update.rc @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/trainer_update.rc" PROPERTIES
    OBJECT_DEPENDS "${update_script};${update_public_key}")
target_sources(victory_mod_host PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/trainer_update.rc")
target_compile_definitions(victory_mod_host PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX TRAINER_VERSION="${trainer_version}")
target_compile_options(victory_mod_host PRIVATE /W4 /EHsc /utf-8)
target_link_libraries(victory_mod_host PRIVATE minhook d3dcompiler)
set_target_properties(victory_mod_host PROPERTIES OUTPUT_NAME "gta6-mod-sdk")

# Darner loads every DLL in %LOCALAPPDATA%/darner/mods (VIctory, its name before v2026.12.01:
# %LOCALAPPDATA%/victory/mods; set GTA6_MOD_SDK_DEPLOY_DIR to it). Each build
# installs the host there and the mods in its gta6-mod-sdk subfolder, which the host loads.
file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}" gta6_local_app_data)
set(GTA6_MOD_SDK_DEPLOY_DIR "${gta6_local_app_data}/darner/mods" CACHE PATH "Darner's mods folder")
option(GTA6_MOD_SDK_DEPLOY "Install the host and mods into GTA6_MOD_SDK_DEPLOY_DIR after each build" ON)
set(GTA6_MOD_SDK_MODS_DIR "${GTA6_MOD_SDK_DEPLOY_DIR}/gta6-mod-sdk")

function(gta6_mod_sdk_deploy target destination)
    if(GTA6_MOD_SDK_DEPLOY)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} "-DSRC=$<TARGET_FILE:${target}>"
                "-DDST=${destination}/$<TARGET_FILE_NAME:${target}>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy.cmake"
            VERBATIM)
    endif()
endfunction()

gta6_mod_sdk_deploy(victory_mod_host "${GTA6_MOD_SDK_DEPLOY_DIR}")

# A minimal mod that uses the game and menu APIs. It is built to keep it compiling, and only
# installed on request: -DGTA6_MOD_SDK_DEPLOY_EXAMPLE=ON.
option(GTA6_MOD_SDK_DEPLOY_EXAMPLE "Also install the example mod" OFF)
add_library(example_mod SHARED examples/minimal/mod.cpp)
target_include_directories(example_mod PRIVATE include)
target_compile_definitions(example_mod PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(example_mod PRIVATE /W4 /EHsc)
set_target_properties(example_mod PROPERTIES OUTPUT_NAME "ExampleMod")

if(GTA6_MOD_SDK_DEPLOY_EXAMPLE)
    gta6_mod_sdk_deploy(example_mod "${GTA6_MOD_SDK_MODS_DIR}")
endif()

add_executable(menu_focus WIN32 src/menu_focus.cpp)

add_library(host_reload_fixture SHARED EXCLUDE_FROM_ALL tests/reload_fixture.cpp)
target_include_directories(host_reload_fixture PRIVATE include)
target_compile_options(host_reload_fixture PRIVATE /Od)

add_executable(host_reload_test EXCLUDE_FROM_ALL tests/reload_test.cpp ${host_support_sources})
target_include_directories(host_reload_test PRIVATE include ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(host_reload_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX TRAINER_VERSION="${trainer_version}")
target_compile_options(host_reload_test PRIVATE /W4 /EHsc /utf-8)
target_link_libraries(host_reload_test PRIVATE minhook d3dcompiler)

