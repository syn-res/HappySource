cmake_minimum_required(VERSION 3.20)
project(HappyWarsRuntime LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Squirrel 2.1.1 stable, unmodified upstream source (HappyWars.exe embeds "Squirrel 2.1.1 stable").
# Built narrow-char (scripts are CP932) and with _SQ64 because the runtime is x64; see vendor/README.hwrt.md.
set(SQ_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/squirrel-2.1.1)
file(GLOB SQ_SOURCES ${SQ_DIR}/squirrel/*.cpp ${SQ_DIR}/sqstdlib/*.cpp)
add_library(squirrel211 STATIC ${SQ_SOURCES})
target_include_directories(squirrel211 PUBLIC ${SQ_DIR}/include)
target_compile_definitions(squirrel211 PUBLIC _SQ64 PRIVATE _CRT_SECURE_NO_WARNINGS)
set_target_properties(squirrel211 PROPERTIES CXX_STANDARD 14)
if(MSVC)
    target_compile_options(squirrel211 PRIVATE /W0 /EHsc)
endif()

add_executable(hwrt
    runtime/main.cpp
    runtime/bres.cpp
    runtime/bfbr.cpp
    runtime/anim.cpp
    runtime/strings.cpp
    runtime/ui.cpp
    runtime/collision.cpp
    runtime/game.cpp
    runtime/gfx.cpp
    runtime/sgfx.cpp
    runtime/sgfx_draw.cpp
    runtime/sgfx_player.cpp
    runtime/sgfx_link.cpp
    runtime/as2.cpp
    runtime/ui_controller.cpp
    runtime/ui_input.cpp
    runtime/ui_flow.cpp
    runtime/save_profile.cpp
    runtime/dressup.cpp
    runtime/options.cpp
    runtime/hud.cpp
    runtime/select_screen.cpp
    runtime/game_mission.cpp
    runtime/action.cpp
    runtime/combat.cpp
    runtime/navmesh.cpp
    runtime/routegraph.cpp
    runtime/rewards.cpp
    runtime/sqhost.cpp
    runtime/json.cpp
    runtime/rrm.cpp
    runtime/dds.cpp
    runtime/renderer.cpp
)
target_compile_definitions(hwrt PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_link_libraries(hwrt PRIVATE squirrel211 d3d11 dxgi d3dcompiler bcrypt d2d1 dwrite xinput dxguid)
if(MSVC)
    target_compile_options(hwrt PRIVATE /W4 /permissive- /utf-8 /EHsc)
    # 8 MB main-thread stack: the AS2 VM allows 96 nested script calls (as2.cpp kMaxDepth), and with MSVC 14.52 those
    # frames overflowed the default 1 MB before the limit tripped (Dress-Up tab switch, found in the VM 2026-11-26).
    target_link_options(hwrt PRIVATE /STACK:8388608)
endif()

# Audio (XACT banks + XAudio2): src/runtime/audio.*, owned by the [goal-script] session.
target_sources(hwrt PRIVATE runtime/audio.cpp)
target_link_libraries(hwrt PRIVATE xaudio2 ole32)
