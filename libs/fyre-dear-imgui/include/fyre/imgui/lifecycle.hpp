#pragma once

#include "fyre/bridge/lifecycle_store.hpp"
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
#include <vector>

namespace fyre::imgui {

using LifecycleTier = bridge::LifecycleTier;
using ResolvedLifecycleTemplate = bridge::ResolvedLifecycleTemplate;
using LifecycleContextValues = bridge::LifecycleContextValues;

// 4-Tier Origin-Keyed <head> Lifecycle Template Store backed by fyre::bridge::LifecycleTemplateStore (SPEC.md §9.3).
class FyreLifecycleTemplateStore {
public:
    static constexpr int kSchemaVersion = static_cast<int>(bridge::LifecycleTemplateStore::kSchemaVersion);
    static constexpr size_t kMaxBytesPerOrigin = bridge::LifecycleTemplateStore::kMaxBytesPerOrigin; // 128 KiB
    static constexpr size_t kMaxCachedOrigins = bridge::LifecycleTemplateStore::kMaxCachedOrigins;   // 32 origins

    explicit FyreLifecycleTemplateStore(
        std::filesystem::path cacheDir = {},
        FyreDiagnostics* diag = nullptr);

    [[nodiscard]] static std::string normalizeOrigin(std::string_view url);
    [[nodiscard]] static std::string kindToKey(bridge::LifecycleKind kind) noexcept;
    [[nodiscard]] static std::optional<bridge::LifecycleKind> kindFromKey(std::string_view key) noexcept;
    [[nodiscard]] static std::string presentationToString(bridge::LifecyclePresentation pres) noexcept;
    [[nodiscard]] static bridge::LifecyclePresentation presentationFromString(std::string_view raw) noexcept;
    [[nodiscard]] static std::string resolveContextText(
        std::string_view contextAttr,
        std::string_view fallbackText,
        const LifecycleContextValues& values);

    void setCacheDirectory(std::filesystem::path dir);
    [[nodiscard]] std::filesystem::path cacheDirectory() const;

    // Tier 1 + Tier 2: Extract lifecycle templates from committed remote VML <head> (via crane_vml_parse_ex).
    // Non-Destructive Merge Rule: if the document omits lifecycle templates, existing Tier-2 cache is preserved.
    void ingestRemoteVml(std::string_view url, std::string_view rawVml);
    void ingestParsedTemplates(
        std::string_view url,
        const std::vector<bridge::VmlLifecycleTemplate>& templates);

    // Tier 3: Register app-bundled VML containing <head> lifecycle templates.
    bool registerBundledVml(std::string_view rawVml);
    void clearBundledTemplates();

    // Resolve (kind, origin) strictly across Tier 1 -> Tier 2 -> Tier 3 -> Tier 4.
    [[nodiscard]] ResolvedLifecycleTemplate resolve(
        bridge::LifecycleKind kind,
        std::string_view urlOrOrigin) const;

    // Clear Tier 1 live session templates (leaves Tier 2 disk cache & Tier 3 bundled intact).
    void clearLiveTemplates(std::string_view urlOrOrigin = {});
    void flushToDisk();
    [[nodiscard]] uint64_t version() const noexcept { return m_version.load(std::memory_order_acquire); }

    // Computes deterministic SHA-256 JSON cache filename for canonical origin.
    [[nodiscard]] std::filesystem::path diskPathForOrigin(std::string_view origin) const;
    [[nodiscard]] size_t cachedOriginCount() const;

private:
    mutable bridge::LifecycleTemplateStore m_store;
    std::atomic<uint64_t> m_version{1};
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
