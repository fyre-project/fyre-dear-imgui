#include "fyre/imgui/media.hpp"

#include "fyre/imgui/safe_attributes.hpp"
#include "fyre/imgui/sha256.hpp"
#include "imgui.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>

namespace fyre::imgui {

namespace {

std::vector<uint8_t> decodeBase64(std::string_view input) {
    static constexpr int8_t kTable[128] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
    };
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (c == '=') break;
        if (c >= 128) continue;
        const int8_t d = kTable[c];
        if (d == -1) continue;
        val = (val << 6u) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> static_cast<unsigned>(valb)) & 0xFFu));
            valb -= 8;
        }
    }
    return out;
}

uint32_t readBe32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24u)
        | (static_cast<uint32_t>(p[1]) << 16u)
        | (static_cast<uint32_t>(p[2]) << 8u)
        | static_cast<uint32_t>(p[3]);
}

uint8_t paethPredictor(int a, int b, int c) noexcept {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
    if (pb <= pc) return static_cast<uint8_t>(b);
    return static_cast<uint8_t>(c);
}

} // namespace

// ============================================================================
// FyreFontRegistry
// ============================================================================

FyreFontRegistry::FyreFontRegistry(FyreDiagnostics* diag, std::filesystem::path diskCacheDir)
    : m_diag(diag)
    , m_diskCacheDir(std::move(diskCacheDir)) {}

void FyreFontRegistry::setFetcher(std::shared_ptr<FyreFontResourceFetcher> fetcher) {
    std::lock_guard lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

void FyreFontRegistry::setDiskCacheDirectory(std::filesystem::path dir) {
    std::lock_guard lock(m_mutex);
    m_diskCacheDir = std::move(dir);
}

bool FyreFontRegistry::isWoffOrWoff2(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() < 4) {
        return false;
    }
    const bool woff = bytes[0] == 'w' && bytes[1] == 'O' && bytes[2] == 'F' && bytes[3] == 'F';
    const bool woff2 = bytes[0] == 'w' && bytes[1] == 'O' && bytes[2] == 'F' && bytes[3] == '2';
    return woff || woff2;
}

bool FyreFontRegistry::isValidSfnt(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() < 12) {
        return false;
    }
    const bool ttf = (bytes[0] == 0x00 && bytes[1] == 0x01 && bytes[2] == 0x00 && bytes[3] == 0x00);
    const bool otf = (bytes[0] == 'O' && bytes[1] == 'T' && bytes[2] == 'T' && bytes[3] == 'O');
    const bool appleTrue = (bytes[0] == 't' && bytes[1] == 'r' && bytes[2] == 'u' && bytes[3] == 'e');
    const bool ttc = (bytes[0] == 't' && bytes[1] == 't' && bytes[2] == 'c' && bytes[3] == 'f');
    return ttf || otf || appleTrue || ttc;
}

