#include "fyre/imgui/lifecycle.hpp"

#include "fyre/bridge/bridge.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "fyre/imgui/sha256.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>

namespace fyre::imgui {

namespace {

uint64_t unixEpochMs() {
    const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    return static_cast<uint64_t>(now.time_since_epoch().count());
}

std::string readFileString(const std::filesystem::path& path, bool& ok) {
    ok = false;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    ok = ifs.good() || ifs.eof();
    return oss.str();
}

} // namespace

FyreLifecycleTemplateStore::FyreLifecycleTemplateStore(
    std::filesystem::path cacheDir,
    FyreDiagnostics* diag)
    : m_cacheDir(std::move(cacheDir))
    , m_diag(diag) {}

std::string FyreLifecycleTemplateStore::normalizeOrigin(std::string_view url) {
    const std::string_view trimmed = SafeAttributes::trimAscii(url);
    const size_t sep = trimmed.find("://");
    if (sep == std::string_view::npos) {
        return "local://default";
    }
    const std::string scheme = SafeAttributes::toLowerAscii(trimmed.substr(0, sep));
    const std::string_view after = trimmed.substr(sep + 3);
    const size_t pathPos = after.find_first_of("/?#");
    std::string authority = SafeAttributes::toLowerAscii(
        pathPos == std::string_view::npos ? after : after.substr(0, pathPos));
    if (authority.empty()) {
        return scheme + "://default";
    }
    return scheme + "://" + authority;
}

std::string FyreLifecycleTemplateStore::kindToKey(bridge::LifecycleKind kind) noexcept {
    switch (kind) {
    case bridge::LifecycleKind::Launch: return "launch";
    case bridge::LifecycleKind::Connecting: return "connecting";
    case bridge::LifecycleKind::Disconnected: return "disconnected";
    case bridge::LifecycleKind::Error: return "error";
    }
    return "error";
}

std::optional<bridge::LifecycleKind> FyreLifecycleTemplateStore::kindFromKey(std::string_view key) noexcept {
    if (key == "launch") return bridge::LifecycleKind::Launch;
    if (key == "connecting") return bridge::LifecycleKind::Connecting;
    if (key == "disconnected") return bridge::LifecycleKind::Disconnected;
    if (key == "error") return bridge::LifecycleKind::Error;
    return std::nullopt;
}

std::string FyreLifecycleTemplateStore::presentationToString(bridge::LifecyclePresentation pres) noexcept {
    switch (pres) {
    case bridge::LifecyclePresentation::Automatic: return "automatic";
    case bridge::LifecyclePresentation::Overlay: return "overlay";
    case bridge::LifecyclePresentation::Replace: return "replace";
    }
    return "automatic";
}

bridge::LifecyclePresentation FyreLifecycleTemplateStore::presentationFromString(std::string_view raw) noexcept {
    const std::string lower = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(raw));
    if (lower == "overlay") return bridge::LifecyclePresentation::Overlay;
    if (lower == "replace") return bridge::LifecyclePresentation::Replace;
    return bridge::LifecyclePresentation::Automatic;
}

void FyreLifecycleTemplateStore::setCacheDirectory(std::filesystem::path dir) {
    std::lock_guard lock(m_mutex);
    m_cacheDir = std::move(dir);
    m_tier2Cache.clear();
    m_version.fetch_add(1, std::memory_order_release);
}

std::filesystem::path FyreLifecycleTemplateStore::diskPathForOrigin(std::string_view origin) const {
    const std::string normalized = normalizeOrigin(origin);
    return m_cacheDir / (sha256Hex(normalized) + ".json");
}

void FyreLifecycleTemplateStore::ingestRemoteVml(std::string_view url, std::string_view rawVml) {
    bridge::NodeId nextId = 1;
    const auto env = bridge::parseVmlEnvelope(rawVml, nextId, nullptr);
    if (!env.has_value() || env->lifecycleTemplates.empty()) {
        // Non-Destructive Merge Rule (SPEC.md §9.3): NEVER wipe existing Tier-2 cache when omitted!
        return;
    }
    ingestParsedTemplates(url, env->lifecycleTemplates);
}

void FyreLifecycleTemplateStore::ingestParsedTemplates(
    std::string_view url,
    const std::vector<bridge::VmlLifecycleTemplate>& templates) {
    if (templates.empty()) {
        return;
    }
    const std::string origin = normalizeOrigin(url);

    std::lock_guard lock(m_mutex);
    OriginTemplateMap merged;
    if (const auto diskOpt = loadOriginFromDisk(origin); diskOpt.has_value()) {
        merged = *diskOpt;
    }
    auto& live = m_tier1Live[origin];

    for (const auto& tmpl : templates) {
        const auto serialized = bridge::serializeVml(tmpl.node);
        StoredTemplate st;
        st.presentation = tmpl.presentation;
        st.vmlMarkup = serialized.value_or("");
        st.parsedNode = tmpl.node;

        const uint8_t key = static_cast<uint8_t>(tmpl.kind);
        live.insert_or_assign(key, st);
        merged.insert_or_assign(key, std::move(st));
    }

    if (!m_cacheDir.empty()) {
        if (persistOriginToDiskLocked(origin, merged)) {
            const auto path = m_cacheDir / (sha256Hex(origin) + ".json");
            std::error_code ec;
            const auto sz = std::filesystem::file_size(path, ec);
            const auto mt = std::filesystem::last_write_time(path, ec);
            if (!ec) {
                m_tier2Cache.insert_or_assign(origin, CachedDiskOrigin{mt, sz, merged});
            } else {
                m_tier2Cache.erase(origin);
            }
        }
    }
    m_version.fetch_add(1, std::memory_order_release);
}

