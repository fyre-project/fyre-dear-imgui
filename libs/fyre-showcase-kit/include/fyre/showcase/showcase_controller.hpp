#pragma once

#include "fyre/bridge/engine_host.hpp"
#include "fyre/imgui/engine.hpp"
#include "fyre/showcase/showcase_routes.hpp"
#include "fyre/showcase/source_inspector.hpp"
#include "imgui.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace fyre::showcase {

struct BenchmarkTelemetry {
    double modifierColdParseUs = 0.0;
    double modifierLruHitUs = 0.0;
    double commitBurstTotalMs = 0.0;
    double commitBurstP50Us = 0.0;
    double commitBurstP95Us = 0.0;
    double wire2000DepthUs = 0.0;
    int opsApplied = 0;
};

struct ShowcaseOptions {
    std::string initialRoute = "/counter";
    std::string initialTarget = "desktop"; // desktop | editor | overlay | hud
    std::string initialTheme = "dark";     // dark | light
    int viewportWidth = 1280;
    int viewportHeight = 800;
    double scale = 1.0;
    bool showInspector = false;
    std::filesystem::path brandIconPath;
};

// End-to-end 16-Route Showcase Controller powered by crane-mock v0.3.0 & fyre-bridge-cpp.
class ShowcaseController {
public:
    explicit ShowcaseController(ShowcaseOptions options = {});
    ~ShowcaseController();

    bool boot();
    void shutdown();

    void navigateToRoute(std::string_view path);
    void setTargetPreset(std::string_view target);
    void setColorScheme(std::string_view scheme);
    void setScale(double scale);
    void setReducedMotion(bool reduced);
    void updateViewport(int width, int height, double scale, double refreshHz = 60.0);
    void setTextureUploader(imgui::TextureUploadFn uploader);
    void setTextureDestroyer(imgui::TextureDestroyFn destroyer);
    void showToast(std::string message, float durationSeconds = 2.6f);

    // Run live 200-op RenderCommit burst telemetry on active tab
    BenchmarkTelemetry runBenchmark200OpBurst();

    // Renders the complete Dear ImGui showcase shell (Sidebar + VML Canvas + Source Inspector)
    void renderShowcaseUi(float deltaSeconds = 1.0f / 60.0f);

    // Apply idiomatic Fyre dark or light Dear ImGui palette
    static void applyFyreImGuiTheme(bool darkMode);

    [[nodiscard]] imgui::FyreEngine& engine() noexcept { return *m_engine; }
    [[nodiscard]] const imgui::FyreEngine& engine() const noexcept { return *m_engine; }
    [[nodiscard]] bridge::LocalVmlMockHost& mockHost() noexcept { return *m_mockHost; }
    [[nodiscard]] imgui::FyreTabSession* activeTab() noexcept;
    [[nodiscard]] SourceInspector& inspector() noexcept { return m_inspector; }
    [[nodiscard]] const std::string& currentRoute() const noexcept { return m_currentRoute; }
    [[nodiscard]] int counterValue() const noexcept { return m_counter; }
    [[nodiscard]] const BenchmarkTelemetry& lastBenchmark() const noexcept { return m_lastBenchmark; }
    [[nodiscard]] const std::string& lastToastMessage() const noexcept { return m_toastMessage; }

private:
    void registerAllRoutesAndStylesheets();
    void handleInteractiveInput(bridge::TabId tabId, const bridge::InputEvent& ev);
    void handleNavigationObserved(const bridge::NavigationEvent& ev);
    void updateInspectorForRoute(std::string_view routePath);
    void loadBrandLogoIfAvailable();

    ShowcaseOptions m_options;
    std::shared_ptr<bridge::LocalVmlMockHost> m_mockHost;
    std::unique_ptr<imgui::FyreEngine> m_engine;
    bridge::TabId m_tabId = bridge::kInvalidTabId;
    SourceInspector m_inspector;

    std::string m_currentRoute = "/counter";
    int m_counter = 0;
    int m_collectionCounter = 4;
    bool m_vssAccentAlt = false;
    BenchmarkTelemetry m_lastBenchmark;

    float m_sidebarWidth = 248.0f;
    float m_canvasSplitWidth = 0.0f;
    std::string m_toastMessage;
    float m_toastTimer = 0.0f;

    imgui::TextureUploadFn m_textureUploader;
    imgui::TextureDestroyFn m_textureDestroyer;
    ImTextureID m_brandTextureId = ImTextureID_Invalid;
    std::shared_ptr<imgui::DecodedImage> m_brandImage;
};

} // namespace fyre::showcase