FontLoadOutcome FyreFontRegistry::registerFontBytes(
    const bridge::FontFacePayload& payload,
    std::span<const uint8_t> bytes,
    float basePixelSize) {
    if (payload.family.empty()) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "FontFace missing required family name");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    if (bytes.empty() || bytes.size() > kMaxFontBytes) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "Font '" + payload.family + "' is empty or exceeded 16 MiB cap");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    if (isWoffOrWoff2(bytes)) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontUnsupportedWoff,
                "Font '" + payload.family + "' uses un-decoded WOFF/WOFF2 container; serve SFNT (.ttf/.otf)",
                std::nullopt,
                "Decode WOFF/WOFF2 in Crane or serve raw TTF/OTF bytes");
        }
        return FontLoadOutcome::RejectedWoff;
    }

    if (!isValidSfnt(bytes)) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "Font '" + payload.family + "' has corrupt or unrecognized SFNT header");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    RegisteredFontFace face;
    face.family = payload.family;
    face.sourceUrl = payload.sourceUrl.value_or("");
    face.weight = std::clamp<uint16_t>(payload.weight == 0 ? 400u : payload.weight, 100u, 900u);
    face.style = payload.style;
    face.display = payload.display;
    face.sfntBytes.assign(bytes.begin(), bytes.end());
    face.loaded = true;

    // Optional disk cache persistence
    if (!m_diskCacheDir.empty() && !face.sourceUrl.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(m_diskCacheDir, ec);
        if (!ec) {
            const auto outPath = m_diskCacheDir / (sha256Hex(face.sourceUrl) + ".sfnt");
            std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs.write(
                    reinterpret_cast<const char*>(face.sfntBytes.data()),
                    static_cast<std::streamsize>(face.sfntBytes.size()));
            }
        }
    }

    // Load into active Dear ImGui ImFontAtlas if a context is active and SFNT has full tables
    if (ImGui::GetCurrentContext() != nullptr && bytes.size() >= 64) {
        auto& io = ImGui::GetIO();
        if (io.Fonts != nullptr) {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            face.imguiFont = io.Fonts->AddFontFromMemoryTTF(
                face.sfntBytes.data(),
                static_cast<int>(face.sfntBytes.size()),
                basePixelSize > 0.0f ? basePixelSize : 16.0f,
                &cfg);
        }
    }

    std::lock_guard lock(m_mutex);
    m_faces.push_back(std::move(face));
    return FontLoadOutcome::Loaded;
}

FontLoadOutcome FyreFontRegistry::loadFontFace(const bridge::FontFacePayload& payload, float basePixelSize) {
    if (payload.data.has_value() && !payload.data->empty()) {
        const auto decoded = decodeBase64(*payload.data);
        return registerFontBytes(payload, decoded, basePixelSize);
    }

    if (!payload.sourceUrl.has_value() || payload.sourceUrl->empty()) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "FontFace '" + payload.family + "' has no src URL or inline data");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    const auto sanitized = SafeAttributes::sanitizeUrl(*payload.sourceUrl, true, m_diag, "<FontFace>", "src");
    if (!sanitized.has_value()) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "FontFace '" + payload.family + "' URL rejected");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    // Check disk cache first
    if (!m_diskCacheDir.empty()) {
        const auto cachePath = m_diskCacheDir / (sha256Hex(*sanitized) + ".sfnt");
        std::error_code ec;
        if (std::filesystem::exists(cachePath, ec) && std::filesystem::file_size(cachePath, ec) <= kMaxFontBytes) {
            std::ifstream ifs(cachePath, std::ios::binary);
            if (ifs) {
                std::vector<uint8_t> cached((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                return registerFontBytes(payload, cached, basePixelSize);
            }
        }
    }

    // Pluggable fetcher
    std::shared_ptr<FyreFontResourceFetcher> fetcherCopy;
    {
        std::lock_guard lock(m_mutex);
        fetcherCopy = m_fetcher;
    }
    if (fetcherCopy) {
        if (auto res = fetcherCopy->fetchFontData(*sanitized, kMaxFontBytes); res.has_value()) {
            return registerFontBytes(payload, res->data, basePixelSize);
        }
    }

    // Local filesystem fallback (only for safe relative/existing paths)
    std::error_code ec;
    if (std::filesystem::exists(*sanitized, ec) && std::filesystem::is_regular_file(*sanitized, ec)) {
        const auto sz = std::filesystem::file_size(*sanitized, ec);
        if (!ec && sz <= kMaxFontBytes) {
            std::ifstream ifs(*sanitized, std::ios::binary);
            if (ifs) {
                std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                return registerFontBytes(payload, bytes, basePixelSize);
            }
        }
    }

    if (m_diag != nullptr) {
        m_diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Media,
            diag_code::kFontFailed,
            "Failed to fetch FontFace '" + payload.family + "' from '" + *sanitized + "'");
    }
    return FontLoadOutcome::RejectedInvalid;
}

