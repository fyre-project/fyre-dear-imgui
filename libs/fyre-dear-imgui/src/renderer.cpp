#include "fyre/imgui/renderer.hpp"

#include "fyre/imgui/engine.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "imgui_internal.h"
#include "renderer_widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sstream>

namespace fyre::imgui {

namespace {

using detail::toImU32;
using detail::toImVec4;

struct StyleScopeGuard {
    int pushedCols = 0;
    int pushedVars = 0;
    bool pushedFont = false;
    bool pushedDisabled = false;
    bool pushedExplicitId = false;

    void pushCol(ImGuiCol idx, const RgbaColor& c) {
        ImGui::PushStyleColor(idx, toImVec4(c));
        ++pushedCols;
    }

    void pushVar(ImGuiStyleVar idx, float v) {
        ImGui::PushStyleVar(idx, v);
        ++pushedVars;
    }

    void pushVar(ImGuiStyleVar idx, const ImVec2& v) {
        ImGui::PushStyleVar(idx, v);
        ++pushedVars;
    }

    void pushFont(ImFont* font, float size) {
        ImGui::PushFont(font, size);
        pushedFont = true;
    }

    void beginDisabled(bool disabled) {
        if (disabled) {
            ImGui::BeginDisabled(true);
            pushedDisabled = true;
        }
    }

    void pushExplicitId(const std::string& idStr) {
        if (!idStr.empty()) {
            ImGui::PushID(idStr.c_str());
            pushedExplicitId = true;
        }
    }

    ~StyleScopeGuard() {
        if (pushedExplicitId) {
            ImGui::PopID();
        }
        if (pushedDisabled) {
            ImGui::EndDisabled();
        }
        if (pushedFont) {
            ImGui::PopFont();
        }
        if (pushedVars > 0) {
            ImGui::PopStyleVar(pushedVars);
        }
        if (pushedCols > 0) {
            ImGui::PopStyleColor(pushedCols);
        }
    }
};

struct NodeIdScopeGuard {
    explicit NodeIdScopeGuard(bridge::NodeId id) {
        ImGui::PushID(static_cast<int>(id & 0xFFFFFFFFu));
        ImGui::PushID(static_cast<int>((id >> 32u) & 0xFFFFFFFFu));
    }
    ~NodeIdScopeGuard() {
        ImGui::PopID();
        ImGui::PopID();
    }
};

// Shrinks ImGuiWindow::WorkRect.Max.x and ContentRegionRect.Max.x cleanly inside padded containers
// (Cards, Sections, GroupBoxes, boxed VStacks) so -FLT_MIN, ProgressBar, PlotLines, TextEditor, etc.
// honor right-side padding and never clip past the container border.
struct WorkRectRightPadGuard {
    ImGuiWindow* win = nullptr;
    float savedWorkMaxX = 0.0f;
    float savedContentMaxX = 0.0f;

    explicit WorkRectRightPadGuard(float rightLimitScreenX) {
        win = ImGui::GetCurrentWindow();
        if (win != nullptr) {
            savedWorkMaxX = win->WorkRect.Max.x;
            savedContentMaxX = win->ContentRegionRect.Max.x;
            const float minAllowed = win->DC.CursorPos.x + 40.0f;
            const float clamped = std::max(minAllowed, std::min(savedWorkMaxX, rightLimitScreenX));
            win->WorkRect.Max.x = clamped;
            win->ContentRegionRect.Max.x = std::min(savedContentMaxX, clamped);
        }
    }

    ~WorkRectRightPadGuard() {
        if (win != nullptr) {
            win->WorkRect.Max.x = savedWorkMaxX;
            win->ContentRegionRect.Max.x = savedContentMaxX;
        }
    }
};

std::vector<float> parseFloatCsv(std::string_view raw) {
    std::vector<float> out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t sep = raw.find_first_of(",; ", pos);
        const std::string_view tok = SafeAttributes::trimAscii(
            sep == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, sep - pos));
        if (!tok.empty()) {
            const double val = SafeAttributes::parseFiniteDouble(tok, std::nan(""), nullptr);
            if (std::isfinite(val)) {
                out.push_back(static_cast<float>(val));
            }
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 1;
    }
    return out;
}

std::vector<std::string> parseOptionCsv(std::string_view raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t sep = raw.find_first_of(",|", pos);
        const std::string_view tok = SafeAttributes::trimAscii(
            sep == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, sep - pos));
        if (!tok.empty()) {
            out.emplace_back(tok);
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 1;
    }
    return out;
}

bool isTemplateSlotNode(const FyreNode& node) {
    return node.attribute("template").has_value();
}

float applyDimConstraints(float value, std::optional<float> minV, std::optional<float> maxV) noexcept {
    if (minV.has_value()) value = std::max(value, *minV);
    if (maxV.has_value()) value = std::min(value, *maxV);
    return value;
}

void applyHorizontalAlignment(float itemWidth, std::string_view align) {
    if (align.empty()) return;
    const std::string lower = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(align));
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail <= itemWidth) return;
    if (lower == "center" || lower == ".center") {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - itemWidth) * 0.5f);
    } else if (lower == "right" || lower == "trailing" || lower == ".trailing" || lower == ".right") {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - itemWidth));
    }
}

std::string truncateLineLimit(std::string_view text, int limit) {
    if (limit <= 0) {
        return std::string(text);
    }
    int lines = 1;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            if (lines >= limit) {
                return std::string(text.substr(0, i)) + "...";
            }
            ++lines;
        }
    }
    return std::string(text);
}

void drawTextDecorations(const ResolvedImGuiStyle& style) {
    if (!style.underline && !style.strikethrough) {
        return;
    }
    const ImVec2 rMin = ImGui::GetItemRectMin();
    const ImVec2 rMax = ImGui::GetItemRectMax();
    if (rMax.x <= rMin.x || rMax.y <= rMin.y) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
    if (style.underline) {
        const float y = rMax.y - 1.0f;
        dl->AddLine(ImVec2(rMin.x, y), ImVec2(rMax.x, y), col, 1.0f);
    }
    if (style.strikethrough) {
        const float y = rMin.y + (rMax.y - rMin.y) * 0.52f;
        dl->AddLine(ImVec2(rMin.x, y), ImVec2(rMax.x, y), col, 1.2f);
    }
}

} // namespace

// ============================================================================
// RenderContext Helpers
// ============================================================================

const FyreNode* RenderContext::findNode(bridge::NodeId id) const noexcept {
    if (activeNodes == nullptr) {
        return nullptr;
    }
    const auto it = activeNodes->find(id);
    return it != activeNodes->end() ? &it->second : nullptr;
}

std::string RenderContext::collectText(const FyreNode& node) const {
    if (node.kind == bridge::NodeKind::Text) {
        return node.textValue;
    }
    std::string out;
    std::vector<bridge::NodeId> stack;
    for (size_t i = node.childIds.size(); i > 0; --i) {
        stack.push_back(node.childIds[i - 1]);
    }
    while (!stack.empty()) {
        const bridge::NodeId cid = stack.back();
        stack.pop_back();
        const FyreNode* ch = findNode(cid);
        if (ch == nullptr || isTemplateSlotNode(*ch)) {
            continue;
        }
        if (ch->kind == bridge::NodeKind::Text) {
            out.append(ch->textValue);
        } else {
            for (size_t i = ch->childIds.size(); i > 0; --i) {
                stack.push_back(ch->childIds[i - 1]);
            }
        }
    }
    return out;
}

const FyreNode* RenderContext::findTemplateSlot(const FyreNode& parent, std::string_view slotName) const {
    for (bridge::NodeId cid : parent.childIds) {
        const FyreNode* ch = findNode(cid);
        if (ch != nullptr && ch->kind == bridge::NodeKind::Element) {
            if (const auto slot = ch->attribute("template"); slot.has_value() && *slot == slotName) {
                return ch;
            }
        }
    }
    return nullptr;
}

void RenderContext::renderChildren(const FyreNode& node) {
    if (session != nullptr) {
        for (bridge::NodeId cid : node.childIds) {
            if (const FyreNode* ch = findNode(cid); ch != nullptr && !isTemplateSlotNode(*ch)) {
                session->renderer().renderNode(*ch, *this);
            }
        }
    }
}

void RenderContext::dispatchActivate(const FyreNode& node) {
    if (session == nullptr) {
        if (diagnostics != nullptr) {
            diagnostics->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Environment,
                diag_code::kEnvMissing,
                "Activate event fired on detached view outside FyreTabSession",
                node.summary());
        }
        return;
    }
    if (isLifecycleTemplate) {
        if (const auto action = node.attribute("action"); action.has_value()) {
            session->performLifecycleAction(*action);
            return;
        }
    }
    (void)session->dispatchActivate(node.id, isFrozenSnapshot);
}

void RenderContext::dispatchEditControl(const FyreNode& node, const bridge::ControlState& state) {
    if (session == nullptr) {
        if (diagnostics != nullptr) {
            diagnostics->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Environment,
                diag_code::kEnvMissing,
                "EditControl event fired on detached view outside FyreTabSession",
                node.summary());
        }
        return;
    }
    (void)session->dispatchEditControl(node.id, state, isFrozenSnapshot);
}

void RenderContext::dispatchCustomEvent(
    const FyreNode& node,
    std::string_view eventName,
    std::optional<std::string> detailJson) {
    if (session == nullptr) {
        if (diagnostics != nullptr) {
            diagnostics->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Environment,
                diag_code::kEnvMissing,
                "CustomEvent fired on detached view outside FyreTabSession",
                node.summary());
        }
        return;
    }
    (void)session->dispatchCustomEvent(node.id, std::string(eventName), std::move(detailJson), isFrozenSnapshot);
}

void RenderContext::dispatchAttributeMutation(
    const FyreNode& node,
    std::string_view attrName,
    std::optional<std::string> value,
    std::string_view eventName,
    std::optional<std::string> detailJson) {
    if (session == nullptr) {
        if (diagnostics != nullptr) {
            diagnostics->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Environment,
                diag_code::kEnvMissing,
                "AttributeMutation fired on detached view outside FyreTabSession",
                node.summary());
        }
        return;
    }
    (void)session->dispatchAttributeMutation(
        node.id,
        std::string(attrName),
        std::move(value),
        std::string(eventName),
        std::move(detailJson),
        isFrozenSnapshot);
}

// ============================================================================
// ImGuiRenderer
// ============================================================================

void ImGuiRenderer::prunePerDocumentState() {
    m_hoveredNodes.clear();
    m_lastFocusedNode.reset();
    m_textBuffers.clear();
    m_searchBuffers.clear();
    m_colorBuffers.clear();
    m_tabStates.clear();
    m_datePopupStates.clear();
    m_toggleAnim.clear();
    m_lastNodeWidths.clear();
    m_radioGroupSelection.clear();
}

const ResolvedImGuiStyle& ImGuiRenderer::resolveNodeStyle(const FyreNode& node, RenderContext& ctx) {
    if (node.hasCachedStyle
        && node.cachedStyleVersion == node.styleRevision
        && node.cachedModifierGeneration == ctx.modifierGeneration) {
        return node.cachedStyle;
    }

    std::vector<std::string> statements;
    if (node.resolvedStyleStatements.has_value()) {
        statements = *node.resolvedStyleStatements;
    } else if (const auto inlineStyle = node.attribute("style"); inlineStyle.has_value() && !inlineStyle->empty()) {
        statements.emplace_back(*inlineStyle);
    }

    const auto* modsPtr = (ctx.customModifiersPtr != nullptr) ? ctx.customModifiersPtr : &ctx.customModifiers;
    if (ctx.styleParser != nullptr && !statements.empty()) {
        node.cachedStyle = ctx.styleParser->resolveStatements(
            node.tagName,
            statements,
            node.attributes,
            ctx.modifierGeneration,
            modsPtr,
            ctx.diagnostics,
            node.summary());
    } else {
        node.cachedStyle = ResolvedImGuiStyle{};
    }

    node.cachedStyleVersion = node.styleRevision;
    node.cachedModifierGeneration = ctx.modifierGeneration;
    node.hasCachedStyle = true;
    return node.cachedStyle;
}

float ImGuiRenderer::estimateChildWidth(const FyreNode& child, const RenderContext& ctx) const {
    if (const auto it = m_lastNodeWidths.find(child.id); it != m_lastNodeWidths.end() && it->second > 1.0f) {
        return it->second;
    }
    const auto& st = ImGui::GetStyle();
    if (child.tagName == "Button" || child.tagName == "SmallButton" || child.tagName == "NavigationLink" || child.tagName == "ShareLink") {
        std::string lbl = ctx.collectText(child);
        if (lbl.empty()) lbl = std::string(child.attribute("title").value_or(child.attribute("label").value_or("Button")));
        return ImGui::CalcTextSize(lbl.c_str()).x + st.FramePadding.x * 2.0f + 4.0f;
    }
    if (child.tagName == "Badge") {
        const std::string txt(child.attribute("text").value_or(ctx.collectText(child)));
        return ImGui::CalcTextSize(txt.c_str()).x + 18.0f;
    }
    if (child.tagName == "Text" || child.tagName == "Link" || child.tagName == "Label") {
        const std::string txt = ctx.collectText(child);
        return ImGui::CalcTextSize(txt.c_str()).x + 8.0f;
    }
    if (const auto wAttr = child.attribute("width"); wAttr.has_value()) {
        return static_cast<float>(SafeAttributes::parseNonNegativeExtent(*wAttr, 80.0, nullptr));
    }
    return 96.0f;
}

