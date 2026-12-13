add_library(fyre_showcase_kit STATIC
    include/fyre/showcase/showcase_routes.hpp
    include/fyre/showcase/source_inspector.hpp
    include/fyre/showcase/showcase_controller.hpp
    src/showcase_routes.cpp
    src/showcase_documents.cpp
    src/source_inspector.cpp
    src/showcase_controller.cpp
)
add_library(fyre::showcase_kit ALIAS fyre_showcase_kit)

target_include_directories(fyre_showcase_kit
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(fyre_showcase_kit PUBLIC cxx_std_20)

# Strictly Layer 2 (NEVER links Layer 3 opt-in privacy modules!)
target_link_libraries(fyre_showcase_kit
    PUBLIC
        fyre::dear_imgui
    PRIVATE
        fyre_compile_options
)

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fyre_showcase_tests.cpp")
    add_executable(fyre_showcase_tests
        tests/fyre_showcase_tests.cpp
    )
    target_link_libraries(fyre_showcase_tests
        PRIVATE
            fyre::showcase_kit
            fyre_compile_options
    )
    add_test(NAME fyre_showcase_tests COMMAND fyre_showcase_tests)
endif()
