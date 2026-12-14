#include "fyre/imgui/headless_rasterizer.hpp"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace fyre::imgui {

namespace {

void appendBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void appendPngChunk(std::vector<uint8_t>& out, const char type[4], std::span<const uint8_t> data) {
    appendBe32(out, static_cast<uint32_t>(data.size()));
    const size_t typeStart = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    const uLong crc = crc32(0L, out.data() + typeStart, static_cast<uInt>(4u + data.size()));
    appendBe32(out, static_cast<uint32_t>(crc));
}

float edgeFunction(float ax, float ay, float bx, float by, float px, float py) noexcept {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

} // namespace

HeadlessRasterizer::HeadlessRasterizer(int width, int height) {
    resize(width, height);
}

void HeadlessRasterizer::resize(int width, int height) {
    m_width = std::clamp(width, 1, 16384);
    m_height = std::clamp(height, 1, 16384);
    m_framebuffer.assign(static_cast<size_t>(m_width) * static_cast<size_t>(m_height) * 4u, 0u);
}

void HeadlessRasterizer::attachToImGuiIO(ImGuiIO& io) const {
    io.DisplaySize = ImVec2(static_cast<float>(m_width), static_cast<float>(m_height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.BackendRendererName = "fyre_headless_software";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
}

ImTextureID HeadlessRasterizer::registerRgbaTexture(
    int width,
    int height,
    std::span<const uint8_t> rgbaPixels) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return ImTextureID_Invalid;
    }
    const size_t expectedBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (rgbaPixels.size() < expectedBytes) {
        return ImTextureID_Invalid;
    }
    const uint64_t id = m_nextTexId++;
    SoftwareTexture tex;
    tex.width = width;
    tex.height = height;
    tex.bytesPerPixel = 4;
    tex.pixels.assign(rgbaPixels.begin(), rgbaPixels.begin() + static_cast<ptrdiff_t>(expectedBytes));
    m_textures.insert_or_assign(id, std::move(tex));
    return static_cast<ImTextureID>(id);
}

void HeadlessRasterizer::destroyTexture(ImTextureID texId) {
    m_textures.erase(static_cast<uint64_t>(texId));
}

void HeadlessRasterizer::syncImGuiTextures(const ImDrawData* drawData) {
    if (drawData == nullptr || drawData->Textures == nullptr) {
        return;
    }
    for (ImTextureData* tex : *drawData->Textures) {
        if (tex == nullptr) {
            continue;
        }
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
            uint64_t id = static_cast<uint64_t>(tex->GetTexID());
            if (tex->Status == ImTextureStatus_WantCreate || id == static_cast<uint64_t>(ImTextureID_Invalid)) {
                id = m_nextTexId++;
                tex->SetTexID(static_cast<ImTextureID>(id));
            }
            SoftwareTexture sw;
            sw.width = tex->Width;
            sw.height = tex->Height;
            sw.bytesPerPixel = tex->BytesPerPixel;
            const size_t totalBytes = static_cast<size_t>(tex->GetSizeInBytes());
            if (tex->Pixels != nullptr && totalBytes > 0) {
                sw.pixels.assign(tex->Pixels, tex->Pixels + totalBytes);
            }
            m_textures.insert_or_assign(id, std::move(sw));
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy) {
            const uint64_t id = static_cast<uint64_t>(tex->GetTexID());
            m_textures.erase(id);
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

void HeadlessRasterizer::sampleTexture(
    const SoftwareTexture* tex,
    float u,
    float v,
    uint8_t& outR,
    uint8_t& outG,
    uint8_t& outB,
    uint8_t& outA) const noexcept {
    if (tex == nullptr || tex->width <= 0 || tex->height <= 0 || tex->pixels.empty()) {
        outR = outG = outB = outA = 255u;
        return;
    }

    const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(tex->width - 1);
    const float fy = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(tex->height - 1);
    const int x0 = static_cast<int>(fx);
    const int y0 = static_cast<int>(fy);
    const int x1 = std::min(x0 + 1, tex->width - 1);
    const int y1 = std::min(y0 + 1, tex->height - 1);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);

    auto fetch = [&](int x, int y, float& r, float& g, float& b, float& a) {
        const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(tex->width) + static_cast<size_t>(x))
            * static_cast<size_t>(tex->bytesPerPixel);
        if (tex->bytesPerPixel == 4) {
            r = tex->pixels[idx + 0];
            g = tex->pixels[idx + 1];
            b = tex->pixels[idx + 2];
            a = tex->pixels[idx + 3];
        } else {
            r = g = b = 255.0f;
            a = tex->pixels[idx];
        }
    };

    float r00, g00, b00, a00;
    float r10, g10, b10, a10;
    float r01, g01, b01, a01;
    float r11, g11, b11, a11;
    fetch(x0, y0, r00, g00, b00, a00);
    fetch(x1, y0, r10, g10, b10, a10);
    fetch(x0, y1, r01, g01, b01, a01);
    fetch(x1, y1, r11, g11, b11, a11);

    const float w00 = (1.0f - tx) * (1.0f - ty);
    const float w10 = tx * (1.0f - ty);
    const float w01 = (1.0f - tx) * ty;
    const float w11 = tx * ty;

    outR = static_cast<uint8_t>(std::clamp(r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11, 0.0f, 255.0f));
    outG = static_cast<uint8_t>(std::clamp(g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11, 0.0f, 255.0f));
    outB = static_cast<uint8_t>(std::clamp(b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11, 0.0f, 255.0f));
    outA = static_cast<uint8_t>(std::clamp(a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11, 0.0f, 255.0f));
}

void HeadlessRasterizer::rasterizeTriangle(
    const ImDrawVert& v0,
    const ImDrawVert& v1,
    const ImDrawVert& v2,
    const ImVec4& clipRect,
    const ImVec2& displayPos,
    const SoftwareTexture* tex) {
    const float x0 = v0.pos.x - displayPos.x;
    const float y0 = v0.pos.y - displayPos.y;
    const float x1 = v1.pos.x - displayPos.x;
    const float y1 = v1.pos.y - displayPos.y;
    const float x2 = v2.pos.x - displayPos.x;
    const float y2 = v2.pos.y - displayPos.y;

    const float area = edgeFunction(x0, y0, x1, y1, x2, y2);
    if (std::abs(area) < 1e-5f) {
        return;
    }

    const int clipMinX = std::max(0, static_cast<int>(std::floor(clipRect.x - displayPos.x)));
    const int clipMinY = std::max(0, static_cast<int>(std::floor(clipRect.y - displayPos.y)));
    const int clipMaxX = std::min(m_width - 1, static_cast<int>(std::ceil(clipRect.z - displayPos.x)) - 1);
    const int clipMaxY = std::min(m_height - 1, static_cast<int>(std::ceil(clipRect.w - displayPos.y)) - 1);
    if (clipMinX > clipMaxX || clipMinY > clipMaxY) {
        return;
    }

    const int minX = std::max(clipMinX, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
    const int minY = std::max(clipMinY, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
    const int maxX = std::min(clipMaxX, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
    const int maxY = std::min(clipMaxY, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));
    if (minX > maxX || minY > maxY) {
        return;
    }

    const float invArea = 1.0f / area;

    const float r0 = static_cast<float>((v0.col >> IM_COL32_R_SHIFT) & 0xFFu);
    const float g0 = static_cast<float>((v0.col >> IM_COL32_G_SHIFT) & 0xFFu);
    const float b0 = static_cast<float>((v0.col >> IM_COL32_B_SHIFT) & 0xFFu);
    const float a0 = static_cast<float>((v0.col >> IM_COL32_A_SHIFT) & 0xFFu);

    const float r1 = static_cast<float>((v1.col >> IM_COL32_R_SHIFT) & 0xFFu);
    const float g1 = static_cast<float>((v1.col >> IM_COL32_G_SHIFT) & 0xFFu);
    const float b1 = static_cast<float>((v1.col >> IM_COL32_B_SHIFT) & 0xFFu);
    const float a1 = static_cast<float>((v1.col >> IM_COL32_A_SHIFT) & 0xFFu);

    const float r2 = static_cast<float>((v2.col >> IM_COL32_R_SHIFT) & 0xFFu);
    const float g2 = static_cast<float>((v2.col >> IM_COL32_G_SHIFT) & 0xFFu);
    const float b2 = static_cast<float>((v2.col >> IM_COL32_B_SHIFT) & 0xFFu);
    const float a2 = static_cast<float>((v2.col >> IM_COL32_A_SHIFT) & 0xFFu);

    const bool uniformColor = (v0.col == v1.col && v1.col == v2.col);

    for (int py = minY; py <= maxY; ++py) {
        const float cy = static_cast<float>(py) + 0.5f;
        uint8_t* rowPtr = m_framebuffer.data() + static_cast<size_t>(py) * static_cast<size_t>(m_width) * 4u;

        for (int px = minX; px <= maxX; ++px) {
            const float cx = static_cast<float>(px) + 0.5f;
            const float w0 = edgeFunction(x1, y1, x2, y2, cx, cy) * invArea;
            const float w1 = edgeFunction(x2, y2, x0, y0, cx, cy) * invArea;
            const float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) {
                continue;
            }

            const float u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
            const float v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;

            uint8_t tr = 255, tg = 255, tb = 255, ta = 255;
            sampleTexture(tex, u, v, tr, tg, tb, ta);

            const float vr = uniformColor ? r0 : (w0 * r0 + w1 * r1 + w2 * r2);
            const float vg = uniformColor ? g0 : (w0 * g0 + w1 * g1 + w2 * g2);
            const float vb = uniformColor ? b0 : (w0 * b0 + w1 * b1 + w2 * b2);
            const float va = uniformColor ? a0 : (w0 * a0 + w1 * a1 + w2 * a2);

            const float srcA = (va * static_cast<float>(ta)) / (255.0f * 255.0f);
            if (srcA <= 0.001f) {
                continue;
            }

            const float srcR = (vr * static_cast<float>(tr)) / 255.0f;
            const float srcG = (vg * static_cast<float>(tg)) / 255.0f;
            const float srcB = (vb * static_cast<float>(tb)) / 255.0f;

            uint8_t* dst = rowPtr + static_cast<size_t>(px) * 4u;
            const float invA = 1.0f - srcA;
            dst[0] = static_cast<uint8_t>(std::clamp(srcR * srcA + static_cast<float>(dst[0]) * invA, 0.0f, 255.0f));
            dst[1] = static_cast<uint8_t>(std::clamp(srcG * srcA + static_cast<float>(dst[1]) * invA, 0.0f, 255.0f));
            dst[2] = static_cast<uint8_t>(std::clamp(srcB * srcA + static_cast<float>(dst[2]) * invA, 0.0f, 255.0f));
            dst[3] = 255u;
        }
    }
}

void HeadlessRasterizer::rasterize(const ImDrawData* drawData, ImU32 clearColor) {
    const uint8_t cr = static_cast<uint8_t>((clearColor >> IM_COL32_R_SHIFT) & 0xFFu);
    const uint8_t cg = static_cast<uint8_t>((clearColor >> IM_COL32_G_SHIFT) & 0xFFu);
    const uint8_t cb = static_cast<uint8_t>((clearColor >> IM_COL32_B_SHIFT) & 0xFFu);
    const uint8_t ca = static_cast<uint8_t>((clearColor >> IM_COL32_A_SHIFT) & 0xFFu);

    const size_t totalPixels = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
    for (size_t i = 0; i < totalPixels; ++i) {
        m_framebuffer[i * 4 + 0] = cr;
        m_framebuffer[i * 4 + 1] = cg;
        m_framebuffer[i * 4 + 2] = cb;
        m_framebuffer[i * 4 + 3] = ca;
    }

    if (drawData == nullptr || !drawData->Valid) {
        return;
    }

    syncImGuiTextures(drawData);

    const ImVec2 displayPos = drawData->DisplayPos;
    for (int n = 0; n < drawData->CmdLists.Size; ++n) {
        const ImDrawList* cmdList = drawData->CmdLists[n];
        if (cmdList == nullptr) {
            continue;
        }
        const ImDrawVert* vtxBuf = cmdList->VtxBuffer.Data;
        const ImDrawIdx* idxBuf = cmdList->IdxBuffer.Data;

        for (int cmdIdx = 0; cmdIdx < cmdList->CmdBuffer.Size; ++cmdIdx) {
            const ImDrawCmd& cmd = cmdList->CmdBuffer[cmdIdx];
            if (cmd.UserCallback != nullptr) {
                continue;
            }
            const uint64_t texId = static_cast<uint64_t>(cmd.GetTexID());
            const SoftwareTexture* tex = nullptr;
            if (const auto it = m_textures.find(texId); it != m_textures.end()) {
                tex = &it->second;
            }

            for (unsigned int i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert& v0 = vtxBuf[cmd.VtxOffset + idxBuf[cmd.IdxOffset + i + 0]];
                const ImDrawVert& v1 = vtxBuf[cmd.VtxOffset + idxBuf[cmd.IdxOffset + i + 1]];
                const ImDrawVert& v2 = vtxBuf[cmd.VtxOffset + idxBuf[cmd.IdxOffset + i + 2]];
                rasterizeTriangle(v0, v1, v2, cmd.ClipRect, displayPos, tex);
            }
        }
    }
}

size_t HeadlessRasterizer::countNonBackgroundPixels(ImU32 bgColor) const noexcept {
    const uint8_t br = static_cast<uint8_t>((bgColor >> IM_COL32_R_SHIFT) & 0xFFu);
    const uint8_t bg = static_cast<uint8_t>((bgColor >> IM_COL32_G_SHIFT) & 0xFFu);
    const uint8_t bb = static_cast<uint8_t>((bgColor >> IM_COL32_B_SHIFT) & 0xFFu);

    size_t count = 0;
    const size_t total = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
    for (size_t i = 0; i < total; ++i) {
        if (m_framebuffer[i * 4 + 0] != br
            || m_framebuffer[i * 4 + 1] != bg
            || m_framebuffer[i * 4 + 2] != bb) {
            ++count;
        }
    }
    return count;
}

std::vector<uint8_t> HeadlessRasterizer::encodePng() const {
    const size_t rowBytes = static_cast<size_t>(m_width) * 4u;
    std::vector<uint8_t> raw(static_cast<size_t>(m_height) * (1u + rowBytes), 0u);
    for (int y = 0; y < m_height; ++y) {
        const size_t dst = static_cast<size_t>(y) * (1u + rowBytes);
        raw[dst] = 0u; // PNG Filter Type 0 (None)
        std::memcpy(
            raw.data() + dst + 1u,
            m_framebuffer.data() + static_cast<size_t>(y) * rowBytes,
            rowBytes);
    }

    uLongf compBound = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> compressed(compBound);
    if (compress2(
            compressed.data(),
            &compBound,
            raw.data(),
            static_cast<uLong>(raw.size()),
            Z_BEST_SPEED)
        != Z_OK) {
        return {};
    }
    compressed.resize(compBound);

    std::vector<uint8_t> png;
    png.reserve(64 + compressed.size());
    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    appendBe32(ihdr, static_cast<uint32_t>(m_width));
    appendBe32(ihdr, static_cast<uint32_t>(m_height));
    ihdr.push_back(8u); // bit depth
    ihdr.push_back(6u); // RGBA
    ihdr.push_back(0u); // compression
    ihdr.push_back(0u); // filter
    ihdr.push_back(0u); // interlace
    appendPngChunk(png, "IHDR", ihdr);
    appendPngChunk(png, "IDAT", compressed);
    appendPngChunk(png, "IEND", {});
    return png;
}

bool HeadlessRasterizer::writePng(const std::filesystem::path& outputPath) const {
    const auto png = encodePng();
    if (png.empty()) {
        return false;
    }
    if (outputPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(outputPath.parent_path(), ec);
    }
    std::ofstream ofs(outputPath, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

} // namespace fyre::imgui
