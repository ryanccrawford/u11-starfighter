cmake_minimum_required(VERSION 3.30)
project(shooter LANGUAGES CXX)

include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
if(ANDROID)
    # raylib for Android with an OpenGL ES 3.0 context (raylib defaults to ES 2.0 there)
    set(PLATFORM "Android" CACHE STRING "" FORCE)
    set(OPENGL_VERSION "ES 3.0" CACHE STRING "" FORCE)
endif()
FetchContent_Declare(
    raylib
    URL https://github.com/raysan5/raylib/archive/refs/tags/5.5.tar.gz
    URL_HASH SHA256=aea98ecf5bc5c5e0b789a76de0083a21a70457050ea4cc2aec7566935f5e258e
)
FetchContent_MakeAvailable(raylib)

FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/archive/refs/tags/v3.11.3.tar.gz
    URL_HASH SHA256=0d8ef5af7f9794e3263480193c491549b2ba6cc74bb018906202ada498a79406
)
FetchContent_MakeAvailable(nlohmann_json)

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

if(ANDROID)
    # NativeActivity loads libshooter.so (android.app.lib_name in android/AndroidManifest.xml)
    list(APPEND SHOOTER_SOURCES platform_android.cpp)
    add_library(shooter SHARED ${SHOOTER_SOURCES})
    target_include_directories(shooter PRIVATE ${ANDROID_NDK}/sources/android/native_app_glue)
    target_link_libraries(shooter PRIVATE android nativewindow log EGL GLESv3 OpenSLES)
    # Keep ANativeActivity_onCreate (from raylib's bundled native_app_glue) in the .so
    target_link_options(shooter PRIVATE -Wl,-u,ANativeActivity_onCreate -Wl,-z,max-page-size=16384)
else()
    add_executable(shooter ${SHOOTER_SOURCES})
endif()
target_compile_features(shooter PRIVATE cxx_std_17)
target_compile_options(shooter PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4 /O2>)
target_link_libraries(shooter PRIVATE raylib nlohmann_json::nlohmann_json)

# The executable must be runnable directly from its output directory.
# (Android: assets are adb-pushed to the app's external files dir, see tools/push-assets-android.ps1.)
if(NOT ANDROID)
add_custom_command(TARGET shooter POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:shooter>/assets"
)
endif()
