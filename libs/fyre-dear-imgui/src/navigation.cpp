#include "fyre/imgui/navigation.hpp"

#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>
#include <cmath>

namespace fyre::imgui {

// ============================================================================
// NavigationCoordinator
// ============================================================================

int64_t NavigationCoordinator::clampHistoryDelta(int64_t delta) noexcept {
    if (delta == 0) {
        return 0;
    }
    return std::clamp(delta, -kMaxHistoryDelta, kMaxHistoryDelta);
}

void NavigationCoordinator::handleNavigationEvent(
    const bridge::NavigationEvent& event,
    const FyreNodeStore* outgoingStore) {
    // Capture frozen back-stack snapshot of outgoing page before pushing a new page
    if (outgoingStore != nullptr && outgoingStore->hasRenderedBody()
        && m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex) < m_entries.size()
        && event.kind == bridge::NavigationKind::Committed
        && event.presentationHint != bridge::PresentationHint::Replace) {
        const auto& outgoing = m_entries[static_cast<size_t>(m_currentIndex)];
        if (!outgoing.entryKey.empty()) {
            saveFrozenSnapshot(outgoingStore->captureSnapshot(outgoing.entryKey, outgoing.url, outgoing.title));
        }
    }

    NavigationEntry entry;
    entry.url = event.url;
    entry.title = event.title.value_or("");
    entry.entryIndex = event.entryIndex;
    entry.entryKey = event.entryKey;
    entry.presentation = event.presentationHint;

    m_errorBanner.reset();

    if (event.presentationHint == bridge::PresentationHint::Sheet) {
        m_activeSheet = std::move(entry);
        m_expectingMount = true;
        return;
    } else if (event.presentationHint == bridge::PresentationHint::FullScreenCover) {
        m_activeFullScreenCover = std::move(entry);
        m_expectingMount = true;
        return;
    } else if (event.presentationHint == bridge::PresentationHint::PopToRoot) {
        m_activeSheet.reset();
        m_activeFullScreenCover.reset();
        m_expectingUnmount = true;
        if (!m_entries.empty()) {
            m_entries.resize(1);
            m_entries[0] = entry;
            m_currentIndex = 0;
        } else {
            m_entries.push_back(entry);
            m_currentIndex = 0;
        }
        return;
    }

    switch (event.kind) {
    case bridge::NavigationKind::Committed:
        if (event.presentationHint == bridge::PresentationHint::Replace && m_currentIndex >= 0
            && static_cast<size_t>(m_currentIndex) < m_entries.size()) {
            m_entries[static_cast<size_t>(m_currentIndex)] = std::move(entry);
        } else {
            if (m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex + 1) < m_entries.size()) {
                m_entries.resize(static_cast<size_t>(m_currentIndex + 1));
            }
            m_entries.push_back(std::move(entry));
            m_currentIndex = static_cast<int32_t>(m_entries.size()) - 1;
            m_expectingMount = true;
        }
        break;

    case bridge::NavigationKind::SameDocumentPush:
        if (m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex + 1) < m_entries.size()) {
            m_entries.resize(static_cast<size_t>(m_currentIndex + 1));
        }
        m_entries.push_back(std::move(entry));
        m_currentIndex = static_cast<int32_t>(m_entries.size()) - 1;
        break;

    case bridge::NavigationKind::SameDocumentReplace:
        if (m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex) < m_entries.size()) {
            m_entries[static_cast<size_t>(m_currentIndex)] = std::move(entry);
        } else {
            m_entries.push_back(std::move(entry));
            m_currentIndex = 0;
        }
        break;

    case bridge::NavigationKind::SameDocumentTraverse: {
        bool matched = false;
        for (size_t i = 0; i < m_entries.size(); ++i) {
            if ((!entry.entryKey.empty() && m_entries[i].entryKey == entry.entryKey)
                || m_entries[i].entryIndex == entry.entryIndex) {
                m_currentIndex = static_cast<int32_t>(i);
                m_entries[i].url = entry.url;
                if (!entry.title.empty()) {
                    m_entries[i].title = entry.title;
                }
                matched = true;
                break;
            }
        }
        if (!matched && !m_entries.empty()) {
            const int32_t clamped = std::clamp(
                entry.entryIndex,
                0,
                static_cast<int32_t>(m_entries.size()) - 1);
            m_currentIndex = clamped;
        }
        m_activeSheet.reset();
        m_activeFullScreenCover.reset();
        m_expectingUnmount = true;
        break;
    }
    }
}

