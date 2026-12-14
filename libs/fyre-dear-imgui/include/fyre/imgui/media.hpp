#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/imgui/capabilities.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ImFont;

namespace fyre::imgui {

// ============================================================================
// Remote Web Fonts & UI Typography (`FyreFontRegistry` — SPEC.md §10.1)
// ============================================================================

struct UiFontSet {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* italic = nullptr;
    ImFont* boldItalic = nullptr;
    ImFont* monospace = nullptr;
    float basePixelSize = 16.0f;
};

// Lightweight font handle/metadata returned by matchFont() (never deep-copies SFNT bytes).
struct RegisteredFontFace {
    uint64_t handleId = 0;
    std::string family;
    std::string sourceUrl;
    uint16_t weight = 400;
    bridge::FontStyle style = bridge::FontStyle::Normal;
    bridge::FontDisplay display = bridge::FontDisplay::Swap;
    size_t byteSize = 0;
    ImFont* imguiFont = nullptr;
    bool loaded = false;
};

enum class FontLoadOutcome : uint8_t {
    Loaded = 0,
    RejectedWoff = 1,   // FYRE-FONT-002
    RejectedInvalid = 2 // FYRE-FONT-001
};

class FyreFontRegistry {
public:
    static constexpr size_t kMaxFontBytes = 16u * 1024u * 1024u; // 16 MiB cap (SPEC.md §10.1)

    explicit FyreFontRegistry(
        FyreDiagnostics* diag = nullptr,
        std::filesystem::path diskCacheDir = {});

    void setFetcher(std::shared_ptr<FyreFontResourceFetcher> fetcher);
    void setDiskCacheDirectory(std::filesystem::path dir);
    // Optional strictly sandboxed root for app-bundled relative font assets (no '..' escape).
    void setBundledAssetRoot(std::filesystem::path rootDir);

    // Load crisp default proportional sans-serif (Regular/Bold/Italic/BoldItalic) + Monospace TTF fonts
    // into the active Dear ImGui ImFontAtlas. MUST be called before ImGui::NewFrame() (while atlas unlocked).
    bool loadDefaultUiFonts(float basePixelSize = 16.0f);
    void resetUiFonts() noexcept;
    [[nodiscard]] UiFontSet uiFonts() const noexcept;

    // Register a font face from raw bytes (validates <= 16 MiB, rejects WOFF/WOFF2 -> FYRE-FONT-002,
    // validates SFNT magic -> FYRE-FONT-001, and queues ImFontAtlas upload safely for pre-NewFrame flush).
    FontLoadOutcome registerFontBytes(
        const bridge::FontFacePayload& payload,
        std::span<const uint8_t> bytes,
        float basePixelSize = 16.0f);

    // Register a font face from FontFacePayload::fontBytes, data:font/* URL, disk cache, or pluggable fetcher.
    // NEVER reads arbitrary local filesystem paths!
    FontLoadOutcome loadFontFace(const bridge::FontFacePayload& payload, float basePixelSize = 16.0f);

    // Flush queued SFNT uploads into the active ImFontAtlas using IM_ALLOC-owned buffers
    // (FontDataOwnedByAtlas = true). Safe no-op if no ImGui context is active or io.Fonts->Locked is true.
    size_t flushPendingImGuiFonts();
    [[nodiscard]] size_t pendingUploadCount() const;

    // CSS Fonts Level 4 matching (case-insensitive family, weight distance, slant fallback).
    // Returns lightweight metadata/handle only (never copies raw SFNT bytes).
    [[nodiscard]] std::optional<RegisteredFontFace> matchFont(
        std::string_view family,
        uint16_t weight = 400,
        bridge::FontStyle style = bridge::FontStyle::Normal) const;

    [[nodiscard]] size_t registeredCount() const;
    void clear();

    [[nodiscard]] static bool isWoffOrWoff2(std::span<const uint8_t> bytes) noexcept;
    [[nodiscard]] static bool isValidSfnt(std::span<const uint8_t> bytes) noexcept;
    [[nodiscard]] static std::string_view safeExtensionForSfnt(std::span<const uint8_t> bytes) noexcept;

private:
    struct PendingFontUpload {
        uint64_t handleId = 0;
        std::vector<uint8_t> sfntBytes;
        float basePixelSize = 16.0f;
    };

