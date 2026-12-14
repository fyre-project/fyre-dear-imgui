#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

enum class LifecycleTier : uint8_t {
    LiveRemoteHead = 1,
    PersistedRemoteHead = 2,
    Bundled = 3,
    BuiltIn = 4,
};

struct ResolvedLifecycleTemplate {
    bridge::LifecycleKind kind = bridge::LifecycleKind::Launch;
    bridge::LifecyclePresentation presentation = bridge::LifecyclePresentation::Automatic;
    LifecycleTier tier = LifecycleTier::BuiltIn;
    std::string vmlMarkup;
    std::optional<bridge::SubtreeNode> rootNode;
};

// 4-Tier <head> Lifecycle Template Store with SHA-256 Per-Origin Disk JSON Cache (SPEC.md §9.3)
class FyreLifecycleTemplateStore {
public:
    static constexpr int kSchemaVersion = 1;
    static constexpr size_t kMaxBytesPerOrigin = 131'072; // 128 KiB
    static constexpr size_t kMaxCachedOrigins = 32;

    explicit FyreLifecycleTemplateStore(
        std::filesystem::path cacheDir = {},
        FyreDiagnostics* diag = nullptr);

    // Normalizes any URL into canonical "scheme://host[:port]" origin string.
    [[nodiscard]] static std::string normalizeOrigin(std::string_view url);
    [[nodiscard]] static std::string kindToKey(bridge::LifecycleKind kind) noexcept;
    [[nodiscard]] static std::optional<bridge::LifecycleKind> kindFromKey(std::string_view key) noexcept;
    [[nodiscard]] static std::string presentationToString(bridge::LifecyclePresentation pres) noexcept;
    [[nodiscard]] static bridge::LifecyclePresentation presentationFromString(std::string_view raw) noexcept;

    void setCacheDirectory(std::filesystem::path dir);
    [[nodiscard]] const std::filesystem::path& cacheDirectory() const noexcept { return m_cacheDir; }

    // Tier 1 + Tier 2: Extract lifecycle templates from committed remote VML <head> (via crane_vml_parse_ex).
    // Non-Destructive Merge Rule: if the document omits lifecycle templates, existing Tier-2 cache is preserved!
    void ingestRemoteVml(std::string_view url, std::string_view rawVml);
    void ingestParsedTemplates(
        std::string_view url,
        const std::vector<bridge::VmlLifecycleTemplate>& templates);

    // Tier 3: Register app-bundled VML containing <head> lifecycle templates.
    bool registerBundledVml(std::string_view rawVml);

    // Resolve (kind, origin) strictly across Tier 1 -> Tier 2 -> Tier 3 -> Tier 4.
    [[nodiscard]] ResolvedLifecycleTemplate resolve(
        bridge::LifecycleKind kind,
        std::string_view urlOrOrigin) const;

    // Clear Tier 1 live session templates (leaves Tier 2 disk cache & Tier 3 bundled intact).
    void clearLiveTemplates();
    void flushToDisk();
    [[nodiscard]] uint64_t version() const noexcept { return m_version.load(std::memory_order_acquire); }

    // Computes deterministic SHA-256 JSON cache filename for an origin.
    [[nodiscard]] std::filesystem::path diskPathForOrigin(std::string_view origin) const;

private:
    struct StoredTemplate {
        bridge::LifecyclePresentation presentation = bridge::LifecyclePresentation::Automatic;
        std::string vmlMarkup;
        std::optional<bridge::SubtreeNode> parsedNode;
    };

    using OriginTemplateMap = std::unordered_map<uint8_t, StoredTemplate>;

    struct CachedDiskOrigin {
        std::filesystem::file_time_type mtime{};
        uintmax_t fileSize = 0;
        OriginTemplateMap templates;
    };

    bool persistOriginToDiskLocked(const std::string& origin, const OriginTemplateMap& map) const;
    std::optional<OriginTemplateMap> loadOriginFromDisk(const std::string& origin) const;
    void evictDiskOriginsIfNeededLocked() const;

    mutable std::mutex m_mutex;
    std::atomic<uint64_t> m_version{1};
    std::filesystem::path m_cacheDir;
    FyreDiagnostics* m_diag = nullptr;

    std::unordered_map<std::string, OriginTemplateMap> m_tier1Live;
    mutable std::unordered_map<std::string, CachedDiskOrigin> m_tier2Cache;
    OriginTemplateMap m_tier3Bundled;
};

// PWA-Aware Network Reachability Monitor (SPEC.md §9.4)
class FyreReachabilityMonitor {
public:
    using ListenerFn = std::function<void(const bridge::ReachabilityState& prev, const bridge::ReachabilityState& next)>;

    FyreReachabilityMonitor() = default;

    void update(const bridge::ReachabilityState& state);
    [[nodiscard]] bridge::ReachabilityState current() const;

    void setAutoReloadOnReconnect(bool enabled);
    [[nodiscard]] bool autoReloadOnReconnect() const;

    // Determines if transitioning offline -> online should auto-retry the session.
    // MUST return false when the tab is already Connected (e.g. active offline PWA page)!
    [[nodiscard]] bool shouldAutoReload(
        const bridge::ReachabilityState& prev,
        const bridge::ReachabilityState& next,
        bridge::ConnectionStateTag currentConnection) const;

    void addListener(ListenerFn listener);

private:
    mutable std::mutex m_mutex;
    bridge::ReachabilityState m_current;
    bool m_autoReloadOnReconnect = true;
    std::vector<ListenerFn> m_listeners;
};

} // namespace fyre::imgui
