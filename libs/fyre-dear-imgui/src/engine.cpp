#include "fyre/imgui/engine.hpp"

#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>

namespace fyre::imgui {

// ============================================================================
// FyreWindowCoordinator
// ============================================================================

uint64_t FyreWindowCoordinator::openWindow(bridge::TabId tabId, std::string url, std::string title) {
    std::lock_guard lock(m_mutex);
    const uint64_t id = m_nextId++;
    m_windows.push_back(SecondaryWindowSpec{id, tabId, std::move(url), std::move(title), true});
    return id;
}

bool FyreWindowCoordinator::closeWindow(uint64_t windowId) {
    std::lock_guard lock(m_mutex);
    const auto it = std::find_if(m_windows.begin(), m_windows.end(), [windowId](const auto& w) {
        return w.windowId == windowId;
    });
    if (it == m_windows.end()) {
        return false;
    }
    m_windows.erase(it);
    return true;
}

std::vector<SecondaryWindowSpec> FyreWindowCoordinator::openWindows() const {
    std::lock_guard lock(m_mutex);
    return m_windows;
}

size_t FyreWindowCoordinator::openCount() const {
    std::lock_guard lock(m_mutex);
    return m_windows.size();
}

// ============================================================================
// FyreTabSession
// ============================================================================

FyreTabSession::FyreTabSession(
    FyreEngine& engine,
    bridge::TabId tabId,
    std::shared_ptr<bridge::GeometrySnapshot> geometry)
    : m_engine(engine)
    , m_tabId(tabId)
    , m_geometry(std::move(geometry)) {}

void FyreTabSession::navigate(std::string_view url) {
    {
        std::lock_guard lock(m_sessionMutex);
        m_lifecycleCoverDismissed = false;
        m_currentUrl = std::string(url);
    }
    m_engine.host().navigate(m_tabId, url);
}

void FyreTabSession::reload() {
    {
        std::lock_guard lock(m_sessionMutex);
        m_lifecycleCoverDismissed = false;
    }
    m_engine.host().reload(m_tabId);
}

void FyreTabSession::goBack() {
    goHistory(-1);
}

void FyreTabSession::goForward() {
    goHistory(+1);
}

void FyreTabSession::goHistory(int64_t delta) {
    const int64_t clamped = NavigationCoordinator::clampHistoryDelta(delta);
    if (clamped == 0) {
        return;
    }
    m_engine.host().goHistory(m_tabId, clamped);
}

void FyreTabSession::popToRoot() {
    int64_t delta = 0;
    {
        std::lock_guard lock(m_sessionMutex);
        delta = m_navigation.popToRootDelta();
    }
    if (delta < 0) {
        goHistory(delta);
    }
}

void FyreTabSession::retryLastNavigation() {
    std::string targetUrl;
    bool shouldReload = false;
    {
        std::lock_guard lock(m_sessionMutex);
        m_navigation.dismissErrorBanner();
        m_lifecycleCoverDismissed = false;
        if (!m_lastFailedUrl.empty()) {
            targetUrl = m_lastFailedUrl;
        } else if (!m_currentUrl.empty()) {
            shouldReload = true;
        }
    }
    if (!targetUrl.empty()) {
        m_engine.host().navigate(m_tabId, targetUrl);
    } else if (shouldReload) {
        m_engine.host().reload(m_tabId);
    }
}

void FyreTabSession::dismissSheet() {
    std::lock_guard lock(m_sessionMutex);
    (void)m_navigation.dismissActiveSheet();
}

void FyreTabSession::dismissFullScreenCover() {
    std::lock_guard lock(m_sessionMutex);
    (void)m_navigation.dismissActiveFullScreenCover();
}

void FyreTabSession::respondDialog(uint64_t requestId, const bridge::DialogResponse& response) {
    bool resolved = false;
    {
        std::lock_guard lock(m_sessionMutex);
        resolved = m_dialogs.resolve(requestId);
    }
    if (resolved) {
        m_engine.host().respondDialog(requestId, response);
    }
}

void FyreTabSession::performLifecycleAction(std::string_view action) {
    const std::string lower = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(action));
    if (lower == "retry") {
        retryLastNavigation();
    } else if (lower == "reload") {
        reload();
    } else if (lower == "back") {
        bool hadBody = false;
        {
            std::lock_guard lock(m_sessionMutex);
            hadBody = m_store.hasRenderedBody();
            if (hadBody) {
                m_lifecycleCoverDismissed = true;
                m_navigation.dismissErrorBanner();
            }
        }
        if (!hadBody) {
            goBack();
        }
    }
}

