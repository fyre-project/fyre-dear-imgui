#include "fyre/imgui/media.hpp"

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "fyre/imgui/sha256.hpp"
#include "imgui.h"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <utility>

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

[[nodiscard]] bool isAllowedProceduralImageUri(std::string_view uri) noexcept {
    return uri == "fyre://aurora"
        || uri == "fyre://sunset"
        || uri == "fyre://emerald"
        || uri == "fyre://brand"
        || uri == "fyre://broken";
}

// Resolves a root-relative path ("/assets/logo.png") strictly inside `sandboxRoot`.
// Rejects any '..' escape, symlink escape, or non-regular file.
[[nodiscard]] std::optional<std::filesystem::path> resolveSandboxedAssetPath(
    const std::filesystem::path& sandboxRoot,
    std::string_view relativeUrl) {
    if (sandboxRoot.empty() || relativeUrl.empty() || relativeUrl.front() != '/') {
        return std::nullopt;
    }
    std::string_view rel = relativeUrl;
    while (!rel.empty() && rel.front() == '/') {
        rel.remove_prefix(1);
    }
    if (rel.empty() || rel.find("..") != std::string_view::npos || rel.find('\\') != std::string_view::npos) {
        return std::nullopt;
    }

    std::error_code ec;
    const std::filesystem::path canonRoot = std::filesystem::weakly_canonical(sandboxRoot, ec);
    if (ec || canonRoot.empty()) {
        return std::nullopt;
    }
    const std::filesystem::path candidate = std::filesystem::weakly_canonical(canonRoot / std::string(rel), ec);
    if (ec || candidate.empty()) {
        return std::nullopt;
    }

    // Verify `candidate` starts with `canonRoot` component-wise.
    auto rootIt = canonRoot.begin();
    auto candIt = candidate.begin();
    for (; rootIt != canonRoot.end(); ++rootIt, ++candIt) {
        if (candIt == candidate.end() || *rootIt != *candIt) {
            return std::nullopt;
        }
    }
    if (candIt == candidate.end()) {
        return std::nullopt; // Points to root directory itself, not a file inside it.
    }
    if (!std::filesystem::is_regular_file(candidate, ec) || ec) {
        return std::nullopt;
    }
    return candidate;
}

ImFont* loadAtlasFontFromFileOwned(
    ImFontAtlas* atlas,
    const std::filesystem::path& path,
    float pixelSize,
    float rasterizerMultiply = 1.0f,
    int fontNo = 0) {
    if (atlas == nullptr || atlas->Locked || path.empty()) {
        return nullptr;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        return nullptr;
    }
    const auto fsize = std::filesystem::file_size(path, ec);
    if (ec || fsize <= 100 || fsize > FyreFontRegistry::kMaxFontBytes) {
        return nullptr;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return nullptr;
    }
    void* ownedBuf = IM_ALLOC(static_cast<size_t>(fsize));
    if (ownedBuf == nullptr) {
        return nullptr;
    }
    ifs.read(reinterpret_cast<char*>(ownedBuf), static_cast<std::streamsize>(fsize));
    if (!ifs || static_cast<uintmax_t>(ifs.gcount()) != fsize) {
        IM_FREE(ownedBuf);
        return nullptr;
    }

    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = true; // Atlas owns & frees ownedBuf cleanly on destruction (never UAF)
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = false;
    cfg.RasterizerMultiply = rasterizerMultiply;
    cfg.FontNo = fontNo;
    return atlas->AddFontFromMemoryTTF(ownedBuf, static_cast<int>(fsize), pixelSize, &cfg);
}

ImFont* tryLoadFirstAvailableFont(
    ImFontAtlas* atlas,
    const std::vector<std::filesystem::path>& candidates,
    float pixelSize,
    float rasterizerMultiply = 1.0f) {
    for (const auto& p : candidates) {
        if (ImFont* f = loadAtlasFontFromFileOwned(atlas, p, pixelSize, rasterizerMultiply)) {
            return f;
        }
    }
    return nullptr;
}

