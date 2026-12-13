add_library(fyre_notifications STATIC
    include/fyre/notifications/notifications_capability.hpp
    src/notifications_capability.cpp
)
add_library(fyre::notifications ALIAS fyre_notifications)

target_include_directories(fyre_notifications
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(fyre_notifications PUBLIC cxx_std_20)
target_link_libraries(fyre_notifications
    PUBLIC
        fyre::dear_imgui
    PRIVATE
        fyre_compile_options
)