bool FyreTabSession::checkInteractiveAllowedLocked(bridge::NodeId nodeId, bool isFrozenSnapshot) {
    if (isFrozenSnapshot) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Event,
            diag_code::kEvtSuppressed,
            "Suppressed interactive event on frozen navigation snapshot",
            "node#" + std::to_string(nodeId));
        return false;
    }
    const auto* node = m_store.findNode(nodeId);
    if (node == nullptr) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Event,
            diag_code::kEvtSuppressed,
            "Suppressed interactive event on stale or unmounted node",
            "node#" + std::to_string(nodeId));
        return false;
    }
    const bool disabled = SafeAttributes::parsePresenceBool(node->attributes, "disabled")
        || ((node->interactionStates & bridge::InteractionBits::kDisabled) != 0u);
    if (disabled) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            diag_code::kEvtSuppressed,
            "Suppressed interactive event on disabled node",
            node->summary());
        return false;
    }
    return true;
}

bool FyreTabSession::dispatchActivate(bridge::NodeId nodeId, bool isFrozenSnapshot) {
    {
        std::lock_guard lock(m_sessionMutex);
        if (!checkInteractiveAllowedLocked(nodeId, isFrozenSnapshot)) {
            return false;
        }
    }
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::activate(nodeId));
    return true;
}

bool FyreTabSession::dispatchEditControl(
    bridge::NodeId nodeId,
    const bridge::ControlState& state,
    bool isFrozenSnapshot) {
    uint64_t editRev = 0;
    {
        std::lock_guard lock(m_sessionMutex);
        if (!checkInteractiveAllowedLocked(nodeId, isFrozenSnapshot)) {
            return false;
        }
        // Strictly unidirectional: records monotonic local edit_revision & draft ControlState
        // WITHOUT mutating any DOM attribute!
        editRev = m_store.recordLocalControlEdit(nodeId, state);
    }
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::editControl(nodeId, state, editRev));
    return true;
}

bool FyreTabSession::dispatchKey(
    std::optional<bridge::NodeId> nodeId,
    std::string key,
    std::string code,
    bool isDown,
    uint32_t modifiers,
    bool isFrozenSnapshot) {
    if (isFrozenSnapshot) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Event,
            diag_code::kEvtSuppressed,
            "Suppressed key event on frozen navigation snapshot");
        return false;
    }
    m_engine.host().dispatchInput(
        m_tabId,
        bridge::InputEvent::keyEvent(nodeId, std::move(key), std::move(code), isDown, modifiers));
    return true;
}

bool FyreTabSession::dispatchIme(
    bridge::NodeId nodeId,
    bridge::ImePhase phase,
    std::string text,
    bool isFrozenSnapshot) {
    {
        std::lock_guard lock(m_sessionMutex);
        if (!checkInteractiveAllowedLocked(nodeId, isFrozenSnapshot)) {
            return false;
        }
        const bool active = (phase == bridge::ImePhase::Start || phase == bridge::ImePhase::Update);
        m_store.setImeComposing(nodeId, active);
    }
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::imeEvent(nodeId, phase, std::move(text)));
    return true;
}

bool FyreTabSession::dispatchFocus(std::optional<bridge::NodeId> nodeId, bool isFrozenSnapshot) {
    if (isFrozenSnapshot) {
        return false;
    }
    {
        std::lock_guard lock(m_sessionMutex);
        m_store.setLocalFocus(nodeId);
    }
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::focusEvent(nodeId));
    return true;
}

bool FyreTabSession::dispatchHover(bridge::NodeId nodeId, bool isHovering, bool isFrozenSnapshot) {
    if (isFrozenSnapshot) {
        return false;
    }
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::hoverEvent(nodeId, isHovering));
    return true;
}