bool FyreLifecycleTemplateStore::registerBundledVml(std::string_view rawVml) {
    bridge::NodeId nextId = 1;
    const auto env = bridge::parseVmlEnvelope(rawVml, nextId, nullptr);
    if (!env.has_value()) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    for (const auto& tmpl : env->lifecycleTemplates) {
        StoredTemplate st;
        st.presentation = tmpl.presentation;
        st.vmlMarkup = bridge::serializeVml(tmpl.node).value_or("");
        st.parsedNode = tmpl.node;
        m_tier3Bundled.insert_or_assign(static_cast<uint8_t>(tmpl.kind), std::move(st));
    }
    m_version.fetch_add(1, std::memory_order_release);
    return true;
}

bool FyreLifecycleTemplateStore::persistOriginToDiskLocked(
    const std::string& origin,
    const OriginTemplateMap& map) const {
    if (m_cacheDir.empty()) {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(m_cacheDir, ec);
    if (ec) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                diag_code::kLifecycleCache,
                "Failed to create lifecycle cache directory: " + ec.message());
        }
        return false;
    }

    JsonValue::Object root;
    root["schemaVersion"] = kSchemaVersion;
    root["origin"] = origin;
    root["updatedAt"] = static_cast<double>(unixEpochMs());

    JsonValue::Object tmpls;
    for (const auto& [k, st] : map) {
        JsonValue::Object entry;
        entry["presentation"] = presentationToString(st.presentation);
        entry["vml"] = st.vmlMarkup;
        tmpls[kindToKey(static_cast<bridge::LifecycleKind>(k))] = std::move(entry);
    }
    root["templates"] = std::move(tmpls);

    const auto encoded = serializeJson(JsonValue{std::move(root)});
    if (!encoded.has_value() || encoded->size() > kMaxBytesPerOrigin) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                diag_code::kLifecycleCache,
                "Tier-2 lifecycle cache for '" + origin + "' exceeded 128 KiB cap; not written");
        }
        return false;
    }

    const auto finalPath = m_cacheDir / (sha256Hex(origin) + ".json");
    const auto tmpPath = finalPath.string() + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            if (m_diag != nullptr) {
                m_diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Network,
                    diag_code::kLifecycleCache,
                    "Failed to open lifecycle cache file for writing");
            }
            return false;
        }
        ofs.write(encoded->data(), static_cast<std::streamsize>(encoded->size()));
        if (!ofs.good()) {
            return false;
        }
    }
    std::filesystem::rename(tmpPath, finalPath, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    evictDiskOriginsIfNeededLocked();
    return true;
}

void FyreLifecycleTemplateStore::evictDiskOriginsIfNeededLocked() const {
    if (m_cacheDir.empty()) {
        return;
    }
    std::error_code ec;
    struct CacheFile {
        std::filesystem::path path;
        uint64_t updatedAt = 0;
        std::filesystem::file_time_type mtime{};
    };
    std::vector<CacheFile> files;
    for (const auto& entry : std::filesystem::directory_iterator(m_cacheDir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") {
            continue;
        }
        CacheFile cf;
        cf.path = entry.path();
        cf.mtime = entry.last_write_time(ec);
        bool ok = false;
        const std::string body = readFileString(cf.path, ok);
        if (ok && body.size() <= kMaxBytesPerOrigin) {
            if (const auto parsed = parseJson(body); parsed.has_value()) {
                if (const auto* ts = parsed->field("updatedAt"); ts != nullptr && ts->asNumber().has_value()) {
                    cf.updatedAt = static_cast<uint64_t>(*ts->asNumber());
                }
            }
        }
        files.push_back(std::move(cf));
    }

    if (files.size() <= kMaxCachedOrigins) {
        return;
    }

    // Sort oldest first and evict least-recently-used origins down to <= 32
    std::sort(files.begin(), files.end(), [](const CacheFile& a, const CacheFile& b) {
        if (a.updatedAt != b.updatedAt) {
            return a.updatedAt < b.updatedAt;
        }
        return a.mtime < b.mtime;
    });
    const size_t excess = files.size() - kMaxCachedOrigins;
    for (size_t i = 0; i < excess; ++i) {
        std::filesystem::remove(files[i].path, ec);
    }
}

