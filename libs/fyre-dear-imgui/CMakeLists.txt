add_library(fyre_dear_imgui STATIC
    include/fyre/imgui/dialect.hpp
    include/fyre/imgui/diagnostics.hpp
    include/fyre/imgui/json_utils.hpp
    include/fyre/imgui/sha256.hpp
    include/fyre/imgui/safe_attributes.hpp
    include/fyre/imgui/style_parser.hpp
    include/fyre/imgui/element_registry.hpp
    include/fyre/imgui/store.hpp
    include/fyre/imgui/capabilities.hpp
    include/fyre/imgui/navigation.hpp
    include/fyre/imgui/lifecycle.hpp
    include/fyre/imgui/media.hpp
    include/fyre/imgui/headless_rasterizer.hpp
    include/fyre/imgui/devtools.hpp
    include/fyre/imgui/renderer.hpp
    include/fyre/imgui/engine.hpp
    include/fyre/imgui/fyre_dear_imgui.hpp
    src/diagnostics.cpp
    src/json_utils.cpp
    src/sha256.cpp
    src/safe_attributes.cpp
    src/style_parser.cpp
    src/element_registry.cpp
    src/store.cpp
    src/capabilities.cpp
    src/navigation.cpp
    src/lifecycle.cpp
    src/media.cpp
    src/headless_rasterizer.cpp
    src/devtools.cpp
    src/renderer_widgets.cpp
    src/renderer.cpp
    src/engine.cpp
)

add_library(fyre::dear_imgui ALIAS fyre_dear_imgui)

set_target_properties(fyre_dear_imgui PROPERTIES
    EXPORT_NAME dear_imgui
    OUTPUT_NAME fyre_dear_imgui
    VERSION ${PROJECT_VERSION}
)

target_include_directories(fyre_dear_imgui
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(fyre_dear_imgui PUBLIC cxx_std_20)

# Strictly Layer 1 + Dear ImGui Core + ZLIB (NEVER Layer 3 privacy modules!)
target_link_libraries(fyre_dear_imgui
    PUBLIC
        fyre::bridge
        fyre::imgui_core
    PRIVATE
        ZLIB::ZLIB
        $<BUILD_INTERFACE:fyre_compile_options>
)

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fyre_dear_imgui_tests.cpp")
    add_executable(fyre_dear_imgui_tests
        tests/fyre_dear_imgui_tests.cpp
    )
    target_link_libraries(fyre_dear_imgui_tests
        PRIVATE
            fyre::dear_imgui
            fyre_compile_options
    )
    add_test(NAME fyre_dear_imgui_tests COMMAND fyre_dear_imgui_tests)
endif()