void ImGuiRenderer::recordGeometryAndInteractions(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    const std::string& renderedText,
    RenderContext& ctx) {
    const ImVec2 rMin = ImGui::GetItemRectMin();
    const ImVec2 rMax = ImGui::GetItemRectMax();
    const double w = std::max(0.0, static_cast<double>(rMax.x - rMin.x));
    const double h = std::max(0.0, static_cast<double>(rMax.y - rMin.y));
    if (w > 0.0 && std::isfinite(w)) {
        m_lastNodeWidths[node.id] = static_cast<float>(w);
    }

    if (ctx.isLifecycleTemplate) {
        return;
    }

    if (ctx.geometry != nullptr && std::isfinite(rMin.x) && std::isfinite(rMin.y)) {
        const bridge::Rect box{static_cast<double>(rMin.x), static_cast<double>(rMin.y), w, h};
        const std::optional<std::string_view> txtOpt = renderedText.empty()
            ? std::nullopt
            : std::optional<std::string_view>(renderedText);
        ctx.geometry->updateNode(node.id, box, w > 0.0 && h > 0.0, ctx.nextZOrder++, std::nullopt, txtOpt);
    }

    // Hover tracking
    const bool hoveredNow = ImGui::IsItemHovered();
    const bool wasHovered = m_hoveredNodes.contains(node.id);
    if (hoveredNow != wasHovered) {
        if (hoveredNow) {
            m_hoveredNodes.insert(node.id);
        } else {
            m_hoveredNodes.erase(node.id);
        }
        if (ctx.session != nullptr) {
            (void)ctx.session->dispatchHover(node.id, hoveredNow, ctx.isFrozenSnapshot);
            if (style.hoverEventName.has_value()) {
                ctx.dispatchCustomEvent(
                    node,
                    *style.hoverEventName,
                    hoveredNow ? "{\"hovering\":true}" : "{\"hovering\":false}");
            }
        }
    }

    if (hoveredNow && style.tooltip.has_value() && !style.tooltip->empty()) {
        ImGui::SetTooltip("%s", style.tooltip->c_str());
    }

    if (style.tapEventName.has_value() && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        ctx.dispatchCustomEvent(node, *style.tapEventName, "{\"button\":0}");
    }

    // Bidirectional focus tracking (guard against echo loop with store focus generation)
    if (ImGui::IsItemFocused()) {
        if (!m_lastFocusedNode.has_value() || *m_lastFocusedNode != node.id) {
            m_lastFocusedNode = node.id;
            if (ctx.session != nullptr) {
                (void)ctx.session->dispatchFocus(node.id, ctx.isFrozenSnapshot);
            }
        }
    }

    // Programmatic ScrollIntoView
    if (node.pendingScrollIntoView.has_value()) {
        float ratio = 0.5f;
        switch (node.pendingScrollIntoView->anchor) {
        case bridge::ScrollAnchor::Top:
        case bridge::ScrollAnchor::Leading: ratio = 0.0f; break;
        case bridge::ScrollAnchor::Center:
        case bridge::ScrollAnchor::Nearest: ratio = 0.5f; break;
        case bridge::ScrollAnchor::Bottom:
        case bridge::ScrollAnchor::Trailing: ratio = 1.0f; break;
        }
        ImGui::SetScrollHereY(ratio);
        if (ctx.session != nullptr) {
            if (auto* mutNode = ctx.session->store().findNodeMutable(node.id)) {
                mutNode->pendingScrollIntoView.reset();
            }
        }
    }
}

