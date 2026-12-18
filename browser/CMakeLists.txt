# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(wpebrowser LANGUAGES C CXX)

# The kit: -DWNK_KIT_DIR=..., else $WNK_KIT_DIR, else where it was when tools/new-app.py made this.
# A relative path is taken from this folder (a git submodule at kit/ would be "kit").
if (DEFINED ENV{WNK_KIT_DIR})
    set(_kit_default "$ENV{WNK_KIT_DIR}")
else ()
    set(_kit_default "../third_party/webos-native-app-kit")
endif ()
set(WNK_KIT_DIR "${_kit_default}" CACHE PATH "The webOS native app kit (absolute, or relative to this folder)")
get_filename_component(_kit "${WNK_KIT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if (NOT EXISTS "${_kit}/cmake/WnkApp.cmake")
    message(FATAL_ERROR "The webOS native app kit is not at ${_kit}: set WNK_KIT_DIR")
endif ()
# set(WNK_FFMPEG ON)  # media playback: see the kit's docs/AGENT-APP-GUIDE.md, "Media playback"
include("${_kit}/cmake/WnkApp.cmake")

# The WebKit engine (engine/ built with the glibc 2.28 toolchain, plus its bundled libraries) is staged by
# tools/stage-engine.sh into a folder named "engine"; when it exists the ipk carries it next to the app.
# SwiftTV: the softfp JIT build (tools/build-softfp-jit.sh, the one upstream ships) stages to engine-stage-jit; that
# folder is preferred when it exists. -DSWIFTTV_REQUIRE_ENGINE=ON (tools/swifttv/package.sh) makes a package
# without an engine an error instead of a quiet "engine not found" on the TV.
set(_stage_default "${CMAKE_CURRENT_SOURCE_DIR}/../build/engine-stage/engine")
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../build/engine-stage-jit/engine/wpe-engine")
    set(_stage_default "${CMAKE_CURRENT_SOURCE_DIR}/../build/engine-stage-jit/engine")
endif ()
set(WPEB_ENGINE_STAGE "${_stage_default}" CACHE PATH "Staged engine folder")
option(SWIFTTV_REQUIRE_ENGINE "Fail the configuration when no staged engine is found" OFF)
if (EXISTS "${WPEB_ENGINE_STAGE}/wpe-engine")
    set(WPEB_ENGINE_EXTRA_DIR "${WPEB_ENGINE_STAGE}")
    message(STATUS "wpebrowser: packaging the engine from ${WPEB_ENGINE_STAGE}")
elseif (SWIFTTV_REQUIRE_ENGINE)
    message(FATAL_ERROR "No staged engine at ${WPEB_ENGINE_STAGE} (tools/bootstrap-engine.sh, tools/stage-engine.sh)")
else ()
    set(WPEB_ENGINE_EXTRA_DIR "")
    message(WARNING "wpebrowser: no staged engine at ${WPEB_ENGINE_STAGE}; the package will show 'engine not found'")
endif ()

# SwiftTV: one place for the app's id (also browser/build.sh and tools/stage-engine.sh, which take SWIFTTV_APPID
# from the environment). A different id from Wren's: the two install side by side and never share a profile,
# runtime folder or update feed.
set(SWIFTTV_APPID "org.swifttv.c3" CACHE STRING "webOS app id of this build")
if (DEFINED ENV{SWIFTTV_APPID})
    set(SWIFTTV_APPID "$ENV{SWIFTTV_APPID}" CACHE STRING "webOS app id of this build" FORCE)
endif ()

add_executable(wpebrowser main.cpp chrome.cpp screens.cpp profile.cpp storage.cpp private_loader.cpp engine_client.cpp page_view.cpp keys.cpp direct_owner.cpp media_server.cpp lg_media_player.cpp wren_ui.cpp log_export.cpp
        send_queue.cpp flags.cpp tab_policy.cpp perf_stats.cpp socket_watcher.cpp site_modes.cpp)
target_include_directories(wpebrowser PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_compile_definitions(wpebrowser PRIVATE SWIFTTV_APPID="${SWIFTTV_APPID}")
target_link_libraries(wpebrowser PRIVATE wnk_app wnk_media_ndl wnk_media_starfish ${CMAKE_DL_LIBS})
if (WNK_WEBOS)
    # LG's buffer-feed media pipeline (lg_media_player.cpp), from the NDK's starfish-media-pipeline header.
    target_include_directories(wpebrowser SYSTEM PRIVATE "${CMAKE_SYSROOT}/usr/include/starfish-media-pipeline")
    target_link_libraries(wpebrowser PRIVATE playerAPIs)
endif ()  # dlopen: libwpeb-owner.so (direct_owner.cpp)
target_include_directories(wpebrowser SYSTEM PRIVATE "${WNK_KIT_DIR}/third_party")  # nlohmann/json.hpp

# Fonts live in fonts/ next to the executable, on the host and in the ipk: the kit's Atkinson Hyperlegible and Wren's
# Manrope (both OFL; Manrope from Google Fonts, static weights 300/400/600/700).
add_custom_command(TARGET wpebrowser POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${WNK_FONT_DIR}" "$<TARGET_FILE_DIR:wpebrowser>/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/fonts" "$<TARGET_FILE_DIR:wpebrowser>/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/icons" "$<TARGET_FILE_DIR:wpebrowser>/icons"
        VERBATIM)

wnk_add_webos_package(
        TARGET wpebrowser
        APPID ${SWIFTTV_APPID}
        TITLE "SwiftTV"
        VERSION 0.1.0
        VENDOR "SwiftTV (fork of Wren by sostk)"
        ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.png"
        LARGE_ICON "${CMAKE_CURRENT_SOURCE_DIR}/largeIcon.png"
        ICON_COLOR "#0b1020"
        SUPPORT_GIP  # webOS 3.x launcher: the icon instead of a dark tile (PR #4)
        EXPECTED_NEEDED "${CMAKE_CURRENT_SOURCE_DIR}/expected-needed.txt"
        EXTRA_DIRS "${WNK_FONT_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/fonts" "${CMAKE_CURRENT_SOURCE_DIR}/icons"
        GLIBC_RUNTIMES ${WPEB_ENGINE_EXTRA_DIR}
        # Direct GPU presentation (engine/lib/libWPEBackend-webos.so, libwpeb-owner.so) must use the TV's own
        # Wayland client and wayland-egl, the ones its Mali EGL is built against.
        # Sound goes through the TV's libpulse: its PulseAudio 9.0 server rejects our newer client (tools/stage-engine.sh).
        SYSTEM_LIBS libwayland-client.so.0 libwayland-egl.so libpulse.so.0 libplayerAPIs.so.1)

# Host smoke test: OK on the focused button, then Back twice at the root quits.
wnk_add_app_test(NAME e2e.wpebrowser.starts_and_quits TARGET wpebrowser PREFIX APP_WPEBROWSER
        KEYS "Escape,Escape" PASS "browser ui ready")

if (NOT CMAKE_CROSSCOMPILING)
    # SwiftTV P4: the chrome's reaction to a loading page's engine events, batched (default) and as upstream.
    foreach (_mode batched upstream)
        add_test(NAME swifttv.chrome_refresh.${_mode} COMMAND wpebrowser)
        if (_mode STREQUAL "upstream")
            set(_flags "dirty_chrome=0")
        else ()
            set(_flags "dirty_chrome=1")
        endif ()
        set_tests_properties(swifttv.chrome_refresh.${_mode} PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=offscreen;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/test-data/chrome-${_mode};APP_WPEBROWSER_KEYS=Escape,Escape;SWIFTTV_SELFTEST=chrome;SWIFTTV_FLAGS=${_flags}"
                PASS_REGULAR_EXPRESSION "chrome selftest \\(${_mode}\\): [0-9]+ engine events, [0-9]+ refreshes, [0-9]+ tab rebuilds: PASS"
                FAIL_REGULAR_EXPRESSION "ERROR: AddressSanitizer|runtime error:|selftest.*FAIL"
                TIMEOUT 30)
    endforeach ()
    add_executable(engine-environment-test tests/engine_environment.cpp engine_client.cpp private_loader.cpp send_queue.cpp socket_watcher.cpp)
    target_compile_features(engine-environment-test PRIVATE cxx_std_17)
    target_include_directories(engine-environment-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../common")
    target_link_libraries(engine-environment-test PRIVATE wnk_logging)
    add_test(NAME engine.environment COMMAND engine-environment-test)
    # SwiftTV: policy units, host-tested without the kit.
    add_executable(send-queue-test tests/send_queue.cpp send_queue.cpp flags.cpp)
    target_compile_features(send-queue-test PRIVATE cxx_std_17)
    target_include_directories(send-queue-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../common")
    add_test(NAME swifttv.send_queue COMMAND send-queue-test)
    find_package(Threads REQUIRED)
    target_link_libraries(engine-environment-test PRIVATE Threads::Threads)
    add_executable(socket-watcher-test tests/socket_watcher.cpp socket_watcher.cpp)
    target_compile_features(socket-watcher-test PRIVATE cxx_std_17)
    target_include_directories(socket-watcher-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(socket-watcher-test PRIVATE Threads::Threads)
    add_test(NAME swifttv.socket_watcher COMMAND socket-watcher-test)
    add_executable(site-modes-test tests/site_modes.cpp site_modes.cpp)
    target_compile_features(site-modes-test PRIVATE cxx_std_17)
    target_include_directories(site-modes-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME swifttv.site_modes COMMAND site-modes-test)
    add_executable(perf-stats-test tests/perf_stats.cpp perf_stats.cpp)
    target_compile_features(perf-stats-test PRIVATE cxx_std_17)
    target_include_directories(perf-stats-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME swifttv.perf_stats COMMAND perf-stats-test)
    add_executable(tab-policy-test tests/tab_policy.cpp tab_policy.cpp)
    target_compile_features(tab-policy-test PRIVATE cxx_std_17)
    target_include_directories(tab-policy-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME swifttv.tab_policy COMMAND tab-policy-test)
    add_executable(engine-stall-test tests/engine_stall.cpp engine_client.cpp private_loader.cpp send_queue.cpp socket_watcher.cpp)
    target_compile_features(engine-stall-test PRIVATE cxx_std_17)
    target_include_directories(engine-stall-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../common")
    target_link_libraries(engine-stall-test PRIVATE wnk_logging Threads::Threads)
    add_test(NAME swifttv.engine_stall COMMAND engine-stall-test)
    add_executable(storage-test tests/storage.cpp storage.cpp)
    target_compile_features(storage-test PRIVATE cxx_std_17)
    target_include_directories(storage-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME browser.storage COMMAND storage-test)
    add_executable(log-export-test tests/log_export.cpp log_export.cpp)
    target_compile_features(log-export-test PRIVATE cxx_std_17)
    target_include_directories(log-export-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME browser.log_export COMMAND log-export-test)
    set(LOADER_FIXTURE_INTERP "/tmp/wpe-loader-test/ld-test.so.1")
    add_executable(loader-fixture tests/loader_fixture.c)
    target_link_options(loader-fixture PRIVATE "-Wl,--dynamic-linker=${LOADER_FIXTURE_INTERP}")
    add_executable(private-loader-test tests/private_loader.cpp private_loader.cpp)
    target_compile_features(private-loader-test PRIVATE cxx_std_17)
    target_include_directories(private-loader-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(private-loader-test PRIVATE
        LOADER_FIXTURE="$<TARGET_FILE:loader-fixture>" LOADER_FIXTURE_INTERP="${LOADER_FIXTURE_INTERP}")
    add_dependencies(private-loader-test loader-fixture)
    add_test(NAME browser.private_loader COMMAND private-loader-test)
endif ()