void NavigationCoordinator::recordNavigationFailure(
    const bridge::NavigationFailure& failure,
    bool hasRenderedBody,
    FyreDiagnostics* diag) {
    if (diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Navigation,
            diag_code::kNavFailureOrSecurity,
            "Navigation failed for '" + failure.url + "': " + failure.message);
    }
    if (hasRenderedBody) {
        m_errorBanner = NavigationErrorBanner{
            failure.url,
            failure.message,
            failure.statusCode,
            failure.isOffline,
        };
    }
}

bool NavigationCoordinator::dismissActiveSheet() {
    if (!m_activeSheet.has_value()) {
        return false;
    }
    m_activeSheet.reset();
    m_expectingUnmount = true;
    return true;
}

bool NavigationCoordinator::dismissActiveFullScreenCover() {
    if (!m_activeFullScreenCover.has_value()) {
        return false;
    }
    m_activeFullScreenCover.reset();
    m_expectingUnmount = true;
    return true;
}

void NavigationCoordinator::checkMountWatchdog(bool destinationMounted, FyreDiagnostics* diag) {
    if (m_expectingMount && !destinationMounted && diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Navigation,
            diag_code::kNavMountWatchdog,
            "Navigation destination or modal sheet failed to mount within watchdog check");
    }
    m_expectingMount = false;
}

void NavigationCoordinator::checkUnmountWatchdog(bool poppedStillMounted, FyreDiagnostics* diag) {
    if (m_expectingUnmount && poppedStillMounted && diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Navigation,
            diag_code::kNavUnmountWatchdog,
            "Popped navigation destination remained mounted after pop/popToRoot");
    }
    m_expectingUnmount = false;
}

std::optional<NavigationEntry> NavigationCoordinator::currentEntry() const {
    if (m_currentIndex < 0 || static_cast<size_t>(m_currentIndex) >= m_entries.size()) {
        return std::nullopt;
    }
    return m_entries[static_cast<size_t>(m_currentIndex)];
}

void NavigationCoordinator::saveFrozenSnapshot(FyreNodeSnapshot snapshot) {
    if (snapshot.entryKey.empty()) {
        return;
    }
    if (const auto it = m_snapshotIndex.find(snapshot.entryKey); it != m_snapshotIndex.end()) {
        m_snapshotLru.erase(it->second);
        m_snapshotIndex.erase(it);
    }
    while (m_snapshotLru.size() >= kFrozenSnapshotLruCapacity) {
        m_snapshotIndex.erase(m_snapshotLru.back().entryKey);
        m_snapshotLru.pop_back();
    }
    const std::string key = snapshot.entryKey;
    m_snapshotLru.push_front(std::move(snapshot));
    m_snapshotIndex.emplace(key, m_snapshotLru.begin());
}

std::optional<FyreNodeSnapshot> NavigationCoordinator::frozenSnapshot(std::string_view entryKey) const {
    const auto it = m_snapshotIndex.find(std::string(entryKey));
    if (it == m_snapshotIndex.end()) {
        return std::nullopt;
    }
    m_snapshotLru.splice(m_snapshotLru.begin(), m_snapshotLru, it->second);
    return *it->second;
}

void NavigationCoordinator::clearFrozenSnapshots() {
    m_snapshotLru.clear();
    m_snapshotIndex.clear();
}

// ============================================================================
// PendingDialogQueue
// ============================================================================

void PendingDialogQueue::enqueue(bridge::DialogRequest request) {
    m_queue.push_back(std::move(request));
}

const bridge::DialogRequest* PendingDialogQueue::front() const noexcept {
    return m_queue.empty() ? nullptr : &m_queue.front();
}

bool PendingDialogQueue::resolve(uint64_t requestId) {
    const auto it = std::find_if(m_queue.begin(), m_queue.end(), [requestId](const auto& req) {
        return req.id == requestId;
    });
    if (it == m_queue.end()) {
        return false;
    }
    m_queue.erase(it);
    return true;
}

std::vector<uint64_t> PendingDialogQueue::cancelAllForTab(bridge::TabId tabId) {
    std::vector<uint64_t> cancelled;
    auto it = m_queue.begin();
    while (it != m_queue.end()) {
        if (it->tabId == tabId) {
            cancelled.push_back(it->id);
            it = m_queue.erase(it);
        } else {
            ++it;
        }
    }
    return cancelled;
}

// ============================================================================
// FyreDeepLinkRouter
// ============================================================================

FyreDeepLinkRouter::FyreDeepLinkRouter(FyreDeepLinkConfiguration config)
    : m_config(std::move(config)) {}