void ImGuiRenderer::renderNode(const FyreNode& node, RenderContext& ctx) {
    if (node.kind == bridge::NodeKind::Comment || node.kind == bridge::NodeKind::DocumentType) {
        return;
    }
    if (node.kind == bridge::NodeKind::Text) {
        const std::string_view trimmed = SafeAttributes::trimAscii(node.textValue);
        if (!trimmed.empty()) {
            ImGui::TextUnformatted(trimmed.data(), trimmed.data() + trimmed.size());
        }
        return;
    }
    if (node.kind == bridge::NodeKind::Document || node.kind == bridge::NodeKind::DocumentFragment
        || node.kind == bridge::NodeKind::Template) {
        for (bridge::NodeId cid : node.childIds) {
            if (const FyreNode* ch = ctx.findNode(cid); ch != nullptr && !isTemplateSlotNode(*ch)) {
                renderNode(*ch, ctx);
            }
        }
        return;
    }

    // VML Core envelope tags (SPEC.md §3.2): <vml>/<body> pass through to children;
    // non-visual lowercase metadata tags (<head>, <title>, <link>, <style>, <meta>, <script>) are skipped.
    // Note: PascalCase <Link> and <Title> are distinct dialect elements and render normally below!
    if (node.tagName == "body" || node.tagName == "vml") {
        for (bridge::NodeId cid : node.childIds) {
            if (const FyreNode* ch = ctx.findNode(cid); ch != nullptr && !isTemplateSlotNode(*ch)) {
                renderNode(*ch, ctx);
            }
        }
        return;
    }
    if (node.tagName == "head" || node.tagName == "title" || node.tagName == "link"
        || node.tagName == "style" || node.tagName == "meta" || node.tagName == "script") {
        return;
    }

    NodeIdScopeGuard idGuard(node.id);

    // 1. Exact case-sensitive lookup (lock-free zero-copy when registry is frozen after engine.start()!)
    const RegisteredViewEntry* regPtr = nullptr;
    std::optional<RegisteredViewEntry> regFallbackStorage;
    if (ctx.registry != nullptr) {
        if (ctx.registry->isFrozen()) {
            regPtr = ctx.registry->lookupExactFrozen(node.tagName);
        } else {
            regFallbackStorage = ctx.registry->lookupExact(node.tagName);
            regPtr = regFallbackStorage ? &*regFallbackStorage : nullptr;
        }
    }

    if (regPtr == nullptr) {
        if (ctx.diagnostics != nullptr) {
            const auto suggestion = ctx.registry != nullptr ? ctx.registry->suggestTag(node.tagName) : std::nullopt;
            if (suggestion.has_value()) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Tag,
                    diag_code::kTagCaseMismatch,
                    "Unknown element <" + node.tagName + "> (case-sensitive lookup failed)",
                    node.summary(),
                    "Did you mean <" + *suggestion + ">?");
            } else {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Tag,
                    diag_code::kTagUnknown,
                    "Unregistered element <" + node.tagName + ">; rendering children transparently",
                    node.summary());
            }
        }
        ImGui::BeginGroup();
        for (bridge::NodeId cid : node.childIds) {
            if (const FyreNode* ch = ctx.findNode(cid); ch != nullptr && !isTemplateSlotNode(*ch)) {
                renderNode(*ch, ctx);
            }
        }
        ImGui::EndGroup();
        return;
    }

    // 2. Parse all 13 WAI-ARIA attributes + aria-live and expose in ARIA snapshot
    if (ctx.ariaSnapshotOut != nullptr) {
        (*ctx.ariaSnapshotOut)[node.id] = SafeAttributes::parseAria(
            node.attributes,
            regPtr->spec.defaultAriaRole,
            ctx.diagnostics,
            node.summary());
    }

    // 3. Resolve VSS & inline modifiers
    const ResolvedImGuiStyle& style = resolveNodeStyle(node, ctx);
    if (style.hidden || SafeAttributes::parsePresenceBool(node.attributes, "hidden")) {
        return;
    }

    const bool isDisabled = style.disabled
        || SafeAttributes::parsePresenceBool(node.attributes, "disabled")
        || ((node.interactionStates & bridge::InteractionBits::kDisabled) != 0u);

    // 4. Push scoped ImGui styles & colors (RAII-safe against custom view exceptions!)
    StyleScopeGuard styleGuard;
    styleGuard.beginDisabled(isDisabled);
    if (style.explicitId.has_value()) {
        styleGuard.pushExplicitId(*style.explicitId);
    }
    if (style.alpha.has_value()) styleGuard.pushVar(ImGuiStyleVar_Alpha, *style.alpha);
    if (style.framePadding.has_value()) {
        styleGuard.pushVar(ImGuiStyleVar_FramePadding, ImVec2(style.framePadding->x, style.framePadding->y));
    }
    if (style.windowPadding.has_value()) {
        styleGuard.pushVar(ImGuiStyleVar_WindowPadding, ImVec2(style.windowPadding->x, style.windowPadding->y));
    }
    if (style.itemSpacing.has_value()) {
        styleGuard.pushVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.itemSpacing->x, style.itemSpacing->y));
    }
    if (style.itemInnerSpacing.has_value()) {
        styleGuard.pushVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(style.itemInnerSpacing->x, style.itemInnerSpacing->y));
    }
    if (style.indentSpacing.has_value()) styleGuard.pushVar(ImGuiStyleVar_IndentSpacing, *style.indentSpacing);
    if (style.frameRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_FrameRounding, *style.frameRounding);
    else if (style.cornerRadius.has_value()) styleGuard.pushVar(ImGuiStyleVar_FrameRounding, *style.cornerRadius);
    if (style.windowRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_WindowRounding, *style.windowRounding);
    if (style.childRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_ChildRounding, *style.childRounding);
    else if (style.cornerRadius.has_value()) styleGuard.pushVar(ImGuiStyleVar_ChildRounding, *style.cornerRadius);
    if (style.popupRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_PopupRounding, *style.popupRounding);
    if (style.grabRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_GrabRounding, *style.grabRounding);
    if (style.tabRounding.has_value()) styleGuard.pushVar(ImGuiStyleVar_TabRounding, *style.tabRounding);
    if (style.frameBorderSize.has_value()) styleGuard.pushVar(ImGuiStyleVar_FrameBorderSize, *style.frameBorderSize);
    else if (style.borderSize.has_value()) styleGuard.pushVar(ImGuiStyleVar_FrameBorderSize, *style.borderSize);
    if (style.windowBorderSize.has_value()) styleGuard.pushVar(ImGuiStyleVar_WindowBorderSize, *style.windowBorderSize);
    if (style.childBorderSize.has_value()) styleGuard.pushVar(ImGuiStyleVar_ChildBorderSize, *style.childBorderSize);

    if (style.textColor.has_value()) styleGuard.pushCol(ImGuiCol_Text, *style.textColor);
    if (style.childBg.has_value()) styleGuard.pushCol(ImGuiCol_ChildBg, *style.childBg);
    if (style.windowBg.has_value()) styleGuard.pushCol(ImGuiCol_WindowBg, *style.windowBg);
    if (style.popupBg.has_value()) styleGuard.pushCol(ImGuiCol_PopupBg, *style.popupBg);
    if (style.buttonColor.has_value()) styleGuard.pushCol(ImGuiCol_Button, *style.buttonColor);
    if (style.buttonHoveredColor.has_value()) styleGuard.pushCol(ImGuiCol_ButtonHovered, *style.buttonHoveredColor);
    if (style.buttonActiveColor.has_value()) styleGuard.pushCol(ImGuiCol_ButtonActive, *style.buttonActiveColor);
    if (style.frameBg.has_value()) styleGuard.pushCol(ImGuiCol_FrameBg, *style.frameBg);
    if (style.frameBgHovered.has_value()) styleGuard.pushCol(ImGuiCol_FrameBgHovered, *style.frameBgHovered);
    if (style.frameBgActive.has_value()) styleGuard.pushCol(ImGuiCol_FrameBgActive, *style.frameBgActive);
    if (style.headerColor.has_value()) styleGuard.pushCol(ImGuiCol_Header, *style.headerColor);
    if (style.headerHoveredColor.has_value()) styleGuard.pushCol(ImGuiCol_HeaderHovered, *style.headerHoveredColor);
    if (style.headerActiveColor.has_value()) styleGuard.pushCol(ImGuiCol_HeaderActive, *style.headerActiveColor);
    if (style.borderColor.has_value()) styleGuard.pushCol(ImGuiCol_Border, *style.borderColor);
    if (style.accentColor.has_value()) {
        styleGuard.pushCol(ImGuiCol_SliderGrab, *style.accentColor);
        styleGuard.pushCol(ImGuiCol_SliderGrabActive, *style.accentColor);
        styleGuard.pushCol(ImGuiCol_CheckMark, *style.accentColor);
        styleGuard.pushCol(ImGuiCol_PlotHistogram, *style.accentColor);
        styleGuard.pushCol(ImGuiCol_PlotLines, *style.accentColor);
        styleGuard.pushCol(ImGuiCol_TabSelected, *style.accentColor);
    }

    // Resolve font family / bold / italic / monospace / fontSize
    ImFont* selectedFont = nullptr;
    if (style.fontFamily.has_value()) {
        const std::string lowerFam = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(*style.fontFamily));
        if (lowerFam == "monospace" || lowerFam == "mono" || lowerFam == "courier" || lowerFam == "menlo" || lowerFam == "cousine") {
            selectedFont = ctx.uiFonts.monospace;
        } else if (ctx.fontRegistry != nullptr) {
            const uint16_t weight = static_cast<uint16_t>(style.fontWeight.value_or(style.bold ? 700 : 400));
            const auto fstyle = style.italic ? bridge::FontStyle::Italic : bridge::FontStyle::Normal;
            if (const auto match = ctx.fontRegistry->matchFont(*style.fontFamily, weight, fstyle); match.has_value()) {
                selectedFont = match->imguiFont;
            }
        }
    }
    if (selectedFont == nullptr) {
        const bool wantBold = style.bold || (style.fontWeight.has_value() && *style.fontWeight >= 600);
        if (style.monospace && ctx.uiFonts.monospace != nullptr) {
            selectedFont = ctx.uiFonts.monospace;
        } else if (wantBold && style.italic && ctx.uiFonts.boldItalic != nullptr) {
            selectedFont = ctx.uiFonts.boldItalic;
        } else if (wantBold && ctx.uiFonts.bold != nullptr) {
            selectedFont = ctx.uiFonts.bold;
        } else if (style.italic && ctx.uiFonts.italic != nullptr) {
            selectedFont = ctx.uiFonts.italic;
        }
    }
    if (selectedFont != nullptr || style.fontSize.has_value()) {
        styleGuard.pushFont(selectedFont, style.fontSize.value_or(0.0f));
    }

    // Optional .searchable($binding) modifier bar
    if (style.searchBindingAttr.has_value() && !style.searchBindingAttr->empty()) {
        const std::string& bindAttr = *style.searchBindingAttr;
        const std::string auth(node.attribute(bindAttr).value_or(""));
        auto& sbuf = m_searchBuffers[node.id];
        const std::string searchId = "##search_" + std::to_string(node.id);
        const ImGuiID swid = ImGui::GetID(searchId.c_str());
        if (ImGui::GetActiveID() != swid && sbuf != auth) {
            sbuf = auth;
        }
        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth("", std::nullopt));
        if (detail::inputTextWithHintStdString(searchId.c_str(), "Search...", sbuf)) {
            ctx.dispatchAttributeMutation(
                node,
                bindAttr,
                sbuf,
                bindAttr + "Changed",
                std::string("{\"value\":") + escapeJsonString(sbuf) + "}");
        }
    }

    // Programmatic focus hand-off (SetFocus)
    if (ctx.pendingProgrammaticFocus.has_value() && *ctx.pendingProgrammaticFocus == node.id) {
        ImGui::SetKeyboardFocusHere();
        ctx.pendingProgrammaticFocus.reset();
    }

    // 5. Custom View Builder with Fault Isolation (FYRE-VIEW-001)
    if (regPtr->isCustom && regPtr->customBuilder) {
        ImGui::BeginGroup();
        try {
            regPtr->customBuilder(node, ctx);
        } catch (const std::exception& ex) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::View,
                    diag_code::kViewException,
                    "Custom view <" + node.tagName + "> threw exception: " + ex.what(),
                    node.summary());
            }
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "[View Error: <%s>]", node.tagName.c_str());
        } catch (...) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::View,
                    diag_code::kViewException,
                    "Custom view <" + node.tagName + "> threw unknown exception",
                    node.summary());
            }
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "[View Error: <%s>]", node.tagName.c_str());
        }
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, node.tagName, ctx);
        return;
    }

    // 6. Built-in Dear ImGui Element Renderer
    renderBuiltInElement(node, style, ctx);

    // 7. Handle declarative $binding sheet / fullScreenCover modifier slots
    auto renderBoundModalSlot = [&](const std::optional<std::string>& bindingAttr,
                                    const std::optional<std::string>& slotName,
                                    const char* popupPrefix) {
        if (!bindingAttr.has_value()) {
            return;
        }
        const bool isPresented = SafeAttributes::parseExplicitBool(node.attributes, *bindingAttr, false);
        if (!isPresented) {
            return;
        }
        const std::string popupId = std::string(popupPrefix) + "#" + std::to_string(node.id);
        ImGui::OpenPopup(popupId.c_str());
        bool open = true;
        if (ImGui::BeginPopupModal(popupId.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (slotName.has_value()) {
                if (const FyreNode* slot = ctx.findTemplateSlot(node, *slotName)) {
                    renderNode(*slot, ctx);
                } else if (ctx.diagnostics != nullptr) {
                    ctx.diagnostics->emit(
                        DiagnosticSeverity::Warning,
                        DiagnosticCategory::Tag,
                        diag_code::kTagSlotOrReserved,
                        "Missing referenced template slot ':" + *slotName + "'",
                        node.summary());
                }
            }
            if (ImGui::Button("Dismiss")) {
                open = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (!open) {
            ctx.dispatchAttributeMutation(
                node,
                *bindingAttr,
                "false",
                *bindingAttr + "Changed",
                "{\"value\":false}");
        }
    };
    renderBoundModalSlot(style.sheetBindingAttr, style.sheetSlotName, "Sheet");
    renderBoundModalSlot(style.coverBindingAttr, style.coverSlotName, "FullScreenCover");
}

void ImGuiRenderer::renderBuiltInElement(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx) {
    const std::string_view tag = node.tagName;

    auto renderChildrenList = [&](bool horizontal, float spacing, bool wrapHorizontal = false) {
        ImGuiWindow* win = ImGui::GetCurrentWindow();
        const float maxRightX = (win != nullptr)
            ? win->WorkRect.Max.x
            : (ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x);
        const float gap = spacing >= 0.0f ? spacing : ImGui::GetStyle().ItemSpacing.x;

        bool first = true;
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch == nullptr || isTemplateSlotNode(*ch)) {
                continue;
            }
            if (!first) {
                if (horizontal) {
                    if (wrapHorizontal) {
                        const float lastRight = ImGui::GetItemRectMax().x;
                        const float nextEstW = estimateChildWidth(*ch, ctx);
                        if (lastRight + gap + nextEstW <= maxRightX) {
                            ImGui::SameLine(0.0f, gap);
                        }
                    } else {
                        ImGui::SameLine(0.0f, spacing >= 0.0f ? spacing : -1.0f);
                    }
                } else if (spacing > 0.0f) {
                    ImGui::Dummy(ImVec2(0.0f, spacing));
                }
            }
            first = false;
            renderNode(*ch, ctx);
        }
    };

    // ---- Layout & Containers ----
    if (tag == "VStack" || tag == "Group" || tag == "Form" || tag == "NavigationStack" || tag == "DockSpace") {
        const float spacing = node.attribute("spacing").has_value()
            ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("spacing"), 6.0, ctx.diagnostics, node.summary(), "spacing"))
            : -1.0f;
        const bool drawBox = style.bgColor.has_value() || style.borderColor.has_value()
            || style.paddingTop.has_value() || style.paddingBottom.has_value()
            || style.paddingLeft.has_value() || style.paddingRight.has_value();
        const float padLeft = style.paddingLeft.value_or(drawBox ? 10.0f : 0.0f);
        const float padRight = style.paddingRight.value_or(padLeft);
        const float padTop = style.paddingTop.value_or(drawBox ? 8.0f : 0.0f);
        const float padBottom = style.paddingBottom.value_or(padTop);

        if (drawBox) {
            const float availW = std::max(60.0f, ImGui::GetContentRegionAvail().x);
            const float targetW = applyDimConstraints(
                style.width.value_or(availW),
                style.minWidth,
                style.maxWidth);
            const float boxW = std::min(targetW, availW);
            const ImVec2 startScreen = ImGui::GetCursorScreenPos();

            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImDrawListSplitter splitter;
            splitter.Split(dl, 2);
            splitter.SetCurrentChannel(dl, 1);

            ImGui::BeginGroup();
            if (padTop > 0.0f) ImGui::Dummy(ImVec2(boxW, padTop));
            if (padLeft > 0.0f) ImGui::Indent(padLeft);
            {
                WorkRectRightPadGuard rightPadGuard(startScreen.x + boxW - padRight);
                renderChildrenList(false, spacing);
            }
            if (padLeft > 0.0f) ImGui::Unindent(padLeft);
            if (padBottom > 0.0f) ImGui::Dummy(ImVec2(0.0f, padBottom));
            ImGui::EndGroup();

            ImVec2 bMin(startScreen.x, ImGui::GetItemRectMin().y);
            ImVec2 bMax(startScreen.x + boxW, ImGui::GetItemRectMax().y);
            if (style.height.has_value() || style.minHeight.has_value()) {
                const float minH = applyDimConstraints(style.height.value_or(0.0f), style.minHeight, style.maxHeight);
                bMax.y = std::max(bMax.y, bMin.y + minH);
            }
            const float radius = style.cornerRadius.value_or(style.childRounding.value_or(8.0f));
            splitter.SetCurrentChannel(dl, 0);
            if (style.bgColor.has_value()) {
                dl->AddRectFilled(bMin, bMax, toImU32(*style.bgColor), radius);
            }
            if (style.borderColor.has_value()) {
                dl->AddRect(bMin, bMax, toImU32(*style.borderColor), radius, 0, style.borderSize.value_or(1.0f));
            }
            splitter.Merge(dl);
        } else {
            ImGui::BeginGroup();
            renderChildrenList(false, spacing);
            ImGui::EndGroup();
        }
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Flow") {
        const float spacing = node.attribute("spacing").has_value()
            ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("spacing"), 8.0, ctx.diagnostics, node.summary(), "spacing"))
            : 8.0f;
        ImGui::BeginGroup();
        renderChildrenList(true, spacing, /*wrapHorizontal=*/true);
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "HStack") {
        const float spacing = node.attribute("spacing").has_value()
            ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("spacing"), 8.0, ctx.diagnostics, node.summary(), "spacing"))
            : 8.0f;
        const bool wrap = SafeAttributes::parseExplicitBool(node.attributes, "wrap", false);
        ImGui::BeginGroup();
        renderChildrenList(true, spacing, wrap);
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "ZStack") {
        ImGui::BeginGroup();
        const ImVec2 startPos = ImGui::GetCursorPos();
        ImVec2 maxExtent = startPos;
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
            ImGui::SetCursorPos(startPos);
            renderNode(*ch, ctx);
            const ImVec2 itemSz = ImGui::GetItemRectSize();
            const ImVec2 end = ImGui::GetCursorPos();
            maxExtent.x = std::max(maxExtent.x, startPos.x + itemSz.x);
            maxExtent.y = std::max(maxExtent.y, std::max(end.y, startPos.y + itemSz.y));
        }
        const float zW = std::max(0.0f, maxExtent.x - startPos.x);
        const float zH = std::max(0.0f, maxExtent.y - startPos.y);
        ImGui::SetCursorPos(startPos);
        ImGui::Dummy(ImVec2(zW, zH));
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Window" || tag == "Child" || tag == "ScrollView" || tag == "List") {
        float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), 0.0, ctx.diagnostics, node.summary(), "width"))
                : 0.0f);
        float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 0.0, ctx.diagnostics, node.summary(), "height"))
                : (style.fillHeight ? std::max(120.0f, ImGui::GetContentRegionAvail().y) : (tag == "ScrollView" || tag == "List" ? 220.0f : 0.0f)));
        if (w > 0.0f) w = applyDimConstraints(w, style.minWidth, style.maxWidth);
        if (h > 0.0f) h = applyDimConstraints(h, style.minHeight, style.maxHeight);

        ImGuiChildFlags cflags = ImGuiChildFlags_AutoResizeY;
        if (h > 0.0f) {
            cflags = ImGuiChildFlags_None;
        }
        if (SafeAttributes::parseExplicitBool(node.attributes, "border", tag == "Child" || tag == "Window" || tag == "ScrollView")) {
            cflags |= ImGuiChildFlags_Borders;
        }
        if (style.minWidth.has_value() || style.maxWidth.has_value() || style.minHeight.has_value() || style.maxHeight.has_value()) {
            ImGui::SetNextWindowSizeConstraints(
                ImVec2(style.minWidth.value_or(0.0f), style.minHeight.value_or(0.0f)),
                ImVec2(style.maxWidth.value_or(FLT_MAX), style.maxHeight.value_or(FLT_MAX)));
        }
        const std::string cidStr = "##" + node.tagName + "_" + std::to_string(node.id);
        if (ImGui::BeginChild(cidStr.c_str(), ImVec2(w, h), cflags)) {
            if (node.pendingScrollTo.has_value()) {
                ImGui::SetScrollX(static_cast<float>(node.pendingScrollTo->x));
                ImGui::SetScrollY(static_cast<float>(node.pendingScrollTo->y));
                if (ctx.session != nullptr) {
                    if (auto* mutNode = ctx.session->store().findNodeMutable(node.id)) {
                        mutNode->pendingScrollTo.reset();
                    }
                }
            }
            if (const auto title = node.attribute("title"); title.has_value() && !title->empty() && tag == "Window") {
                ImGui::SeparatorText(std::string(*title).c_str());
            }
            renderChildrenList(false, 4.0f);

            if (ctx.geometry != nullptr && !ctx.isLifecycleTemplate) {
                const ImVec2 winSz = ImGui::GetWindowSize();
                bridge::ScrollMetrics sm{
                    static_cast<double>(ImGui::GetScrollX()),
                    static_cast<double>(ImGui::GetScrollY()),
                    static_cast<double>(winSz.x + ImGui::GetScrollMaxX()),
                    static_cast<double>(winSz.y + ImGui::GetScrollMaxY()),
                    static_cast<double>(winSz.x),
                    static_cast<double>(winSz.y),
                };
                ctx.geometry->updateScroll(node.id, sm);
            }
        }
        ImGui::EndChild();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Card" || tag == "Section" || tag == "GroupBox") {
        const float availW = std::max(80.0f, ImGui::GetContentRegionAvail().x);
        float cardW = style.width.has_value() ? std::min(*style.width, availW) : availW;
        cardW = std::min(availW, applyDimConstraints(cardW, style.minWidth, style.maxWidth));
        const ImVec2 startScreen = ImGui::GetCursorScreenPos();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImDrawListSplitter splitter;
        splitter.Split(dl, 2);
        splitter.SetCurrentChannel(dl, 1);

        const float padLeft = style.paddingLeft.value_or(14.0f);
        const float padRight = style.paddingRight.value_or(padLeft);
        const float padTop = style.paddingTop.value_or(12.0f);
        const float padBottom = style.paddingBottom.value_or(padTop);
        const float innerW = std::max(40.0f, cardW - padLeft - padRight);
        const float wrapLocalX = ImGui::GetCursorPosX() + padLeft + innerW;

        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(wrapLocalX);
        ImGui::Dummy(ImVec2(cardW, padTop));
        ImGui::Indent(padLeft);
        {
            WorkRectRightPadGuard rightPadGuard(startScreen.x + cardW - padRight);

            if (const auto title = node.attribute("title").has_value()
                    ? node.attribute("title")
                    : (node.attribute("header").has_value() ? node.attribute("header") : node.attribute("label"));
                title.has_value() && !title->empty()) {
                ImGui::PushFont(ctx.uiFonts.bold, ImGui::GetStyle().FontSizeBase * 1.08f);
                ImGui::TextColored(
                    ctx.darkMode ? ImVec4(0.95f, 0.97f, 1.0f, 1.0f) : ImVec4(0.08f, 0.12f, 0.20f, 1.0f),
                    "%s",
                    std::string(*title).c_str());
                ImGui::PopFont();
                if (const auto sub = node.attribute("subtitle"); sub.has_value() && !sub->empty()) {
                    ImGui::TextColored(
                        ctx.darkMode ? ImVec4(0.60f, 0.68f, 0.80f, 1.0f) : ImVec4(0.36f, 0.43f, 0.54f, 1.0f),
                        "%s",
                        std::string(*sub).c_str());
                }
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
            }

            renderChildrenList(false, 6.0f);

            if (const auto footer = node.attribute("footer"); footer.has_value() && !footer->empty()) {
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                ImGui::TextColored(
                    ctx.darkMode ? ImVec4(0.55f, 0.62f, 0.72f, 1.0f) : ImVec4(0.40f, 0.46f, 0.56f, 1.0f),
                    "%s",
                    std::string(*footer).c_str());
            }
        }
        ImGui::Unindent(padLeft);
        ImGui::Dummy(ImVec2(0.0f, padBottom));
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        const ImVec2 itemMin = ImGui::GetItemRectMin();
        const ImVec2 itemMax = ImGui::GetItemRectMax();
        const ImVec2 pMin(startScreen.x, itemMin.y);
        ImVec2 pMax(startScreen.x + cardW, itemMax.y);
        if (style.height.has_value() || style.minHeight.has_value()) {
            const float targetH = applyDimConstraints(style.height.value_or(0.0f), style.minHeight, style.maxHeight);
            pMax.y = std::max(pMax.y, pMin.y + targetH);
        }

        const float rounding = style.cornerRadius.value_or(style.childRounding.value_or(10.0f));
        const ImU32 bgCol = style.bgColor.has_value()
            ? toImU32(*style.bgColor)
            : (ctx.darkMode ? IM_COL32(26, 32, 46, 245) : IM_COL32(246, 248, 252, 255));
        const ImU32 borderCol = style.borderColor.has_value()
            ? toImU32(*style.borderColor)
            : (ctx.darkMode ? IM_COL32(58, 70, 96, 220) : IM_COL32(205, 213, 225, 255));

        splitter.SetCurrentChannel(dl, 0);
        dl->AddRectFilled(pMin, pMax, bgCol, rounding);
        dl->AddRect(pMin, pMax, borderCol, rounding, 0, style.borderSize.value_or(1.0f));
        splitter.Merge(dl);

        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Grid" || tag == "VGrid" || tag == "HGrid") {
        int cols = 2;
        if (const auto c = node.attribute("columns"); c.has_value()) {
            cols = static_cast<int>(SafeAttributes::parseFiniteDouble(*c, 2.0, ctx.diagnostics, node.summary(), "columns"));
        }
        if (cols < 1) cols = 1;
        if (cols > 64) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::View,
                    diag_code::kViewStructural,
                    "Grid column count exceeded ImGui 64-column maximum; clamped to 64",
                    node.summary());
            }
            cols = 64;
        }
        const std::string tblId = "##Grid_" + std::to_string(node.id);
        if (ImGui::BeginTable(tblId.c_str(), cols, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
            int colIdx = 0;
            for (bridge::NodeId cid : node.childIds) {
                const FyreNode* ch = ctx.findNode(cid);
                if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
                if (colIdx % cols == 0) {
                    ImGui::TableNextRow();
                }
                ImGui::TableSetColumnIndex(colIdx % cols);
                renderNode(*ch, ctx);
                ++colIdx;
            }
            ImGui::EndTable();
        }
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "NavigationSplitView") {
        const float availW = std::max(240.0f, ImGui::GetContentRegionAvail().x);
        const float sideW = std::clamp(
            static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                node.attribute("sidebarWidth").value_or("220"), 220.0, ctx.diagnostics, node.summary(), "sidebarWidth")),
            120.0f,
            std::max(140.0f, availW * 0.6f));
        const FyreNode* sidebar = ctx.findTemplateSlot(node, "sidebar");
        const FyreNode* detail = ctx.findTemplateSlot(node, "detail");
        const std::string sideId = "##SplitSidebar_" + std::to_string(node.id);
        const std::string detailId = "##SplitDetail_" + std::to_string(node.id);
        const float h = style.height.value_or(240.0f);

        ImGui::SetNextWindowSizeConstraints(ImVec2(120.0f, -1.0f), ImVec2(std::max(160.0f, availW - 140.0f), FLT_MAX));
        if (ImGui::BeginChild(sideId.c_str(), ImVec2(sideW, h), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
            if (sidebar != nullptr) renderNode(*sidebar, ctx);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild(detailId.c_str(), ImVec2(0.0f, h), ImGuiChildFlags_Borders)) {
            if (detail != nullptr) {
                renderNode(*detail, ctx);
            } else {
                renderChildrenList(false, 4.0f);
            }
        }
        ImGui::EndChild();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "CollapsingHeader" || tag == "DisclosureGroup") {
        const std::string title(node.attribute("title").value_or(node.attribute("label").value_or("Section")));
        const bool defaultOpen = SafeAttributes::parseExplicitBool(node.attributes, "defaultOpen", false)
            || SafeAttributes::parseExplicitBool(node.attributes, "isExpanded", false)
            || (node.controlState.tag == bridge::ControlStateSchema::Checked && node.controlState.checkedValue);
        const ImGuiTreeNodeFlags flags = defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if (ImGui::CollapsingHeader(title.c_str(), flags)) {
            ImGui::Indent(10.0f);
            renderChildrenList(false, 4.0f);
            ImGui::Unindent(10.0f);
        }
        recordGeometryAndInteractions(node, style, title, ctx);
        return;
    }

    if (tag == "TreeNode") {
        const std::string label(node.attribute("label").value_or(node.attribute("title").value_or("Item")));
        const bool defaultOpen = SafeAttributes::parseExplicitBool(node.attributes, "defaultOpen", false)
            || SafeAttributes::parseExplicitBool(node.attributes, "isExpanded", false);
        const ImGuiTreeNodeFlags flags = defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if (ImGui::TreeNodeEx(label.c_str(), flags)) {
            renderChildrenList(false, 2.0f);
            ImGui::TreePop();
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "TabBar" || tag == "TabView") {
        const std::string barId = "##TabBar_" + std::to_string(node.id);
        std::string controlledSel;
        if (node.controlState.tag == bridge::ControlStateSchema::Selection && !node.controlState.listValues.empty()) {
            controlledSel = node.controlState.listValues.front();
        } else if (const auto sel = node.attribute("selected"); sel.has_value()) {
            controlledSel = std::string(*sel);
        } else if (const auto sel = node.attribute("selection"); sel.has_value()) {
            controlledSel = std::string(*sel);
        }

        auto& tbState = m_tabStates[node.id];
        const bool applyControlledNow = !controlledSel.empty()
            && (!tbState.initialized || controlledSel != tbState.lastControlledValue);
        if (applyControlledNow) {
            tbState.lastControlledValue = controlledSel;
        }

        std::string activeThisFrame;
        if (ImGui::BeginTabBar(barId.c_str())) {
            for (bridge::NodeId cid : node.childIds) {
                const FyreNode* ch = ctx.findNode(cid);
                if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
                if (ch->tagName == "TabItem" || ch->tagName == "Tab") {
                    NodeIdScopeGuard tabIdGuard(ch->id);
                    const std::string title(ch->attribute("title").value_or(ch->attribute("label").value_or("Tab")));
                    const std::string val(ch->attribute("value").value_or(title));
                    const std::string tabLabel = title + "###tab_" + std::to_string(ch->id);
                    ImGuiTabItemFlags tflags = ImGuiTabItemFlags_None;
                    if (applyControlledNow && val == controlledSel) {
                        tflags |= ImGuiTabItemFlags_SetSelected;
                    }
                    const bool isSelected = ImGui::BeginTabItem(tabLabel.c_str(), nullptr, tflags);
                    // Record tab item rect in geometry snapshot so tests/DevTools can locate tab headers
                    if (ctx.geometry != nullptr && !ctx.isLifecycleTemplate) {
                        const ImVec2 tMin = ImGui::GetItemRectMin();
                        const ImVec2 tMax = ImGui::GetItemRectMax();
                        const double tw = std::max(0.0, static_cast<double>(tMax.x - tMin.x));
                        const double th = std::max(0.0, static_cast<double>(tMax.y - tMin.y));
                        ctx.geometry->updateNode(
                            ch->id,
                            bridge::Rect{static_cast<double>(tMin.x), static_cast<double>(tMin.y), tw, th},
                            tw > 0.0 && th > 0.0,
                            ctx.nextZOrder++,
                            std::nullopt,
                            title);
                    }
                    if (isSelected) {
                        activeThisFrame = val;
                        for (bridge::NodeId gcid : ch->childIds) {
                            if (const FyreNode* gch = ctx.findNode(gcid); gch != nullptr && !isTemplateSlotNode(*gch)) {
                                renderNode(*gch, ctx);
                            }
                        }
                        ImGui::EndTabItem();
                    }
                } else {
                    renderNode(*ch, ctx);
                }
            }
            ImGui::EndTabBar();
        }

        if (!activeThisFrame.empty()) {
            if (!tbState.initialized) {
                tbState.activeValue = activeThisFrame;
                tbState.initialized = true;
            } else if (activeThisFrame != tbState.activeValue) {
                tbState.activeValue = activeThisFrame;
                if (!applyControlledNow || activeThisFrame != controlledSel) {
                    tbState.lastControlledValue = activeThisFrame;
                    ctx.dispatchEditControl(node, bridge::ControlState::selection({activeThisFrame}));
                }
            }
        }
        recordGeometryAndInteractions(node, style, activeThisFrame, ctx);
        return;
    }

    if (tag == "Table") {
        std::vector<const FyreNode*> cols;
        std::vector<const FyreNode*> rows;
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch == nullptr) continue;
            if (ch->tagName == "TableColumn") cols.push_back(ch);
            else if (ch->tagName == "TableRow") rows.push_back(ch);
        }
        int colCount = static_cast<int>(cols.size());
        if (colCount == 0 && node.attribute("columns").has_value()) {
            colCount = static_cast<int>(SafeAttributes::parseFiniteDouble(*node.attribute("columns"), 1.0, ctx.diagnostics, node.summary(), "columns"));
        }
        if (colCount <= 0) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::View,
                    diag_code::kViewStructural,
                    "<Table> has 0 columns; falling back to 1 column",
                    node.summary());
            }
            colCount = 1;
        }
        if (colCount > 64) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::View,
                    diag_code::kViewStructural,
                    "<Table> exceeded 64-column Dear ImGui limit; truncated to 64",
                    node.summary());
            }
            colCount = 64;
        }
        const std::string tblId = "##Table_" + std::to_string(node.id);
        const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable(tblId.c_str(), colCount, tflags)) {
            if (!cols.empty()) {
                for (int i = 0; i < colCount; ++i) {
                    const std::string hTitle(cols[static_cast<size_t>(i)]->attribute("title").value_or("Col"));
                    ImGui::TableSetupColumn(hTitle.c_str());
                }
                ImGui::TableHeadersRow();
            }
            for (const FyreNode* row : rows) {
                ImGui::TableNextRow();
                int ci = 0;
                for (bridge::NodeId cellId : row->childIds) {
                    if (ci >= colCount) break;
                    const FyreNode* cell = ctx.findNode(cellId);
                    if (cell == nullptr || isTemplateSlotNode(*cell)) continue;
                    ImGui::TableSetColumnIndex(ci++);
                    renderNode(*cell, ctx);
                }
            }
            ImGui::EndTable();
        }
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "MenuBar") {
        if (ImGui::BeginMenuBar()) {
            renderChildrenList(true, 4.0f);
            ImGui::EndMenuBar();
        }
        return;
    }

    if (tag == "Menu") {
        const std::string label(node.attribute("label").value_or(node.attribute("title").value_or("Menu")));
        if (ImGui::Button(label.c_str())) {
            ImGui::OpenPopup("##FyreMenuPopup");
        }
        if (ImGui::BeginPopup("##FyreMenuPopup")) {
            renderChildrenList(false, 2.0f);
            ImGui::EndPopup();
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "MenuItem") {
        const std::string label(node.attribute("label").value_or(node.attribute("title").value_or(ctx.collectText(node))));
        const std::string shortcut(node.attribute("shortcut").value_or(""));
        if (ImGui::MenuItem(label.c_str(), shortcut.empty() ? nullptr : shortcut.c_str())) {
            ctx.dispatchActivate(node);
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Popup" || tag == "Modal" || tag == "Dialog") {
        const bool hasOpenAttr = SafeAttributes::parseExplicitBool(node.attributes, "open", false);
        const bool hasIsPresentedAttr = SafeAttributes::parseExplicitBool(node.attributes, "isPresented", false);
        const bool hasControlChecked = (node.controlState.tag == bridge::ControlStateSchema::Checked
                                        && node.controlState.checkedValue);
        const bool isOpen = hasOpenAttr || hasIsPresentedAttr || hasControlChecked;
        if (isOpen) {
            const std::string title(node.attribute("title").value_or("Dialog"));
            const std::string popupId = title + "##Modal_" + std::to_string(node.id);
            ImGui::OpenPopup(popupId.c_str());
            bool openFlag = true;
            if (ImGui::BeginPopupModal(popupId.c_str(), &openFlag, ImGuiWindowFlags_AlwaysAutoResize)) {
                if (const auto msg = node.attribute("message"); msg.has_value() && !msg->empty()) {
                    ImGui::TextWrapped("%s", std::string(*msg).c_str());
                }
                renderChildrenList(false, 6.0f);
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                if (ImGui::Button("Close")) {
                    openFlag = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (!openFlag) {
                if (hasIsPresentedAttr) {
                    ctx.dispatchAttributeMutation(node, "isPresented", "false", "isPresentedChanged", "{\"value\":false}");
                }
                if (hasOpenAttr) {
                    ctx.dispatchAttributeMutation(node, "open", "false", "openChanged", "{\"value\":false}");
                }
                if (hasControlChecked) {
                    ctx.dispatchEditControl(node, bridge::ControlState::checked(false));
                }
            }
        }
        return;
    }

    if (tag == "Tooltip") {
        if (ImGui::IsItemHovered()) {
            const std::string txt(node.attribute("text").value_or(ctx.collectText(node)));
            ImGui::SetTooltip("%s", txt.c_str());
        }
        return;
    }

    if (tag == "Spacer") {
        const float w = style.width.value_or(
            static_cast<float>(SafeAttributes::parseNonNegativeExtent(node.attribute("width").value_or("0"), 0.0, ctx.diagnostics, node.summary(), "width")));
        const float h = style.height.value_or(
            static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                node.attribute("height").value_or(node.attribute("size").value_or("8")), 8.0, ctx.diagnostics, node.summary(), "height")));
        ImGui::Dummy(ImVec2(w, h));
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Divider" || tag == "Separator") {
        const std::string lbl(node.attribute("label").value_or(node.attribute("text").value_or("")));
        if (!lbl.empty()) {
            ImGui::SeparatorText(lbl.c_str());
        } else {
            ImGui::Separator();
        }
        recordGeometryAndInteractions(node, style, lbl, ctx);
        return;
    }

    // ---- Typography & Display ----
    if (tag == "Markdown") {
        std::string text = ctx.collectText(node);
        if (text.empty() && node.attribute("content").has_value()) {
            text = std::string(*node.attribute("content"));
        }
        if (style.lineLimit.has_value()) {
            text = truncateLineLimit(text, *style.lineLimit);
        }
        detail::renderMarkdownBlock(text, style, ctx);
        drawTextDecorations(style);
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Text") {
        std::string text = ctx.collectText(node);
        if (text.empty() && node.attribute("content").has_value()) {
            text = std::string(*node.attribute("content"));
        }
        // Zero-JS lifecycle context substitution (SPEC.md §9.4)
        if (ctx.isLifecycleTemplate) {
            if (const auto ctxKey = node.attribute("context"); ctxKey.has_value()) {
                if (*ctxKey == "errorMessage" && !ctx.lifecycleValues.errorMessage.empty()) {
                    text = ctx.lifecycleValues.errorMessage;
                } else if (*ctxKey == "statusCode" && !ctx.lifecycleValues.statusCode.empty()) {
                    text = ctx.lifecycleValues.statusCode;
                } else if (*ctxKey == "failedURL" && !ctx.lifecycleValues.failedUrl.empty()) {
                    text = ctx.lifecycleValues.failedUrl;
                }
            }
        }
        if (style.lineLimit.has_value()) {
            text = truncateLineLimit(text, *style.lineLimit);
        }
        const std::string_view alignSpec = !style.textAlign.empty() ? std::string_view(style.textAlign) : std::string_view(style.alignment);
        if (!alignSpec.empty()) {
            applyHorizontalAlignment(ImGui::CalcTextSize(text.c_str()).x, alignSpec);
        }
        if (style.wrapText || text.size() > 56) {
            ImGui::TextWrapped("%s", text.c_str());
        } else {
            ImGui::TextUnformatted(text.c_str());
        }
        drawTextDecorations(style);
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Heading" || tag == "Title") {
        std::string text = ctx.collectText(node);
        if (style.lineLimit.has_value()) {
            text = truncateLineLimit(text, *style.lineLimit);
        }
        int level = 1;
        if (const auto lv = node.attribute("level"); lv.has_value()) {
            level = std::clamp(
                static_cast<int>(SafeAttributes::parseFiniteDouble(*lv, 1.0, ctx.diagnostics, node.summary(), "level")),
                1,
                6);
        }
        const float base = ImGui::GetStyle().FontSizeBase;
        const float scale = (level == 1) ? 1.50f : (level == 2 ? 1.28f : (level == 3 ? 1.14f : 1.05f));
        const float targetSz = style.fontSize.value_or(base * scale);
        ImFont* headingFont = (style.italic && ctx.uiFonts.boldItalic != nullptr)
            ? ctx.uiFonts.boldItalic
            : (ctx.uiFonts.bold != nullptr ? ctx.uiFonts.bold : nullptr);
        ImGui::PushFont(headingFont, targetSz);
        const std::string_view alignSpec = !style.textAlign.empty() ? std::string_view(style.textAlign) : std::string_view(style.alignment);
        if (!alignSpec.empty()) {
            applyHorizontalAlignment(ImGui::CalcTextSize(text.c_str()).x, alignSpec);
        }
        ImGui::TextWrapped("%s", text.c_str());
        drawTextDecorations(style);
        ImGui::PopFont();
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Label") {
        const std::string icon(node.attribute("icon").value_or(node.attribute("systemName").value_or("")));
        const std::string title(node.attribute("title").value_or(ctx.collectText(node)));
        const std::string combined = icon.empty() ? title : ("[" + icon + "] " + title);
        ImGui::TextUnformatted(combined.c_str());
        drawTextDecorations(style);
        recordGeometryAndInteractions(node, style, combined, ctx);
        return;
    }

    if (tag == "Badge") {
        const std::string text(node.attribute("text").value_or(ctx.collectText(node)));
        const std::string variant = SafeAttributes::toLowerAscii(node.attribute("variant").value_or("accent"));
        ImU32 bg = IM_COL32(249, 115, 22, 230);
        ImU32 fg = IM_COL32(255, 255, 255, 255);
        if (variant == "success" || variant == "green") bg = IM_COL32(22, 163, 74, 230);
        else if (variant == "warning" || variant == "amber") { bg = IM_COL32(234, 179, 8, 240); fg = IM_COL32(15, 23, 42, 255); }
        else if (variant == "danger" || variant == "destructive" || variant == "error") bg = IM_COL32(220, 38, 38, 230);
        else if (variant == "info" || variant == "blue") bg = IM_COL32(37, 99, 235, 230);
        else if (variant == "neutral" || variant == "muted") bg = IM_COL32(71, 85, 105, 230);
        if (style.bgColor.has_value()) bg = toImU32(*style.bgColor);
        if (style.textColor.has_value()) fg = toImU32(*style.textColor);

        const ImVec2 tsz = ImGui::CalcTextSize(text.c_str());
        const ImVec2 pad(9.0f, 3.5f);
        const ImVec2 sz(tsz.x + pad.x * 2.0f, tsz.y + pad.y * 2.0f);
        if (!style.alignment.empty()) {
            applyHorizontalAlignment(sz.x, style.alignment);
        }
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(pos, ImVec2(pos.x + sz.x, pos.y + sz.y), bg, style.cornerRadius.value_or(sz.y * 0.5f));
        dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), fg, text.c_str());
        ImGui::Dummy(sz);
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "ContentUnavailableView") {
        const std::string title(node.attribute("title").value_or("Content Unavailable"));
        const std::string desc(node.attribute("description").value_or(ctx.collectText(node)));
        ImGui::BeginGroup();
        ImGui::PushFont(ctx.uiFonts.bold, ImGui::GetStyle().FontSizeBase * 1.20f);
        ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.28f, 1.0f), "%s", title.c_str());
        ImGui::PopFont();
        if (!desc.empty()) {
            ImGui::TextWrapped("%s", desc.c_str());
        }
        if (const FyreNode* actions = ctx.findTemplateSlot(node, "actions")) {
            renderNode(*actions, ctx);
        }
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, title, ctx);
        return;
    }

    // ---- Buttons & Links ----
    if (tag == "Button" || tag == "SmallButton" || tag == "NavigationLink" || tag == "ShareLink") {
        std::string label = ctx.collectText(node);
        if (label.empty()) {
            label = std::string(node.attribute("title").value_or(node.attribute("label").value_or("Button")));
        }
        const std::string variant = SafeAttributes::toLowerAscii(
            node.attribute("variant").value_or(node.attribute("role").value_or("")));

        StyleScopeGuard btnGuard;
        if (!style.buttonColor.has_value()) {
            if (variant == "primary" || variant == "accent") {
                const RgbaColor ac = style.accentColor.value_or(RgbaColor{0.95f, 0.42f, 0.10f, 1.0f});
                btnGuard.pushCol(ImGuiCol_Button, ac);
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {std::min(1.0f, ac.r + 0.06f), std::min(1.0f, ac.g + 0.08f), std::min(1.0f, ac.b + 0.08f), 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {std::max(0.0f, ac.r - 0.10f), std::max(0.0f, ac.g - 0.08f), std::max(0.0f, ac.b - 0.04f), 1.0f});
                if (!style.textColor.has_value()) {
                    btnGuard.pushCol(ImGuiCol_Text, {1.0f, 1.0f, 1.0f, 1.0f});
                }
            } else if (variant == "destructive" || variant == "danger") {
                btnGuard.pushCol(ImGuiCol_Button, {0.82f, 0.20f, 0.22f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {0.92f, 0.28f, 0.28f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {0.68f, 0.16f, 0.18f, 1.0f});
                if (!style.textColor.has_value()) {
                    btnGuard.pushCol(ImGuiCol_Text, {1.0f, 1.0f, 1.0f, 1.0f});
                }
            } else if (variant == "plain" || variant == "ghost") {
                btnGuard.pushCol(ImGuiCol_Button, {0.0f, 0.0f, 0.0f, 0.0f});
            }
        }

        const float reqW = style.fillWidth ? -FLT_MIN : style.width.value_or(0.0f);
        const float reqH = style.height.value_or(0.0f);
        if (!style.alignment.empty() && reqW >= 0.0f) {
            const float estW = (reqW > 0.0f) ? reqW : (ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
            applyHorizontalAlignment(estW, style.alignment);
        }
        const ImVec2 btnSize(reqW, reqH);
        const bool clicked = (tag == "SmallButton")
            ? ImGui::SmallButton(label.c_str())
            : ImGui::Button(label.c_str(), btnSize);

        if (clicked) {
            if (tag == "ShareLink" && ctx.session != nullptr) {
                SharePayload sp;
                sp.title = std::string(node.attribute("title").value_or(label));
                sp.text = std::string(node.attribute("message").value_or(""));
                sp.url = std::string(node.attribute("item").value_or(node.attribute("href").value_or("")));
                if (auto shareCap = ctx.session->engine().shareCapability()) {
                    (void)shareCap->share(sp);
                }
            }
            if (tag == "NavigationLink" && ctx.session != nullptr) {
                const auto dest = node.attribute("destination").has_value()
                    ? node.attribute("destination")
                    : node.attribute("href");
                if (dest.has_value()) {
                    if (const auto safe = SafeAttributes::sanitizeUrl(*dest, false, ctx.diagnostics, node.summary(), "destination")) {
                        ctx.session->navigate(*safe);
                    }
                }
            }
            ctx.dispatchActivate(node);
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Link") {
        std::string label = ctx.collectText(node);
        if (label.empty()) {
            label = std::string(node.attribute("title").value_or(node.attribute("href").value_or("Link")));
        }
        const auto rawHref = node.attribute("href").has_value()
            ? node.attribute("href")
            : node.attribute("destination");
        std::optional<std::string> safeUrl;
        if (rawHref.has_value()) {
            safeUrl = SafeAttributes::sanitizeUrl(*rawHref, false, ctx.diagnostics, node.summary(), "href");
        }
        if (ImGui::TextLink(label.c_str())) {
            if (safeUrl.has_value() && ctx.session != nullptr) {
                ctx.session->navigate(*safeUrl);
            }
            ctx.dispatchActivate(node);
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    // ---- Form Controls ----
    if (tag == "Checkbox") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        bool checked = (node.controlState.tag == bridge::ControlStateSchema::Checked)
            ? node.controlState.checkedValue
            : (SafeAttributes::parseExplicitBool(node.attributes, "checked", false)
               || SafeAttributes::parseExplicitBool(node.attributes, "isOn", false));
        if (ImGui::Checkbox(label.c_str(), &checked)) {
            ctx.dispatchEditControl(node, bridge::ControlState::checked(checked));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Toggle" || tag == "Switch") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        bool checked = (node.controlState.tag == bridge::ControlStateSchema::Checked)
            ? node.controlState.checkedValue
            : (SafeAttributes::parseExplicitBool(node.attributes, "isOn", false)
               || SafeAttributes::parseExplicitBool(node.attributes, "checked", false));
        auto [it, inserted] = m_toggleAnim.try_emplace(node.id, checked ? 1.0f : 0.0f);
        const std::string swId = "##toggle_" + std::to_string(node.id);
        if (detail::renderToggleSwitch(swId.c_str(), label, checked, it->second, style, ctx)) {
            ctx.dispatchEditControl(node, bridge::ControlState::checked(checked));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "RadioButton") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        const std::string group(node.attribute("group").value_or("default"));
        const std::string value(node.attribute("value").value_or(label));
        bool active = (node.controlState.tag == bridge::ControlStateSchema::Checked)
            ? node.controlState.checkedValue
            : SafeAttributes::parseExplicitBool(node.attributes, "checked", false);
        if (const auto it = m_radioGroupSelection.find(group); it != m_radioGroupSelection.end()) {
            active = (it->second == value);
        }
        if (ImGui::RadioButton(label.c_str(), active)) {
            m_radioGroupSelection[group] = value;
            ctx.dispatchEditControl(node, bridge::ControlState::checked(true));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Slider" || tag == "SliderInt" || tag == "DragFloat" || tag == "Stepper") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        const ClosedRange range = SafeAttributes::parseClosedRange(node.attributes, 0.0, 100.0, ctx.diagnostics, node.summary());
        double val = (node.controlState.tag == bridge::ControlStateSchema::Numeric)
            ? node.controlState.numericValue
            : SafeAttributes::parseFiniteDouble(node.attribute("value").value_or("0"), range.min, ctx.diagnostics, node.summary(), "value");
        const double step = SafeAttributes::parseNonNegativeExtent(node.attribute("step").value_or("1"), 1.0, ctx.diagnostics, node.summary(), "step");

        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth(label, style.width));
        bool changed = false;
        if (tag == "SliderInt") {
            constexpr double kMinInt = static_cast<double>(std::numeric_limits<int>::min() / 2);
            constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max() / 2);
            const int iMin = static_cast<int>(std::lround(std::clamp(range.min, kMinInt, kMaxInt)));
            const int iMax = static_cast<int>(std::lround(std::clamp(range.max, static_cast<double>(iMin), kMaxInt)));
            int iv = static_cast<int>(std::lround(std::clamp(val, static_cast<double>(iMin), static_cast<double>(iMax))));
            if (ImGui::SliderInt(label.c_str(), &iv, iMin, iMax)) {
                val = static_cast<double>(iv);
                changed = true;
            }
        } else if (tag == "DragFloat") {
            float fv = static_cast<float>(val);
            const float speed = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                node.attribute("speed").value_or("0.5"), 0.5, ctx.diagnostics, node.summary(), "speed"));
            if (ImGui::DragFloat(label.c_str(), &fv, speed, static_cast<float>(range.min), static_cast<float>(range.max))) {
                val = static_cast<double>(fv);
                changed = true;
            }
        } else if (tag == "Stepper") {
            double dv = val;
            if (ImGui::InputDouble(label.c_str(), &dv, step > 0.0 ? step : 1.0, step * 5.0, "%.2f")) {
                val = std::clamp(dv, range.min, range.max);
                changed = true;
            }
        } else {
            float fv = static_cast<float>(val);
            if (ImGui::SliderFloat(label.c_str(), &fv, static_cast<float>(range.min), static_cast<float>(range.max))) {
                val = static_cast<double>(fv);
                changed = true;
            }
        }
        if (changed) {
            ctx.dispatchEditControl(node, bridge::ControlState::numeric(val, range.min, range.max, step));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Combo" || tag == "Picker" || tag == "ListBox") {
        const std::string label(node.attribute("label").value_or("Select"));
        const auto options = parseOptionCsv(node.attribute("options").value_or("Option A,Option B,Option C"));
        std::string current = (node.controlState.tag == bridge::ControlStateSchema::Selection
                               && !node.controlState.listValues.empty())
            ? node.controlState.listValues.front()
            : std::string(node.attribute("value").value_or(node.attribute("selection").value_or(
                  options.empty() ? "" : options.front())));

        const float itemW = detail::computeLabeledItemWidth(label, style.width);
        ImGui::SetNextItemWidth(itemW);
        if (tag == "ListBox") {
            if (ImGui::BeginListBox(label.c_str(), ImVec2(itemW, style.height.value_or(96.0f)))) {
                for (const auto& opt : options) {
                    const bool selected = (opt == current);
                    if (ImGui::Selectable(opt.c_str(), selected)) {
                        ctx.dispatchEditControl(node, bridge::ControlState::selection({opt}));
                    }
                }
                ImGui::EndListBox();
            }
        } else {
            if (ImGui::BeginCombo(label.c_str(), current.c_str())) {
                for (const auto& opt : options) {
                    const bool selected = (opt == current);
                    if (ImGui::Selectable(opt.c_str(), selected)) {
                        ctx.dispatchEditControl(node, bridge::ControlState::selection({opt}));
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        }
        recordGeometryAndInteractions(node, style, current, ctx);
        return;
    }

    if (tag == "InputText" || tag == "TextField" || tag == "SecureField" || tag == "TextEditor") {
        const std::string label(node.attribute("label").value_or(""));
        const std::string placeholder(node.attribute("placeholder").value_or(
            node.attribute("hint").value_or(node.attribute("prompt").value_or(""))));
        const std::string authoritative = (node.controlState.tag == bridge::ControlStateSchema::Text)
            ? node.controlState.textValue
            : std::string(node.attribute("value").value_or(""));

        const std::string displayLabel = label.empty() ? ("##input_" + std::to_string(node.id)) : label;
        const ImGuiID widgetId = ImGui::GetID(displayLabel.c_str());
        const bool isActive = (ImGui::GetActiveID() == widgetId);

        auto& bufStr = m_textBuffers[node.id];
        if (!isActive && bufStr != authoritative) {
            bufStr = authoritative;
        }

        const float fieldW = detail::computeLabeledItemWidth(label, style.width);
        bool changed = false;
        if (tag == "TextEditor") {
            float h = 100.0f;
            if (style.height.has_value()) {
                h = *style.height;
            } else if (const auto hAttr = node.attribute("height"); hAttr.has_value()) {
                h = static_cast<float>(SafeAttributes::parseNonNegativeExtent(*hAttr, 100.0, ctx.diagnostics, node.summary(), "height"));
            } else if (const auto rowsAttr = node.attribute("rows"); rowsAttr.has_value()) {
                const double rows = std::clamp(SafeAttributes::parseFiniteDouble(*rowsAttr, 4.0, ctx.diagnostics, node.summary(), "rows"), 1.0, 64.0);
                h = static_cast<float>(rows) * ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2.0f + 4.0f;
            }
            h = applyDimConstraints(std::max(36.0f, h), style.minHeight, style.maxHeight);
            changed = detail::inputTextMultilineStdString(displayLabel.c_str(), bufStr, ImVec2(fieldW, h));
        } else if (tag == "SecureField") {
            ImGui::SetNextItemWidth(fieldW);
            changed = detail::inputTextWithHintStdString(displayLabel.c_str(), placeholder.c_str(), bufStr, ImGuiInputTextFlags_Password);
        } else {
            ImGui::SetNextItemWidth(fieldW);
            changed = detail::inputTextWithHintStdString(displayLabel.c_str(), placeholder.c_str(), bufStr);
        }
        if (changed) {
            ctx.dispatchEditControl(node, bridge::ControlState::text(bufStr));
        }
        recordGeometryAndInteractions(node, style, bufStr, ctx);
        return;
    }

    if (tag == "ColorPicker") {
        const std::string label(node.attribute("label").value_or("Color"));
        const std::string rawColor = (node.controlState.tag == bridge::ControlStateSchema::Color)
            ? node.controlState.textValue
            : std::string(node.attribute("value").value_or(node.attribute("color").value_or("#f97316")));

        auto& cbuf = m_colorBuffers[node.id];
        if (cbuf.lastSyncedHex != rawColor) {
            const RgbaColor parsed = ImGuiModifierParser::parseColor(rawColor).value_or(RgbaColor{0.98f, 0.45f, 0.09f, 1.0f});
            cbuf.rgba = {parsed.r, parsed.g, parsed.b, parsed.a};
            cbuf.lastSyncedHex = rawColor;
        }

        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth(label, style.width));
        if (ImGui::ColorEdit4(label.c_str(), cbuf.rgba.data(), ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
            const std::string newHex = detail::rgbaToHexPreservingAlpha(cbuf.rgba.data());
            cbuf.lastSyncedHex = newHex;
            ctx.dispatchEditControl(node, bridge::ControlState::color(newHex));
        }
        recordGeometryAndInteractions(node, style, cbuf.lastSyncedHex, ctx);
        return;
    }

    if (tag == "DatePicker" || tag == "MultiDatePicker") {
        const bool isMulti = (tag == "MultiDatePicker");
        const std::string rendered = detail::renderDatePickerControl(
            node,
            style,
            ctx,
            isMulti,
            m_textBuffers[node.id],
            m_datePopupStates[node.id]);
        recordGeometryAndInteractions(node, style, rendered, ctx);
        return;
    }

    // ---- Indicators, Gauges & Plots ----
    if (tag == "ProgressBar" || tag == "ProgressView") {
        const bool indeterminate = SafeAttributes::parsePresenceBool(node.attributes, "indeterminate");
        const double total = std::max(0.0001, SafeAttributes::parseFiniteDouble(
            node.attribute("total").value_or("1.0"), 1.0, ctx.diagnostics, node.summary(), "total"));
        const double rawVal = (node.controlState.tag == bridge::ControlStateSchema::Numeric)
            ? node.controlState.numericValue
            : SafeAttributes::parseFiniteDouble(node.attribute("value").value_or("0.5"), 0.5, ctx.diagnostics, node.summary(), "value");
        const float fraction = indeterminate
            ? (ctx.reducedMotion ? 0.5f : static_cast<float>(0.5 + 0.45 * std::sin(ctx.timeSeconds * 3.0f)))
            : std::clamp(static_cast<float>(rawVal / total), 0.0f, 1.0f);
        const std::string overlay(node.attribute("overlay").value_or(node.attribute("label").value_or("")));
        const float barW = style.width.value_or(std::max(60.0f, ImGui::GetContentRegionAvail().x));
        ImGui::ProgressBar(
            fraction,
            ImVec2(barW, style.height.value_or(0.0f)),
            overlay.empty() ? nullptr : overlay.c_str());
        recordGeometryAndInteractions(node, style, overlay, ctx);
        return;
    }

    if (tag == "Gauge") {
        const ClosedRange range = SafeAttributes::parseClosedRange(node.attributes, 0.0, 100.0, ctx.diagnostics, node.summary());
        const double val = SafeAttributes::parseFiniteDouble(node.attribute("value").value_or("65"), range.min, ctx.diagnostics, node.summary(), "value");
        const float t = (range.max > range.min)
            ? std::clamp(static_cast<float>((val - range.min) / (range.max - range.min)), 0.0f, 1.0f)
            : 0.0f;
        const std::string lbl(node.attribute("label").value_or("Gauge"));
        const float r = 34.0f;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 center(pos.x + r + 8.0f, pos.y + r + 8.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float aMin = 2.35619f;
        const float aMax = 7.06858f;
        dl->PathArcTo(center, r, aMin, aMax, 28);
        dl->PathStroke(ctx.darkMode ? IM_COL32(55, 65, 85, 220) : IM_COL32(203, 213, 225, 240), 0, 7.0f);
        dl->PathArcTo(center, r, aMin, aMin + (aMax - aMin) * t, 28);
        const ImU32 accent = style.accentColor.has_value() ? toImU32(*style.accentColor) : IM_COL32(249, 115, 22, 255);
        dl->PathStroke(accent, 0, 7.0f);

        char valBuf[32];
        std::snprintf(valBuf, sizeof(valBuf), "%.0f%%", static_cast<double>(t * 100.0f));
        const ImVec2 tsz = ImGui::CalcTextSize(valBuf);
        dl->AddText(
            ImVec2(center.x - tsz.x * 0.5f, center.y - tsz.y * 0.5f),
            ctx.darkMode ? IM_COL32(240, 244, 252, 255) : IM_COL32(15, 23, 42, 255),
            valBuf);
        const ImVec2 lsz = ImGui::CalcTextSize(lbl.c_str());
        dl->AddText(
            ImVec2(center.x - lsz.x * 0.5f, center.y + r * 0.65f),
            ctx.darkMode ? IM_COL32(156, 168, 188, 255) : IM_COL32(71, 85, 105, 255),
            lbl.c_str());
        ImGui::Dummy(ImVec2((r + 8.0f) * 2.0f, (r + 12.0f) * 2.0f));
        recordGeometryAndInteractions(node, style, lbl, ctx);
        return;
    }

    if (tag == "Spinner" || tag == "BusyIndicator") {
        const float radius = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("radius").value_or("12"), 12.0, ctx.diagnostics, node.summary(), "radius"));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 center(pos.x + radius + 4.0f, pos.y + radius + 4.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float start = ctx.reducedMotion ? 0.0f : (ctx.timeSeconds * 4.5f);
        const ImU32 spinCol = style.accentColor.has_value() ? toImU32(*style.accentColor) : IM_COL32(56, 189, 248, 255);
        dl->PathArcTo(center, radius, start, start + 4.2f, 20);
        dl->PathStroke(spinCol, 0, 3.0f);
        ImGui::Dummy(ImVec2((radius + 4.0f) * 2.0f, (radius + 4.0f) * 2.0f));
        if (const auto lbl = node.attribute("label"); lbl.has_value() && !lbl->empty()) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(std::string(*lbl).c_str());
        }
        recordGeometryAndInteractions(node, style, "Loading", ctx);
        return;
    }

    if (tag == "PlotLines" || tag == "PlotHistogram" || tag == "Sparkline") {
        auto vals = parseFloatCsv(node.attribute("values").value_or("10,24,18,42,35,58,49,72"));
        if (vals.empty()) {
            vals = {0.0f, 1.0f};
        }
        const std::string lbl(node.attribute("label").value_or(""));
        const std::string overlay(node.attribute("overlay").value_or(""));
        const float h = style.height.value_or(
            static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                node.attribute("height").value_or(tag == "Sparkline" ? "44" : "80"), 64.0, ctx.diagnostics, node.summary(), "height")));
        const float availW = std::max(80.0f, ImGui::GetContentRegionAvail().x);

        if (tag == "Sparkline") {
            const float w = style.width.has_value() ? std::min(*style.width, availW) : availW;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(
                pos,
                ImVec2(pos.x + w, pos.y + h),
                ctx.darkMode ? IM_COL32(18, 24, 36, 220) : IM_COL32(236, 241, 248, 255),
                6.0f);
            float mn = *std::min_element(vals.begin(), vals.end());
            float mx = *std::max_element(vals.begin(), vals.end());
            if (mx - mn < 1e-4f) mx = mn + 1.0f;
            std::vector<ImVec2> pts;
            pts.reserve(vals.size());
            for (size_t i = 0; i < vals.size(); ++i) {
                const float x = pos.x + 6.0f + (w - 12.0f) * (vals.size() > 1 ? static_cast<float>(i) / static_cast<float>(vals.size() - 1) : 0.5f);
                const float y = pos.y + h - 6.0f - (h - 12.0f) * ((vals[i] - mn) / (mx - mn));
                pts.emplace_back(x, y);
            }
            const ImU32 lineCol = style.accentColor.has_value() ? toImU32(*style.accentColor) : IM_COL32(56, 189, 248, 255);
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), lineCol, 0, 2.0f);
            ImGui::Dummy(ImVec2(w, h));
        } else {
            // Reserve label width so right-side plot labels never clip past Card padding!
            const float labelExtra = lbl.empty() ? 0.0f : (ImGui::CalcTextSize(lbl.c_str()).x + ImGui::GetStyle().ItemInnerSpacing.x + 4.0f);
            const float plotW = style.width.has_value()
                ? std::min(*style.width, std::max(60.0f, availW - labelExtra))
                : std::max(60.0f, availW - labelExtra);
            if (tag == "PlotHistogram") {
                ImGui::PlotHistogram(
                    lbl.c_str(),
                    vals.data(),
                    static_cast<int>(vals.size()),
                    0,
                    overlay.empty() ? nullptr : overlay.c_str(),
                    FLT_MAX,
                    FLT_MAX,
                    ImVec2(plotW, h));
            } else {
                ImGui::PlotLines(
                    lbl.c_str(),
                    vals.data(),
                    static_cast<int>(vals.size()),
                    0,
                    overlay.empty() ? nullptr : overlay.c_str(),
                    FLT_MAX,
                    FLT_MAX,
                    ImVec2(plotW, h));
            }
        }
        recordGeometryAndInteractions(node, style, lbl, ctx);
        return;
    }

    // ---- Vector Primitives & Shapes ----
    if (tag == "Canvas" || tag == "Rectangle" || tag == "RoundedRectangle" || tag == "Circle" || tag == "Capsule") {
        const float availW = std::max(40.0f, ImGui::GetContentRegionAvail().x);
        float w = style.width.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("width").value_or(tag == "Circle" ? "64" : (tag == "Canvas" ? "420" : "120")),
            96.0,
            ctx.diagnostics,
            node.summary(),
            "width")));
        float h = style.height.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("height").value_or(tag == "Circle" ? "64" : (tag == "Canvas" ? "130" : "52")),
            52.0,
            ctx.diagnostics,
            node.summary(),
            "height")));
        w = applyDimConstraints(style.fillWidth ? availW : std::min(w, availW), style.minWidth, style.maxWidth);
        h = applyDimConstraints(h, style.minHeight, style.maxHeight);

        if (!style.alignment.empty()) {
            applyHorizontalAlignment(w, style.alignment);
        }

        if (tag == "Canvas") {
            detail::renderCanvasWidget(node, style, ctx, w, h);
            ImGui::Dummy(ImVec2(w, h));
            recordGeometryAndInteractions(node, style, "Canvas", ctx);
            return;
        }

        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        RgbaColor fillC = style.shapeFill.value_or(
            ImGuiModifierParser::parseColor(node.attribute("fill").value_or("#3b82f6")).value_or(RgbaColor{0.23f, 0.51f, 0.96f, 1.0f}));
        std::optional<RgbaColor> strokeC = style.shapeStroke;
        if (!strokeC.has_value() && node.attribute("stroke").has_value()) {
            strokeC = ImGuiModifierParser::parseColor(*node.attribute("stroke"));
        }
        const float strokeW = style.shapeStrokeWidth.value_or(2.0f);

        if (tag == "Circle") {
            const float rad = std::min(w, h) * 0.5f;
            const ImVec2 c(pos.x + rad, pos.y + rad);
            dl->AddCircleFilled(c, rad, toImU32(fillC), 32);
            if (strokeC.has_value()) dl->AddCircle(c, rad, toImU32(*strokeC), 32, strokeW);
        } else {
            float rounding = 0.0f;
            if (tag == "RoundedRectangle") {
                rounding = style.cornerRadius.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                    node.attribute("cornerRadius").value_or("12"), 12.0, ctx.diagnostics, node.summary(), "cornerRadius")));
            } else if (tag == "Capsule") {
                rounding = h * 0.5f;
            }
            dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), toImU32(fillC), rounding);
            if (strokeC.has_value()) {
                dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), toImU32(*strokeC), rounding, 0, strokeW);
            }
        }
        ImGui::Dummy(ImVec2(w, h));
        recordGeometryAndInteractions(node, style, std::string(tag), ctx);
        return;
    }

    // ---- Media & Fonts (applying ALL 5 VSS §11 Image Modifiers!) ----
    if (tag == "Image" || tag == "AsyncImage") {
        const std::string src(node.attribute("src").value_or(node.attribute("url").value_or("")));
        const std::string alt(node.attribute("alt").value_or("Image"));
        const float availW = std::max(40.0f, ImGui::GetContentRegionAvail().x);
        const bool hasExplicitW = style.width.has_value() || node.attribute("width").has_value();
        const bool hasExplicitH = style.height.has_value() || node.attribute("height").has_value();

        float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), 160.0, ctx.diagnostics, node.summary(), "width"))
                : 160.0f);
        float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 96.0, ctx.diagnostics, node.summary(), "height"))
                : 96.0f);

        ImageLoadResult res;
        if (ctx.imageLoader != nullptr && !src.empty()) {
            res = (tag == "AsyncImage")
                ? ctx.imageLoader->loadAsync(src, node.summary())
                : ctx.imageLoader->load(src, node.summary());
        } else {
            res.phase = AsyncImagePhase::Failure;
        }

        // Apply VSS §11 Image modifiers: resizable(), aspectRatio(), imageScale(), imageTint(), imageBorder()
        if (res.phase == AsyncImagePhase::Success && res.image && res.image->valid()) {
            if (!hasExplicitW && !hasExplicitH) {
                if (style.resizable || style.fillWidth) {
                    w = availW;
                    const float naturalAspect = static_cast<float>(res.image->width) / static_cast<float>(std::max(1, res.image->height));
                    h = w / std::max(0.01f, naturalAspect);
                } else {
                    w = std::min(availW, static_cast<float>(res.image->width));
                    h = static_cast<float>(res.image->height) * (w / static_cast<float>(std::max(1, res.image->width)));
                }
            } else if (style.resizable && style.fillWidth) {
                w = availW;
            }
        }
        if (style.aspectRatio.has_value() && *style.aspectRatio > 0.0f) {
            const float ratio = *style.aspectRatio;
            if (hasExplicitW && !hasExplicitH) {
                h = w / ratio;
            } else if (!hasExplicitW && hasExplicitH) {
                w = h * ratio;
            } else {
                // Fit within (w, h) preserving requested aspectRatio
                if (w / std::max(1.0f, h) > ratio) {
                    w = h * ratio;
                } else {
                    h = w / ratio;
                }
            }
        }
        if (style.imageScale.has_value() && *style.imageScale > 0.0f) {
            w *= *style.imageScale;
            h *= *style.imageScale;
        }
        w = applyDimConstraints(std::min(w, availW), style.minWidth, style.maxWidth);
        h = applyDimConstraints(std::max(8.0f, h), style.minHeight, style.maxHeight);

        if (!style.alignment.empty()) {
            applyHorizontalAlignment(w, style.alignment);
        }

        if (res.phase == AsyncImagePhase::Success && res.image && res.image->valid()) {
            ImTextureID texId = static_cast<ImTextureID>(res.image->gpuTextureId);
            if (texId == ImTextureID_Invalid && ctx.textureUploader) {
                texId = ctx.textureUploader(*res.image);
                res.image->gpuTextureId = static_cast<uint64_t>(texId);
            }
            const ImVec2 imgPos = ImGui::GetCursorScreenPos();
            if (texId != ImTextureID_Invalid) {
                const ImVec4 tintCol = style.imageTint.has_value()
                    ? toImVec4(*style.imageTint)
                    : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
                ImGui::ImageWithBg(
                    ImTextureRef(texId),
                    ImVec2(w, h),
                    ImVec2(0.0f, 0.0f),
                    ImVec2(1.0f, 1.0f),
                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                    tintCol);
            } else {
                const ImU32 fallbackFill = style.imageTint.has_value()
                    ? toImU32(*style.imageTint)
                    : IM_COL32(36, 56, 84, 255);
                ImGui::GetWindowDrawList()->AddRectFilled(imgPos, ImVec2(imgPos.x + w, imgPos.y + h), fallbackFill, style.cornerRadius.value_or(6.0f));
                ImGui::GetWindowDrawList()->AddText(ImVec2(imgPos.x + 8.0f, imgPos.y + 8.0f), IM_COL32(230, 240, 255, 255), alt.c_str());
                ImGui::Dummy(ImVec2(w, h));
            }
            if (style.imageBorder.has_value()) {
                ImGui::GetWindowDrawList()->AddRect(
                    imgPos,
                    ImVec2(imgPos.x + w, imgPos.y + h),
                    toImU32(*style.imageBorder),
                    style.cornerRadius.value_or(0.0f),
                    0,
                    style.borderSize.value_or(2.0f));
            }
            if (const FyreNode* succSlot = ctx.findTemplateSlot(node, "phase.success")) {
                renderNode(*succSlot, ctx);
            }
        } else if (res.phase == AsyncImagePhase::Empty) {
            if (const FyreNode* emptySlot = ctx.findTemplateSlot(node, "phase.empty")) {
                renderNode(*emptySlot, ctx);
            } else {
                ImGui::TextColored(ImVec4(0.6f, 0.7f, 0.8f, 1.0f), "Loading %s...", alt.c_str());
            }
        } else {
            if (const FyreNode* failSlot = ctx.findTemplateSlot(node, "phase.failure")) {
                renderNode(*failSlot, ctx);
            } else {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(55, 28, 34, 230), 6.0f);
                ImGui::GetWindowDrawList()->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(220, 68, 68, 220), 6.0f);
                ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + 8.0f, pos.y + h * 0.4f), IM_COL32(248, 180, 180, 255), alt.c_str());
                ImGui::Dummy(ImVec2(w, h));
            }
        }
        recordGeometryAndInteractions(node, style, alt, ctx);
        return;
    }

    if (tag == "FontFace") {
        // Non-visual metadata node (handled via CRANE_EVENT_FONT_FACE / FyreFontRegistry)
        return;
    }

    // ---- Declarative Animations (Honoring duration, offsetX/Y, scale, phases, repeating & reducedMotion) ----
    if (tag == "AnimatedBox" || tag == "PhaseAnimator" || tag == "KeyframeAnimator") {
        const float duration = std::max(
            0.05f,
            static_cast<float>(SafeAttributes::parseFiniteDouble(
                node.attribute("duration").value_or("1.0"), 1.0, ctx.diagnostics, node.summary(), "duration")));
        const float maxOffsetX = static_cast<float>(SafeAttributes::parseFiniteDouble(
            node.attribute("offsetX").value_or("36"), 36.0, ctx.diagnostics, node.summary(), "offsetX"));
        const float maxOffsetY = static_cast<float>(SafeAttributes::parseFiniteDouble(
            node.attribute("offsetY").value_or("0"), 0.0, ctx.diagnostics, node.summary(), "offsetY"));
        const float targetScale = std::clamp(
            static_cast<float>(SafeAttributes::parseFiniteDouble(
                node.attribute("scale").value_or("1.0"), 1.0, ctx.diagnostics, node.summary(), "scale")),
            0.5f,
            2.0f);
        const bool repeating = SafeAttributes::parseExplicitBool(node.attributes, "repeating", true);
        const std::string easing = SafeAttributes::toLowerAscii(node.attribute("easing").value_or("ease-in-out"));

        float wave = 0.0f;
        if (!ctx.reducedMotion) {
            const float cycles = ctx.timeSeconds / duration;
            if (!repeating && cycles >= 1.0f) {
                wave = 1.0f;
            } else {
                const float pingPong = 1.0f - std::abs(std::fmod(cycles, 2.0f) - 1.0f); // 0..1..0
                if (easing == "linear") {
                    wave = pingPong;
                } else {
                    // Smoothstep ease-in-out
                    wave = pingPong * pingPong * (3.0f - 2.0f * pingPong);
                }
            }
        }

        const float curOffX = ctx.reducedMotion ? 0.0f : (wave * maxOffsetX);
        const float curOffY = ctx.reducedMotion ? 0.0f : (wave * maxOffsetY);
        const float curScale = ctx.reducedMotion ? 1.0f : (1.0f + (targetScale - 1.0f) * wave);

        ImGui::BeginGroup();
        if (curOffY > 0.5f) {
            ImGui::Dummy(ImVec2(0.0f, curOffY));
        }
        if (curOffX > 0.5f) {
            ImGui::Indent(curOffX);
        }
        const bool pushScaleFont = std::abs(curScale - 1.0f) > 0.01f;
        if (pushScaleFont) {
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * curScale);
        }
        if (tag == "PhaseAnimator") {
            const auto phases = parseOptionCsv(node.attribute("phases").value_or("Idle,Active,Peak"));
            if (!phases.empty()) {
                const size_t idx = ctx.reducedMotion
                    ? 0u
                    : (static_cast<size_t>(std::floor(ctx.timeSeconds / duration)) % phases.size());
                ImGui::TextColored(
                    ctx.darkMode ? ImVec4(0.56f, 0.80f, 0.98f, 1.0f) : ImVec4(0.04f, 0.45f, 0.72f, 1.0f),
                    "Phase: %s (%.1fs)",
                    phases[idx].c_str(),
                    static_cast<double>(duration));
            }
        }
        renderChildrenList(false, 4.0f);
        if (pushScaleFont) {
            ImGui::PopFont();
        }
        if (curOffX > 0.5f) {
            ImGui::Unindent(curOffX);
        }
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    // Generic fallback for any remaining registered container tags
    ImGui::BeginGroup();
    renderChildrenList(false, 4.0f);
    ImGui::EndGroup();
    recordGeometryAndInteractions(node, style, {}, ctx);
}

