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

// Escapes '##' / '###' runs in untrusted user text so Dear ImGui cannot misinterpret them as ID overrides.
[[nodiscard]] std::string sanitizeImGuiLabel(std::string_view raw);

// Builds a safe Dear ImGui label combining sanitized visible text with an internal trusted "##suffix_<id>".
[[nodiscard]] std::string formatSafeWidgetLabel(
    std::string_view visibleText,
    std::string_view suffixTag,
    bridge::NodeId id);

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

// ISO-8601 date validation (YYYY-MM-DD, leap-year aware) + live local date lookup
struct IsoDate {
    int year = 2026;
    int month = 1;
    int day = 1;
};

[[nodiscard]] IsoDate todayIsoDate() noexcept;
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

// Renders <Canvas> using cached pre-parsed draw commands (zero per-frame JSON/DSL reparsing!).
void renderCanvasWidget(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx,
    CachedCanvasData& cache,
    float w,
    float h);

// Renders <Markdown> using cached pre-parsed blocks & spans (zero per-frame splitting/parsing!).
void renderMarkdownBlock(
    std::string_view markdown,
    const ResolvedImGuiStyle& style,
    const RenderContext& ctx,
    CachedMarkdownData& cache);

} // namespace fyre::imgui::detail
