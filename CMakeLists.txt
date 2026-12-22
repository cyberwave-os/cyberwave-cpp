# Top-level build: REST client, cyberwave SDK layer, and optional tests/examples.
cmake_minimum_required(VERSION 3.14)
# 0.5.0: AssetManager::rebuild_universal_schema dropped its trailing
# `preserve_authored` parameter, because the backend endpoint no longer takes it
# (a rebuild is now parse + asset patches, and discards live edits). A call site
# passing three arguments no longer compiles, and the mangled symbol changed again,
# so a consumer linking a prebuilt cyberwave_sdk must rebuild.
# 0.4.0: PointCloudSample carries map/session identity; rebuild binary consumers.
# 0.3.0: IDepthSource gains captured point-cloud samples with frame + timestamp.
# Existing sources remain source-compatible; rebuild binary consumers of the interface.
# 0.2.1: acquisition stamps are read off a suspend-inclusive clock
# (CLOCK_BOOTTIME where it exists), so a host that sleeps no longer skews the
# (wall, monotonic) offset by the whole suspend. Purely additive to the ABI --
# `monotonic_clock_name()` and `monotonic_clock_is_suspend_inclusive()` are new
# symbols and no existing signature moved, so a prebuilt consumer still links.
# 0.2.0: AssetManager::rebuild_universal_schema gained a trailing
# `preserve_authored` parameter. Defaulted, so every existing call site still
# compiles, but the mangled symbol changed — a consumer linking a prebuilt
# cyberwave_sdk must rebuild rather than swap the artifact. The version is what
# `find_package(CyberwaveCppSDK 0.2)` pins against; `SameMajorVersion` below means
# 0.x consumers are not locked out, so this is a signal, not a wall.
project(CyberwaveCppSDK VERSION 0.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(FetchContent)

option(CYBERWAVE_BUILD_TESTS "Build cyberwave C++ SDK tests" ON)
option(CYBERWAVE_BUILD_EXAMPLES "Build cyberwave C++ SDK examples" ON)
option(CYBERWAVE_ENABLE_WEBRTC "Enable WebRTC support (fetches LibDataChannel if not found)" ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/rest/CMakeLists.txt")
    message(FATAL_ERROR
        "Generated REST sources are missing in ${CMAKE_CURRENT_SOURCE_DIR}/rest.\n"
        "Run ./install.sh (preferred) or ../cpp-sdk-gen.sh first.")
endif()

find_package(cpprestsdk REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(FFMPEG QUIET IMPORTED_TARGET libavcodec libavutil libswscale)
endif()

# REST client (generated)
add_subdirectory(rest)

# Suppress cpprestsdk's U() macro for all consumers of CppRestOpenAPIClient.
# Without this, U(x) leaks into downstream headers (e.g. fmt/core.h) where 'U'
# is used as a template parameter name, causing hard compilation errors on
# Ubuntu 24.04 (fmt 9 + GCC 13 + C++20).
target_compile_definitions(CppRestOpenAPIClient INTERFACE _TURN_OFF_PLATFORM_STRING)

# Suppress warnings in auto-generated OpenAPI REST client code.
# The cpp-restsdk generator emits enum-to-string switch statements without a
# default return path, triggering -Wreturn-type on every model that has enums.
# These are harmless (the switch is exhaustive) but drown CI logs in noise.
target_compile_options(CppRestOpenAPIClient PRIVATE -Wno-return-type)

# The generated rest/CMakeLists.txt may contain Clang-only flags like
# -Wno-unused-lambda-capture.  Strip them on GCC where they produce notes.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    get_target_property(_rest_opts CppRestOpenAPIClient COMPILE_OPTIONS)
    if(_rest_opts)
        list(REMOVE_ITEM _rest_opts "-Wno-unused-lambda-capture")
        set_target_properties(CppRestOpenAPIClient PROPERTIES COMPILE_OPTIONS "${_rest_opts}")
    endif()
endif()

# Hand-crafted SDK layer (config, exceptions, client, twin, alerts, workspaces, edges)
set(CYBERWAVE_SDK_HEADERS
    include/cyberwave/config.h
    include/cyberwave/exceptions.h
    include/cyberwave/client.h
    include/cyberwave/twin.h
    include/cyberwave/alerts.h
    include/cyberwave/workspaces.h
    include/cyberwave/edges.h
    include/cyberwave/projects.h
    include/cyberwave/environments.h
    include/cyberwave/assets.h
    include/cyberwave/twins.h
    include/cyberwave/workflows.h
    include/cyberwave/scene.h
    include/cyberwave/data.h
    include/cyberwave/workers.h
    include/cyberwave/manifest.h
    include/cyberwave/navigation.h
    include/cyberwave/motion.h
    include/cyberwave/locomotion_contracts.h
    include/cyberwave/joints.h
    include/cyberwave/constants.h
    include/cyberwave/utils.h
    include/cyberwave/twin_subclasses.h
    include/cyberwave/compact.h
    include/cyberwave/keyboard.h
    include/cyberwave/mqtt_identity.h
    include/cyberwave/mqtt_interface.h
    include/cyberwave/cyberwave_mqtt_client_adapter.h
    include/cyberwave/device_pairing.h
    include/cyberwave/edge/edge_config.h
    include/cyberwave/edge/base_edge_node.h
    include/cyberwave/edge/amr_types.h
    include/cyberwave/edge/amr_adapter.h
    include/cyberwave/edge/amr_edge_node.h
    include/cyberwave/camera_streaming.h
)
set(CYBERWAVE_SDK_SOURCES
    src/cyberwave/config.cpp
    src/cyberwave/exceptions.cpp
    src/cyberwave/client.cpp
    src/cyberwave/twin.cpp
    src/cyberwave/alerts.cpp
    src/cyberwave/workspaces.cpp
    src/cyberwave/edges.cpp
    src/cyberwave/projects.cpp
    src/cyberwave/environments.cpp
    src/cyberwave/assets.cpp
    src/cyberwave/twins.cpp
    src/cyberwave/workflows.cpp
    src/cyberwave/scene.cpp
    src/cyberwave/data.cpp
    src/cyberwave/workers.cpp
    src/cyberwave/manifest.cpp
    src/cyberwave/navigation.cpp
    src/cyberwave/motion.cpp
    src/cyberwave/joints.cpp
    src/cyberwave/utils.cpp
    src/cyberwave/twin_subclasses.cpp
    src/cyberwave/compact.cpp
    src/cyberwave/keyboard.cpp
    src/cyberwave/device_pairing.cpp
    src/cyberwave/edge/edge_config.cpp
    src/cyberwave/edge/base_edge_node.cpp
    src/cyberwave/edge/amr_types.cpp
    src/cyberwave/edge/amr_edge_node.cpp
    src/cyberwave/camera_streaming.cpp
)

add_library(cyberwave_sdk ${CYBERWAVE_SDK_HEADERS} ${CYBERWAVE_SDK_SOURCES})
target_include_directories(cyberwave_sdk
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/rest/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(cyberwave_sdk PUBLIC
    CppRestOpenAPIClient
    cpprestsdk::cpprest
    OpenSSL::SSL
    OpenSSL::Crypto
)
if(FFMPEG_FOUND)
    target_link_libraries(cyberwave_sdk PUBLIC PkgConfig::FFMPEG)
    target_compile_definitions(cyberwave_sdk PRIVATE CYBERWAVE_HAS_FFMPEG=1)
    set(CYBERWAVE_SDK_HAS_FFMPEG TRUE)
else()
    message(STATUS "FFmpeg development libraries not found — CameraStreamer will build without H264 encoding support.")
    set(CYBERWAVE_SDK_HAS_FFMPEG FALSE)
endif()

# WebRTC producer support (libdatachannel / rtc.hpp).
# Tries the system package first; fetches from source automatically when missing.
set(CYBERWAVE_SDK_HAS_WEBRTC FALSE)
if(CYBERWAVE_ENABLE_WEBRTC)
    set(CYBERWAVE_SDK_HAS_WEBRTC TRUE)
    find_package(LibDataChannel QUIET)
    if(LibDataChannel_FOUND)
        message(STATUS "Using system LibDataChannel")
        target_link_libraries(cyberwave_sdk PRIVATE LibDataChannel::LibDataChannel)
    else()
        message(STATUS "LibDataChannel not found on system — fetching v0.22.4 from source")
        FetchContent_Declare(
            libdatachannel
            GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
            GIT_TAG v0.22.4
            GIT_SHALLOW TRUE
        )
        set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
        set(NO_MEDIA OFF CACHE BOOL "" FORCE)
        set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
        set(NO_TESTS ON CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        # plog (bundled inside libdatachannel) uses cmake_minimum_required < 3.5,
        # which CMake 3.30+ rejects unless this floor is set explicitly.
        set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
        FetchContent_MakeAvailable(libdatachannel)
        target_link_libraries(cyberwave_sdk PRIVATE datachannel)
    endif()
    target_compile_definitions(cyberwave_sdk PRIVATE CYBERWAVE_HAS_LIBDATACHANNEL=1)

    # camera_streaming.cpp uses spdlog/fmt for logging inside the WebRTC code path.
    # Define SPDLOG_HEADER_ONLY and FMT_HEADER_ONLY so that all spdlog and fmt
    # symbols are fully instantiated inside camera_streaming.cpp.o without linking
    # against a compiled libspdlog.so or libfmt.so.  This avoids exporting a
    # shared-library dependency into the installed CMake targets file, which would
    # break downstream consumers that don't have spdlog on their CMake search path.
    target_compile_definitions(cyberwave_sdk PRIVATE SPDLOG_HEADER_ONLY FMT_HEADER_ONLY)

    # Homebrew and some distro spdlog packages are built with SPDLOG_FMT_EXTERNAL,
    # so spdlog/fmt/fmt.h includes <fmt/format.h> and needs fmt headers on the path.
    # Use include paths only — target_link_libraries would leak spdlog/fmt imported
    # targets into install(EXPORT) and break find_package-only downstream consumers.
    find_package(fmt CONFIG QUIET)
    find_package(spdlog CONFIG QUIET)
    if(TARGET spdlog::spdlog_header_only)
        get_target_property(_spdlog_inc spdlog::spdlog_header_only INTERFACE_INCLUDE_DIRECTORIES)
        if(_spdlog_inc)
            target_include_directories(cyberwave_sdk PRIVATE ${_spdlog_inc})
        endif()
    elseif(TARGET spdlog::spdlog)
        get_target_property(_spdlog_inc spdlog::spdlog INTERFACE_INCLUDE_DIRECTORIES)
        if(_spdlog_inc)
            target_include_directories(cyberwave_sdk PRIVATE ${_spdlog_inc})
        endif()
    else()
        find_path(SPDLOG_INCLUDE_DIR NAMES spdlog/spdlog.h)
        if(SPDLOG_INCLUDE_DIR)
            get_filename_component(SPDLOG_INCLUDE_PARENT "${SPDLOG_INCLUDE_DIR}" DIRECTORY)
            target_include_directories(cyberwave_sdk PRIVATE "${SPDLOG_INCLUDE_PARENT}")
        endif()
    endif()
    if(TARGET fmt::fmt-header-only)
        get_target_property(_fmt_inc fmt::fmt-header-only INTERFACE_INCLUDE_DIRECTORIES)
        if(_fmt_inc)
            target_include_directories(cyberwave_sdk PRIVATE ${_fmt_inc})
        endif()
    elseif(TARGET fmt::fmt)
        get_target_property(_fmt_inc fmt::fmt INTERFACE_INCLUDE_DIRECTORIES)
        if(_fmt_inc)
            target_include_directories(cyberwave_sdk PRIVATE ${_fmt_inc})
        endif()
    else()
        find_path(FMT_INCLUDE_DIR NAMES fmt/format.h)
        if(FMT_INCLUDE_DIR)
            get_filename_component(FMT_INCLUDE_PARENT "${FMT_INCLUDE_DIR}" DIRECTORY)
            target_include_directories(cyberwave_sdk PRIVATE "${FMT_INCLUDE_PARENT}")
        else()
            message(WARNING
                "fmt development headers not found. camera_streaming.cpp requires fmt when "
                "spdlog is built with SPDLOG_FMT_EXTERNAL (e.g. Homebrew spdlog).")
        endif()
    endif()
endif()

# Install targets and package config so downstream users can find_package(CyberwaveCppSDK CONFIG REQUIRED).
install(
    TARGETS cyberwave_sdk
    EXPORT CyberwaveCppSDKTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(TARGET CppRestOpenAPIClient)
    install(
        TARGETS CppRestOpenAPIClient
        EXPORT CyberwaveCppSDKTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
endif()

install(
    DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/include/cyberwave
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

# cyberwave_mqtt_adapter.h includes this public header.
install(
    FILES ${CMAKE_CURRENT_SOURCE_DIR}/mqtt/mqtt_client.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cyberwave
)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/rest/include/CppRestOpenAPIClient")
    install(
        DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/rest/include/CppRestOpenAPIClient
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
endif()

set(CYBERWAVE_CMAKE_CONFIG_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/CyberwaveCppSDK")

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CyberwaveCppSDKConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKConfig.cmake
    INSTALL_DESTINATION ${CYBERWAVE_CMAKE_CONFIG_INSTALL_DIR}
)

# Stamp build-time feature flags so the config template can conditionally
# require optional dependencies only when they were part of the build.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CyberwaveCppSDKBuildConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKBuildConfig.cmake
    @ONLY
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKConfigVersion.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/CyberwaveCppSDKBuildConfig.cmake
    DESTINATION ${CYBERWAVE_CMAKE_CONFIG_INSTALL_DIR}
)

install(
    EXPORT CyberwaveCppSDKTargets
    FILE CyberwaveCppSDKTargets.cmake
    NAMESPACE CyberwaveCppSDK::
    DESTINATION ${CYBERWAVE_CMAKE_CONFIG_INSTALL_DIR}
)

if(CYBERWAVE_BUILD_TESTS)
    enable_testing()

    # All tests link cyberwave_sdk which transitively provides OpenSSL, cpprestsdk,
    # and rest/include — no need to repeat those dependencies per target.
    set(_CYBERWAVE_UNIT_TESTS
        test_config test_exceptions test_client test_alerts test_workspaces
        test_edges test_projects test_environments test_assets test_twins
        test_workflows test_scene test_data test_workers test_manifest
        test_utils test_twin_subclasses test_compact test_motion test_locomotion_contracts
        test_navigation test_keyboard test_device_pairing test_edge_node
        test_amr_edge_node test_camera_streaming test_h264_capture_sei test_depth_streaming
        test_mqtt_config test_twin test_mqtt_interface test_mqtt_identity
    )
    foreach(_t IN LISTS _CYBERWAVE_UNIT_TESTS)
        add_executable(${_t} tests/${_t}.cpp)
        target_link_libraries(${_t} PRIVATE cyberwave_sdk)
        # CI builds Release, whose -DNDEBUG compiles every assert() in these
        # tests away, so they would pass whatever they observed. GCC and Clang
        # apply -D/-U in order, and target options follow the config flags.
        target_compile_options(${_t} PRIVATE -UNDEBUG)
        add_test(NAME ${_t} COMMAND ${_t})
    endforeach()

    # Wire shape of the real MQTT client's joint payload, checked without a
    # broker. Header-only: it needs the libmosquitto and nlohmann_json headers
    # that mqtt_client.h includes, and links nothing of the SDK.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND AND NOT TARGET PkgConfig::MOSQUITTO)
        pkg_check_modules(MOSQUITTO QUIET IMPORTED_TARGET libmosquitto)
    endif()
    find_package(nlohmann_json QUIET)
    # libmosquitto 2.1 headers include <cjson/cJSON.h>, and Homebrew's
    # libmosquitto.pc does not put cJSON on the include path.
    if(PkgConfig_FOUND AND NOT TARGET PkgConfig::CJSON)
        pkg_check_modules(CJSON QUIET IMPORTED_TARGET libcjson)
        if(NOT CJSON_FOUND)
            pkg_check_modules(CJSON QUIET IMPORTED_TARGET cjson)
        endif()
    endif()
    if(TARGET PkgConfig::MOSQUITTO AND nlohmann_json_FOUND)
        add_executable(test_mqtt_joint_payload tests/test_mqtt_joint_payload.cpp)
        target_include_directories(test_mqtt_joint_payload PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/mqtt
            ${CMAKE_CURRENT_SOURCE_DIR}/include
        )
        target_link_libraries(test_mqtt_joint_payload PRIVATE PkgConfig::MOSQUITTO nlohmann_json::nlohmann_json)
        if(TARGET PkgConfig::CJSON)
            target_link_libraries(test_mqtt_joint_payload PRIVATE PkgConfig::CJSON)
        else()
            find_path(CJSON_INCLUDE_DIR NAMES cjson/cJSON.h)
            if(CJSON_INCLUDE_DIR)
                target_include_directories(test_mqtt_joint_payload PRIVATE ${CJSON_INCLUDE_DIR})
            endif()
        endif()
        add_test(NAME test_mqtt_joint_payload COMMAND test_mqtt_joint_payload)
    else()
        message(STATUS "test_mqtt_joint_payload skipped: libmosquitto or nlohmann_json headers not found")
    endif()

    # What the SDK publishes, checked against the golden MQTT fixtures the
    # backend's contract tests also read (common/protobuf/fixtures/mqtt in the
    # monorepo). The tests read the fixtures in place, so they always check the
    # current contract; the open-source mirror of this SDK has no common/ tree,
    # and there they are not built.
    set(_CW_MQTT_FIXTURES "${CMAKE_CURRENT_SOURCE_DIR}/../../common/protobuf/fixtures/mqtt")
    get_filename_component(_CW_MQTT_FIXTURES "${_CW_MQTT_FIXTURES}" ABSOLUTE)
    if(EXISTS "${_CW_MQTT_FIXTURES}/twin/v1/position.json" AND nlohmann_json_FOUND)
        # The real MQTT client, compiled in, with libmosquitto replaced by a
        # fake in the test (so no libmosquitto is linked, only its header).
        find_package(spdlog QUIET)
        find_package(Threads REQUIRED)
        if(TARGET PkgConfig::MOSQUITTO AND TARGET spdlog::spdlog)
            add_executable(test_mqtt_contract_fixtures
                tests/test_mqtt_contract_fixtures.cpp
                mqtt/mqtt_client.cpp
            )
            set_target_properties(test_mqtt_contract_fixtures PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
            target_include_directories(test_mqtt_contract_fixtures PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/mqtt
                ${CMAKE_CURRENT_SOURCE_DIR}/include
                ${MOSQUITTO_INCLUDE_DIRS}
            )
            if(TARGET PkgConfig::CJSON)
                target_include_directories(test_mqtt_contract_fixtures PRIVATE ${CJSON_INCLUDE_DIRS})
            else()
                find_path(CJSON_INCLUDE_DIR NAMES cjson/cJSON.h)
                if(CJSON_INCLUDE_DIR)
                    target_include_directories(test_mqtt_contract_fixtures PRIVATE ${CJSON_INCLUDE_DIR})
                endif()
            endif()
            target_link_libraries(test_mqtt_contract_fixtures PRIVATE
                nlohmann_json::nlohmann_json spdlog::spdlog OpenSSL::Crypto Threads::Threads
            )
            target_compile_definitions(test_mqtt_contract_fixtures PRIVATE
                CYBERWAVE_MQTT_FIXTURES_DIR="${_CW_MQTT_FIXTURES}"
            )
            target_compile_options(test_mqtt_contract_fixtures PRIVATE -UNDEBUG)
            add_test(NAME test_mqtt_contract_fixtures COMMAND test_mqtt_contract_fixtures)
        else()
            message(STATUS "test_mqtt_contract_fixtures skipped: libmosquitto headers or spdlog not found")
        endif()

        # BaseEdgeNode's publish_* helpers and the camera streamer's heartbeat.
        add_executable(test_edge_contract_fixtures tests/test_edge_contract_fixtures.cpp)
        target_link_libraries(test_edge_contract_fixtures PRIVATE cyberwave_sdk nlohmann_json::nlohmann_json)
        target_compile_definitions(test_edge_contract_fixtures PRIVATE
            CYBERWAVE_MQTT_FIXTURES_DIR="${_CW_MQTT_FIXTURES}"
        )
        target_compile_options(test_edge_contract_fixtures PRIVATE -UNDEBUG)
        add_test(NAME test_edge_contract_fixtures COMMAND test_edge_contract_fixtures)
    else()
        message(STATUS "MQTT contract fixture tests skipped: no ${_CW_MQTT_FIXTURES} (open-source mirror) "
                       "or no nlohmann_json")
    endif()

    # Integration test: exercises the generated REST client against a live backend.
    add_executable(test_sdk tests/test_sdk.cpp)
    target_link_libraries(test_sdk PRIVATE CppRestOpenAPIClient cpprestsdk::cpprest OpenSSL::SSL OpenSSL::Crypto)
    add_test(NAME test_sdk COMMAND test_sdk)
    set_tests_properties(test_sdk PROPERTIES LABELS integration)
endif()

if(CYBERWAVE_BUILD_EXAMPLES)
    # ---------------------------------------------------------------------------
    # SDK-level examples (mirror Python examples/)
    # These are not registered as ctest targets — they need a live backend /
    # MQTT broker. Set CYBERWAVE_API_KEY and CYBERWAVE_BASE_URL before running.
    # ---------------------------------------------------------------------------

    # REST-only examples: build unconditionally (no MQTT lib required).
    foreach(_ex quickstart compact alerts workflows capture_frame)
        add_executable(example_${_ex} examples/${_ex}.cpp)
        target_link_libraries(example_${_ex} PRIVATE cyberwave_sdk)
        set_target_properties(example_${_ex} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
    endforeach()

    # MQTT examples: only built when libmosquitto (and its deps) are available.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND AND NOT TARGET PkgConfig::MOSQUITTO)
        pkg_check_modules(MOSQUITTO QUIET IMPORTED_TARGET libmosquitto)
    endif()
    find_package(nlohmann_json QUIET)
    find_package(spdlog QUIET)

    if(TARGET PkgConfig::MOSQUITTO AND nlohmann_json_FOUND AND spdlog_FOUND)
        message(STATUS "libmosquitto found — building MQTT examples (camera_stream, depth_stream, command_receiver_simple, go2_locomotion)")

        # Build the mqtt/ subdirectory to get the cyberwave_mqtt_client target.
        # EXCLUDE_FROM_ALL avoids polluting `make all` / `cmake --build`.
        add_subdirectory(mqtt EXCLUDE_FROM_ALL)

        foreach(_ex camera_stream depth_stream command_receiver_simple go2_locomotion)
            add_executable(example_${_ex} examples/${_ex}.cpp)
            # mqtt/ directory provides mqtt_client.h (needed by cyberwave_mqtt_adapter.h)
            target_include_directories(example_${_ex} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/mqtt)
            target_link_libraries(example_${_ex} PRIVATE cyberwave_sdk cyberwave_mqtt_client)
            set_target_properties(example_${_ex} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
        endforeach()

        # quickstart can optionally auto-wire MQTT subscriptions when the MQTT
        # adapter is available.
        target_include_directories(example_quickstart PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/mqtt)
        target_link_libraries(example_quickstart PRIVATE cyberwave_mqtt_client)
        target_compile_definitions(example_quickstart PRIVATE CYBERWAVE_HAVE_MQTT=1)

        # Optional OpenCV frame-source example for the raw VideoFrame contract.
        find_package(OpenCV QUIET COMPONENTS core imgproc videoio)
        if(OpenCV_FOUND)
            add_executable(example_camera_stream_opencv examples/camera_stream_opencv.cpp)
            target_include_directories(example_camera_stream_opencv PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/mqtt
                ${OpenCV_INCLUDE_DIRS}
            )
            target_link_libraries(example_camera_stream_opencv PRIVATE
                cyberwave_sdk
                cyberwave_mqtt_client
                ${OpenCV_LIBS}
            )
            set_target_properties(example_camera_stream_opencv PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
        else()
            message(STATUS "OpenCV not found — skipping MQTT example camera_stream_opencv.")
        endif()
    else()
        message(STATUS "libmosquitto not found — MQTT examples skipped (camera_stream, depth_stream, command_receiver_simple, go2_locomotion).")
        message(STATUS "  Install libmosquitto-dev, nlohmann-json and spdlog to build them.")
    endif()
endif()
