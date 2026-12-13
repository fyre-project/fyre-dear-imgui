cmake_minimum_required(VERSION 3.24)

project(fyre_dear_imgui
    VERSION 0.1.0
    DESCRIPTION "Spec-conformant Fyre Native Client for Dear ImGui (text/dear-imgui+vml & text/dear-imgui+vss)"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
enable_testing()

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

# Layer 1: Bridge over crane-mock v0.2.0
add_subdirectory(libs/fyre-bridge)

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

# Layer 4: 16-route Showcase Kit & Showcase App
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/fyre-showcase-kit/CMakeLists.txt")
    add_subdirectory(libs/fyre-showcase-kit)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
    add_subdirectory(app)
endif()