std::optional<RegisteredFontFace> FyreFontRegistry::matchFont(
    std::string_view family,
    uint16_t weight,
    bridge::FontStyle style) const {
    const std::string targetFamily = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(family));
    if (targetFamily.empty()) {
        return std::nullopt;
    }

    std::lock_guard lock(m_mutex);
    const RegisteredFontFace* best = nullptr;
    int bestScore = std::numeric_limits<int>::max();

    for (const auto& face : m_faces) {
        if (SafeAttributes::toLowerAscii(face.family) != targetFamily) {
            continue;
        }
        // CSS Fonts Level 4 distance: style match prioritized, then weight distance
        int stylePenalty = 0;
        if (face.style != style) {
            if ((style == bridge::FontStyle::Italic && face.style == bridge::FontStyle::Oblique)
                || (style == bridge::FontStyle::Oblique && face.style == bridge::FontStyle::Italic)) {
                stylePenalty = 50;
            } else {
                stylePenalty = 1000;
            }
        }
        const int weightDiff = std::abs(static_cast<int>(face.weight) - static_cast<int>(weight));
        const int score = stylePenalty + weightDiff;
        if (score < bestScore) {
            bestScore = score;
            best = &face;
        }
    }

    if (best == nullptr) {
        return std::nullopt;
    }
    return *best;
}

size_t FyreFontRegistry::registeredCount() const {
    std::lock_guard lock(m_mutex);
    return m_faces.size();
}

void FyreFontRegistry::clear() {
    std::lock_guard lock(m_mutex);
    m_faces.clear();
}

// ============================================================================
// FyreImageLoader
// ============================================================================

FyreImageLoader::FyreImageLoader(FyreDiagnostics* diag, size_t lruCapacity, int maxPixelDimension)
    : m_diag(diag)
    , m_lruCapacity(std::max<size_t>(1, lruCapacity))
    , m_maxPixelDimension(std::max(16, maxPixelDimension)) {}

