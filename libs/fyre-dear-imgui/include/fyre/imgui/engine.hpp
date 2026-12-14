#pragma once

#include "fyre/bridge/engine_host.hpp"
#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/capabilities.hpp"
#include "fyre/imgui/devtools.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/dialect.hpp"
#include "fyre/imgui/element_registry.hpp"
#include "fyre/imgui/lifecycle.hpp"
#include "fyre/imgui/media.hpp"
#include "fyre/imgui/navigation.hpp"
#include "fyre/imgui/renderer.hpp"
#include "fyre/imgui/store.hpp"
#include "fyre/imgui/style_parser.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

class FyreEngine;

// Multi-Window Coordinator for desktop targets (SPEC.md §4.4)
struct SecondaryWindowSpec {
    uint64_t windowId = 0;
    bridge::TabId tabId = bridge::kInvalidTabId;
    std::string url;
    std::string title;
    bool open = true;
};

class FyreWindowCoordinator {
public:
    uint64_t openWindow(bridge::TabId tabId, std::string url, std::string title = {});
    bool closeWindow(uint64_t windowId);
    [[nodiscard]] std::vector<SecondaryWindowSpec> openWindows() const;
    [[nodiscard]] size_t openCount() const;

private:
    mutable std::mutex m_mutex;
    uint64_t m_nextId = 1;
    std::vector<SecondaryWindowSpec> m_windows;
};

// Per-Tab Runtime Session (SPEC.md §4.1)
// Thread-safe via recursive_mutex against concurrent host callbacks and UI frame renders.
// Strictly unidirectional: ZERO local DOM attribute mutation methods.
class FyreTabSession {
public:
    FyreTabSession(FyreEngine& engine, bridge::TabId tabId, std::shared_ptr<bridge::GeometrySnapshot> geometry);

    [[nodiscard]] bridge::TabId tabId() const noexcept { return m_tabId; }
    [[nodiscard]] FyreEngine& engine() noexcept { return m_engine; }
    [[nodiscard]] const FyreEngine& engine() const noexcept { return m_engine; }

    [[nodiscard]] FyreNodeStore& store() noexcept { return m_store; }
    [[nodiscard]] const FyreNodeStore& store() const noexcept { return m_store; }

    [[nodiscard]] NavigationCoordinator& navigation() noexcept { return m_navigation; }
    [[nodiscard]] const NavigationCoordinator& navigation() const noexcept { return m_navigation; }

    [[nodiscard]] PendingDialogQueue& dialogs() noexcept { return m_dialogs; }
    [[nodiscard]] const PendingDialogQueue& dialogs() const noexcept { return m_dialogs; }

    [[nodiscard]] std::shared_ptr<bridge::GeometrySnapshot> geometry() const noexcept { return m_geometry; }
    [[nodiscard]] const bridge::ConnectionState& connectionState() const noexcept { return m_connectionState; }
    [[nodiscard]] const std::string& currentUrl() const noexcept { return m_currentUrl; }
    [[nodiscard]] const std::string& lastFailedUrl() const noexcept { return m_lastFailedUrl; }

    [[nodiscard]] ImGuiRenderer& renderer() noexcept { return m_renderer; }
    [[nodiscard]] const ImGuiRenderer& renderer() const noexcept { return m_renderer; }
    [[nodiscard]] std::recursive_mutex& sessionMutex() const noexcept { return m_sessionMutex; }

    // Navigation helpers
    void navigate(std::string_view url);
    void reload();
    void goBack();
    void goForward();
    void goHistory(int64_t delta);
    void popToRoot();
    void retryLastNavigation();
    void dismissSheet();
    void dismissFullScreenCover();
    void respondDialog(uint64_t requestId, const bridge::DialogResponse& response);

    // Zero-JS lifecycle declarative actions ("retry" | "reload" | "back")
    void performLifecycleAction(std::string_view action);

