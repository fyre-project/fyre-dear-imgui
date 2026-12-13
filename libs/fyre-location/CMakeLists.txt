add_library(fyre_location STATIC
    include/fyre/location/location_capability.hpp
    src/location_capability.cpp
)
add_library(fyre::location ALIAS fyre_location)

target_include_directories(fyre_location
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(fyre_location PUBLIC cxx_std_20)
target_link_libraries(fyre_location
    PUBLIC
        fyre::dear_imgui
    PRIVATE
        fyre_compile_options
)
