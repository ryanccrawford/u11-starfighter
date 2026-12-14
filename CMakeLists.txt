cmake_minimum_required(VERSION 3.30)
project(shooter LANGUAGES CXX)

include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
# Desktop PC (RTX 5070 Ti): OpenGL 4.3 core for compute shaders / SSBOs (strand hair).
# Must be set before raylib is configured. shooter-android keeps ES via its own CMakeLists.
set(OPENGL_VERSION "4.3" CACHE STRING "Force a specific OpenGL Version?" FORCE)
FetchContent_Declare(
    raylib
    URL https://github.com/raysan5/raylib/archive/refs/tags/5.5.tar.gz
    URL_HASH SHA256=aea98ecf5bc5c5e0b789a76de0083a21a70457050ea4cc2aec7566935f5e258e
)
FetchContent_MakeAvailable(raylib)
message(STATUS "raylib OpenGL: OPENGL_VERSION=${OPENGL_VERSION}")

FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/archive/refs/tags/v3.11.3.tar.gz
    URL_HASH SHA256=0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406
)
FetchContent_MakeAvailable(nlohmann_json)

# Jolt Physics (character controller / collision for Stacy onboard gameplay).
# Keep OVERRIDE_CXX_FLAGS and INTERPROCEDURAL_OPTIMIZATION off so Jolt does not
# rewrite this project's compiler flags or force whole-program LTO.
set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.7.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build
)
FetchContent_MakeAvailable(JoltPhysics)

# ozz-animation (skeletal playback / blending). Disable tools/samples/tests and
# use the DLL MSVC runtime so it matches shooter/raylib (/MD).
set(ozz_build_tools OFF CACHE BOOL "" FORCE)
set(ozz_build_fbx OFF CACHE BOOL "" FORCE)
set(ozz_build_gltf OFF CACHE BOOL "" FORCE)
set(ozz_build_data OFF CACHE BOOL "" FORCE)
set(ozz_build_samples OFF CACHE BOOL "" FORCE)
set(ozz_build_howtos OFF CACHE BOOL "" FORCE)
set(ozz_build_tests OFF CACHE BOOL "" FORCE)
set(ozz_build_msvc_rt_dll ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    ozz-animation
    GIT_REPOSITORY https://github.com/guillaumeblanc/ozz-animation.git
    GIT_TAG 0.16.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(ozz-animation)

set(SHOOTER_SOURCES
    main.cpp
    game.cpp
    camera_system.cpp
    ship_physics.cpp
    world_physics.cpp
    bulkhead.cpp
    assets.cpp
    data.cpp
    background.cpp
    particles.cpp
    weapons.cpp
    enemies.cpp
    player.cpp
    audio.cpp
    cutscene.cpp
    talking_character.cpp
    hair_strands.cpp
    cinematic.cpp
    bay_door.cpp
    profile.cpp
    render3d.cpp
    vfx.cpp
    planet_terrain.cpp
    planet_render.cpp
    title.cpp
    menus.cpp
    ui_theme.cpp
    moon_level.cpp
    trench_run.cpp
    flight_audio.cpp
    pc_display.cpp
)

add_executable(shooter ${SHOOTER_SOURCES})
target_compile_features(shooter PRIVATE cxx_std_17)
target_compile_options(shooter PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4 /O2>)
target_link_libraries(shooter PRIVATE raylib nlohmann_json::nlohmann_json Jolt ozz_animation)

# Close-up strand / hipoly face preview (PC). Run from out dir so assets/ is beside the exe.
add_executable(talk_strands_preview tools/talk_strands_preview.cpp talking_character.cpp hair_strands.cpp)
target_compile_features(talk_strands_preview PRIVATE cxx_std_17)
target_link_libraries(talk_strands_preview PRIVATE raylib nlohmann_json::nlohmann_json)
add_custom_command(TARGET talk_strands_preview POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:talk_strands_preview>/assets"
)

# PC-only link+run proof for Jolt + ozz (not shipped as gameplay).
add_executable(jolt_ozz_smoke tools/jolt_ozz_smoke.cpp)
target_compile_features(jolt_ozz_smoke PRIVATE cxx_std_17)
target_include_directories(jolt_ozz_smoke PRIVATE ${JoltPhysics_SOURCE_DIR}/..)
target_link_libraries(jolt_ozz_smoke PRIVATE Jolt ozz_animation ozz_animation_offline)
if (MSVC)
    target_compile_options(jolt_ozz_smoke PRIVATE /W4)
endif()

# The executable must be runnable directly from its output directory.
add_custom_command(TARGET shooter POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:shooter>/assets"
)
