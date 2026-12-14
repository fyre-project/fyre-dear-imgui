add_library(fyre_notifications STATIC
    include/fyre/notifications/notifications_capability.hpp
    src/notifications_capability.cpp
)
add_library(fyre::notifications ALIAS fyre_notifications)

set_target_properties(fyre_notifications PROPERTIES
    EXPORT_NAME notifications
    OUTPUT_NAME fyre_notifications
)

target_include_directories(fyre_notifications
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(fyre_notifications PUBLIC cxx_std_20)
target_link_libraries(fyre_notifications
    PUBLIC
        fyre::dear_imgui
    PRIVATE
        $<BUILD_INTERFACE:fyre_compile_options>
)
