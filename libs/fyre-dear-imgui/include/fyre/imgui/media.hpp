#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/imgui/capabilities.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ImFont;

namespace fyre::imgui {

// ============================================================================
// Remote Web Fonts (`FyreFontRegistry` — SPEC.md §10.1)
// ============================================================================

struct RegisteredFontFace {
    std::string family;
    std::string sourceUrl;
    uint16_t weight = 400;
    bridge::FontStyle style = bridge::FontStyle::Normal;
    bridge::FontDisplay display = bridge::FontDisplay::Swap;
    std::vector<uint8_t> sfntBytes;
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

    // Register a font face from raw bytes (validates <= 16 MiB, rejects WOFF/WOFF2 -> FYRE-FONT-002,
    // validates SFNT magic -> FYRE-FONT-001, optionally registers into active ImFontAtlas).
    FontLoadOutcome registerFontBytes(
        const bridge::FontFacePayload& payload,
        std::span<const uint8_t> bytes,
        float basePixelSize = 16.0f);

    // Register a font face via pluggable FyreFontResourceFetcher or local file path.
    FontLoadOutcome loadFontFace(const bridge::FontFacePayload& payload, float basePixelSize = 16.0f);

    // CSS Fonts Level 4 matching (case-insensitive family, weight distance, slant fallback).
    [[nodiscard]] std::optional<RegisteredFontFace> matchFont(
        std::string_view family,
        uint16_t weight = 400,
        bridge::FontStyle style = bridge::FontStyle::Normal) const;

    [[nodiscard]] size_t registeredCount() const;
    void clear();

    [[nodiscard]] static bool isWoffOrWoff2(std::span<const uint8_t> bytes) noexcept;
    [[nodiscard]] static bool isValidSfnt(std::span<const uint8_t> bytes) noexcept;

private:
    mutable std::mutex m_mutex;
    FyreDiagnostics* m_diag = nullptr;
    std::filesystem::path m_diskCacheDir;
    std::shared_ptr<FyreFontResourceFetcher> m_fetcher;
    std::vector<RegisteredFontFace> m_faces;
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

    void setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher);
    void setMaxPixelDimension(int maxDim);

    // Loads from LRU cache, procedural fyre:// URIs, local PNG files, data:image/png;base64,..., or fetcher.
    [[nodiscard]] ImageLoadResult load(std::string_view rawUrl, std::string_view nodeSummary = {});

    // Register an already-decoded RGBA image under a key (e.g. bundled Fyre logo).
    void putDecoded(std::string url, DecodedImage image);

    // Real PNG decoder (ZLIB-backed, supports 8-bit RGB, RGBA, Grayscale, Grayscale+Alpha, Palette).
    [[nodiscard]] static std::optional<DecodedImage> decodePng(
        std::span<const uint8_t> pngBytes,
        int maxDimension = kDefaultMaxPixelDimension);

    // Downsample RGBA32 image cleanly if width or height exceeds maxDimension.
    [[nodiscard]] static DecodedImage downsampleIfNeeded(DecodedImage img, int maxDimension);

    void clearCache();
    [[nodiscard]] size_t cacheSize() const;

private:
    std::optional<DecodedImage> generateProcedural(std::string_view uri) const;

    mutable std::mutex m_mutex;
    FyreDiagnostics* m_diag = nullptr;
    std::shared_ptr<FyreImageResourceFetcher> m_fetcher;
    size_t m_lruCapacity = kDefaultLruCapacity;
    int m_maxPixelDimension = kDefaultMaxPixelDimension;

    using LruList = std::list<std::pair<std::string, std::shared_ptr<DecodedImage>>>;
    LruList m_lru;
    std::unordered_map<std::string, LruList::iterator> m_cache;
    std::unordered_map<std::string, std::string> m_failed;
};

} // namespace fyre::imgui