void FyreImageLoader::setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher) {
    std::lock_guard lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

void FyreImageLoader::setMaxPixelDimension(int maxDim) {
    std::lock_guard lock(m_mutex);
    m_maxPixelDimension = std::max(16, maxDim);
}

void FyreImageLoader::putDecoded(std::string url, DecodedImage image) {
    if (!image.valid()) {
        return;
    }
    std::lock_guard lock(m_mutex);
    image = downsampleIfNeeded(std::move(image), m_maxPixelDimension);
    auto ptr = std::make_shared<DecodedImage>(std::move(image));
    if (const auto it = m_cache.find(url); it != m_cache.end()) {
        m_lru.erase(it->second);
        m_cache.erase(it);
    }
    while (m_lru.size() >= m_lruCapacity) {
        m_cache.erase(m_lru.back().first);
        m_lru.pop_back();
    }
    m_failed.erase(url);
    m_lru.emplace_front(url, std::move(ptr));
    m_cache.emplace(std::move(url), m_lru.begin());
}

DecodedImage FyreImageLoader::downsampleIfNeeded(DecodedImage img, int maxDimension) {
    if (!img.valid() || maxDimension <= 0 || (img.width <= maxDimension && img.height <= maxDimension)) {
        return img;
    }
    const double scale = static_cast<double>(maxDimension) / static_cast<double>(std::max(img.width, img.height));
    const int newW = std::max(1, static_cast<int>(std::lround(img.width * scale)));
    const int newH = std::max(1, static_cast<int>(std::lround(img.height * scale)));
    DecodedImage out;
    out.width = newW;
    out.height = newH;
    out.rgbaPixels.resize(static_cast<size_t>(newW) * static_cast<size_t>(newH) * 4u);

    for (int y = 0; y < newH; ++y) {
        const int srcY = std::min(img.height - 1, (y * img.height) / newH);
        for (int x = 0; x < newW; ++x) {
            const int srcX = std::min(img.width - 1, (x * img.width) / newW);
            const size_t srcIdx = (static_cast<size_t>(srcY) * static_cast<size_t>(img.width) + static_cast<size_t>(srcX)) * 4u;
            const size_t dstIdx = (static_cast<size_t>(y) * static_cast<size_t>(newW) + static_cast<size_t>(x)) * 4u;
            std::memcpy(out.rgbaPixels.data() + dstIdx, img.rgbaPixels.data() + srcIdx, 4u);
        }
    }
    return out;
}

std::optional<DecodedImage> FyreImageLoader::decodePng(std::span<const uint8_t> png, int maxDimension) {
    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (png.size() < 33 || std::memcmp(png.data(), kSig, 8) != 0) {
        return std::nullopt;
    }

    int width = 0;
    int height = 0;
    uint8_t bitDepth = 0;
    uint8_t colorType = 0;
    bool gotIhdr = false;
    std::vector<uint8_t> idat;
    std::vector<uint8_t> palette;
    std::vector<uint8_t> trns;

    size_t pos = 8;
    while (pos + 12 <= png.size()) {
        const uint32_t chunkLen = readBe32(png.data() + pos);
        const char* type = reinterpret_cast<const char*>(png.data() + pos + 4);
        pos += 8;
        if (chunkLen > png.size() - pos - 4) {
            return std::nullopt;
        }
        const uint8_t* data = png.data() + pos;
        pos += chunkLen + 4; // skip CRC

        if (std::memcmp(type, "IHDR", 4) == 0 && chunkLen == 13) {
            const uint32_t w = readBe32(data);
            const uint32_t h = readBe32(data + 4);
            if (w == 0 || h == 0 || w > 16384 || h > 16384) {
                return std::nullopt;
            }
            width = static_cast<int>(w);
            height = static_cast<int>(h);
            bitDepth = data[8];
            colorType = data[9];
            const uint8_t interlace = data[12];
            if (bitDepth != 8 || interlace != 0) {
                return std::nullopt;
            }
            gotIhdr = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            palette.assign(data, data + chunkLen);
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            trns.assign(data, data + chunkLen);
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), data, data + chunkLen);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
    }

    if (!gotIhdr || idat.empty()) {
        return std::nullopt;
    }

    size_t bpp = 0;
    switch (colorType) {
    case 0: bpp = 1; break; // Grayscale
    case 2: bpp = 3; break; // RGB
    case 3: bpp = 1; break; // Indexed
    case 4: bpp = 2; break; // Grayscale + Alpha
    case 6: bpp = 4; break; // RGBA
    default: return std::nullopt;
    }

    const size_t stride = static_cast<size_t>(width) * bpp;
    const size_t rawSize = static_cast<size_t>(height) * (1u + stride);
    if (rawSize > 128u * 1024u * 1024u) {
        return std::nullopt;
    }
    std::vector<uint8_t> raw(rawSize, 0u);
    uLongf destLen = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &destLen, idat.data(), static_cast<uLong>(idat.size())) != Z_OK
        || destLen != raw.size()) {
        return std::nullopt;
    }

    // Reconstruct PNG scanline filters
    std::vector<uint8_t> recon(static_cast<size_t>(height) * stride, 0u);
    for (int y = 0; y < height; ++y) {
        const uint8_t filter = raw[static_cast<size_t>(y) * (1u + stride)];
        const uint8_t* srcRow = raw.data() + static_cast<size_t>(y) * (1u + stride) + 1u;
        uint8_t* dstRow = recon.data() + static_cast<size_t>(y) * stride;
        const uint8_t* prevRow = (y > 0) ? (recon.data() + static_cast<size_t>(y - 1) * stride) : nullptr;

        for (size_t x = 0; x < stride; ++x) {
            const int left = (x >= bpp) ? dstRow[x - bpp] : 0;
            const int up = (prevRow != nullptr) ? prevRow[x] : 0;
            const int upLeft = (prevRow != nullptr && x >= bpp) ? prevRow[x - bpp] : 0;
            uint8_t val = srcRow[x];
            switch (filter) {
            case 0: break;
            case 1: val = static_cast<uint8_t>((val + left) & 0xFF); break;
            case 2: val = static_cast<uint8_t>((val + up) & 0xFF); break;
            case 3: val = static_cast<uint8_t>((val + ((left + up) >> 1)) & 0xFF); break;
            case 4: val = static_cast<uint8_t>((val + paethPredictor(left, up, upLeft)) & 0xFF); break;
            default: return std::nullopt;
            }
            dstRow[x] = val;
        }
    }

    DecodedImage out;
    out.width = width;
    out.height = height;
    out.rgbaPixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);

    for (int y = 0; y < height; ++y) {
        const uint8_t* row = recon.data() + static_cast<size_t>(y) * stride;
        for (int x = 0; x < width; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (colorType == 6) {
                r = row[x * 4 + 0]; g = row[x * 4 + 1]; b = row[x * 4 + 2]; a = row[x * 4 + 3];
            } else if (colorType == 2) {
                r = row[x * 3 + 0]; g = row[x * 3 + 1]; b = row[x * 3 + 2];
            } else if (colorType == 0) {
                r = g = b = row[x];
            } else if (colorType == 4) {
                r = g = b = row[x * 2 + 0]; a = row[x * 2 + 1];
            } else if (colorType == 3) {
                const size_t idx = row[x];
                if (idx * 3 + 2 < palette.size()) {
                    r = palette[idx * 3 + 0];
                    g = palette[idx * 3 + 1];
                    b = palette[idx * 3 + 2];
                }
                if (idx < trns.size()) {
                    a = trns[idx];
                }
            }
            const size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
            out.rgbaPixels[dst + 0] = r;
            out.rgbaPixels[dst + 1] = g;
            out.rgbaPixels[dst + 2] = b;
            out.rgbaPixels[dst + 3] = a;
        }
    }

    return downsampleIfNeeded(std::move(out), maxDimension);
}

