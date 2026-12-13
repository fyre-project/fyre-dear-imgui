#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/store.hpp"

#include <cstdint>
#include <deque>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

struct NavigationEntry {
    std::string url;
    std::string title;
    int32_t entryIndex = 0;
    std::string entryKey;
    bridge::PresentationHint presentation = bridge::PresentationHint::None;
};

struct NavigationErrorBanner {
    std::string url;
    std::string message;
    std::optional<int32_t> statusCode;
    bool isOffline = false;
};

// NavigationCoordinator (SPEC.md §9.1–§9.2)
class NavigationCoordinator {
public:
    static constexpr int64_t kMaxHistoryDelta = 1024;
    static constexpr size_t kFrozenSnapshotLruCapacity = 16;

    // Clamps delta to [-1024, +1024]; returns 0 for no-op.
    [[nodiscard]] static int64_t clampHistoryDelta(int64_t delta) noexcept;

    void handleNavigationEvent(
        const bridge::NavigationEvent& event,
        const FyreNodeStore* outgoingStore = nullptr);

    void recordNavigationFailure(
        const bridge::NavigationFailure& failure,
        bool hasRenderedBody,
        FyreDiagnostics* diag = nullptr);

    void dismissErrorBanner() noexcept { m_errorBanner.reset(); }
    [[nodiscard]] const std::optional<NavigationErrorBanner>& errorBanner() const noexcept {
        return m_errorBanner;
    }

    // Modal sheet vs fullScreenCover (distinct presentations!)
    [[nodiscard]] const std::optional<NavigationEntry>& activeSheet() const noexcept { return m_activeSheet; }
    [[nodiscard]] const std::optional<NavigationEntry>& activeFullScreenCover() const noexcept {
        return m_activeFullScreenCover;
    }
    bool dismissActiveSheet();
    bool dismissActiveFullScreenCover();

    // Watchdog checks (FYRE-NAV-001 / FYRE-NAV-002)
    void checkMountWatchdog(bool destinationMounted, FyreDiagnostics* diag);
    void checkUnmountWatchdog(bool poppedStillMounted, FyreDiagnostics* diag);

    // History inspection
    [[nodiscard]] const std::vector<NavigationEntry>& stack() const noexcept { return m_entries; }
    [[nodiscard]] int32_t currentIndex() const noexcept { return m_currentIndex; }
    [[nodiscard]] std::optional<NavigationEntry> currentEntry() const;
    [[nodiscard]] bool canGoBack() const noexcept { return m_currentIndex > 0; }
    [[nodiscard]] bool canGoForward() const noexcept {
        return m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex + 1) < m_entries.size();
    }
    [[nodiscard]] int64_t popToRootDelta() const noexcept {
        return m_currentIndex > 0 ? -static_cast<int64_t>(m_currentIndex) : 0;
    }

    // 16-entry LRU frozen snapshots
    void saveFrozenSnapshot(FyreNodeSnapshot snapshot);
    [[nodiscard]] std::optional<FyreNodeSnapshot> frozenSnapshot(std::string_view entryKey) const;
    [[nodiscard]] size_t frozenSnapshotCount() const noexcept { return m_snapshotLru.size(); }
    void clearFrozenSnapshots();

private:
    std::vector<NavigationEntry> m_entries;
    int32_t m_currentIndex = -1;
    std::optional<NavigationEntry> m_activeSheet;
    std::optional<NavigationEntry> m_activeFullScreenCover;
    std::optional<NavigationErrorBanner> m_errorBanner;
    bool m_expectingMount = false;
    bool m_expectingUnmount = false;

    using SnapList = std::list<FyreNodeSnapshot>;
    mutable SnapList m_snapshotLru;
    mutable std::unordered_map<std::string, SnapList::iterator> m_snapshotIndex;
};

// FIFO Dialog Queue keyed by requestId (SPEC.md §9.2)
class PendingDialogQueue {
public:
    void enqueue(bridge::DialogRequest request);
    [[nodiscard]] const bridge::DialogRequest* front() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return m_queue.empty(); }
    [[nodiscard]] size_t size() const noexcept { return m_queue.size(); }

    // Dequeue exact matching requestId; returns true if found & removed.
    bool resolve(uint64_t requestId);

    // Returns all pending requestIds belonging to `tabId` and removes them from the queue.
    std::vector<uint64_t> cancelAllForTab(bridge::TabId tabId);

private:
    std::deque<bridge::DialogRequest> m_queue;
};

// Deep-Link Sanitization (SPEC.md §4.4)
struct FyreDeepLinkConfiguration {
    std::vector<std::string> allowedSchemes = {"https", "http"};
    std::vector<std::string> allowedHosts; // Empty => any host permitted
    // Optional rewrite: custom scheme -> origin e.g. "fyre" -> "https://demo.fyre.dev"
    std::unordered_map<std::string, std::string> customSchemeToOrigin;
};

class FyreDeepLinkRouter {
public:
    explicit FyreDeepLinkRouter(FyreDeepLinkConfiguration config = {});

    void setConfiguration(FyreDeepLinkConfiguration config) { m_config = std::move(config); }
    [[nodiscard]] const FyreDeepLinkConfiguration& configuration() const noexcept { return m_config; }

    // Validates and resolves a deep-link URL; emits FYRE-NAV-003 and returns std::nullopt on violation.
    [[nodiscard]] std::optional<std::string> resolve(
        std::string_view rawUrl,
        FyreDiagnostics* diag = nullptr) const;

private:
    FyreDeepLinkConfiguration m_config;
};

// Bounded 64 KiB Restorable Session State (SPEC.md §4.4)
struct FyreRestorableSessionState {
    static constexpr int kCurrentSchemaVersion = 1;
    static constexpr size_t kMaxEncodedBytes = 65'536; // 64 KiB

    int schemaVersion = kCurrentSchemaVersion;
    std::string url;
    std::string title;
    std::unordered_map<std::string, double> scrollOffsets;

    [[nodiscard]] std::optional<std::string> encodeJson(FyreDiagnostics* diag = nullptr) const;
    [[nodiscard]] static std::optional<FyreRestorableSessionState> decodeJson(
        std::string_view json,
        FyreDiagnostics* diag = nullptr);
};

} // namespace fyre::imgui