bool FyreTabSession::dispatchCustomEvent(
    bridge::NodeId nodeId,
    std::string name,
    std::optional<std::string> detailJson,
    bool isFrozenSnapshot) {
    {
        std::lock_guard lock(m_sessionMutex);
        if (!checkInteractiveAllowedLocked(nodeId, isFrozenSnapshot)) {
            return false;
        }
    }
    if (detailJson.has_value() && !validateStrictJson(*detailJson)) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Event,
            diag_code::kEvtInvalidJson,
            "Dropped CustomEvent '" + name + "' with malformed or non-finite JSON detail",
            "node#" + std::to_string(nodeId));
        return false;
    }
    m_engine.host().dispatchInput(
        m_tabId,
        bridge::InputEvent::customEvent(nodeId, std::move(name), std::move(detailJson)));
    return true;
}

void FyreTabSession::renderFrame(float deltaSeconds) {
    std::lock_guard lock(m_sessionMutex);
    m_renderer.renderSession(*this, deltaSeconds);
}

void FyreTabSession::setViewport(const bridge::ViewportMetrics& metrics) {
    m_engine.host().setViewport(m_tabId, metrics);
}

void FyreTabSession::setCssEnv(const bridge::CSSEnv& env) {
    m_engine.host().setCssEnv(m_tabId, env);
}

void FyreTabSession::setVisibility(bool visible) {
    m_engine.host().setVisibility(m_tabId, visible);
}

FyreRestorableSessionState FyreTabSession::captureRestorableState() const {
    std::lock_guard lock(m_sessionMutex);
    FyreRestorableSessionState state;
    state.url = m_currentUrl;
    if (const auto entry = m_navigation.currentEntry(); entry.has_value()) {
        state.title = entry->title;
        if (state.url.empty()) {
            state.url = entry->url;
        }
    }
    if (m_geometry && m_store.rootId().has_value()) {
        if (const auto sc = m_geometry->scrollMetrics(*m_store.rootId()); sc.has_value()) {
            state.scrollOffsets["root"] = sc->offsetY;
        }
    }
    return state;
}

bool FyreTabSession::restoreFromState(const FyreRestorableSessionState& state) {
    if (state.url.empty()) {
        return false;
    }
    navigate(state.url);
    return true;
}

void FyreTabSession::handleRenderCommit(const bridge::RenderCommit& commit) {
    bool requestResyncNow = false;
    {
        std::lock_guard lock(m_sessionMutex);
        const CommitApplyResult res = m_store.applyCommitEx(
            commit,
            &m_engine.diagnostics(),
            m_geometry.get(),
            m_engine.preferences().reducedMotion);

        if (res.documentReset) {
            m_renderer.prunePerDocumentState();
        } else if (!res.removedNodes.empty()) {
            m_renderer.pruneNodes(res.removedNodes);
        }

        if (res.status == CommitApplyStatus::Rejected && res.needsResync) {
            requestResyncNow = true;
        } else if (res.applied && m_store.hasRenderedBody()
                   && (m_connectionState.tag == bridge::ConnectionStateTag::Launch
                       || m_connectionState.tag == bridge::ConnectionStateTag::Connecting)) {
            m_connectionState = bridge::ConnectionState::connected();
        }
    }
    if (requestResyncNow) {
        m_engine.host().requestResync(m_tabId);
    }
}

void FyreTabSession::handleNavigationEvent(const bridge::NavigationEvent& event) {
    std::lock_guard lock(m_sessionMutex);
    m_navigation.handleNavigationEvent(event, &m_store);
    if (event.presentationHint != bridge::PresentationHint::Sheet
        && event.presentationHint != bridge::PresentationHint::FullScreenCover) {
        m_currentUrl = event.url;
        m_lifecycleCoverDismissed = false;
    }
}

void FyreTabSession::handleDialogRequest(const bridge::DialogRequest& request) {
    std::lock_guard lock(m_sessionMutex);
    m_dialogs.enqueue(request);
}

void FyreTabSession::handleNavigationFailure(const bridge::NavigationFailure& failure) {
    std::lock_guard lock(m_sessionMutex);
    m_lastFailedUrl = failure.url;
    m_navigation.recordNavigationFailure(failure, m_store.hasRenderedBody(), &m_engine.diagnostics());
    if (!m_store.hasRenderedBody()) {
        m_connectionState = bridge::ConnectionState::error(failure);
    }
}

void FyreTabSession::handleConnectionState(const bridge::ConnectionState& state) {
    std::lock_guard lock(m_sessionMutex);
    m_connectionState = state;
    if (state.tag == bridge::ConnectionStateTag::Connected) {
        m_lifecycleCoverDismissed = false;
    } else if (state.tag == bridge::ConnectionStateTag::Error && !state.failure.url.empty()) {
        m_lastFailedUrl = state.failure.url;
    }
}