std::optional<std::string> FyreDeepLinkRouter::resolve(
    std::string_view rawUrl,
    FyreDiagnostics* diag) const {
    auto reject = [&](std::string_view reason) -> std::optional<std::string> {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                diag_code::kNavFailureOrSecurity,
                "Deep link rejected: " + std::string(reason));
        }
        return std::nullopt;
    };

    const std::string_view trimmed = SafeAttributes::trimAscii(rawUrl);
    if (trimmed.empty()) {
        return reject("empty URL");
    }

    // Reject ANY raw ASCII control char (< 0x20, 0x7F) even before trimming (blocks \r, \n, \0, \t).
    for (unsigned char c : rawUrl) {
        if (c < 0x20u || c == 0x7Fu) {
            return reject("control byte or null byte in deep link");
        }
    }
    for (unsigned char c : trimmed) {
        if (c == '\\') {
            return reject("backslash in deep link");
        }
    }

    // Reject percent-encoded control chars (%00..%1F, %7F), backslash (%5c), and encoded dot (%2e).
    auto hexNibble = [](char ch) noexcept -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };
    for (size_t i = 0; i < trimmed.size(); ++i) {
        if (trimmed[i] == '%' && i + 2u < trimmed.size()) {
            const int hi = hexNibble(trimmed[i + 1u]);
            const int lo = hexNibble(trimmed[i + 2u]);
            if (hi >= 0 && lo >= 0) {
                const uint8_t decoded = static_cast<uint8_t>((hi << 4) | lo);
                if (decoded < 0x20u || decoded == 0x7Fu || decoded == '\\' || decoded == '.') {
                    return reject("encoded control byte, backslash, or dot-segment in deep link");
                }
            }
        }
    }

    if (trimmed.front() == ':' || (trimmed.size() >= 2u && trimmed[0] == '/' && trimmed[1] == '/')) {
        return reject("malformed scheme or protocol-relative deep link");
    }

    const std::string lower = SafeAttributes::toLowerAscii(trimmed);
    const size_t schemeEnd = lower.find("://");
    if (schemeEnd == std::string::npos || schemeEnd == 0) {
        return reject("missing '://' scheme separator");
    }
    const std::string scheme = lower.substr(0, schemeEnd);
    if (scheme == "javascript" || scheme == "vbscript" || scheme == "data" || scheme == "file"
        || scheme == "intent" || scheme == "content") {
        return reject("forbidden scheme '" + scheme + "'");
    }

    const std::string_view afterScheme = trimmed.substr(schemeEnd + 3);
    const size_t pathStart = afterScheme.find_first_of("/?#");
    const std::string_view authority = (pathStart == std::string_view::npos)
        ? afterScheme
        : afterScheme.substr(0, pathStart);
    const std::string_view rest = (pathStart == std::string_view::npos)
        ? std::string_view("/")
        : afterScheme.substr(pathStart);

    // Reject empty or dot-segment authority (e.g. fyre://../admin or fyre://./secret).
    if (authority.empty() || authority == "." || authority == "..") {
        return reject("empty or dot-segment authority in deep link");
    }
    if (authority.find('@') != std::string_view::npos) {
        return reject("userinfo forbidden in deep link authority");
    }

    // Reject dot-segment path traversal (. / ..) in path segments.
    const size_t queryOrFrag = rest.find_first_of("?#");
    const std::string_view pathOnly = (queryOrFrag == std::string_view::npos) ? rest : rest.substr(0, queryOrFrag);
    {
        size_t pos = 0;
        while (pos < pathOnly.size()) {
            const size_t slash = pathOnly.find('/', pos);
            const std::string_view seg = (slash == std::string_view::npos)
                ? pathOnly.substr(pos)
                : pathOnly.substr(pos, slash - pos);
            if (seg == "." || seg == "..") {
                return reject("dot-segment path traversal in deep link");
            }
            if (slash == std::string_view::npos) {
                break;
            }
            pos = slash + 1;
        }
    }

    // Check custom scheme rewrite first
    if (const auto customIt = m_config.customSchemeToOrigin.find(scheme);
        customIt != m_config.customSchemeToOrigin.end()) {
        if (authority.find(':') != std::string_view::npos) {
            return reject("port override forbidden on custom-scheme rewrite");
        }
        std::string origin = customIt->second;
        while (!origin.empty() && origin.back() == '/') {
            origin.pop_back();
        }
        std::string rewritten = origin;
        rewritten.push_back('/');
        rewritten.append(authority);
        if (rest != "/") {
            rewritten.append(rest);
        }
        // Final post-rewrite verification via canonical bridge URL sanitizer.
        const auto verified = bridge::sanitizeUrl(rewritten, bridge::UrlContext::Navigation);
        if (!verified.has_value()) {
            return reject("rewritten deep link failed URL sanitization");
        }
        return verified;
    }

    // Standard scheme allowlist check + canonical bridge DeepLink sanitizer.
    const bool schemeAllowed = std::find(
        m_config.allowedSchemes.begin(),
        m_config.allowedSchemes.end(),
        scheme) != m_config.allowedSchemes.end();
    if (!schemeAllowed) {
        return reject("scheme '" + scheme + "' not in allowedSchemes");
    }

    const auto verified = bridge::sanitizeUrl(trimmed, bridge::UrlContext::DeepLink);
    if (!verified.has_value()) {
        return reject("failed canonical DeepLink URL sanitization");
    }

    // Extract host without optional port
    std::string_view host = authority;
    if (const size_t colon = host.find(':'); colon != std::string_view::npos) {
        host = host.substr(0, colon);
    }
    if (host.empty()) {
        return reject("empty host in deep link");
    }
    if (!m_config.allowedHosts.empty()) {
        const std::string lowerHost = SafeAttributes::toLowerAscii(host);
        bool hostAllowed = false;
        for (const auto& allowed : m_config.allowedHosts) {
            if (SafeAttributes::toLowerAscii(allowed) == lowerHost) {
                hostAllowed = true;
                break;
            }
        }
        if (!hostAllowed) {
            return reject("host '" + std::string(host) + "' not in allowedHosts");
        }
    }

    return verified;
}