std::optional<DecodedImage> FyreImageLoader::generateProcedural(std::string_view uri) const {
    if (uri == "fyre://broken") {
        return std::nullopt;
    }
    const int w = 160;
    const int h = 96;
    DecodedImage img;
    img.width = w;
    img.height = h;
    img.rgbaPixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);

    for (int y = 0; y < h; ++y) {
        const float fy = static_cast<float>(y) / static_cast<float>(h - 1);
        for (int x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) / static_cast<float>(w - 1);
            float r = 0.1f, g = 0.2f, b = 0.4f;
            if (uri == "fyre://aurora") {
                const float wave = 0.5f + 0.5f * std::sin(fx * 6.28318f + fy * 3.14159f);
                r = 0.08f + 0.20f * wave;
                g = 0.55f * (1.0f - fy) + 0.35f * wave;
                b = 0.45f + 0.45f * fy;
            } else if (uri == "fyre://sunset") {
                r = 0.96f - 0.35f * fy;
                g = 0.48f * (1.0f - fy) + 0.14f * fx;
                b = 0.22f + 0.52f * fy;
            } else if (uri == "fyre://emerald") {
                const float dx = fx - 0.5f;
                const float dy = fy - 0.5f;
                const float ring = std::max(0.0f, 1.0f - std::sqrt(dx * dx + dy * dy) * 1.6f);
                r = 0.05f + 0.15f * ring;
                g = 0.42f + 0.48f * ring;
                b = 0.32f + 0.35f * (1.0f - fy);
            } else if (uri == "fyre://brand") {
                // Faceted Glass Planes inspired warm orange/coral/amber gradient
                const float diag = fx * 0.65f + fy * 0.35f;
                r = 0.98f - 0.12f * fy;
                g = 0.34f + 0.38f * diag;
                b = 0.08f + 0.14f * (1.0f - fx);
            } else {
                return std::nullopt;
            }
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            img.rgbaPixels[idx + 0] = static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f));
            img.rgbaPixels[idx + 1] = static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f));
            img.rgbaPixels[idx + 2] = static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f));
            img.rgbaPixels[idx + 3] = 255u;
        }
    }
    return img;
}

