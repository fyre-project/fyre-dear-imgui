add_library(fyre_motion STATIC
    include/fyre/motion/motion_capability.hpp
    src/motion_capability.cpp
)
add_library(fyre::motion ALIAS fyre_motion)

set_target_properties(fyre_motion PROPERTIES
    EXPORT_NAME motion
    OUTPUT_NAME fyre_motion
)

target_include_directories(fyre_motion
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(fyre_motion PUBLIC cxx_std_20)
target_link_libraries(fyre_motion
    PUBLIC
        fyre::dear_imgui
    PRIVATE
        $<BUILD_INTERFACE:fyre_compile_options>
)
