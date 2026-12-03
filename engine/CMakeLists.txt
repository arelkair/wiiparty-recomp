add_library(wp_engine STATIC
    src/core/runtime.cpp
    src/core/fpu.cpp
    src/core/fiber.cpp
    src/core/big_stack.cpp
    src/core/dol.cpp
    src/core/boot.cpp
    src/core/hle.cpp
    src/core/threads.cpp
    src/core/interrupts.cpp
    src/core/modules.cpp
    src/core/format.cpp
    src/core/log.cpp
    src/gpu/gx.cpp
    src/gpu/gx_lighting.cpp
    src/gpu/custom_textures.cpp
    src/gpu/gx_state.cpp
    src/gpu/gx_render_common.cpp
    src/audio/dsp.cpp
    src/audio/audio.cpp
    src/audio/dsp_roms.cpp
    src/ios/ios.cpp
    src/ios/ipc.cpp
    src/ios/nand.cpp
    src/ios/disc.cpp
    src/input/bluetooth.cpp
    src/input/frame_input.cpp
    src/net/netplay.cpp
    src/net/online_profile.cpp
    src/net/crypto.cpp
    src/net/invite.cpp
    ${CMAKE_SOURCE_DIR}/third_party/monocypher/monocypher.c
    src/core/build_info.cpp
    src/input/wiimote.cpp
    src/input/input.cpp
    src/input/keymap.cpp
    src/input/padmap.cpp
    src/input/si.cpp
    src/core/exi.cpp
    src/core/hollywood.cpp
    src/core/io.cpp
    src/platform/discord_presence.cpp
    src/platform/game_presence.cpp
    src/core/vclock.cpp
    src/core/determinism.cpp
    src/platform/png.cpp
    src/platform/save_backup.cpp
    src/platform/screenshot.cpp
    src/platform/settings.cpp
    src/platform/ui_text.cpp
    src/platform/options.cpp
    src/platform/button_prompts.cpp
    src/platform/mii.cpp
    src/platform/options_window.cpp
)
if(WIN32)
    target_sources(wp_engine PRIVATE src/gpu/gx_render.cpp src/platform/video.cpp)