void FyreTabSession::handleFontFace(const bridge::FontFacePayload& fontFace) {
    const FontLoadOutcome outcome = m_engine.fontRegistry().loadFontFace(fontFace);
    const char* evName = (outcome == FontLoadOutcome::Loaded) ? "load" : "error";
    const std::string detail = std::string("{\"family\":") + escapeJsonString(fontFace.family) + "}";

    std::vector<bridge::NodeId> targets;
    {
        std::lock_guard lock(m_sessionMutex);
        if (fontFace.nodeId != bridge::kInvalidNodeId) {
            targets.push_back(fontFace.nodeId);
        } else {
            for (const auto& [nid, node] : m_store.nodes()) {
                if (node.tagName == "FontFace") {
                    if (const auto fam = node.attribute("family"); fam.has_value() && *fam == fontFace.family) {
                        targets.push_back(nid);
                    }
                }
            }
        }
    }

    for (bridge::NodeId nid : targets) {
        m_engine.host().dispatchInput(
            m_tabId,
            bridge::InputEvent::customEvent(nid, evName, detail));
    }
}

// ============================================================================
// FyreEngine
// ============================================================================

FyreEngine::FyreEngine(std::shared_ptr<bridge::FyreEngineHost> host, FyreEngineConfig config)
    : m_host(std::move(host))
    , m_registry(&m_diagnostics)
    , m_fontRegistry(&m_diagnostics, config.fontCacheDir)
    , m_imageLoader(&m_diagnostics)
    , m_lifecycleStore(config.lifecycleCacheDir, &m_diagnostics)
    , m_deepLinks(std::move(config.deepLinkConfig))
    , m_clipboardCapability(std::make_shared<ImGuiClipboardCapability>())
    , m_filePickerCapability(std::make_shared<ImGuiFilePickerCapability>())
    , m_shareCapability(std::make_shared<ImGuiShareCapability>())
    , m_profile(std::move(config.initialProfile))
    , m_preferences(config.initialPreferences) {
    // Register ONLY Layer-2 built-in privacy-safe capabilities (desktop haptics opt-in;
    // location/motion/notifications live exclusively in separate Layer-3 opt-in targets!)
    (void)m_registry.registerCapability(m_clipboardCapability);
    (void)m_registry.registerCapability(m_filePickerCapability);
    (void)m_registry.registerCapability(m_shareCapability);

#ifndef NDEBUG
    m_devToolsServer = std::make_unique<DevToolsServer>(*this);
#endif
}

FyreEngine::~FyreEngine() {
    shutdown();
}

bridge::Status FyreEngine::start() {
    if (!m_host) {
        return bridge::Status::Internal;
    }
    if (m_started) {
        return bridge::Status::Ok;
    }

    // 1. Freeze boot-time registry (SPEC.md §3.5)
    m_registry.freeze();

    // 2. Wire delegate & JS<->Native capability + native-function hooks
    m_host->setDelegate(this);
    m_host->setCapabilityHook([this](std::string_view capId, std::string_view method, std::string_view payload) {
        return m_registry.invokeCapability(capId, method, payload);
    });
    m_host->setNativeFunctionHook([this](
                                      bridge::TabId tabId,
                                      bridge::NodeId nodeId,
                                      std::string_view fnName,
                                      std::string_view argJson) {
        return m_registry.invokeFunction(tabId, nodeId, fnName, argJson);
    });

    // 3. Publish immutable boot-time DialectManifest & DialectCapabilities + lock-free @supports probe
    const auto manifest = m_registry.buildDialectManifest();
    for (const auto& capId : manifest.capabilityIds) {
        m_host->registerCapabilityId(capId);
    }
    const bridge::Status manifestStatus = m_host->registerDialectManifest(manifest);
    if (manifestStatus != bridge::Status::Ok) {
        return manifestStatus;
    }
    m_host->setDialectCapabilities(m_registry.buildDialectCapabilities(), m_registry.makeSupportsProbe());

    // 4. Push initial ClientProfile & UserPreferences
    m_host->setClientProfile(m_profile);
    m_host->setPreferences(m_preferences);

    // 5. Start host
    const bridge::Status st = m_host->start();
    if (st == bridge::Status::Ok) {
        m_started = true;
    }
    return st;
}