    // Strictly unidirectional InputEvent dispatch helpers (tags 0..6 ONLY, FYRE-EVT-001/002 enforced)
    bool dispatchActivate(bridge::NodeId nodeId, bool isFrozenSnapshot = false);
    bool dispatchEditControl(bridge::NodeId nodeId, const bridge::ControlState& state, bool isFrozenSnapshot = false);
    bool dispatchKey(
        std::optional<bridge::NodeId> nodeId,
        std::string key,
        std::string code,
        bool isDown,
        uint32_t modifiers,
        bool isFrozenSnapshot = false);
    bool dispatchIme(bridge::NodeId nodeId, bridge::ImePhase phase, std::string text, bool isFrozenSnapshot = false);
    bool dispatchFocus(std::optional<bridge::NodeId> nodeId, bool isFrozenSnapshot = false);
    bool dispatchHover(bridge::NodeId nodeId, bool isHovering, bool isFrozenSnapshot = false);
    bool dispatchCustomEvent(
        bridge::NodeId nodeId,
        std::string name,
        std::optional<std::string> detailJson = std::nullopt,
        bool isFrozenSnapshot = false);

    // Render one ImGui frame of this tab (tree + modals + dialogs + lifecycle overlay)
    void renderFrame(float deltaSeconds = 1.0f / 60.0f);

    // Environment & state restoration (physical TRBL CSSEnv)
    void setViewport(const bridge::ViewportMetrics& metrics);
    void setCssEnv(const bridge::CSSEnv& env);
    void setVisibility(bool visible);
    [[nodiscard]] FyreRestorableSessionState captureRestorableState() const;
    bool restoreFromState(const FyreRestorableSessionState& state);

    // Internal host event handlers invoked by FyreEngine
    void handleRenderCommit(const bridge::RenderCommit& commit);
    void handleNavigationEvent(const bridge::NavigationEvent& event);
    void handleDialogRequest(const bridge::DialogRequest& request);
    void handleNavigationFailure(const bridge::NavigationFailure& failure);
    void handleConnectionState(const bridge::ConnectionState& state);
    void handleFontFace(const bridge::FontFacePayload& fontFace);

    // Optional explicit lifecycle presentation override (used by /lifecycle showcase demos)
    void setLifecyclePresentationOverride(std::optional<bridge::LifecyclePresentation> pres) {
        std::lock_guard lock(m_sessionMutex);
        m_lifecyclePresentationOverride = pres;
    }
    [[nodiscard]] std::optional<bridge::LifecyclePresentation> lifecyclePresentationOverride() const noexcept {
        std::lock_guard lock(m_sessionMutex);
        return m_lifecyclePresentationOverride;
    }
    void dismissLifecycleCover() noexcept {
        std::lock_guard lock(m_sessionMutex);
        m_lifecycleCoverDismissed = true;
    }
    [[nodiscard]] bool isLifecycleCoverDismissed() const noexcept {
        std::lock_guard lock(m_sessionMutex);
        return m_lifecycleCoverDismissed;
    }

private:
    bool checkInteractiveAllowedLocked(bridge::NodeId nodeId, bool isFrozenSnapshot);

    FyreEngine& m_engine;
    bridge::TabId m_tabId = bridge::kInvalidTabId;
    std::shared_ptr<bridge::GeometrySnapshot> m_geometry;
    mutable std::recursive_mutex m_sessionMutex;
    FyreNodeStore m_store;
    NavigationCoordinator m_navigation;
    PendingDialogQueue m_dialogs;
    ImGuiRenderer m_renderer;
    bridge::ConnectionState m_connectionState = bridge::ConnectionState::launch();
    std::string m_currentUrl;
    std::string m_lastFailedUrl;
    std::optional<bridge::LifecyclePresentation> m_lifecyclePresentationOverride;
    bool m_lifecycleCoverDismissed = false;
};

