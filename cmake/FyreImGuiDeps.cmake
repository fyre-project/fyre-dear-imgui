include_guard(GLOBAL)

include(FetchContent)

set(FYRE_IMGUI_TAG "v1.93.1-docking" CACHE STRING "Dear ImGui git tag to fetch via FetchContent")
set(FYRE_IMGUI_SOURCE_DIR "" CACHE PATH "Optional pre-fetched Dear ImGui source directory")

if(FYRE_IMGUI_SOURCE_DIR AND EXISTS "${FYRE_IMGUI_SOURCE_DIR}/imgui.h")
    set(imgui_SOURCE_DIR "${FYRE_IMGUI_SOURCE_DIR}")
else()
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG "${FYRE_IMGUI_TAG}"
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(imgui)
endif()

if(NOT TARGET imgui_core)
    add_library(imgui_core STATIC
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    )
    set_target_properties(imgui_core PROPERTIES
        EXPORT_NAME imgui_core
    )
    target_include_directories(imgui_core SYSTEM PUBLIC
        $<BUILD_INTERFACE:${imgui_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fyre/imgui_vendor>
    )
    target_compile_definitions(imgui_core PUBLIC
        $<BUILD_INTERFACE:FYRE_IMGUI_FONTS_DIR="${imgui_SOURCE_DIR}/misc/fonts">
    )
    target_compile_features(imgui_core PUBLIC cxx_std_20)
    if(MSVC)
        target_compile_options(imgui_core PRIVATE /W0)
    else()
        target_compile_options(imgui_core PRIVATE -w)
    endif()
    add_library(fyre::imgui_core ALIAS imgui_core)
endif()

find_package(PkgConfig QUIET)
set(FYRE_HAS_SDL2_GL3 OFF)

if(PkgConfig_FOUND)
    pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
endif()

if(NOT TARGET PkgConfig::SDL2)
    find_package(SDL2 QUIET)
endif()

find_package(OpenGL QUIET)

if((TARGET PkgConfig::SDL2 OR TARGET SDL2::SDL2) AND OpenGL_FOUND)
    set(FYRE_HAS_SDL2_GL3 ON)
    if(NOT TARGET imgui_sdl2_gl3)
        add_library(imgui_sdl2_gl3 STATIC
            "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp"
            "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
        )
        target_include_directories(imgui_sdl2_gl3 SYSTEM PUBLIC
            $<BUILD_INTERFACE:${imgui_SOURCE_DIR}>
            $<BUILD_INTERFACE:${imgui_SOURCE_DIR}/backends>
        )
        target_link_libraries(imgui_sdl2_gl3 PUBLIC imgui_core OpenGL::GL)
        if(TARGET PkgConfig::SDL2)
            target_link_libraries(imgui_sdl2_gl3 PUBLIC PkgConfig::SDL2)
        else()
            target_link_libraries(imgui_sdl2_gl3 PUBLIC SDL2::SDL2)
        endif()
        if(APPLE)
            target_compile_definitions(imgui_sdl2_gl3 PUBLIC GL_SILENCE_DEPRECATION)
        endif()
        if(MSVC)
            target_compile_options(imgui_sdl2_gl3 PRIVATE /W0)
        else()
            target_compile_options(imgui_sdl2_gl3 PRIVATE -w)
        endif()
        add_library(fyre::imgui_sdl2_gl3 ALIAS imgui_sdl2_gl3)
    endif()
endif()
