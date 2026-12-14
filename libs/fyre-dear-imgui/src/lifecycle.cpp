#include "fyre/imgui/lifecycle.hpp"

#include "fyre/bridge/url_sanitizer.hpp"

namespace fyre::imgui {

namespace {

bridge::LifecycleDiagnosticFn makeDiagForwarder(FyreDiagnostics* diag) {
    if (diag == nullptr) {
        return {};
    }
    return [diag](std::string_view code, std::string_view message) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Network,
            code.empty() ? diag_code::kLifecycleCache : code,
            message);
    };
}

} // namespace

FyreLifecycleTemplateStore::FyreLifecycleTemplateStore(
    std::filesystem::path cacheDir,
    FyreDiagnostics* diag)
    : m_store(std::move(cacheDir), makeDiagForwarder(diag)) {}

std::string FyreLifecycleTemplateStore::normalizeOrigin(std::string_view url) {
    return bridge::normalizeOrigin(url);
}

std::string FyreLifecycleTemplateStore::kindToKey(bridge::LifecycleKind kind) noexcept {
    return std::string(bridge::LifecycleTemplateStore::kindToKey(kind));
}

std::optional<bridge::LifecycleKind> FyreLifecycleTemplateStore::kindFromKey(std::string_view key) noexcept {
    return bridge::LifecycleTemplateStore::kindFromKey(key);
}

std::string FyreLifecycleTemplateStore::presentationToString(bridge::LifecyclePresentation pres) noexcept {
    return std::string(bridge::LifecycleTemplateStore::presentationToString(pres));
}

bridge::LifecyclePresentation FyreLifecycleTemplateStore::presentationFromString(std::string_view raw) noexcept {
    return bridge::LifecycleTemplateStore::presentationFromString(raw);
}

std::string FyreLifecycleTemplateStore::resolveContextText(
    std::string_view contextAttr,
    std::string_view fallbackText,
    const LifecycleContextValues& values) {
    return bridge::LifecycleTemplateStore::resolveContextText(contextAttr, fallbackText, values);
}

void FyreLifecycleTemplateStore::setCacheDirectory(std::filesystem::path dir) {
    m_store.setCacheDirectory(std::move(dir));
    m_version.fetch_add(1, std::memory_order_release);
}

std::filesystem::path FyreLifecycleTemplateStore::cacheDirectory() const {
    return m_store.cacheDirectory();
}

void FyreLifecycleTemplateStore::ingestRemoteVml(std::string_view url, std::string_view rawVml) {
    const size_t extracted = m_store.ingestRemoteVml(url, rawVml, true);
    if (extracted > 0) {
        m_version.fetch_add(1, std::memory_order_release);
    }
}

void FyreLifecycleTemplateStore::ingestParsedTemplates(
    std::string_view url,
    const std::vector<bridge::VmlLifecycleTemplate>& templates) {
    if (templates.empty()) {
        return;
    }
    m_store.ingestParsedTemplates(url, templates, true);
    m_version.fetch_add(1, std::memory_order_release);
}

bool FyreLifecycleTemplateStore::registerBundledVml(std::string_view rawVml) {
    const bool ok = m_store.registerBundledVml(rawVml);
    if (ok) {
        m_version.fetch_add(1, std::memory_order_release);
    }
    return ok;
}

void FyreLifecycleTemplateStore::clearBundledTemplates() {
    m_store.clearBundledTemplates();
    m_version.fetch_add(1, std::memory_order_release);
}

ResolvedLifecycleTemplate FyreLifecycleTemplateStore::resolve(
    bridge::LifecycleKind kind,
    std::string_view urlOrOrigin) const {
    return m_store.resolve(kind, urlOrOrigin);
}

void FyreLifecycleTemplateStore::clearLiveTemplates(std::string_view urlOrOrigin) {
    m_store.clearLiveTemplates(urlOrOrigin);
    m_version.fetch_add(1, std::memory_order_release);
}

void FyreLifecycleTemplateStore::flushToDisk() {
    m_store.flushToDisk();
}

std::filesystem::path FyreLifecycleTemplateStore::diskPathForOrigin(std::string_view origin) const {
    return m_store.diskPathForOrigin(origin);
}

size_t FyreLifecycleTemplateStore::cachedOriginCount() const {
    return m_store.cachedOriginCount();
}

// ============================================================================
// FyreReachabilityMonitor
// ============================================================================

void FyreReachabilityMonitor::update(const bridge::ReachabilityState& state) {
    bridge::ReachabilityState prev;
    std::vector<ListenerFn> listenersCopy;
    {
        std::lock_guard lock(m_mutex);
        prev = m_current;
        m_current = state;
        listenersCopy = m_listeners;
    }
    for (const auto& fn : listenersCopy) {
        if (fn) {
            fn(prev, state);
        }
    }
}

bridge::ReachabilityState FyreReachabilityMonitor::current() const {
    std::lock_guard lock(m_mutex);
    return m_current;
}

void FyreReachabilityMonitor::setAutoReloadOnReconnect(bool enabled) {
    std::lock_guard lock(m_mutex);
    m_autoReloadOnReconnect = enabled;
}

bool FyreReachabilityMonitor::autoReloadOnReconnect() const {
    std::lock_guard lock(m_mutex);
    return m_autoReloadOnReconnect;
}

bool FyreReachabilityMonitor::shouldAutoReload(
    const bridge::ReachabilityState& prev,
    const bridge::ReachabilityState& next,
    bridge::ConnectionStateTag currentConnection) const {
    if (!autoReloadOnReconnect()) {
        return false;
    }
    if (prev.isConnected || !next.isConnected) {
        return false;
    }
    // NEVER force-reload an already Connected offline PWA page! (SPEC.md §9.4)
    return currentConnection == bridge::ConnectionStateTag::Disconnected
        || currentConnection == bridge::ConnectionStateTag::Error;
}

void FyreReachabilityMonitor::addListener(ListenerFn listener) {
    std::lock_guard lock(m_mutex);
    m_listeners.push_back(std::move(listener));
}

} // namespace fyre::imgui