struct FyreEngineConfig {
    bridge::ClientProfile initialProfile = makeDearImGuiDefaultProfile();
    bridge::UserPreferences initialPreferences{bridge::ColorScheme::Dark, false, false};
    std::filesystem::path lifecycleCacheDir;
    std::filesystem::path fontCacheDir;
    FyreDeepLinkConfiguration deepLinkConfig{};
};

// Top-Level Layer-2 Runtime Coordinator (SPEC.md §3.5 & §4.1)
class FyreEngine final : public bridge::FyreEngineHostDelegate {
public:
    explicit FyreEngine(
        std::shared_ptr<bridge::FyreEngineHost> host,
        FyreEngineConfig config = {});
    ~FyreEngine() override;

    FyreEngine(const FyreEngine&) = delete;
    FyreEngine& operator=(const FyreEngine&) = delete;

    // Boot sequence: freezes FyreElementRegistry, publishes immutable DialectManifest,
    // DialectCapabilities + lock-free @supports probe, installs capability/function hooks,
    // pushes ClientProfile & UserPreferences, and starts host.
    bridge::Status start();
    void shutdown();
    [[nodiscard]] bool isStarted() const noexcept { return m_started; }

    // Pre-start extensibility convenience wrappers (SPEC.md §7)
    bool registerView(std::string tagName, bridge::ElementDefinitionSpec descriptor, CustomViewBuilder builder);
    bool registerView(std::string tagName, CustomViewBuilder builder);
    bool registerThrowingView(std::string tagName, CustomViewBuilder builder);
    bool registerModifier(
        std::string name,
        CustomModifierHandler handler,
        ModifierContextKind contextKind = ModifierContextKind::Generic);
    bool registerFunction(std::string name, NativeFunctionHandler handler);
    bool registerCapability(std::shared_ptr<FyreCapabilityProvider> provider);

    // Tab management
    bridge::Status createTab(std::string_view initialUrl, bridge::TabId& outTabId);
    void closeTab(bridge::TabId tabId);
    [[nodiscard]] std::shared_ptr<FyreTabSession> tabSessionShared(bridge::TabId tabId) noexcept;
    [[nodiscard]] std::shared_ptr<const FyreTabSession> tabSessionShared(bridge::TabId tabId) const noexcept;
    [[nodiscard]] FyreTabSession* tabSession(bridge::TabId tabId) noexcept;
    [[nodiscard]] const FyreTabSession* tabSession(bridge::TabId tabId) const noexcept;
    [[nodiscard]] std::vector<bridge::TabId> openTabIds() const;

    // Navigation observer for shell chrome (route highlight, Source Inspector, URL bar)
    using NavigationObserverFn = std::function<void(const bridge::NavigationEvent&)>;
    void setNavigationObserver(NavigationObserverFn observer);

    // Flush queued SFNT font uploads safely before ImGui::NewFrame() (while atlas unlocked)
    size_t flushPendingFonts() { return m_fontRegistry.flushPendingImGuiFonts(); }

    // Live runtime environment sync (SPEC.md §2.3)
    void setClientProfile(const bridge::ClientProfile& profile);
    [[nodiscard]] const bridge::ClientProfile& clientProfile() const noexcept { return m_profile; }

    void setPreferences(const bridge::UserPreferences& prefs);
    [[nodiscard]] const bridge::UserPreferences& preferences() const noexcept { return m_preferences; }

    void setNetworkReachability(const bridge::ReachabilityState& state);
    bool openDeepLink(bridge::TabId tabId, std::string_view deepLinkUrl);

    // Memory pressure & storage flush (SPEC.md §4.4)
    void handleMemoryPressure(uint8_t level);
    void flushStorage();