std::optional<FyreLifecycleTemplateStore::OriginTemplateMap>
FyreLifecycleTemplateStore::loadOriginFromDisk(const std::string& origin) const {
    if (m_cacheDir.empty()) {
        return std::nullopt;
    }
    const auto path = m_cacheDir / (sha256Hex(origin) + ".json");
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        m_tier2Cache.erase(origin);
        return std::nullopt;
    }

    auto discardCorrupt = [&](std::string_view reason) -> std::optional<OriginTemplateMap> {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                diag_code::kLifecycleCache,
                "Discarded corrupt Tier-2 lifecycle cache for '" + origin + "': " + std::string(reason));
        }
        m_tier2Cache.erase(origin);
        std::filesystem::remove(path, ec);
        return std::nullopt;
    };

    const auto fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize > kMaxBytesPerOrigin) {
        return discardCorrupt("exceeded 128 KiB limit");
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (!ec) {
        if (const auto cit = m_tier2Cache.find(origin);
            cit != m_tier2Cache.end() && cit->second.fileSize == fileSize && cit->second.mtime == mtime) {
            return cit->second.templates;
        }
    }

    bool ok = false;
    const std::string body = readFileString(path, ok);
    if (!ok) {
        return discardCorrupt("I/O read error");
    }

    const auto parsed = parseJson(body);
    if (!parsed.has_value() || !parsed->isObject()) {
        return discardCorrupt("invalid JSON");
    }
    const auto* ver = parsed->field("schemaVersion");
    if (ver == nullptr || !ver->asNumber().has_value() || static_cast<int>(*ver->asNumber()) != kSchemaVersion) {
        return discardCorrupt("schemaVersion mismatch");
    }
    const auto* tmplsVal = parsed->field("templates");
    if (tmplsVal == nullptr || tmplsVal->asObject() == nullptr) {
        return discardCorrupt("missing templates map");
    }

    OriginTemplateMap out;
    for (const auto& [k, v] : *tmplsVal->asObject()) {
        const auto kind = kindFromKey(k);
        if (!kind.has_value() || !v.isObject()) {
            continue;
        }
        const auto* vmlVal = v.field("vml");
        if (vmlVal == nullptr || vmlVal->asString() == nullptr) {
            continue;
        }
        StoredTemplate st;
        if (const auto* presVal = v.field("presentation"); presVal != nullptr && presVal->asString() != nullptr) {
            st.presentation = presentationFromString(*presVal->asString());
        }
        st.vmlMarkup = *vmlVal->asString();
        bridge::NodeId nextId = 1;
        st.parsedNode = bridge::parseVmlRaw(st.vmlMarkup, nextId, nullptr);
        if (st.parsedNode.has_value()) {
            out.insert_or_assign(static_cast<uint8_t>(*kind), std::move(st));
        }
    }
    if (!ec) {
        m_tier2Cache.insert_or_assign(origin, CachedDiskOrigin{mtime, fileSize, out});
    }
    return out;
}

ResolvedLifecycleTemplate FyreLifecycleTemplateStore::resolve(
    bridge::LifecycleKind kind,
    std::string_view urlOrOrigin) const {
    const std::string origin = normalizeOrigin(urlOrOrigin);
    const uint8_t key = static_cast<uint8_t>(kind);

    std::lock_guard lock(m_mutex);

    // Tier 1: Live remote <head>
    if (const auto oIt = m_tier1Live.find(origin); oIt != m_tier1Live.end()) {
        if (const auto tIt = oIt->second.find(key); tIt != oIt->second.end()) {
            return ResolvedLifecycleTemplate{
                kind,
                tIt->second.presentation,
                LifecycleTier::LiveRemoteHead,
                tIt->second.vmlMarkup,
                tIt->second.parsedNode,
            };
        }
    }

    // Tier 2: Persisted per-origin SHA-256 disk JSON cache
    if (const auto diskMap = loadOriginFromDisk(origin); diskMap.has_value()) {
        if (const auto tIt = diskMap->find(key); tIt != diskMap->end()) {
            return ResolvedLifecycleTemplate{
                kind,
                tIt->second.presentation,
                LifecycleTier::PersistedRemoteHead,
                tIt->second.vmlMarkup,
                tIt->second.parsedNode,
            };
        }
    }

    // Tier 3: App-bundled VML
    if (const auto tIt = m_tier3Bundled.find(key); tIt != m_tier3Bundled.end()) {
        return ResolvedLifecycleTemplate{
            kind,
            tIt->second.presentation,
            LifecycleTier::Bundled,
            tIt->second.vmlMarkup,
            tIt->second.parsedNode,
        };
    }

    // Tier 4: Built-in native Dear ImGui fallback
    return ResolvedLifecycleTemplate{
        kind,
        bridge::LifecyclePresentation::Automatic,
        LifecycleTier::BuiltIn,
        {},
        std::nullopt,
    };
}

void FyreLifecycleTemplateStore::clearLiveTemplates() {
    std::lock_guard lock(m_mutex);
    m_tier1Live.clear();
    m_version.fetch_add(1, std::memory_order_release);
}

void FyreLifecycleTemplateStore::flushToDisk() {
    std::lock_guard lock(m_mutex);
    if (m_cacheDir.empty()) {
        return;
    }
    for (const auto& [origin, map] : m_tier1Live) {
        if (!map.empty()) {
            (void)persistOriginToDiskLocked(origin, map);
        }
    }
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