void FyreEngine::shutdown() {
    if (!m_started && !m_host) {
        return;
    }
    flushStorage();
#ifndef NDEBUG
    if (m_devToolsServer) {
        m_devToolsServer->stop();
    }
#endif
    if (m_host) {
        m_host->setDelegate(nullptr);
        m_host->setCapabilityHook({});
        m_host->setNativeFunctionHook({});
        m_host->shutdown();
    }
    {
        std::lock_guard lock(m_tabsMutex);
        m_navigationObserver = nullptr;
        m_tabs.clear();
    }
    m_imageLoader.clearCache();
    m_started = false;
}

bool FyreEngine::registerView(
    std::string tagName,
    bridge::ElementDefinitionSpec descriptor,
    CustomViewBuilder builder) {
    return m_registry.registerView(std::move(tagName), std::move(descriptor), std::move(builder));
}

bool FyreEngine::registerView(std::string tagName, CustomViewBuilder builder) {
    return m_registry.registerView(std::move(tagName), std::move(builder));
}

bool FyreEngine::registerThrowingView(std::string tagName, CustomViewBuilder builder) {
    return m_registry.registerThrowingView(std::move(tagName), std::move(builder));
}

bool FyreEngine::registerModifier(
    std::string name,
    CustomModifierHandler handler,
    ModifierContextKind contextKind) {
    return m_registry.registerModifier(std::move(name), std::move(handler), contextKind);
}

bool FyreEngine::registerFunction(std::string name, NativeFunctionHandler handler) {
    return m_registry.registerFunction(std::move(name), std::move(handler));
}

bool FyreEngine::registerCapability(std::shared_ptr<FyreCapabilityProvider> provider) {
    return m_registry.registerCapability(std::move(provider));
}

bridge::Status FyreEngine::createTab(std::string_view initialUrl, bridge::TabId& outTabId) {
    if (!m_host) {
        return bridge::Status::Internal;
    }
    if (!m_started) {
        const bridge::Status st = start();
        if (st != bridge::Status::Ok) {
            return st;
        }
    }
    bridge::TabId tid = bridge::kInvalidTabId;
    const bridge::Status st = m_host->createTab("", tid);
    if (st != bridge::Status::Ok) {
        return st;
    }
    std::shared_ptr<FyreTabSession> created;
    {
        std::lock_guard lock(m_tabsMutex);
        created = std::make_shared<FyreTabSession>(*this, tid, m_host->geometrySnapshot(tid));
        m_tabs.emplace(tid, created);
    }
    outTabId = tid;
    if (!initialUrl.empty() && created) {
        created->navigate(initialUrl);
    }
    return bridge::Status::Ok;
}

void FyreEngine::closeTab(bridge::TabId tabId) {
    std::vector<uint64_t> pendingToCancel;
    std::shared_ptr<FyreTabSession> removed;
    {
        std::lock_guard lock(m_tabsMutex);
        if (const auto it = m_tabs.find(tabId); it != m_tabs.end()) {
            removed = std::move(it->second);
            m_tabs.erase(it);
        }
    }
    if (removed) {
        std::lock_guard slock(removed->sessionMutex());
        pendingToCancel = removed->dialogs().cancelAllForTab(tabId);
    }
    if (m_host) {
        for (uint64_t reqId : pendingToCancel) {
            m_host->respondDialog(reqId, bridge::DialogResponse{false, std::nullopt});
        }
        m_host->closeTab(tabId);
    }
}

std::shared_ptr<FyreTabSession> FyreEngine::tabSessionShared(bridge::TabId tabId) noexcept {
    std::lock_guard lock(m_tabsMutex);
    const auto it = m_tabs.find(tabId);
    return it != m_tabs.end() ? it->second : nullptr;
}

std::shared_ptr<const FyreTabSession> FyreEngine::tabSessionShared(bridge::TabId tabId) const noexcept {
    std::lock_guard lock(m_tabsMutex);
    const auto it = m_tabs.find(tabId);
    return it != m_tabs.end() ? it->second : nullptr;
}

