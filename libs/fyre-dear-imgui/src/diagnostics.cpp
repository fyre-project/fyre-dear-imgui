#include "fyre/imgui/diagnostics.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>

namespace fyre::imgui {

const char* severityToString(DiagnosticSeverity sev) noexcept {
    switch (sev) {
    case DiagnosticSeverity::Info:
        return "INFO";
    case DiagnosticSeverity::Warning:
        return "WARNING";
    case DiagnosticSeverity::Error:
        return "ERROR";
    }
    return "WARNING";
}

const char* categoryToString(DiagnosticCategory cat) noexcept {
    switch (cat) {
    case DiagnosticCategory::Tag:
        return "tag";
    case DiagnosticCategory::Modifier:
        return "modifier";
    case DiagnosticCategory::Attribute:
        return "attribute";
    case DiagnosticCategory::View:
        return "view";
    case DiagnosticCategory::Event:
        return "event";
    case DiagnosticCategory::Bridge:
        return "bridge";
    case DiagnosticCategory::Environment:
        return "environment";
    case DiagnosticCategory::Navigation:
        return "navigation";
    case DiagnosticCategory::Network:
        return "network";
    case DiagnosticCategory::Media:
        return "media";
    case DiagnosticCategory::Console:
        return "console";
    case DiagnosticCategory::General:
        return "general";
    }
    return "general";
}

FyreDiagnostics::FyreDiagnostics()
#ifdef NDEBUG
    : m_minSeverity(DiagnosticSeverity::Error)
    , m_mirrorToStderr(false)
#else
    : m_minSeverity(DiagnosticSeverity::Warning)
    , m_mirrorToStderr(true)
#endif
{}

void FyreDiagnostics::emit(
    DiagnosticSeverity severity,
    DiagnosticCategory category,
    std::string_view code,
    std::string_view message,
    std::optional<std::string> nodeSummary,
    std::optional<std::string> hint) {
    DiagnosticEvent ev;
    std::vector<ObserverFn> observersCopy;
    bool shouldMirror = false;

    {
        std::lock_guard lock(m_mutex);
        if (static_cast<uint8_t>(severity) < static_cast<uint8_t>(m_minSeverity)) {
            return;
        }

        std::string dedupKey;
        dedupKey.reserve(code.size() + message.size() + (nodeSummary ? nodeSummary->size() : 0) + 4);
        dedupKey.append(code);
        dedupKey.push_back('\x1f');
        if (nodeSummary.has_value()) {
            dedupKey.append(*nodeSummary);
        }
        dedupKey.push_back('\x1f');
        dedupKey.append(message);

        if (m_dedupSet.find(dedupKey) != m_dedupSet.end()) {
            return;
        }
        if (m_dedupOrder.size() >= kDedupRingCapacity) {
            m_dedupSet.erase(m_dedupOrder.front());
            m_dedupOrder.pop_front();
        }
        m_dedupSet.insert(dedupKey);
        m_dedupOrder.push_back(std::move(dedupKey));

        const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now());

        ev.id = m_nextId++;
        ev.timestampMs = static_cast<uint64_t>(now.time_since_epoch().count());
        ev.severity = severity;
        ev.category = category;
        ev.code = std::string(code);
        ev.nodeSummary = std::move(nodeSummary);
        ev.message = std::string(message);
        ev.hint = std::move(hint);

        ++m_totalEmitted;
        if (m_history.size() >= kHistoryCapacity) {
            m_history.pop_front();
        }
        m_history.push_back(ev);

        shouldMirror = m_mirrorToStderr;
        observersCopy.reserve(m_observers.size());
        for (const auto& [_, fn] : m_observers) {
            observersCopy.push_back(fn);
        }
    }

    if (shouldMirror) {
        std::cerr << "[Fyre " << severityToString(ev.severity) << "][" << ev.code << "]["
                  << categoryToString(ev.category) << "]";
        if (ev.nodeSummary.has_value() && !ev.nodeSummary->empty()) {
            std::cerr << " " << *ev.nodeSummary << ":";
        }
        std::cerr << " " << ev.message;
        if (ev.hint.has_value() && !ev.hint->empty()) {
            std::cerr << " (" << *ev.hint << ")";
        }
        std::cerr << "\n";
    }

    for (const auto& obs : observersCopy) {
        if (obs) {
            obs(ev);
        }
    }
}

void FyreDiagnostics::setMinimumSeverity(DiagnosticSeverity severity) {
    std::lock_guard lock(m_mutex);
    m_minSeverity = severity;
}

DiagnosticSeverity FyreDiagnostics::minimumSeverity() const {
    std::lock_guard lock(m_mutex);
    return m_minSeverity;
}

void FyreDiagnostics::setMirrorToStderr(bool mirror) {
    std::lock_guard lock(m_mutex);
    m_mirrorToStderr = mirror;
}

bool FyreDiagnostics::mirrorToStderr() const {
    std::lock_guard lock(m_mutex);
    return m_mirrorToStderr;
}

FyreDiagnostics::ObserverId FyreDiagnostics::addObserver(ObserverFn observer) {
    std::lock_guard lock(m_mutex);
    const ObserverId id = m_nextObserverId++;
    m_observers.emplace_back(id, std::move(observer));
    return id;
}

void FyreDiagnostics::removeObserver(ObserverId id) {
    std::lock_guard lock(m_mutex);
    m_observers.erase(
        std::remove_if(
            m_observers.begin(),
            m_observers.end(),
            [id](const auto& pair) { return pair.first == id; }),
        m_observers.end());
}

void FyreDiagnostics::resetDeduplication() {
    std::lock_guard lock(m_mutex);
    m_dedupOrder.clear();
    m_dedupSet.clear();
}

void FyreDiagnostics::clearHistory() {
    std::lock_guard lock(m_mutex);
    m_history.clear();
}

std::vector<DiagnosticEvent> FyreDiagnostics::recentEvents() const {
    std::lock_guard lock(m_mutex);
    return {m_history.begin(), m_history.end()};
}

size_t FyreDiagnostics::dedupCount() const {
    std::lock_guard lock(m_mutex);
    return m_dedupOrder.size();
}

uint64_t FyreDiagnostics::totalEmittedCount() const {
    std::lock_guard lock(m_mutex);
    return m_totalEmitted;
}

std::vector<std::string_view> FyreDiagnostics::allCanonicalCodes() {
    return {
        diag_code::kTagUnknown,
        diag_code::kTagCaseMismatch,
        diag_code::kTagSlotOrReserved,
        diag_code::kTagReservedEnvelope,
        diag_code::kModUnknown,
        diag_code::kModInvalidArgs,
        diag_code::kModContextViolation,
        diag_code::kModSyntaxOrBudget,
        diag_code::kAttrInvalid,
        diag_code::kViewException,
        diag_code::kViewStructural,
        diag_code::kEvtInvalidJson,
        diag_code::kEvtSuppressed,
        diag_code::kBridgeProtocol,
        diag_code::kEnvMissing,
        diag_code::kNavMountWatchdog,
        diag_code::kNavUnmountWatchdog,
        diag_code::kNavFailureOrSecurity,
        diag_code::kLifecycleCache,
        diag_code::kFontFailed,
        diag_code::kFontUnsupportedWoff,
        diag_code::kConsoleMessage,
        diag_code::kDevToolsFailed,
    };
}

} // namespace fyre::imgui