// ============================================================================
// FyreRestorableSessionState (64 KiB Cap)
// ============================================================================

std::optional<std::string> FyreRestorableSessionState::encodeJson(FyreDiagnostics* diag) const {
    JsonValue::Object root;
    root["schemaVersion"] = schemaVersion;
    root["url"] = url;
    root["title"] = title;
    JsonValue::Object offsets;
    for (const auto& [k, v] : scrollOffsets) {
        if (std::isfinite(v)) {
            offsets[k] = v;
        }
    }
    root["scrollOffsets"] = std::move(offsets);

    auto encoded = serializeJson(JsonValue{std::move(root)});
    if (!encoded.has_value() || encoded->size() > kMaxEncodedBytes) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                diag_code::kNavFailureOrSecurity,
                "FyreRestorableSessionState exceeded 64 KiB cap; dropped");
        }
        return std::nullopt;
    }
    return encoded;
}

std::optional<FyreRestorableSessionState> FyreRestorableSessionState::decodeJson(
    std::string_view json,
    FyreDiagnostics* diag) {
    auto reject = [&](std::string_view msg) -> std::optional<FyreRestorableSessionState> {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                diag_code::kNavFailureOrSecurity,
                msg);
        }
        return std::nullopt;
    };

    if (json.size() > kMaxEncodedBytes) {
        return reject("Restorable session state exceeded 64 KiB cap");
    }
    const auto parsed = parseJson(json);
    if (!parsed.has_value() || !parsed->isObject()) {
        return reject("Corrupt restorable session state JSON");
    }

    const auto* verVal = parsed->field("schemaVersion");
    if (verVal == nullptr || !verVal->asNumber().has_value()
        || static_cast<int>(*verVal->asNumber()) != kCurrentSchemaVersion) {
        return reject("Unsupported schemaVersion in restorable session state");
    }

    const auto* urlVal = parsed->field("url");
    if (urlVal == nullptr || urlVal->asString() == nullptr) {
        return reject("Missing URL in restorable session state");
    }
    FyreDeepLinkRouter strictHttpRouter(FyreDeepLinkConfiguration{{"https", "http"}, {}, {}});
    if (!strictHttpRouter.resolve(*urlVal->asString(), nullptr).has_value()) {
        return reject("Unsafe or non-http(s) URL in restorable session state");
    }

    FyreRestorableSessionState state;
    state.schemaVersion = kCurrentSchemaVersion;
    state.url = *urlVal->asString();
    if (const auto* t = parsed->field("title"); t != nullptr && t->asString() != nullptr) {
        state.title = *t->asString();
    }
    if (const auto* off = parsed->field("scrollOffsets"); off != nullptr && off->asObject() != nullptr) {
        for (const auto& [k, v] : *off->asObject()) {
            if (v.asNumber().has_value() && std::isfinite(*v.asNumber())) {
                state.scrollOffsets.emplace(k, *v.asNumber());
            }
        }
    }
    return state;
}

} // namespace fyre::imgui