    // Service accessors
    [[nodiscard]] bridge::FyreEngineHost& host() noexcept { return *m_host; }
    [[nodiscard]] const bridge::FyreEngineHost& host() const noexcept { return *m_host; }
    [[nodiscard]] FyreElementRegistry& registry() noexcept { return m_registry; }
    [[nodiscard]] const FyreElementRegistry& registry() const noexcept { return m_registry; }
    [[nodiscard]] FyreDiagnostics& diagnostics() noexcept { return m_diagnostics; }
    [[nodiscard]] const FyreDiagnostics& diagnostics() const noexcept { return m_diagnostics; }
    [[nodiscard]] ImGuiModifierParser& styleParser() noexcept { return m_styleParser; }
    [[nodiscard]] const ImGuiModifierParser& styleParser() const noexcept { return m_styleParser; }
    [[nodiscard]] FyreFontRegistry& fontRegistry() noexcept { return m_fontRegistry; }
    [[nodiscard]] FyreImageLoader& imageLoader() noexcept { return m_imageLoader; }
    [[nodiscard]] FyreLifecycleTemplateStore& lifecycleStore() noexcept { return m_lifecycleStore; }
    [[nodiscard]] FyreReachabilityMonitor& reachabilityMonitor() noexcept { return m_reachability; }
    [[nodiscard]] FyreWindowCoordinator& windowCoordinator() noexcept { return m_windows; }
    [[nodiscard]] FyreDeepLinkRouter& deepLinkRouter() noexcept { return m_deepLinks; }

    [[nodiscard]] std::shared_ptr<ImGuiClipboardCapability> clipboardCapability() const noexcept {
        return m_clipboardCapability;
    }
    [[nodiscard]] std::shared_ptr<ImGuiFilePickerCapability> filePickerCapability() const noexcept {
        return m_filePickerCapability;
    }
    [[nodiscard]] std::shared_ptr<ImGuiShareCapability> shareCapability() const noexcept {
        return m_shareCapability;
    }

#ifndef NDEBUG
    [[nodiscard]] DevToolsServer& devToolsServer() noexcept { return *m_devToolsServer; }
    [[nodiscard]] FyreDiagnosticsOverlay& diagnosticsOverlay() noexcept { return m_diagnosticsOverlay; }
    [[nodiscard]] FyreNodeHighlightOverlay& nodeHighlightOverlay() noexcept { return m_highlightOverlay; }
#endif

    // FyreEngineHostDelegate callbacks
    void onRenderCommit(const bridge::RenderCommit& commit) override;
    void onNavigationEvent(const bridge::NavigationEvent& event) override;
    void onDialogRequest(const bridge::DialogRequest& request) override;
    void onConsoleMessage(const bridge::ConsoleMessage& message) override;
    void onNavigationFailure(const bridge::NavigationFailure& failure) override;
    void onConnectionStateChanged(bridge::TabId tabId, const bridge::ConnectionState& state) override;
    void onFontFace(bridge::TabId tabId, const bridge::FontFacePayload& fontFace) override;

private:
    std::shared_ptr<bridge::FyreEngineHost> m_host;
    FyreDiagnostics m_diagnostics;
    FyreElementRegistry m_registry;
    ImGuiModifierParser m_styleParser;
    FyreFontRegistry m_fontRegistry;
    FyreImageLoader m_imageLoader;
    FyreLifecycleTemplateStore m_lifecycleStore;
    FyreReachabilityMonitor m_reachability;
    FyreWindowCoordinator m_windows;
    FyreDeepLinkRouter m_deepLinks;

    std::shared_ptr<ImGuiClipboardCapability> m_clipboardCapability;
    std::shared_ptr<ImGuiFilePickerCapability> m_filePickerCapability;
    std::shared_ptr<ImGuiShareCapability> m_shareCapability;

    bridge::ClientProfile m_profile;
    bridge::UserPreferences m_preferences;
    bool m_started = false;

    mutable std::mutex m_tabsMutex;
    std::unordered_map<bridge::TabId, std::shared_ptr<FyreTabSession>> m_tabs;
    NavigationObserverFn m_navigationObserver;

#ifndef NDEBUG
    std::unique_ptr<DevToolsServer> m_devToolsServer;
    FyreDiagnosticsOverlay m_diagnosticsOverlay;
    FyreNodeHighlightOverlay m_highlightOverlay;
#endif
};

} // namespace fyre::imgui
