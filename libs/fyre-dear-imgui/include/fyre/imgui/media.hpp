#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/imgui/capabilities.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

    // Register a font face via pluggable FyreFontResourceFetcher or local file path.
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

private:
    struct PendingFontUpload {
        uint64_t handleId = 0;
        std::vector<uint8_t> sfntBytes;
        float basePixelSize = 16.0f;
    };

    mutable std::mutex m_mutex;
    FyreDiagnostics* m_diag = nullptr;
    std::filesystem::path m_diskCacheDir;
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
    uint64_t gpuTextureId = 0;       // Assigned lazily by active backend (software or OpenGL3)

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

    // Synchronous load from LRU cache, procedural fyre:// URIs, local PNG files, data:image/png;base64,..., or fetcher.
    [[nodiscard]] ImageLoadResult load(std::string_view rawUrl, std::string_view nodeSummary = {});

    // Non-blocking load for <AsyncImage>: procedural fyre:// and cached entries resolve immediately,
    // while non-procedural fetches/decodes run on a background worker and return AsyncImagePhase::Empty until ready.
    [[nodiscard]] ImageLoadResult loadAsync(std::string_view rawUrl, std::string_view nodeSummary = {});

    // Register an already-decoded RGBA image under a key.
    void putDecoded(std::string url, DecodedImage image);

    // Real PNG decoder (ZLIB-backed, supports 8-bit RGB, RGBA, Grayscale, Grayscale+Alpha, Palette).
    [[nodiscard]] static std::optional<DecodedImage> decodePng(
        std::span<const uint8_t> pngBytes,
        int maxDimension = kDefaultMaxPixelDimension);

    // Decode a local PNG file directly without polluting the LRU cache (e.g. window/brand icons).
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

private:
    void notifyDestroyed(std::vector<std::shared_ptr<DecodedImage>>& evicted);
    void pruneFinishedTasksLocked();
    std::optional<DecodedImage> fetchAndDecodeNonProcedural(
        const std::string& key,
        const std::shared_ptr<FyreImageResourceFetcher>& fetcherCopy,
        int maxDimension,
        std::string& outError) const;

    mutable std::mutex m_mutex;
    FyreDiagnostics* m_diag = nullptr;
    std::shared_ptr<FyreImageResourceFetcher> m_fetcher;
    TextureDestroyFn m_textureDestroyer;
    size_t m_lruCapacity = kDefaultLruCapacity;
    int m_maxPixelDimension = kDefaultMaxPixelDimension;
    std::atomic<bool> m_shuttingDown{false};

    using LruList = std::list<std::pair<std::string, std::shared_ptr<DecodedImage>>>;
    LruList m_lru;
    std::unordered_map<std::string, LruList::iterator> m_cache;
    std::unordered_map<std::string, std::string> m_failed;
    std::unordered_set<std::string> m_inFlight;
    std::vector<std::future<void>> m_pendingTasks;
};

} // namespace fyre::imgui
