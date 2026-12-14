add_executable(fyre_showcase
    main.cpp
)

# Strictly Layer 4 -> Layer 2 (NEVER links Layer 3 opt-in privacy modules!)
target_link_libraries(fyre_showcase
    PRIVATE
        fyre::showcase_kit
        fyre_compile_options
)

target_compile_definitions(fyre_showcase
    PRIVATE
        FYRE_BRAND_ICON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/resources/fyre-mark-128.png"
        FYRE_APP_ICON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/resources/fyre-appicon-256.png"
)

if(FYRE_HAS_SDL2_GL3)
    target_link_libraries(fyre_showcase PRIVATE fyre::imgui_sdl2_gl3)
    target_compile_definitions(fyre_showcase PRIVATE FYRE_HAS_SDL2_GL3=1)
endif()
