cmake_minimum_required(VERSION 3.24)

project(fyre-dear-imgui
    VERSION 0.3.0
    DESCRIPTION "Spec-conformant Fyre Native Client for Dear ImGui (client-spec v1.2.0, text/dear-imgui+vml & text/dear-imgui+vss)"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(FetchContent)
include(CTest)
enable_testing()

option(FYRE_DEAR_IMGUI_INSTALL "Enable CMake install and package config rules" ${PROJECT_IS_TOP_LEVEL})
set(FYRE_BRIDGE_CPP_TAG "v0.3.0" CACHE STRING "fyre-bridge-cpp git tag when fetching via FetchContent")
set(FYRE_TCK_DIR "" CACHE PATH "Optional path to fyre-tck repository for conformance suite")

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_library(fyre_compile_options INTERFACE)
target_compile_features(fyre_compile_options INTERFACE cxx_std_20)
if(MSVC)
    target_compile_options(fyre_compile_options INTERFACE /W4 /permissive-)
else()
    target_compile_options(fyre_compile_options INTERFACE -Wall -Wextra -Wpedantic)
endif()

include(cmake/FyreImGuiDeps.cmake)

# Layer 1: Shared hardened fyre-bridge-cpp (v0.3.0) over crane-mock v0.3.0
if(NOT TARGET fyre::bridge)
    if(NOT FYRE_CRANE_MOCK_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/crane-mock/include/crane_mock.h")
        set(FYRE_CRANE_MOCK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/crane-mock" CACHE PATH "" FORCE)
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-bridge-cpp/CMakeLists.txt")
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-bridge-cpp"
            "${CMAKE_BINARY_DIR}/_deps/fyre-bridge-cpp"
        )
    else()
        find_package(fyre-bridge 0.3.0 CONFIG QUIET)
        if(NOT TARGET fyre::bridge)
            FetchContent_Declare(
                fyre_bridge_cpp
                GIT_REPOSITORY https://github.com/fyre-project/fyre-bridge-cpp.git
                GIT_TAG "${FYRE_BRIDGE_CPP_TAG}"
                GIT_SHALLOW TRUE
            )
            FetchContent_MakeAvailable(fyre_bridge_cpp)
        endif()
    endif()
endif()

# Layer 2: Native Dear ImGui Fyre Runtime (NEVER links Layer 3 privacy modules)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-dear-imgui/CMakeLists.txt")
    add_subdirectory(libs/fyre-dear-imgui)
endif()

# Layer 3: Opt-in privacy-isolated capability modules (separate targets)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-location/CMakeLists.txt")
    add_subdirectory(libs/fyre-location)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-motion/CMakeLists.txt")
    add_subdirectory(libs/fyre-motion)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-notifications/CMakeLists.txt")
    add_subdirectory(libs/fyre-notifications)
endif()

# Dedicated Layer-3 opt-in privacy capability test binary (isolated from Layer 2 & Showcase)
if(BUILD_TESTING
   AND TARGET fyre_location
   AND TARGET fyre_motion
   AND TARGET fyre_notifications
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-dear-imgui/tests/fyre_optin_capabilities_tests.cpp")
    add_executable(fyre_optin_capabilities_tests
        libs/fyre-dear-imgui/tests/fyre_optin_capabilities_tests.cpp
    )
    target_link_libraries(fyre_optin_capabilities_tests
        PRIVATE
            fyre::location
            fyre::motion
            fyre::notifications
            fyre_compile_options
    )
    add_test(NAME fyre_optin_capabilities_tests COMMAND fyre_optin_capabilities_tests)
endif()

# Dedicated fyre-tck conformance adapter test target
if(BUILD_TESTING
   AND TARGET fyre_dear_imgui
   AND TARGET fyre_location
   AND TARGET fyre_motion
   AND TARGET fyre_notifications
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-dear-imgui/tests/fyre_dear_imgui_tck_test.cpp")
    if(FYRE_TCK_DIR)
        set(_fyre_tck_root "${FYRE_TCK_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-tck/fixtures/wire/manifest.json")
        set(_fyre_tck_root "${CMAKE_CURRENT_SOURCE_DIR}/../fyre-tck")
    else()
        set(_fyre_tck_root "")
    endif()

    add_executable(fyre_dear_imgui_tck_test
        libs/fyre-dear-imgui/tests/fyre_dear_imgui_tck_test.cpp
    )
    target_link_libraries(fyre_dear_imgui_tck_test
        PRIVATE
            fyre::location
            fyre::motion
            fyre::notifications
            fyre_compile_options
    )
    if(_fyre_tck_root)
        target_compile_definitions(fyre_dear_imgui_tck_test
            PRIVATE
                FYRE_TCK_DEFAULT_DIR="${_fyre_tck_root}"
        )
    endif()
    add_test(NAME fyre_dear_imgui_tck_test COMMAND fyre_dear_imgui_tck_test)
endif()

# Layer 4: 16-route Showcase Kit & Showcase App
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-showcase-kit/CMakeLists.txt")
    add_subdirectory(libs/fyre-showcase-kit)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
    add_subdirectory(app)
endif()

# CMake Package Install & Export
if(FYRE_DEAR_IMGUI_INSTALL)
    set(_fyre_export_targets imgui_core)
    if(TARGET fyre_dear_imgui)
        list(APPEND _fyre_export_targets fyre_dear_imgui)
    endif()
    if(TARGET fyre_location)
        list(APPEND _fyre_export_targets fyre_location)
    endif()
    if(TARGET fyre_motion)
        list(APPEND _fyre_export_targets fyre_motion)
    endif()
    if(TARGET fyre_notifications)
        list(APPEND _fyre_export_targets fyre_notifications)
    endif()

    install(TARGETS ${_fyre_export_targets}
        EXPORT fyre-dear-imguiTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    # Install vendored Dear ImGui headers needed by public fyre/imgui headers
    install(FILES
        "${imgui_SOURCE_DIR}/imconfig.h"
        "${imgui_SOURCE_DIR}/imgui.h"
        "${imgui_SOURCE_DIR}/imgui_internal.h"
        "${imgui_SOURCE_DIR}/imstb_rectpack.h"
        "${imgui_SOURCE_DIR}/imstb_textedit.h"
        "${imgui_SOURCE_DIR}/imstb_truetype.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/fyre/imgui_vendor"
    )

    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-dear-imgui/include/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-location/include")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-location/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-motion/include")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-motion/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-notifications/include")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-notifications/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        )
    endif()

    set(_fyre_cmake_install_dir "${CMAKE_INSTALL_LIBDIR}/cmake/fyre-dear-imgui")

    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fyre-dear-imguiConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-dear-imguiConfig.cmake"
        INSTALL_DESTINATION "${_fyre_cmake_install_dir}"
    )

    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-dear-imguiConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMajorVersion
    )

    install(EXPORT fyre-dear-imguiTargets
        FILE fyre-dear-imguiTargets.cmake
        NAMESPACE fyre::
        DESTINATION "${_fyre_cmake_install_dir}"
    )

    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-dear-imguiConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/fyre-dear-imguiConfigVersion.cmake"
        DESTINATION "${_fyre_cmake_install_dir}"
    )
endif()