endif()
target_sources(wp_engine PRIVATE src/platform/options_render_stb.cpp)
target_include_directories(wp_engine SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/third_party/stb")
target_include_directories(wp_engine PUBLIC include)
target_include_directories(wp_engine PRIVATE "${CMAKE_SOURCE_DIR}/third_party/monocypher")
set_source_files_properties("${CMAKE_SOURCE_DIR}/third_party/monocypher/monocypher.c" PROPERTIES LANGUAGE CXX)
string(REPLACE ";" " " WP_FP_TEXT "${WP_FP_FLAGS}")
string(TOUPPER "${CMAKE_BUILD_TYPE}" WP_BUILD_TYPE_UPPER)
string(STRIP "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${WP_BUILD_TYPE_UPPER}}" WP_BASE_FLAGS)
target_compile_definitions(wp_engine PRIVATE WP_BUILD="${WP_BUILD}"
    WP_BUILD_FINGERPRINT="engine ${WP_ENGINE_COMMIT} build ${WP_BUILD} code ${WP_CODE_OPT} fp ${WP_FP_TEXT} flags ${WP_BASE_FLAGS} processor ${CMAKE_SYSTEM_PROCESSOR} compiler ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
    WP_DSP_IROM_PATH="${CMAKE_SOURCE_DIR}/third_party/dolphin/Data/Sys/GC/dsp_rom.bin"
    WP_DSP_COEF_PATH="${CMAKE_SOURCE_DIR}/third_party/dolphin/Data/Sys/GC/dsp_coef.bin")
set_source_files_properties(src/audio/dsp_roms.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/dolphin/Data/Sys/GC/dsp_rom.bin;${CMAKE_SOURCE_DIR}/third_party/dolphin/Data/Sys/GC/dsp_coef.bin")
target_link_libraries(wp_engine PUBLIC wp_dolphin_dsp)
if(WIN32)
    target_link_libraries(wp_engine PUBLIC gdi32 user32 d3d11 d3dcompiler dxgi ole32 windowscodecs dwmapi ws2_32 bcrypt)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(wp_engine PUBLIC Threads::Threads)
endif()
if(WP_TRACE_CALLS)
    target_compile_definitions(wp_engine PUBLIC WP_TRACE)
endif()
target_compile_options(wp_engine PRIVATE -Wall -Wextra ${WP_FP_FLAGS})

if(WIN32)
    set(WP_SDL3_DIR "${CMAKE_SOURCE_DIR}/build/deps/SDL3-3.4.16/x86_64-w64-mingw32" CACHE PATH "SDL3 development files for gamepad support")
    find_package(SDL3 CONFIG QUIET GLOBAL PATHS "${WP_SDL3_DIR}/lib/cmake/SDL3" NO_DEFAULT_PATH)
else()
    find_package(SDL3 3.4 CONFIG QUIET GLOBAL)
    option(WP_FETCH_SDL3 "Download and build SDL3 when the system has none" ON)
    if(NOT SDL3_FOUND AND WP_FETCH_SDL3)
        include(FetchContent)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(sdl3
            URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/SDL3-3.4.16.tar.gz
            URL_HASH SHA256=7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68
            DOWNLOAD_EXTRACT_TIMESTAMP ON)
        FetchContent_MakeAvailable(sdl3)
        set(SDL3_FOUND TRUE)
        set(WP_SDL_PACKAGES "Debian and Ubuntu: sudo apt install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev libpulse-dev libasound2-dev libudev-dev libdbus-1-dev\nFedora: sudo dnf install libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXi-devel libXScrnSaver-devel libXtst-devel libxkbcommon-devel wayland-devel wayland-protocols-devel libdecor-devel mesa-libEGL-devel mesa-libGL-devel pulseaudio-libs-devel alsa-lib-devel systemd-devel dbus-devel\nArch: sudo pacman -S --needed sdl3")
        foreach(WP_SDL_FEATURE X11 WAYLAND PULSEAUDIO PIPEWIRE ALSA)
            get_directory_property(WP_HAVE_${WP_SDL_FEATURE} DIRECTORY "${sdl3_SOURCE_DIR}" DEFINITION HAVE_${WP_SDL_FEATURE})
        endforeach()
        if(NOT WP_HAVE_X11 AND NOT WP_HAVE_WAYLAND)
            message(FATAL_ERROR "SDL3 found no X11 or Wayland development files, so the game could not open a window. Install them and build again:\n${WP_SDL_PACKAGES}")
        endif()
        if(NOT WP_HAVE_PULSEAUDIO AND NOT WP_HAVE_PIPEWIRE AND NOT WP_HAVE_ALSA)
            message(FATAL_ERROR "SDL3 found no PulseAudio, PipeWire or ALSA development files, so the game would have no sound. Install them and build again:\n${WP_SDL_PACKAGES}")
        endif()
    endif()
    option(WP_REQUIRE_SDL3 "Stop when SDL3 is missing instead of building the game without a window" OFF)
    if(NOT SDL3_FOUND AND WP_REQUIRE_SDL3)
        message(FATAL_ERROR "SDL3 was not found. Install the SDL3 development package of your distribution, or allow the download of SDL3 (WP_FETCH_SDL3).")
    endif()
endif()
if(SDL3_FOUND)
    target_sources(wp_engine PRIVATE src/input/gamepad.cpp src/input/real_wiimote.cpp)
    if(TARGET SDL3::SDL3)
        target_link_libraries(wp_engine PUBLIC SDL3::SDL3)
    else()
        target_link_libraries(wp_engine PUBLIC SDL3::SDL3-static)
    endif()
else()
    target_sources(wp_engine PRIVATE src/input/no_gamepad.cpp src/input/no_real_wiimote.cpp)
endif()
if(NOT WIN32)
    if(SDL3_FOUND)
        target_sources(wp_engine PRIVATE src/gpu/gx_render_gl.cpp src/platform/video_sdl.cpp src/platform/titlebar_sdl.cpp)
        target_compile_definitions(wp_engine PRIVATE WP_SDL_PLATFORM)
    else()
        target_sources(wp_engine PRIVATE src/gpu/null_render.cpp src/platform/video_headless.cpp)
    endif()
endif()

add_library(wp_app INTERFACE)
target_sources(wp_app INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src/app/main.cpp")
if(WIN32)
    target_link_options(wp_app INTERFACE -Wl,--stack,536870912)
endif()