FyreTabSession* FyreEngine::tabSession(bridge::TabId tabId) noexcept {
    std::lock_guard lock(m_tabsMutex);
    const auto it = m_tabs.find(tabId);
    return it != m_tabs.end() ? it->second.get() : nullptr;
}

const FyreTabSession* FyreEngine::tabSession(bridge::TabId tabId) const noexcept {
    std::lock_guard lock(m_tabsMutex);
    const auto it = m_tabs.find(tabId);
    return it != m_tabs.end() ? it->second.get() : nullptr;
}

void FyreEngine::setNavigationObserver(NavigationObserverFn observer) {
    std::lock_guard lock(m_tabsMutex);
    m_navigationObserver = std::move(observer);
}

std::vector<bridge::TabId> FyreEngine::openTabIds() const {
    std::lock_guard lock(m_tabsMutex);
    std::vector<bridge::TabId> ids;
    ids.reserve(m_tabs.size());
    for (const auto& [tid, _] : m_tabs) {
        ids.push_back(tid);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

void FyreEngine::setClientProfile(const bridge::ClientProfile& profile) {
    m_profile = profile;
    // Normalize color-scheme to concrete "light" or "dark" (never "system" on wire per SPEC.md §2.3)
    if (const auto cs = profile.param("color-scheme"); cs.has_value()) {
        if (*cs == "light") {
            m_preferences.colorScheme = bridge::ColorScheme::Light;
        } else {
            m_preferences.colorScheme = bridge::ColorScheme::Dark;
            if (*cs != "dark") {
                m_profile.setParam("color-scheme", "dark");
            }
        }
    }
    if (const auto rm = profile.param("reduced-motion"); rm.has_value()) {
        m_preferences.reducedMotion = (*rm == "true");
    }
    if (const auto hc = profile.param("contrast"); hc.has_value()) {
        m_preferences.highContrast = (*hc == "increased" || *hc == "high");
    }
    if (m_host) {
        m_host->setClientProfile(m_profile);
        m_host->setPreferences(m_preferences);
    }
}

void FyreEngine::setPreferences(const bridge::UserPreferences& prefs) {
    m_preferences = prefs;
    // Always publish concrete resolved color-scheme ("light" or "dark", never "system") per SPEC.md §2.3
    m_profile.setParam(
        "color-scheme",
        prefs.colorScheme == bridge::ColorScheme::Light ? "light" : "dark");
    m_profile.setParam("reduced-motion", prefs.reducedMotion ? "true" : "false");
    m_profile.setParam("contrast", prefs.highContrast ? "increased" : "standard");
    if (m_host) {
        m_host->setPreferences(m_preferences);
        m_host->setClientProfile(m_profile);
    }
}

void FyreEngine::setNetworkReachability(const bridge::ReachabilityState& state) {
    const bridge::ReachabilityState prev = m_reachability.current();
    m_reachability.update(state);
    if (m_host) {
        m_host->setNetworkReachability(state);
    }

    const auto tids = openTabIds();
    for (bridge::TabId tid : tids) {
        if (auto tab = tabSessionShared(tid)) {
            bridge::ConnectionStateTag connTag = bridge::ConnectionStateTag::Launch;
            {
                std::lock_guard slock(tab->sessionMutex());
                connTag = tab->connectionState().tag;
            }
            if (m_reachability.shouldAutoReload(prev, state, connTag)) {
                tab->retryLastNavigation();
            }
        }
    }
}

bool FyreEngine::openDeepLink(bridge::TabId tabId, std::string_view deepLinkUrl) {
    const auto resolved = m_deepLinks.resolve(deepLinkUrl, &m_diagnostics);
    if (!resolved.has_value()) {
        return false;
    }
    if (auto tab = tabSessionShared(tabId)) {
        tab->navigate(*resolved);
        return true;
    }
    return false;
}

void FyreEngine::handleMemoryPressure(uint8_t level) {
    if (m_host) {
        m_host->notifyMemoryPressure(level);
    }
    m_styleParser.clearCache();
    m_imageLoader.clearCache();
    const auto tids = openTabIds();
    for (bridge::TabId tid : tids) {
        if (auto tab = tabSessionShared(tid)) {
            std::lock_guard slock(tab->sessionMutex());
            tab->navigation().clearFrozenSnapshots();
            tab->store().shrinkIfNeeded();
        }
    }
}

void FyreEngine::flushStorage() {
    m_lifecycleStore.flushToDisk();
    if (m_host) {
        m_host->flushStorage();
    }
}

void FyreEngine::onRenderCommit(const bridge::RenderCommit& commit) {
    if (auto tab = tabSessionShared(commit.tabId)) {
        tab->handleRenderCommit(commit);
    }
}

void FyreEngine::onNavigationEvent(const bridge::NavigationEvent& event) {
    if (auto tab = tabSessionShared(event.tabId)) {
        tab->handleNavigationEvent(event);
    }
    NavigationObserverFn observerCopy;
    {
        std::lock_guard lock(m_tabsMutex);
        observerCopy = m_navigationObserver;
    }
    if (observerCopy) {
        observerCopy(event);
    }
}

void FyreEngine::onDialogRequest(const bridge::DialogRequest& request) {
    if (auto tab = tabSessionShared(request.tabId)) {
        tab->handleDialogRequest(request);
    }
}

void FyreEngine::onConsoleMessage(const bridge::ConsoleMessage& message) {
    const DiagnosticSeverity sev = (message.level == bridge::ConsoleLevel::Error)
        ? DiagnosticSeverity::Error
        : (message.level == bridge::ConsoleLevel::Warning
               ? DiagnosticSeverity::Warning
               : DiagnosticSeverity::Info);
    m_diagnostics.emit(sev, DiagnosticCategory::Console, diag_code::kConsoleMessage, message.message);
}

void FyreEngine::onNavigationFailure(const bridge::NavigationFailure& failure) {
    if (auto tab = tabSessionShared(failure.tabId)) {
        tab->handleNavigationFailure(failure);
    }
}

void FyreEngine::onConnectionStateChanged(bridge::TabId tabId, const bridge::ConnectionState& state) {
    if (auto tab = tabSessionShared(tabId)) {
        tab->handleConnectionState(state);
    }
}

void FyreEngine::onFontFace(bridge::TabId tabId, const bridge::FontFacePayload& fontFace) {
    if (tabId != bridge::kInvalidTabId) {
        if (auto tab = tabSessionShared(tabId)) {
            tab->handleFontFace(fontFace);
        }
        return;
    }

    // Global CRANE_EVENT_FONT_FACE (tabId == 0): load once into FyreFontRegistry, then notify matching tab(s).
    const FontLoadOutcome outcome = m_fontRegistry.loadFontFace(fontFace);
    const char* evName = (outcome == FontLoadOutcome::Loaded) ? "load" : "error";
    const std::string detail = std::string("{\"family\":") + escapeJsonString(fontFace.family) + "}";

    const auto tids = openTabIds();
    if (fontFace.nodeId != bridge::kInvalidNodeId) {
        // Prefer the tab whose store currently contains `fontFace.nodeId`; otherwise route to the first open tab.
        std::shared_ptr<FyreTabSession> fallbackTab;
        for (bridge::TabId tid : tids) {
            auto tab = tabSessionShared(tid);
            if (!tab) continue;
            if (!fallbackTab) fallbackTab = tab;
            bool ownsNode = false;
            {
                std::lock_guard slock(tab->sessionMutex());
                ownsNode = (tab->store().findNode(fontFace.nodeId) != nullptr);
            }
            if (ownsNode) {
                if (m_host) {
                    m_host->dispatchInput(tid, bridge::InputEvent::customEvent(fontFace.nodeId, evName, detail));
                }
                return;
            }
        }
        if (fallbackTab && m_host) {
            m_host->dispatchInput(fallbackTab->tabId(), bridge::InputEvent::customEvent(fontFace.nodeId, evName, detail));
        }
        return;
    }

    for (bridge::TabId tid : tids) {
        auto tab = tabSessionShared(tid);
        if (!tab) continue;
        std::vector<bridge::NodeId> targets;
        {
            std::lock_guard slock(tab->sessionMutex());
            for (const auto& [nid, node] : tab->store().nodes()) {
                if (node.tagName == "FontFace") {
                    if (const auto fam = node.attribute("family"); fam.has_value() && *fam == fontFace.family) {
                        targets.push_back(nid);
                    }
                }
            }
        }
        for (bridge::NodeId nid : targets) {
            if (m_host) {
                m_host->dispatchInput(tid, bridge::InputEvent::customEvent(nid, evName, detail));
            }
        }
    }
}

} // namespace fyre::imgui