void ImGuiRenderer::renderPendingDialog(FyreTabSession& session) {
    const auto* req = session.dialogs().front();
    if (req == nullptr) {
        return;
    }
    const char* title = (req->kind == bridge::DialogKind::Alert)
        ? "Alert"
        : (req->kind == bridge::DialogKind::Confirm ? "Confirm" : "Prompt");
    const std::string popupId = std::string(title) + "##FyreDialog_" + std::to_string(req->id);
    ImGui::OpenPopup(popupId.c_str());

    if (ImGui::BeginPopupModal(popupId.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", req->message.c_str());
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        bool submittedByEnter = false;
        if (req->kind == bridge::DialogKind::Prompt) {
            // Member buffer initialized ONCE via try_emplace so users can clear defaultText cleanly!
            auto [it, _] = m_promptBuffers.try_emplace(req->id, req->defaultText);
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(260.0f);
            submittedByEnter = detail::inputTextStdString("##PromptInput", it->second, ImGuiInputTextFlags_EnterReturnsTrue);
        }

        if (submittedByEnter || ImGui::Button("OK", ImVec2(90.0f, 0.0f))) {
            bridge::DialogResponse resp;
            resp.accepted = true;
            if (req->kind == bridge::DialogKind::Prompt) {
                const auto it = m_promptBuffers.find(req->id);
                resp.text = (it != m_promptBuffers.end()) ? it->second : std::string{};
                m_promptBuffers.erase(req->id);
            }
            const uint64_t idCopy = req->id;
            ImGui::CloseCurrentPopup();
            session.respondDialog(idCopy, resp);
        }
        if (req->kind != bridge::DialogKind::Alert) {
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
                m_promptBuffers.erase(req->id);
                const uint64_t idCopy = req->id;
                ImGui::CloseCurrentPopup();
                session.respondDialog(idCopy, bridge::DialogResponse{false, std::nullopt});
            }
        }
        ImGui::EndPopup();
    }
}