    mutable std::mutex m_mutex;
    FyreDiagnostics* m_diag = nullptr;
    std::filesystem::path m_diskCacheDir;
    std::filesystem::path m_bundledAssetRoot;
    std::shared_ptr<FyreFontResourceFetcher> m_fetcher;
    uint64_t m_nextHandleId = 1;
    std::vector<RegisteredFontFace> m_faces;
    std::vector<PendingFontUpload> m_pendingUploads;
    UiFontSet m_uiFonts;
};

// ============================================================================
// Asynchronous & Procedural Media (`FyreImageLoader` — SPEC.md §10.2)
// ============================================================================

struct DecodedImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgbaPixels; // width * height * 4
    // Atomic GPU texture handle — uploaded and destroyed strictly on the GL/main thread.
    std::atomic<uint64_t> gpuTextureId{0};

    DecodedImage() = default;
    DecodedImage(const DecodedImage& other)
        : width(other.width)
        , height(other.height)
        , rgbaPixels(other.rgbaPixels)
        , gpuTextureId(0) {}
    DecodedImage& operator=(const DecodedImage& other) {
        if (this != &other) {
            width = other.width;
            height = other.height;
            rgbaPixels = other.rgbaPixels;
            gpuTextureId.store(0, std::memory_order_release);
        }
        return *this;
    }
    DecodedImage(DecodedImage&& other) noexcept
        : width(other.width)
        , height(other.height)
        , rgbaPixels(std::move(other.rgbaPixels))
        , gpuTextureId(other.gpuTextureId.exchange(0, std::memory_order_acq_rel)) {
        other.width = 0;
        other.height = 0;
    }
    DecodedImage& operator=(DecodedImage&& other) noexcept {
        if (this != &other) {
            width = other.width;
            height = other.height;
            rgbaPixels = std::move(other.rgbaPixels);
            gpuTextureId.store(other.gpuTextureId.exchange(0, std::memory_order_acq_rel), std::memory_order_release);
            other.width = 0;
            other.height = 0;
        }
        return *this;
    }

    [[nodiscard]] uint64_t loadGpuTextureId() const noexcept {
        return gpuTextureId.load(std::memory_order_acquire);
    }
    void storeGpuTextureId(uint64_t id) noexcept {
        gpuTextureId.store(id, std::memory_order_release);
    }
    [[nodiscard]] uint64_t exchangeGpuTextureId(uint64_t id) noexcept {
        return gpuTextureId.exchange(id, std::memory_order_acq_rel);
    }

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0
            && rgbaPixels.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    }
};

using TextureDestroyFn = std::function<void(uint64_t gpuTextureId)>;

enum class AsyncImagePhase : uint8_t {
    Empty = 0,
    Success = 1,
    Failure = 2,
};

struct ImageLoadResult {
    AsyncImagePhase phase = AsyncImagePhase::Empty;
    std::shared_ptr<DecodedImage> image;
    std::string errorMessage;
};

class FyreImageLoader {
public:
    static constexpr size_t kDefaultLruCapacity = 64;
    static constexpr int kDefaultMaxPixelDimension = 4096;
    static constexpr size_t kMaxEncodedImageBytes = 32u * 1024u * 1024u;
    static constexpr size_t kDecodeWorkerThreads = 3;
    static constexpr size_t kMaxQueuedDecodeJobs = 256;

    explicit FyreImageLoader(
        FyreDiagnostics* diag = nullptr,
        size_t lruCapacity = kDefaultLruCapacity,
        int maxPixelDimension = kDefaultMaxPixelDimension);
    ~FyreImageLoader();

    FyreImageLoader(const FyreImageLoader&) = delete;
    FyreImageLoader& operator=(const FyreImageLoader&) = delete;

