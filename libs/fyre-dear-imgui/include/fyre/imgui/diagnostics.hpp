#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace fyre::imgui {

// All 23 normative FYRE-* diagnostic codes (SPEC.md §11.1)
namespace diag_code {
inline constexpr std::string_view kTagUnknown = "FYRE-TAG-001";
inline constexpr std::string_view kTagCaseMismatch = "FYRE-TAG-002";
inline constexpr std::string_view kTagSlotOrReserved = "FYRE-TAG-003";
inline constexpr std::string_view kTagReservedEnvelope = "FYRE-TAG-004";
inline constexpr std::string_view kModUnknown = "FYRE-MOD-001";
inline constexpr std::string_view kModInvalidArgs = "FYRE-MOD-002";
inline constexpr std::string_view kModContextViolation = "FYRE-MOD-003";
inline constexpr std::string_view kModSyntaxOrBudget = "FYRE-MOD-004";
inline constexpr std::string_view kAttrInvalid = "FYRE-ATTR-001";
inline constexpr std::string_view kViewException = "FYRE-VIEW-001";
inline constexpr std::string_view kViewStructural = "FYRE-VIEW-002";
inline constexpr std::string_view kEvtInvalidJson = "FYRE-EVT-001";
inline constexpr std::string_view kEvtSuppressed = "FYRE-EVT-002";
inline constexpr std::string_view kBridgeProtocol = "FYRE-BRIDGE-001";
inline constexpr std::string_view kEnvMissing = "FYRE-ENV-001";
inline constexpr std::string_view kNavMountWatchdog = "FYRE-NAV-001";
inline constexpr std::string_view kNavUnmountWatchdog = "FYRE-NAV-002";
inline constexpr std::string_view kNavFailureOrSecurity = "FYRE-NAV-003";
inline constexpr std::string_view kLifecycleCache = "FYRE-LIFECYCLE-001";
inline constexpr std::string_view kFontFailed = "FYRE-FONT-001";
inline constexpr std::string_view kFontUnsupportedWoff = "FYRE-FONT-002";
inline constexpr std::string_view kConsoleMessage = "FYRE-CONSOLE-001";
inline constexpr std::string_view kDevToolsFailed = "FYRE-DEVTOOLS-001";
} // namespace diag_code

enum class DiagnosticSeverity : uint8_t {
    Info = 0,
    Warning = 1,
    Error = 2,
};

enum class DiagnosticCategory : uint8_t {
    Tag = 0,
    Modifier = 1,
    Attribute = 2,
    View = 3,
    Event = 4,
    Bridge = 5,
    Environment = 6,
    Navigation = 7,
    Network = 8,
    Media = 9,
    Console = 10,
    General = 11,
};

struct DiagnosticEvent {
    uint64_t id = 0;
    uint64_t timestampMs = 0;
    DiagnosticSeverity severity = DiagnosticSeverity::Warning;
    DiagnosticCategory category = DiagnosticCategory::General;
    std::string code;
    std::optional<std::string> nodeSummary;
    std::string message;
    std::optional<std::string> hint;
};

[[nodiscard]] const char* severityToString(DiagnosticSeverity sev) noexcept;
[[nodiscard]] const char* categoryToString(DiagnosticCategory cat) noexcept;

class FyreDiagnostics {
public:
    static constexpr size_t kDedupRingCapacity = 1024;
    static constexpr size_t kHistoryCapacity = 256;

    using ObserverId = uint64_t;
    using ObserverFn = std::function<void(const DiagnosticEvent&)>;

    FyreDiagnostics();

    void emit(
        DiagnosticSeverity severity,
        DiagnosticCategory category,
        std::string_view code,
        std::string_view message,
        std::optional<std::string> nodeSummary = std::nullopt,
        std::optional<std::string> hint = std::nullopt);

    void setMinimumSeverity(DiagnosticSeverity severity);
    [[nodiscard]] DiagnosticSeverity minimumSeverity() const;

    void setMirrorToStderr(bool mirror);
    [[nodiscard]] bool mirrorToStderr() const;

    ObserverId addObserver(ObserverFn observer);
    void removeObserver(ObserverId id);

    void resetDeduplication();
    void clearHistory();

    [[nodiscard]] std::vector<DiagnosticEvent> recentEvents() const;
    [[nodiscard]] size_t dedupCount() const;
    [[nodiscard]] uint64_t totalEmittedCount() const;

    [[nodiscard]] static std::vector<std::string_view> allCanonicalCodes();

private:
    mutable std::mutex m_mutex;
    DiagnosticSeverity m_minSeverity;
    bool m_mirrorToStderr;
    uint64_t m_nextId = 1;
    uint64_t m_nextObserverId = 1;
    uint64_t m_totalEmitted = 0;

    std::deque<std::string> m_dedupOrder;
    std::unordered_set<std::string> m_dedupSet;
    std::deque<DiagnosticEvent> m_history;
    std::vector<std::pair<ObserverId, ObserverFn>> m_observers;
};

} // namespace fyre::imgui