void ImGuiRenderer::renderErrorBanner(FyreTabSession& session) {
    const auto& banner = session.navigation().errorBanner();
    if (!banner.has_value()) {
        return;
    }
    StyleScopeGuard g;
    g.pushCol(ImGuiCol_ChildBg, {0.36f, 0.10f, 0.12f, 0.96f});
    g.pushCol(ImGuiCol_Border, {0.88f, 0.25f, 0.25f, 1.0f});
    if (ImGui::BeginChild("##FyreErrorBanner", ImVec2(0.0f, 48.0f), ImGuiChildFlags_Borders)) {
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.85f, 1.0f), "Navigation Error: %s (%s)",
                           banner->message.c_str(), banner->url.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Retry")) {
            session.retryLastNavigation();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Dismiss")) {
            session.navigation().dismissErrorBanner();
        }
    }
    ImGui::EndChild();
}

void ImGuiRenderer::renderModalPresentations(FyreTabSession& session) {
    if (const auto& sheet = session.navigation().activeSheet(); sheet.has_value()) {
        const std::string id = "Sheet: " + (sheet->title.empty() ? sheet->url : sheet->title) + "##FyreNavSheet";
        ImGui::OpenPopup(id.c_str());
        bool open = true;
        if (ImGui::BeginPopupModal(id.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Modal Sheet Presentation");
            ImGui::TextColored(ImVec4(0.6f, 0.7f, 0.85f, 1.0f), "Route: %s", sheet->url.c_str());
            if (ImGui::Button("Close Sheet")) {
                open = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (!open) {
            session.dismissSheet();
        }
    }

    if (const auto& cover = session.navigation().activeFullScreenCover(); cover.has_value()) {
        const std::string id = "Full Screen Cover##FyreNavCover";
        ImGui::OpenPopup(id.c_str());
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(24.0f, 24.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, io.DisplaySize.x - 48.0f), std::max(240.0f, io.DisplaySize.y - 48.0f)), ImGuiCond_Always);
        bool open = true;
        if (ImGui::BeginPopupModal(id.c_str(), &open, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) {
            ImGui::TextUnformatted("Full-Screen Cover Presentation");
            ImGui::TextColored(ImVec4(0.6f, 0.7f, 0.85f, 1.0f), "Route: %s", cover->url.c_str());
            if (ImGui::Button("Dismiss Cover")) {
                open = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (!open) {
            session.dismissFullScreenCover();
        }
    }
}

void ImGuiRenderer::renderLifecycleOverlay(FyreTabSession& session, RenderContext& ctx) {
    const auto& conn = session.connectionState();
    if (conn.tag == bridge::ConnectionStateTag::Connected || session.isLifecycleCoverDismissed()) {
        return;
    }

    bridge::LifecycleKind kind = bridge::LifecycleKind::Launch;
    if (conn.tag == bridge::ConnectionStateTag::Connecting) kind = bridge::LifecycleKind::Connecting;
    else if (conn.tag == bridge::ConnectionStateTag::Disconnected) kind = bridge::LifecycleKind::Disconnected;
    else if (conn.tag == bridge::ConnectionStateTag::Error) kind = bridge::LifecycleKind::Error;

    // Cache resolved lifecycle template + parsed FyreNodeStore across frames until state/URL/store version changes
    // (ZERO per-frame disk I/O or FyreNodeStore rebuild!)
    const uint64_t storeVer = session.engine().lifecycleStore().version();
    if (!m_cachedLifecycle.valid
        || m_cachedLifecycle.kind != kind
        || m_cachedLifecycle.url != session.currentUrl()
        || m_cachedLifecycle.storeVersion != storeVer) {
        m_cachedLifecycle.kind = kind;
        m_cachedLifecycle.url = session.currentUrl();
        m_cachedLifecycle.storeVersion = storeVer;
        m_cachedLifecycle.resolved = session.engine().lifecycleStore().resolve(kind, session.currentUrl());
        m_cachedLifecycle.parsedStore.clear(nullptr);
        m_cachedLifecycle.parsedStore.resetSequence();
        m_cachedLifecycle.hasParsedStore = false;

        if (m_cachedLifecycle.resolved.rootNode.has_value()) {
            bridge::RenderCommit synthetic;
            synthetic.sequence = 1;
            synthetic.ops.push_back(bridge::RenderOp::resetDocument(*m_cachedLifecycle.resolved.rootNode));
            bool resync = false;
            if (m_cachedLifecycle.parsedStore.applyCommit(synthetic, nullptr, nullptr, ctx.reducedMotion, resync)
                && m_cachedLifecycle.parsedStore.rootId().has_value()) {
                m_cachedLifecycle.hasParsedStore = true;
            }
        }
        m_cachedLifecycle.valid = true;
    }

    const bridge::LifecyclePresentation pres = session.lifecyclePresentationOverride().value_or(m_cachedLifecycle.resolved.presentation);
    const bool hasBody = session.store().hasRenderedBody();

    LifecycleContextValues lcVals;
    if (conn.tag == bridge::ConnectionStateTag::Error) {
        lcVals.errorMessage = conn.failure.message;
        lcVals.failedUrl = conn.failure.url;
        if (conn.failure.statusCode.has_value()) {
            lcVals.statusCode = std::to_string(*conn.failure.statusCode);
        }
    } else if (conn.tag == bridge::ConnectionStateTag::Disconnected && conn.reason.has_value()) {
        lcVals.errorMessage = *conn.reason;
        lcVals.failedUrl = session.currentUrl();
    }

    const bool fullCover = !hasBody || pres == bridge::LifecyclePresentation::Replace;
    StyleScopeGuard g;
    g.pushCol(ImGuiCol_ChildBg, fullCover ? RgbaColor{0.08f, 0.10f, 0.15f, 0.98f} : RgbaColor{0.12f, 0.15f, 0.22f, 0.94f});
    g.pushCol(ImGuiCol_Border, {0.95f, 0.45f, 0.12f, 0.90f});

    if (ImGui::BeginChild("##FyreLifecycleOverlay", ImVec2(0.0f, fullCover ? 260.0f : 136.0f), ImGuiChildFlags_Borders)) {
        if (m_cachedLifecycle.hasParsedStore && m_cachedLifecycle.parsedStore.rootId().has_value()) {
            RenderContext tmplCtx = ctx;
            tmplCtx.activeNodes = &m_cachedLifecycle.parsedStore.nodes();
            tmplCtx.isLifecycleTemplate = true;
            tmplCtx.lifecycleValues = lcVals;
            if (const auto* r = m_cachedLifecycle.parsedStore.findNode(*m_cachedLifecycle.parsedStore.rootId())) {
                renderNode(*r, tmplCtx);
            }
        } else {
            const char* heading = (kind == bridge::LifecycleKind::Launch) ? "Starting Fyre Session..."
                : (kind == bridge::LifecycleKind::Connecting ? "Connecting..."
                   : (kind == bridge::LifecycleKind::Disconnected ? "Connection Lost" : "Unable to Load Route"));
            ImGui::TextColored(ImVec4(0.98f, 0.52f, 0.18f, 1.0f), "%s", heading);
            if (!lcVals.errorMessage.empty()) {
                ImGui::TextWrapped("%s", lcVals.errorMessage.c_str());
            }
            if (ImGui::Button("Retry")) session.performLifecycleAction("retry");
            ImGui::SameLine();
            if (ImGui::Button("Reload")) session.performLifecycleAction("reload");
            ImGui::SameLine();
            if (ImGui::Button("Back")) session.performLifecycleAction("back");
        }
    }
    ImGui::EndChild();
}

void ImGuiRenderer::renderSession(FyreTabSession& session, float deltaSeconds) {
    const float dt = std::max(0.0f, deltaSeconds);
    m_elapsedSeconds += dt;
    m_lastAriaMetadata.clear();

    if (session.store().documentGeneration() != m_lastDocumentGeneration) {
        m_lastDocumentGeneration = session.store().documentGeneration();
        prunePerDocumentState();
    }

    RenderContext ctx;
    ctx.session = &session;
    ctx.registry = &session.engine().registry();
    ctx.styleParser = &session.engine().styleParser();
    ctx.diagnostics = &session.engine().diagnostics();
    ctx.fontRegistry = &session.engine().fontRegistry();
    ctx.imageLoader = &session.engine().imageLoader();
    ctx.geometry = session.geometry().get();
    ctx.textureUploader = m_textureUploader;
    ctx.uiFonts = ctx.fontRegistry->uiFonts();
    ctx.activeNodes = &session.store().nodes();
    ctx.isFrozenSnapshot = false;
    ctx.reducedMotion = session.engine().preferences().reducedMotion;
    ctx.darkMode = (session.engine().preferences().colorScheme != bridge::ColorScheme::Light);
    ctx.timeSeconds = m_elapsedSeconds;
    ctx.deltaSeconds = dt;
    if (const auto* frozenMods = ctx.registry->customModifiersFrozen()) {
        ctx.customModifiersPtr = frozenMods;
    } else {
        ctx.customModifiers = ctx.registry->customModifiersSnapshot();
        ctx.customModifiersPtr = &ctx.customModifiers;
    }
    ctx.modifierGeneration = ctx.registry->modifierGeneration();
    ctx.ariaSnapshotOut = &m_lastAriaMetadata;

    if (session.store().focusGeneration() != m_lastAppliedFocusGen) {
        m_lastAppliedFocusGen = session.store().focusGeneration();
        ctx.pendingProgrammaticFocus = session.store().focusedNodeId();
    }

    renderErrorBanner(session);

    const bool coverReplacesBody = !session.isLifecycleCoverDismissed()
        && session.connectionState().tag != bridge::ConnectionStateTag::Connected
        && (session.lifecyclePresentationOverride() == bridge::LifecyclePresentation::Replace
            || !session.store().hasRenderedBody());

    if (coverReplacesBody) {
        renderLifecycleOverlay(session, ctx);
    } else {
        if (const auto rootId = session.store().rootId(); rootId.has_value()) {
            if (const FyreNode* root = session.store().findNode(*rootId)) {
                renderNode(*root, ctx);
            }
        }
        renderLifecycleOverlay(session, ctx);
    }

    renderModalPresentations(session);
    renderPendingDialog(session);

    session.engine().host().notifyLayoutUpdated(session.tabId());
}

void ImGuiRenderer::renderFrozenSnapshot(
    FyreTabSession& session,
    const FyreNodeSnapshot& snapshot,
    float deltaSeconds) {
    const float dt = std::max(0.0f, deltaSeconds);
    m_elapsedSeconds += dt;
    if (snapshot.empty()) {
        return;
    }

    RenderContext ctx;
    ctx.session = &session;
    ctx.registry = &session.engine().registry();
    ctx.styleParser = &session.engine().styleParser();
    ctx.diagnostics = &session.engine().diagnostics();
    ctx.fontRegistry = &session.engine().fontRegistry();
    ctx.imageLoader = &session.engine().imageLoader();
    ctx.geometry = nullptr; // Frozen snapshot does not overwrite live DOM geometry
    ctx.textureUploader = m_textureUploader;
    ctx.uiFonts = ctx.fontRegistry->uiFonts();
    ctx.activeNodes = &snapshot.nodes;
    ctx.isFrozenSnapshot = true; // Suppresses interactive events with FYRE-EVT-002!
    ctx.reducedMotion = session.engine().preferences().reducedMotion;
    ctx.darkMode = (session.engine().preferences().colorScheme != bridge::ColorScheme::Light);
    ctx.timeSeconds = m_elapsedSeconds;
    ctx.deltaSeconds = dt;
    if (const auto* frozenMods = ctx.registry->customModifiersFrozen()) {
        ctx.customModifiersPtr = frozenMods;
    } else {
        ctx.customModifiers = ctx.registry->customModifiersSnapshot();
        ctx.customModifiersPtr = &ctx.customModifiers;
    }
    ctx.modifierGeneration = ctx.registry->modifierGeneration();

    if (const auto it = snapshot.nodes.find(*snapshot.rootId); it != snapshot.nodes.end()) {
        renderNode(it->second, ctx);
    }
}

void ImGuiRenderer::renderDetached(
    const FyreNode& root,
    const std::unordered_map<bridge::NodeId, FyreNode>& nodes,
    FyreElementRegistry& registry,
    const ImGuiModifierParser& styleParser,
    FyreDiagnostics& diagnostics) {
    RenderContext ctx;
    ctx.session = nullptr; // Detached -> triggers FYRE-ENV-001 on interactions
    ctx.registry = &registry;
    ctx.styleParser = &styleParser;
    ctx.diagnostics = &diagnostics;
    ctx.activeNodes = &nodes;
    if (const auto* frozenMods = registry.customModifiersFrozen()) {
        ctx.customModifiersPtr = frozenMods;
    } else {
        ctx.customModifiers = registry.customModifiersSnapshot();
        ctx.customModifiersPtr = &ctx.customModifiers;
    }
    ctx.modifierGeneration = registry.modifierGeneration();
    renderNode(root, ctx);
}

} // namespace fyre::imgui