    void setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher);
    void setTextureDestroyer(TextureDestroyFn destroyer);
    void setMaxPixelDimension(int maxDim);
    // Optional strictly sandboxed root for app-bundled relative image assets (zero '..' escape).
    void setBundledAssetRoot(std::filesystem::path rootDir);

    // Synchronous load from LRU cache, explicit procedural fyre:// allowlist, data:image/*,
    // fetcher, or sandboxed bundledAssetRoot. NEVER reads arbitrary local filesystem paths!
    [[nodiscard]] ImageLoadResult load(std::string_view rawUrl, std::string_view nodeSummary = {});

    // Non-blocking load for <AsyncImage>: procedural fyre:// and cached entries resolve immediately,
    // while non-procedural fetches/decodes run on the bounded worker thread pool (max 3 workers).
    [[nodiscard]] ImageLoadResult loadAsync(std::string_view rawUrl, std::string_view nodeSummary = {});

    // Register an already-decoded RGBA image under a key.
    void putDecoded(std::string url, DecodedImage image);

    // Drains all GPU texture IDs evicted by worker or main thread strictly on the GL/main thread.
    void flushPendingTextureDestroys();

    // Real PNG decoder (ZLIB-backed, enforces <= 4096x4096 IHDR header cap BEFORE buffer allocation!).
    [[nodiscard]] static std::optional<DecodedImage> decodePng(
        std::span<const uint8_t> pngBytes,
        int maxDimension = kDefaultMaxPixelDimension);

    // Host-side explicit helper for compile-time app icons (NOT reachable from VML <Image src="...">).
    [[nodiscard]] static std::optional<DecodedImage> decodePngFile(
        const std::filesystem::path& path,
        int maxDimension = kDefaultMaxPixelDimension);

    // Generate procedural fyre:// asset directly (aurora, sunset, emerald, brand).
    [[nodiscard]] static std::optional<DecodedImage> generateProcedural(std::string_view uri);

    // Downsample RGBA32 image cleanly if width or height exceeds maxDimension.
    [[nodiscard]] static DecodedImage downsampleIfNeeded(DecodedImage img, int maxDimension);

    void clearCache();
    void waitForPendingLoads();
    [[nodiscard]] size_t cacheSize() const;
    [[nodiscard]] size_t workerThreadCount() const;
    [[nodiscard]] size_t pendingDestroyTextureCount() const;

private:
    struct DecodeJob {
        std::string key;
        std::shared_ptr<FyreImageResourceFetcher> fetcher;
        std::filesystem::path bundledRoot;
        int maxDimension = kDefaultMaxPixelDimension;
    };

    void ensureWorkerPoolStartedLocked();
    void workerLoop();
    void queueEvictedTexturesLocked(const std::vector<std::shared_ptr<DecodedImage>>& evicted);
    std::optional<DecodedImage> fetchAndDecodeNonProcedural(
        const std::string& key,
        const std::shared_ptr<FyreImageResourceFetcher>& fetcherCopy,
        const std::filesystem::path& bundledRootCopy,
        int maxDimension,
        std::string& outError) const;

    mutable std::mutex m_mutex;
    std::condition_variable m_jobCv;
    std::condition_variable m_idleCv;
    FyreDiagnostics* m_diag = nullptr;
    std::shared_ptr<FyreImageResourceFetcher> m_fetcher;
    std::filesystem::path m_bundledAssetRoot;
    TextureDestroyFn m_textureDestroyer;
    size_t m_lruCapacity = kDefaultLruCapacity;
    int m_maxPixelDimension = kDefaultMaxPixelDimension;
    std::atomic<bool> m_shuttingDown{false};

    using LruList = std::list<std::pair<std::string, std::shared_ptr<DecodedImage>>>;
    LruList m_lru;
    std::unordered_map<std::string, LruList::iterator> m_cache;
    std::unordered_map<std::string, std::string> m_failed;
    std::unordered_set<std::string> m_inFlight;
    std::deque<DecodeJob> m_jobQueue;
    std::vector<std::thread> m_workers;
    size_t m_activeWorkers = 0;
    std::vector<uint64_t> m_pendingDestroyTextureIds;
};

} // namespace fyre::imgui