ImageLoadResult FyreImageLoader::load(std::string_view rawUrl, std::string_view nodeSummary) {
    const auto sanitized = SafeAttributes::sanitizeUrl(rawUrl, true, m_diag, nodeSummary, "src");
    if (!sanitized.has_value()) {
        return {AsyncImagePhase::Failure, nullptr, "Unsafe or invalid image URL"};
    }

    const std::string key = *sanitized;
    {
        std::lock_guard lock(m_mutex);
        if (const auto it = m_cache.find(key); it != m_cache.end()) {
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return {AsyncImagePhase::Success, it->second->second, {}};
        }
        if (const auto fit = m_failed.find(key); fit != m_failed.end()) {
            return {AsyncImagePhase::Failure, nullptr, fit->second};
        }
    }

    // 1. Procedural fyre:// assets
    if (key.rfind("fyre://", 0) == 0) {
        if (auto proc = generateProcedural(key); proc.has_value()) {
            putDecoded(key, std::move(*proc));
            return load(key, nodeSummary);
        }
        std::lock_guard lock(m_mutex);
        m_failed[key] = "Procedural asset not found: " + key;
        return {AsyncImagePhase::Failure, nullptr, m_failed[key]};
    }

    // 2. Inline data:image/png;base64,...
    if (key.rfind("data:image/png;base64,", 0) == 0) {
        const auto bytes = decodeBase64(std::string_view(key).substr(22));
        if (auto decoded = decodePng(bytes, m_maxPixelDimension); decoded.has_value()) {
            putDecoded(key, std::move(*decoded));
            return load(key, nodeSummary);
        }
        std::lock_guard lock(m_mutex);
        m_failed[key] = "Invalid base64 PNG data URL";
        return {AsyncImagePhase::Failure, nullptr, m_failed[key]};
    }

    // 3. Pluggable FyreImageResourceFetcher
    std::shared_ptr<FyreImageResourceFetcher> fetcherCopy;
    {
        std::lock_guard lock(m_mutex);
        fetcherCopy = m_fetcher;
    }
    if (fetcherCopy) {
        if (auto res = fetcherCopy->fetchImageData(key, kMaxEncodedImageBytes); res.has_value()) {
            if (auto decoded = decodePng(res->data, m_maxPixelDimension); decoded.has_value()) {
                putDecoded(key, std::move(*decoded));
                return load(key, nodeSummary);
            }
        }
    }

    // 4. Local PNG file (for bundled assets)
    std::error_code ec;
    if (std::filesystem::exists(key, ec) && std::filesystem::is_regular_file(key, ec)) {
        const auto sz = std::filesystem::file_size(key, ec);
        if (!ec && sz <= kMaxEncodedImageBytes) {
            std::ifstream ifs(key, std::ios::binary);
            if (ifs) {
                std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                if (auto decoded = decodePng(bytes, m_maxPixelDimension); decoded.has_value()) {
                    putDecoded(key, std::move(*decoded));
                    return load(key, nodeSummary);
                }
            }
        }
    }

    std::lock_guard lock(m_mutex);
    m_failed[key] = "Unable to load image: " + key;
    return {AsyncImagePhase::Failure, nullptr, m_failed[key]};
}

void FyreImageLoader::clearCache() {
    std::lock_guard lock(m_mutex);
    m_lru.clear();
    m_cache.clear();
    m_failed.clear();
}

size_t FyreImageLoader::cacheSize() const {
    std::lock_guard lock(m_mutex);
    return m_lru.size();
}

} // namespace fyre::imgui
