#pragma once

#include "imgui.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <unordered_map>
#include <vector>

namespace fyre::imgui {

struct SoftwareTexture {
    int width = 0;
    int height = 0;
    int bytesPerPixel = 4; // 4 = RGBA32, 1 = Alpha8
    std::vector<uint8_t> pixels;
};

// Pure C++20 Headless Software Rasterizer over Dear ImGui v1.93.1 ImDrawData -> RGBA32 -> PNG.
// Enables CI headless visual testing, pixel assertions, and `--screenshot` without a GPU or window!
class HeadlessRasterizer {
public:
    HeadlessRasterizer(int width = 1280, int height = 800);

    void resize(int width, int height);
    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }

    // Configure an ImGuiContext's IO for headless software rendering (sets RendererHasTextures).
    void attachToImGuiIO(ImGuiIO& io) const;

    // Register a custom RGBA32 image texture (e.g. <Image>, <AsyncImage>, brand mark) and get its ImTextureID.
    ImTextureID registerRgbaTexture(int width, int height, std::span<const uint8_t> rgbaPixels);
    void destroyTexture(ImTextureID texId);

    // Sync ImDrawData::Textures (ImGui v1.93.1 ImTextureData) and rasterize all draw lists to RGBA32.
    void rasterize(const ImDrawData* drawData, ImU32 clearColor = IM_COL32(15, 18, 26, 255));

    [[nodiscard]] const std::vector<uint8_t>& framebuffer() const noexcept { return m_framebuffer; }

    // Counts non-clear pixels drawn (handy for headless visual verification tests).
    [[nodiscard]] size_t countNonBackgroundPixels(ImU32 bgColor = IM_COL32(15, 18, 26, 255)) const noexcept;

    // Encodes framebuffer to a crisp standard RGBA PNG file (ZLIB compressed).
    [[nodiscard]] bool writePng(const std::filesystem::path& outputPath) const;
    [[nodiscard]] std::vector<uint8_t> encodePng() const;

private:
    void syncImGuiTextures(const ImDrawData* drawData);
    void sampleTexture(
        const SoftwareTexture* tex,
        float u,
        float v,
        uint8_t& outR,
        uint8_t& outG,
        uint8_t& outB,
        uint8_t& outA) const noexcept;

    void rasterizeTriangle(
        const ImDrawVert& v0,
        const ImDrawVert& v1,
        const ImDrawVert& v2,
        const ImVec4& clipRect,
        const ImVec2& displayPos,
        const SoftwareTexture* tex);

    int m_width = 1280;
    int m_height = 800;
    std::vector<uint8_t> m_framebuffer;
    uint64_t m_nextTexId = 1;
    std::unordered_map<uint64_t, SoftwareTexture> m_textures;
};

} // namespace fyre::imgui
