cmake_minimum_required(VERSION 3.24)

project(fyre_starter
    VERSION 0.1.0
    DESCRIPTION "Minimal Fyre Dear ImGui Layer-2 starter application"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Reuse the parent fyre-dear-imgui repository cleanly without pulling Showcase or Layer-3 privacy targets.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." "${CMAKE_CURRENT_BINARY_DIR}/fyre_dear_imgui_deps" EXCLUDE_FROM_ALL)

add_executable(fyre_starter
    main.cpp
)

# Strictly Layer-2 only (`fyre::dear_imgui`) — ZERO Layer-3 privacy modules!
target_link_libraries(fyre_starter
    PRIVATE
        fyre::dear_imgui
        fyre_compile_options
)