std::filesystem::path bundledFontPath(const char* filename) {
#ifdef FYRE_IMGUI_FONTS_DIR
    return std::filesystem::path(FYRE_IMGUI_FONTS_DIR) / filename;
#else
    (void)filename;
    return {};
#endif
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

void FyreFontRegistry::setBundledAssetRoot(std::filesystem::path rootDir) {
    std::lock_guard lock(m_mutex);
    m_bundledAssetRoot = std::move(rootDir);
}

bool FyreFontRegistry::loadDefaultUiFonts(float basePixelSize) {
    if (ImGui::GetCurrentContext() == nullptr) {
        return false;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts == nullptr || io.Fonts->Locked) {
        return false;
    }

    const float sz = (basePixelSize > 0.0f) ? basePixelSize : 16.0f;

    std::vector<std::filesystem::path> regularCandidates;
    if (auto p = bundledFontPath("Roboto-Medium.ttf"); !p.empty()) regularCandidates.push_back(std::move(p));
    if (auto p = bundledFontPath("DroidSans.ttf"); !p.empty()) regularCandidates.push_back(std::move(p));
#if defined(__APPLE__)
    regularCandidates.emplace_back("/System/Library/Fonts/Supplemental/Arial.ttf");
    regularCandidates.emplace_back("/System/Library/Fonts/SFNS.ttf");
#elif defined(_WIN32)
    regularCandidates.emplace_back("C:/Windows/Fonts/segoeui.ttf");
    regularCandidates.emplace_back("C:/Windows/Fonts/arial.ttf");
#else
    regularCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    regularCandidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
#endif

    std::vector<std::filesystem::path> boldCandidates;
#if defined(__APPLE__)
    boldCandidates.emplace_back("/System/Library/Fonts/Supplemental/Arial Bold.ttf");
    boldCandidates.emplace_back("/System/Library/Fonts/Supplemental/Trebuchet MS Bold.ttf");
#elif defined(_WIN32)
    boldCandidates.emplace_back("C:/Windows/Fonts/segoeuib.ttf");
    boldCandidates.emplace_back("C:/Windows/Fonts/arialbd.ttf");
#else
    boldCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
    boldCandidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf");
#endif

    std::vector<std::filesystem::path> italicCandidates;
#if defined(__APPLE__)
    italicCandidates.emplace_back("/System/Library/Fonts/Supplemental/Arial Italic.ttf");
    italicCandidates.emplace_back("/System/Library/Fonts/SFNSItalic.ttf");
#elif defined(_WIN32)
    italicCandidates.emplace_back("C:/Windows/Fonts/segoeuii.ttf");
    italicCandidates.emplace_back("C:/Windows/Fonts/ariali.ttf");
#else
    italicCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf");
    italicCandidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationSans-Italic.ttf");
#endif

    std::vector<std::filesystem::path> boldItalicCandidates;
#if defined(__APPLE__)
    boldItalicCandidates.emplace_back("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf");
#elif defined(_WIN32)
    boldItalicCandidates.emplace_back("C:/Windows/Fonts/segoeuiz.ttf");
    boldItalicCandidates.emplace_back("C:/Windows/Fonts/arialbi.ttf");
#else
    boldItalicCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf");
    boldItalicCandidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf");
#endif

    std::vector<std::filesystem::path> monoCandidates;
    if (auto p = bundledFontPath("Cousine-Regular.ttf"); !p.empty()) monoCandidates.push_back(std::move(p));
#if defined(__APPLE__)
    monoCandidates.emplace_back("/System/Library/Fonts/SFNSMono.ttf");
    monoCandidates.emplace_back("/System/Library/Fonts/Menlo.ttc");
    monoCandidates.emplace_back("/System/Library/Fonts/Supplemental/Courier New.ttf");
#elif defined(_WIN32)
    monoCandidates.emplace_back("C:/Windows/Fonts/consola.ttf");
    monoCandidates.emplace_back("C:/Windows/Fonts/cour.ttf");
#else
    monoCandidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
    monoCandidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf");
#endif

    UiFontSet loaded;
    loaded.basePixelSize = sz;
    loaded.regular = tryLoadFirstAvailableFont(io.Fonts, regularCandidates, sz, 1.0f);
    loaded.bold = tryLoadFirstAvailableFont(io.Fonts, boldCandidates, sz, 1.0f);
    if (loaded.bold == nullptr && !regularCandidates.empty()) {
        loaded.bold = tryLoadFirstAvailableFont(io.Fonts, regularCandidates, sz, 1.28f);
    }
    loaded.italic = tryLoadFirstAvailableFont(io.Fonts, italicCandidates, sz, 1.0f);
    loaded.boldItalic = tryLoadFirstAvailableFont(io.Fonts, boldItalicCandidates, sz, 1.0f);
    loaded.monospace = tryLoadFirstAvailableFont(io.Fonts, monoCandidates, std::max(12.0f, sz - 1.5f), 1.0f);

    if (loaded.italic == nullptr) loaded.italic = loaded.regular;
    if (loaded.bold == nullptr) loaded.bold = loaded.regular;
    if (loaded.boldItalic == nullptr) loaded.boldItalic = loaded.bold;
    if (loaded.monospace == nullptr) loaded.monospace = loaded.regular;

    if (loaded.regular != nullptr) {
        io.FontDefault = loaded.regular;
        ImGui::GetStyle().FontSizeBase = sz;
    }

    {
        std::lock_guard lock(m_mutex);
        m_uiFonts = loaded;
    }
    return loaded.regular != nullptr;
}

void FyreFontRegistry::resetUiFonts() noexcept {
    std::lock_guard lock(m_mutex);
    m_uiFonts = UiFontSet{};
}

UiFontSet FyreFontRegistry::uiFonts() const noexcept {
    std::lock_guard lock(m_mutex);
    return m_uiFonts;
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

std::string_view FyreFontRegistry::safeExtensionForSfnt(std::span<const uint8_t> bytes) noexcept {
    if (bytes.size() >= 4) {
        if (bytes[0] == 'O' && bytes[1] == 'T' && bytes[2] == 'T' && bytes[3] == 'O') {
            return "otf";
        }
        if (bytes[0] == 't' && bytes[1] == 't' && bytes[2] == 'c' && bytes[3] == 'f') {
            return "ttc";
        }
    }
    return "ttf";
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

    const std::string sourceUrl = payload.srcUrl.value_or("");

    // Optional disk cache persistence using strictly allowlisted extension derived from SFNT magic bytes.
    std::filesystem::path diskCacheDirCopy;
    {
        std::lock_guard lock(m_mutex);
        diskCacheDirCopy = m_diskCacheDir;
    }
    if (!diskCacheDirCopy.empty() && !sourceUrl.empty()) {
        const std::string_view safeExt = safeExtensionForSfnt(bytes);
        if (bridge::isSafeFontExtension(safeExt)) {
            std::error_code ec;
            std::filesystem::create_directories(diskCacheDirCopy, ec);
            if (!ec) {
                const auto outPath = diskCacheDirCopy / (sha256Hex(sourceUrl) + "." + std::string(safeExt));
                std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
                if (ofs) {
                    ofs.write(
                        reinterpret_cast<const char*>(bytes.data()),
                        static_cast<std::streamsize>(bytes.size()));
                }
            }
        }
    }

    // Queue SFNT payload for safe pre-NewFrame ImFontAtlas ingestion (NEVER mutate atlas while Locked!)
    std::lock_guard lock(m_mutex);
    RegisteredFontFace face;
    face.handleId = m_nextHandleId++;
    face.family = payload.family;
    face.sourceUrl = sourceUrl;
    face.weight = std::clamp<uint16_t>(payload.weight == 0 ? 400u : payload.weight, 100u, 900u);
    face.style = payload.style;
    face.display = payload.display;
    face.byteSize = bytes.size();
    face.imguiFont = nullptr;
    face.loaded = true;

    if (bytes.size() >= 64) {
        PendingFontUpload pending;
        pending.handleId = face.handleId;
        pending.sfntBytes.assign(bytes.begin(), bytes.end());
        pending.basePixelSize = (basePixelSize > 0.0f) ? basePixelSize : 16.0f;
        m_pendingUploads.push_back(std::move(pending));
    }

    m_faces.push_back(std::move(face));
    return FontLoadOutcome::Loaded;
}

size_t FyreFontRegistry::flushPendingImGuiFonts() {
    if (ImGui::GetCurrentContext() == nullptr) {
        return 0;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts == nullptr || io.Fonts->Locked) {
        // Atlas is locked mid-frame; preserve queue for the next pre-NewFrame flush.
        return 0;
    }

    std::vector<PendingFontUpload> batch;
    {
        std::lock_guard lock(m_mutex);
        if (m_pendingUploads.empty()) {
            return 0;
        }
        batch.swap(m_pendingUploads);
    }

    size_t uploaded = 0;
    std::vector<std::pair<uint64_t, ImFont*>> results;
    results.reserve(batch.size());

    for (auto& item : batch) {
        if (item.sfntBytes.size() <= 100) {
            continue;
        }
        void* ownedBuf = IM_ALLOC(item.sfntBytes.size());
        if (ownedBuf == nullptr) {
            continue;
        }
        std::memcpy(ownedBuf, item.sfntBytes.data(), item.sfntBytes.size());

        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = true; // Atlas owns & frees ownedBuf; FyreFontRegistry::clear() can never UAF!
        cfg.OversampleH = 2;
        cfg.OversampleV = 1;
        ImFont* font = io.Fonts->AddFontFromMemoryTTF(
            ownedBuf,
            static_cast<int>(item.sfntBytes.size()),
            item.basePixelSize > 0.0f ? item.basePixelSize : 16.0f,
            &cfg);
        if (font != nullptr) {
            results.emplace_back(item.handleId, font);
            ++uploaded;
        }
    }

    if (!results.empty()) {
        std::lock_guard lock(m_mutex);
        for (const auto& [hid, font] : results) {
            for (auto& face : m_faces) {
                if (face.handleId == hid) {
                    face.imguiFont = font;
                    break;
                }
            }
        }
    }
    return uploaded;
}

size_t FyreFontRegistry::pendingUploadCount() const {
    std::lock_guard lock(m_mutex);
    return m_pendingUploads.size();
}

FontLoadOutcome FyreFontRegistry::loadFontFace(const bridge::FontFacePayload& payload, float basePixelSize) {
    // 1. Direct raw binary SFNT bytes from CRANE_EVENT_FONT_FACE (crane-mock v0.3.0).
    if (payload.fontBytes.has_value() && !payload.fontBytes->empty()) {
        return registerFontBytes(payload, *payload.fontBytes, basePixelSize);
    }

    if (!payload.srcUrl.has_value() || payload.srcUrl->empty()) {
        if (m_diag != nullptr) {
            m_diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                diag_code::kFontFailed,
                "FontFace '" + payload.family + "' has no src URL or inline fontBytes");
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    const auto sanitized = SafeAttributes::sanitizeUrl(
        *payload.srcUrl,
        bridge::UrlContext::Font,
        m_diag,
        "<FontFace>",
        "src");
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

    // 2. Inline data:font/*;base64,... URLs
    if (SafeAttributes::toLowerAscii(*sanitized).starts_with("data:")) {
        const size_t comma = sanitized->find(',');
        if (comma != std::string::npos) {
            const std::string_view header = std::string_view(*sanitized).substr(0, comma);
            if (SafeAttributes::toLowerAscii(header).find(";base64") != std::string::npos) {
                const auto decoded = decodeBase64(std::string_view(*sanitized).substr(comma + 1u));
                return registerFontBytes(payload, decoded, basePixelSize);
            }
        }
        return FontLoadOutcome::RejectedInvalid;
    }

    std::filesystem::path diskCacheDirCopy;
    std::filesystem::path bundledRootCopy;
    std::shared_ptr<FyreFontResourceFetcher> fetcherCopy;
    {
        std::lock_guard lock(m_mutex);
        diskCacheDirCopy = m_diskCacheDir;
        bundledRootCopy = m_bundledAssetRoot;
        fetcherCopy = m_fetcher;
    }

    // 3. Check strictly hashed disk cache first
    if (!diskCacheDirCopy.empty()) {
        const std::string hashPrefix = sha256Hex(*sanitized);
        static constexpr std::string_view kCacheExts[] = {"ttf", "otf", "ttc"};
        for (std::string_view ext : kCacheExts) {
            const auto cachePath = diskCacheDirCopy / (hashPrefix + "." + std::string(ext));
            std::error_code ec;
            if (std::filesystem::exists(cachePath, ec)
                && std::filesystem::is_regular_file(cachePath, ec)
                && std::filesystem::file_size(cachePath, ec) <= kMaxFontBytes) {
                std::ifstream ifs(cachePath, std::ios::binary);
                if (ifs) {
                    std::vector<uint8_t> cached(
                        (std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
                    return registerFontBytes(payload, cached, basePixelSize);
                }
            }
        }
    }

    // 4. Pluggable fetcher (for http/https/relative)
    if (fetcherCopy) {
        if (auto res = fetcherCopy->fetchFontData(*sanitized, kMaxFontBytes); res.has_value()) {
            return registerFontBytes(payload, res->data, basePixelSize);
        }
    }

    // 5. Optional strictly sandboxed bundled asset root (ONLY for root-relative paths, zero '..' escape!)
    if (!bundledRootCopy.empty() && !sanitized->empty() && sanitized->front() == '/') {
        if (const auto safePath = resolveSandboxedAssetPath(bundledRootCopy, *sanitized); safePath.has_value()) {
            std::error_code ec;
            const auto sz = std::filesystem::file_size(*safePath, ec);
            if (!ec && sz <= kMaxFontBytes) {
                std::ifstream ifs(*safePath, std::ios::binary);
                if (ifs) {
                    std::vector<uint8_t> bytes(
                        (std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
                    return registerFontBytes(payload, bytes, basePixelSize);
                }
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
    m_pendingUploads.clear();
}

// ============================================================================
// FyreImageLoader
// ============================================================================

FyreImageLoader::FyreImageLoader(FyreDiagnostics* diag, size_t lruCapacity, int maxPixelDimension)
    : m_diag(diag)
    , m_lruCapacity(std::max<size_t>(1, lruCapacity))
    , m_maxPixelDimension(std::clamp(maxPixelDimension, 16, kDefaultMaxPixelDimension)) {}

FyreImageLoader::~FyreImageLoader() {
    std::vector<std::thread> workersToJoin;
    {
        std::lock_guard lock(m_mutex);
        m_shuttingDown.store(true, std::memory_order_release);
        m_jobQueue.clear();
        workersToJoin.swap(m_workers);
    }
    m_jobCv.notify_all();
    for (auto& t : workersToJoin) {
        if (t.joinable()) {
            t.join();
        }
    }
    clearCache();
}

void FyreImageLoader::setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher) {
    std::lock_guard lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

void FyreImageLoader::setTextureDestroyer(TextureDestroyFn destroyer) {
    std::lock_guard lock(m_mutex);
    m_textureDestroyer = std::move(destroyer);
}

void FyreImageLoader::setMaxPixelDimension(int maxDim) {
    std::lock_guard lock(m_mutex);
    m_maxPixelDimension = std::clamp(maxDim, 16, kDefaultMaxPixelDimension);
}

void FyreImageLoader::setBundledAssetRoot(std::filesystem::path rootDir) {
    std::lock_guard lock(m_mutex);
    m_bundledAssetRoot = std::move(rootDir);
}

void FyreImageLoader::ensureWorkerPoolStartedLocked() {
    if (!m_workers.empty() || m_shuttingDown.load(std::memory_order_acquire)) {
        return;
    }
    m_workers.reserve(kDecodeWorkerThreads);
    for (size_t i = 0; i < kDecodeWorkerThreads; ++i) {
        m_workers.emplace_back([this]() { workerLoop(); });
    }
}

void FyreImageLoader::workerLoop() {
    while (true) {
        DecodeJob job;
        {
            std::unique_lock lock(m_mutex);
            m_jobCv.wait(lock, [this]() {
                return m_shuttingDown.load(std::memory_order_acquire) || !m_jobQueue.empty();
            });
            if (m_shuttingDown.load(std::memory_order_acquire) && m_jobQueue.empty()) {
                return;
            }
            job = std::move(m_jobQueue.front());
            m_jobQueue.pop_front();
            ++m_activeWorkers;
        }

        if (!m_shuttingDown.load(std::memory_order_acquire)) {
            std::string err;
            auto decoded = fetchAndDecodeNonProcedural(
                job.key,
                job.fetcher,
                job.bundledRoot,
                job.maxDimension,
                err);

            if (decoded.has_value() && !m_shuttingDown.load(std::memory_order_acquire)) {
                putDecoded(job.key, std::move(*decoded));
                std::lock_guard lock(m_mutex);
                m_inFlight.erase(job.key);
            } else {
                std::lock_guard lock(m_mutex);
                m_inFlight.erase(job.key);
                if (!m_shuttingDown.load(std::memory_order_acquire)) {
                    m_failed[job.key] = err.empty() ? ("Unable to load image: " + job.key) : err;
                }
            }
        } else {
            std::lock_guard lock(m_mutex);
            m_inFlight.erase(job.key);
        }

        {
            std::lock_guard lock(m_mutex);
            if (m_activeWorkers > 0) {
                --m_activeWorkers;
            }
            if (m_jobQueue.empty() && m_activeWorkers == 0) {
                m_idleCv.notify_all();
            }
        }
    }
}

void FyreImageLoader::queueEvictedTexturesLocked(const std::vector<std::shared_ptr<DecodedImage>>& evicted) {
    for (const auto& img : evicted) {
        if (!img) {
            continue;
        }
        const uint64_t tid = img->exchangeGpuTextureId(0u);
        if (tid != 0u) {
            m_pendingDestroyTextureIds.push_back(tid);
        }
    }
}

void FyreImageLoader::flushPendingTextureDestroys() {
    std::vector<uint64_t> toDestroy;
    TextureDestroyFn destroyerCopy;
    {
        std::lock_guard lock(m_mutex);
        if (m_pendingDestroyTextureIds.empty()) {
            return;
        }
        toDestroy.swap(m_pendingDestroyTextureIds);
        destroyerCopy = m_textureDestroyer;
    }
    if (!destroyerCopy) {
        return;
    }
    for (uint64_t tid : toDestroy) {
        if (tid != 0u) {
            destroyerCopy(tid);
        }
    }
}

void FyreImageLoader::waitForPendingLoads() {
    std::unique_lock lock(m_mutex);
    m_idleCv.wait(lock, [this]() {
        return m_jobQueue.empty() && m_activeWorkers == 0;
    });
}

void FyreImageLoader::putDecoded(std::string url, DecodedImage image) {
    if (!image.valid()) {
        return;
    }
    std::lock_guard lock(m_mutex);
    image = downsampleIfNeeded(std::move(image), m_maxPixelDimension);
    auto ptr = std::make_shared<DecodedImage>(std::move(image));

    std::vector<std::shared_ptr<DecodedImage>> evicted;
    if (const auto it = m_cache.find(url); it != m_cache.end()) {
        if (it->second->second) {
            evicted.push_back(std::move(it->second->second));
        }
        m_lru.erase(it->second);
        m_cache.erase(it);
    }
    while (m_lru.size() >= m_lruCapacity) {
        if (m_lru.back().second) {
            evicted.push_back(std::move(m_lru.back().second));
        }
        m_cache.erase(m_lru.back().first);
        m_lru.pop_back();
    }
    m_failed.erase(url);
    m_lru.emplace_front(url, std::move(ptr));
    m_cache.emplace(std::move(url), m_lru.begin());
    // Queue evicted GPU texture IDs for GL/main-thread destruction (NEVER call GL from a worker thread!).
    queueEvictedTexturesLocked(evicted);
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
    if (png.size() < 33 || png.size() > kMaxEncodedImageBytes || std::memcmp(png.data(), kSig, 8) != 0) {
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
            // Enforce strict <= 4096x4096 header check BEFORE allocating ANY decode buffers!
            if (w == 0 || h == 0
                || w > static_cast<uint32_t>(kDefaultMaxPixelDimension)
                || h > static_cast<uint32_t>(kDefaultMaxPixelDimension)) {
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
            if (chunkLen > 768u) {
                return std::nullopt;
            }
            palette.assign(data, data + chunkLen);
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            if (chunkLen > 256u) {
                return std::nullopt;
            }
            trns.assign(data, data + chunkLen);
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            if (!gotIhdr || idat.size() + chunkLen > kMaxEncodedImageBytes) {
                return std::nullopt;
            }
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
    constexpr size_t kMaxRawBytes = static_cast<size_t>(kDefaultMaxPixelDimension)
        * (1u + static_cast<size_t>(kDefaultMaxPixelDimension) * 4u);
    if (rawSize > kMaxRawBytes) {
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

    const int cappedDim = (maxDimension > 0)
        ? std::min(maxDimension, kDefaultMaxPixelDimension)
        : kDefaultMaxPixelDimension;
    return downsampleIfNeeded(std::move(out), cappedDim);
}

std::optional<DecodedImage> FyreImageLoader::decodePngFile(const std::filesystem::path& path, int maxDimension) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        return std::nullopt;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz > kMaxEncodedImageBytes) {
        return std::nullopt;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return std::nullopt;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return decodePng(bytes, maxDimension);
}

std::optional<DecodedImage> FyreImageLoader::generateProcedural(std::string_view uri) {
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

std::optional<DecodedImage> FyreImageLoader::fetchAndDecodeNonProcedural(
    const std::string& key,
    const std::shared_ptr<FyreImageResourceFetcher>& fetcherCopy,
    const std::filesystem::path& bundledRootCopy,
    int maxDimension,
    std::string& outError) const {
    // 1. Inline data:image/png;base64,...
    if (key.rfind("data:image/png;base64,", 0) == 0) {
        const auto bytes = decodeBase64(std::string_view(key).substr(22));
        if (auto decoded = decodePng(bytes, maxDimension); decoded.has_value()) {
            return decoded;
        }
        outError = "Invalid base64 PNG data URL";
        return std::nullopt;
    }

    // 2. Pluggable FyreImageResourceFetcher (for validated http/https/relative URLs)
    if (fetcherCopy) {
        if (auto res = fetcherCopy->fetchImageData(key, kMaxEncodedImageBytes); res.has_value()) {
            if (auto decoded = decodePng(res->data, maxDimension); decoded.has_value()) {
                return decoded;
            }
        }
    }

    // 3. Optional strictly sandboxed bundled asset root (zero arbitrary filesystem reads!)
    if (!bundledRootCopy.empty() && !key.empty() && key.front() == '/') {
        if (const auto safePath = resolveSandboxedAssetPath(bundledRootCopy, key); safePath.has_value()) {
            if (auto decoded = decodePngFile(*safePath, maxDimension); decoded.has_value()) {
                return decoded;
            }
        }
    }

    outError = "Unable to load image: " + key;
    return std::nullopt;
}

ImageLoadResult FyreImageLoader::load(std::string_view rawUrl, std::string_view nodeSummary) {
    const std::string_view trimmed = SafeAttributes::trimAscii(rawUrl);
    std::string key;
    const bool isProcedural = isAllowedProceduralImageUri(trimmed);
    if (isProcedural) {
        key = std::string(trimmed);
    } else {
        const auto sanitized = SafeAttributes::sanitizeUrl(
            rawUrl,
            bridge::UrlContext::Image,
            m_diag,
            nodeSummary,
            "src");
        if (!sanitized.has_value()) {
            return {AsyncImagePhase::Failure, nullptr, "Unsafe or disallowed image URL"};
        }
        key = *sanitized;
    }

    std::shared_ptr<FyreImageResourceFetcher> fetcherCopy;
    std::filesystem::path bundledRootCopy;
    int maxDimCopy = kDefaultMaxPixelDimension;
    {
        std::lock_guard lock(m_mutex);
        if (const auto it = m_cache.find(key); it != m_cache.end()) {
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return {AsyncImagePhase::Success, it->second->second, {}};
        }
        if (const auto fit = m_failed.find(key); fit != m_failed.end()) {
            return {AsyncImagePhase::Failure, nullptr, fit->second};
        }
        fetcherCopy = m_fetcher;
        bundledRootCopy = m_bundledAssetRoot;
        maxDimCopy = m_maxPixelDimension;
    }

    // Procedural fyre:// assets (explicit 5-name allowlist)
    if (isProcedural) {
        if (auto proc = generateProcedural(key); proc.has_value()) {
            putDecoded(key, std::move(*proc));
            return load(key, nodeSummary);
        }
        std::lock_guard lock(m_mutex);
        m_failed[key] = "Procedural asset not found: " + key;
        return {AsyncImagePhase::Failure, nullptr, m_failed[key]};
    }

    std::string err;
    if (auto decoded = fetchAndDecodeNonProcedural(key, fetcherCopy, bundledRootCopy, maxDimCopy, err);
        decoded.has_value()) {
        putDecoded(key, std::move(*decoded));
        return load(key, nodeSummary);
    }

    std::lock_guard lock(m_mutex);
    m_failed[key] = err;
    return {AsyncImagePhase::Failure, nullptr, err};
}

ImageLoadResult FyreImageLoader::loadAsync(std::string_view rawUrl, std::string_view nodeSummary) {
    const std::string_view trimmed = SafeAttributes::trimAscii(rawUrl);
    std::string key;
    const bool isProcedural = isAllowedProceduralImageUri(trimmed);
    if (isProcedural) {
        key = std::string(trimmed);
    } else {
        const auto sanitized = SafeAttributes::sanitizeUrl(
            rawUrl,
            bridge::UrlContext::Image,
            m_diag,
            nodeSummary,
            "src");
        if (!sanitized.has_value()) {
            return {AsyncImagePhase::Failure, nullptr, "Unsafe or disallowed image URL"};
        }
        key = *sanitized;
    }

    {
        std::lock_guard lock(m_mutex);
        if (const auto it = m_cache.find(key); it != m_cache.end()) {
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return {AsyncImagePhase::Success, it->second->second, {}};
        }
        if (const auto fit = m_failed.find(key); fit != m_failed.end()) {
            return {AsyncImagePhase::Failure, nullptr, fit->second};
        }
        if (!isProcedural) {
            if (m_inFlight.contains(key)) {
                return {AsyncImagePhase::Empty, nullptr, {}};
            }
            if (m_shuttingDown.load(std::memory_order_acquire)) {
                return {AsyncImagePhase::Empty, nullptr, {}};
            }
            if (m_jobQueue.size() >= kMaxQueuedDecodeJobs) {
                return {AsyncImagePhase::Failure, nullptr, "Image decode queue saturated"};
            }
            ensureWorkerPoolStartedLocked();
            m_inFlight.insert(key);
            m_jobQueue.push_back(DecodeJob{
                key,
                m_fetcher,
                m_bundledAssetRoot,
                m_maxPixelDimension,
            });
            m_jobCv.notify_one();
            return {AsyncImagePhase::Empty, nullptr, {}};
        }
    }

    // Procedural fyre:// assets remain immediate & non-blocking in-memory
    if (auto proc = generateProcedural(key); proc.has_value()) {
        putDecoded(key, std::move(*proc));
        return load(key, nodeSummary);
    }
    std::lock_guard lock(m_mutex);
    m_failed[key] = "Procedural asset not found: " + key;
    return {AsyncImagePhase::Failure, nullptr, m_failed[key]};
}

void FyreImageLoader::clearCache() {
    {
        std::lock_guard lock(m_mutex);
        std::vector<std::shared_ptr<DecodedImage>> evicted;
        evicted.reserve(m_lru.size());
        for (auto& [_, ptr] : m_lru) {
            if (ptr) {
                evicted.push_back(std::move(ptr));
            }
        }
        m_lru.clear();
        m_cache.clear();
        m_failed.clear();
        queueEvictedTexturesLocked(evicted);
    }
    flushPendingTextureDestroys();
}

size_t FyreImageLoader::cacheSize() const {
    std::lock_guard lock(m_mutex);
    return m_lru.size();
}

size_t FyreImageLoader::workerThreadCount() const {
    std::lock_guard lock(m_mutex);
    return m_workers.size();
}

size_t FyreImageLoader::pendingDestroyTextureCount() const {
    std::lock_guard lock(m_mutex);
    return m_pendingDestroyTextureIds.size();
}

} // namespace fyre::imgui
