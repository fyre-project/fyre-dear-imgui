#pragma once

#include "fyre/imgui/renderer.hpp"
#include "imgui.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fyre::imgui::detail {

[[nodiscard]] ImVec4 toImVec4(const RgbaColor& c) noexcept;
[[nodiscard]] ImU32 toImU32(const RgbaColor& c) noexcept;
[[nodiscard]] std::string rgbaToHexPreservingAlpha(const float rgba[4]);

// Resizable std::string wrappers over Dear ImGui InputText* (ImGuiInputTextFlags_CallbackResize)
bool inputTextStdString(
    const char* label,
    std::string& value,
    ImGuiInputTextFlags flags = 0);

bool inputTextWithHintStdString(
    const char* label,
    const char* hint,
    std::string& value,
    ImGuiInputTextFlags flags = 0);

bool inputTextMultilineStdString(
    const char* label,
    std::string& value,
    const ImVec2& size,
    ImGuiInputTextFlags flags = 0);

// Computes safe item width so right-side Dear ImGui labels never clip past Card / WorkRect right edge.
[[nodiscard]] float computeLabeledItemWidth(
    std::string_view label,
    std::optional<float> styleWidth,
    float extraTrailingWidth = 0.0f);

// Draws a crisp pill Toggle/Switch with circular thumb and optional clickable label.
bool renderToggleSwitch(
    const char* idStr,
    const std::string& label,
    bool& checked,
    float& animState,
    const ResolvedImGuiStyle& style,
    const RenderContext& ctx);

// ISO-8601 date validation (YYYY-MM-DD, leap-year aware)
struct IsoDate {
    int year = 2026;
    int month = 12;
    int day = 13;
};

[[nodiscard]] bool parseIsoDate(std::string_view sv, IsoDate& out) noexcept;
[[nodiscard]] std::string formatIsoDate(const IsoDate& d);
[[nodiscard]] int daysInMonth(int year, int month) noexcept;

// Renders <DatePicker> or <MultiDatePicker> with ISO validation + real interactive calendar popup.
std::string renderDatePickerControl(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx,
    bool isMulti,
    std::string& editBuf,
    DatePickerPopupState& popupState);

// Renders <Canvas> draw commands (DSL or JSON array) + optional positioned child shapes.
void renderCanvasWidget(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx,
    float w,
    float h);

// Renders <Markdown> (# headings, - bullets, --- divider, **bold**, *italic*, `inline code`).
void renderMarkdownBlock(
    std::string_view markdown,
    const ResolvedImGuiStyle& style,
    const RenderContext& ctx);

} // namespace fyre::imgui::detail
