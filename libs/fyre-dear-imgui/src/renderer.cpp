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

namespace fyre::imgui {

namespace {

using detail::formatSafeWidgetLabel;
using detail::sanitizeImGuiLabel;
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
// so -FLT_MIN, ProgressBar, PlotLines, TextEditor, etc. honor right-side padding.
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

// Strict safe format-string allowlist for Slider / DragFloat (prevents printf format injection!)
[[nodiscard]] const char* validateSafeFloatFormat(
    std::optional<std::string_view> attr,
    const char* fallback,
    FyreDiagnostics* diag,
    const FyreNode& node) {
    if (!attr.has_value() || attr->empty()) {
        return fallback;
    }
    const std::string_view sv = SafeAttributes::trimAscii(*attr);
    static constexpr const char* kAllowed[] = {
        "%.0f", "%.1f", "%.2f", "%.3f", "%.4f",
        "%.0f%%", "%.1f%%", "%.2f%%",
        "$%.2f", "%.1f px", "%.0f px",
    };
    for (const char* ok : kAllowed) {
        if (sv == ok) {
            return ok;
        }
    }
    if (diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Attribute,
            diag_code::kAttrInvalid,
            "Rejected non-allowlisted numeric format string '" + std::string(sv) + "'",
            node.summary());
    }
    return fallback;
}

[[nodiscard]] ImGuiWindowFlags parseWindowFlagsAttr(std::optional<std::string_view> raw) noexcept {
    if (!raw.has_value() || raw->empty()) {
        return ImGuiWindowFlags_None;
    }
    ImGuiWindowFlags flags = ImGuiWindowFlags_None;
    const std::string_view sv = *raw;
    size_t pos = 0;
    while (pos < sv.size()) {
        const size_t sep = sv.find_first_of(",| ", pos);
        const std::string_view tok = SafeAttributes::trimAscii(
            sep == std::string_view::npos ? sv.substr(pos) : sv.substr(pos, sep - pos));
        if (SafeAttributes::equalsIgnoreCaseAscii(tok, "noScrollbar")) {
            flags |= ImGuiWindowFlags_NoScrollbar;
        } else if (SafeAttributes::equalsIgnoreCaseAscii(tok, "alwaysVerticalScrollbar")) {
            flags |= ImGuiWindowFlags_AlwaysVerticalScrollbar;
        } else if (SafeAttributes::equalsIgnoreCaseAscii(tok, "horizontalScrollbar")) {
            flags |= ImGuiWindowFlags_HorizontalScrollbar;
        } else if (SafeAttributes::equalsIgnoreCaseAscii(tok, "noBackground")) {
            flags |= ImGuiWindowFlags_NoBackground;
        } else if (SafeAttributes::equalsIgnoreCaseAscii(tok, "noInputs")) {
            flags |= ImGuiWindowFlags_NoInputs;
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return flags;
}

bool isTemplateSlotNode(const FyreNode& node) noexcept {
    return node.attribute("template").has_value();
}

float applyDimConstraints(float value, std::optional<float> minV, std::optional<float> maxV) noexcept {
    if (minV.has_value()) value = std::max(value, *minV);
    if (maxV.has_value()) value = std::min(value, *maxV);
    return value;
}

void applyHorizontalAlignment(float itemWidth, std::string_view align) {
    if (align.empty()) return;
    const std::string_view trimmed = SafeAttributes::trimAscii(align);
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail <= itemWidth) return;
    if (SafeAttributes::equalsIgnoreCaseAscii(trimmed, "center")
        || SafeAttributes::equalsIgnoreCaseAscii(trimmed, ".center")) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - itemWidth) * 0.5f);
    } else if (SafeAttributes::equalsIgnoreCaseAscii(trimmed, "right")
               || SafeAttributes::equalsIgnoreCaseAscii(trimmed, "trailing")
               || SafeAttributes::equalsIgnoreCaseAscii(trimmed, ".trailing")
               || SafeAttributes::equalsIgnoreCaseAscii(trimmed, ".right")) {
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
// RenderContext Helpers (Strictly Unidirectional + Deferred Post-Tree Flush)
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
            if (deferredActions != nullptr) {
                DeferredUiAction act;
                act.kind = DeferredUiAction::Kind::LifecycleAction;
                act.text = std::string(*action);
                deferredActions->push_back(std::move(act));
            } else {
                session->performLifecycleAction(*action);
            }
            return;
        }
    }
    if (deferredActions != nullptr) {
        DeferredUiAction act;
        act.kind = DeferredUiAction::Kind::Activate;
        act.nodeId = node.id;
        act.isFrozenSnapshot = isFrozenSnapshot;
        deferredActions->push_back(std::move(act));
        return;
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
    if (deferredActions != nullptr) {
        DeferredUiAction act;
        act.kind = DeferredUiAction::Kind::EditControl;
        act.nodeId = node.id;
        act.controlState = state;
        act.isFrozenSnapshot = isFrozenSnapshot;
        deferredActions->push_back(std::move(act));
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
    if (deferredActions != nullptr) {
        DeferredUiAction act;
        act.kind = DeferredUiAction::Kind::CustomEvent;
        act.nodeId = node.id;
        act.text = std::string(eventName);
        act.detailJson = std::move(detailJson);
        act.isFrozenSnapshot = isFrozenSnapshot;
        deferredActions->push_back(std::move(act));
        return;
    }
    (void)session->dispatchCustomEvent(node.id, std::string(eventName), std::move(detailJson), isFrozenSnapshot);
}

void RenderContext::requestNavigate(std::string url) {
    if (session == nullptr) {
        return;
    }
    if (deferredActions != nullptr) {
        DeferredUiAction act;
        act.kind = DeferredUiAction::Kind::Navigate;
        act.text = std::move(url);
        deferredActions->push_back(std::move(act));
        return;
    }
    session->navigate(url);
}

void RenderContext::requestShare(SharePayload payload) {
    if (session == nullptr) {
        return;
    }
    if (deferredActions != nullptr) {
        DeferredUiAction act;
        act.kind = DeferredUiAction::Kind::SharePayloadAction;
        act.sharePayload = std::move(payload);
        deferredActions->push_back(std::move(act));
        return;
    }
    if (auto shareCap = session->engine().shareCapability()) {
        (void)shareCap->share(payload);
    }
}

// ============================================================================
// ImGuiRenderer
// ============================================================================

std::string ImGuiRenderer::sanitizeLabel(std::string_view raw) {
    return sanitizeImGuiLabel(raw);
}

void ImGuiRenderer::pruneNodes(std::span<const bridge::NodeId> removedIds) {
    for (bridge::NodeId nid : removedIds) {
        m_hoveredNodes.erase(nid);
        if (m_lastFocusedNode.has_value() && *m_lastFocusedNode == nid) {
            m_lastFocusedNode.reset();
        }
        m_textBuffers.erase(nid);
        m_searchBuffers.erase(nid);
        m_colorBuffers.erase(nid);
        m_tabStates.erase(nid);
        m_datePopupStates.erase(nid);
        m_toggleAnim.erase(nid);
        m_lastNodeWidths.erase(nid);
        m_popupStates.erase(nid);
        m_disclosureOpen.erase(nid);
        m_styleCache.erase(nid);
        m_ariaCache.erase(nid);
        m_lastAriaMetadata.erase(nid);
        m_canvasCache.erase(nid);
        m_markdownCache.erase(nid);
        m_floatCsvCache.erase(nid);
        m_optionCsvCache.erase(nid);
        m_lastGeometry.erase(nid);
        m_lastScrollMetrics.erase(nid);
    }
}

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
    m_popupStates.clear();
    m_disclosureOpen.clear();
    m_styleCache.clear();
    m_ariaCache.clear();
    m_lastAriaMetadata.clear();
    m_canvasCache.clear();
    m_markdownCache.clear();
    m_floatCsvCache.clear();
    m_optionCsvCache.clear();
    m_lastGeometry.clear();
    m_lastScrollMetrics.clear();
    m_radioGroupSelection.clear();
    m_openNavSheetKey.clear();
    m_openNavCoverKey.clear();
    m_openDialogRequestId = 0;
}

size_t ImGuiRenderer::trackedUiStateCount() const noexcept {
    return m_hoveredNodes.size()
        + m_textBuffers.size()
        + m_searchBuffers.size()
        + m_colorBuffers.size()
        + m_tabStates.size()
        + m_datePopupStates.size()
        + m_toggleAnim.size()
        + m_lastNodeWidths.size()
        + m_popupStates.size()
        + m_disclosureOpen.size()
        + m_styleCache.size()
        + m_ariaCache.size()
        + m_lastAriaMetadata.size()
        + m_canvasCache.size()
        + m_markdownCache.size()
        + m_floatCsvCache.size()
        + m_optionCsvCache.size()
        + m_lastGeometry.size()
        + m_lastScrollMetrics.size();
}

void ImGuiRenderer::flushDeferredActions(FyreTabSession& session, std::vector<DeferredUiAction>& actions) {
    if (actions.empty()) {
        return;
    }
    // Move into local vector so any re-entrant work cannot invalidate iterators.
    std::vector<DeferredUiAction> batch;
    batch.swap(actions);

    for (auto& act : batch) {
        switch (act.kind) {
        case DeferredUiAction::Kind::Activate:
            (void)session.dispatchActivate(act.nodeId, act.isFrozenSnapshot);
            break;
        case DeferredUiAction::Kind::EditControl:
            (void)session.dispatchEditControl(act.nodeId, act.controlState, act.isFrozenSnapshot);
            break;
        case DeferredUiAction::Kind::CustomEvent:
            (void)session.dispatchCustomEvent(act.nodeId, std::move(act.text), std::move(act.detailJson), act.isFrozenSnapshot);
            break;
        case DeferredUiAction::Kind::Focus:
            (void)session.dispatchFocus(act.optionalNodeId, act.isFrozenSnapshot);
            break;
        case DeferredUiAction::Kind::Hover:
            (void)session.dispatchHover(act.nodeId, act.flag, act.isFrozenSnapshot);
            break;
        case DeferredUiAction::Kind::Navigate:
            session.navigate(act.text);
            break;
        case DeferredUiAction::Kind::LifecycleAction:
            session.performLifecycleAction(act.text);
            break;
        case DeferredUiAction::Kind::RespondDialog:
            session.respondDialog(act.dialogRequestId, act.dialogResponse);
            break;
        case DeferredUiAction::Kind::DismissSheet:
            session.dismissSheet();
            break;
        case DeferredUiAction::Kind::DismissFullScreenCover:
            session.dismissFullScreenCover();
            break;
        case DeferredUiAction::Kind::RetryLastNavigation:
            session.retryLastNavigation();
            break;
        case DeferredUiAction::Kind::DismissErrorBanner:
            session.navigation().dismissErrorBanner();
            break;
        case DeferredUiAction::Kind::SharePayloadAction:
            if (auto shareCap = session.engine().shareCapability()) {
                (void)shareCap->share(act.sharePayload);
            }
            break;
        }
    }
}

const ResolvedImGuiStyle& ImGuiRenderer::resolveNodeStyle(const FyreNode& node, RenderContext& ctx) {
    if (!ctx.isLifecycleTemplate && !ctx.isFrozenSnapshot) {
        if (const auto it = m_styleCache.find(node.id);
            it != m_styleCache.end()
            && it->second.styleRevision == node.styleRevision
            && it->second.modifierGeneration == ctx.modifierGeneration) {
            return it->second.style;
        }
    }

    std::vector<std::string> statements;
    if (node.resolvedStyleStatements.has_value()) {
        statements = *node.resolvedStyleStatements;
    } else if (const auto inlineStyle = node.attribute("style"); inlineStyle.has_value() && !inlineStyle->empty()) {
        statements.emplace_back(*inlineStyle);
    }

    ResolvedImGuiStyle computed;
    const auto* modsPtr = (ctx.customModifiersPtr != nullptr) ? ctx.customModifiersPtr : &ctx.customModifiers;
    if (ctx.styleParser != nullptr && !statements.empty()) {
        computed = ctx.styleParser->resolveStatements(
            node.tagName,
            statements,
            node.attributes,
            ctx.modifierGeneration,
            modsPtr,
            ctx.diagnostics,
            node.summary());
    }

    if (ctx.isLifecycleTemplate || ctx.isFrozenSnapshot) {
        static thread_local ResolvedImGuiStyle scratchStyle;
        scratchStyle = std::move(computed);
        return scratchStyle;
    }

    auto& entry = m_styleCache[node.id];
    entry.styleRevision = node.styleRevision;
    entry.modifierGeneration = ctx.modifierGeneration;
    entry.style = std::move(computed);
    return entry.style;
}

const std::vector<float>& ImGuiRenderer::cachedFloatCsv(const FyreNode& node, std::string_view fallbackCsv) {
    auto& entry = m_floatCsvCache[node.id];
    if (entry.styleRevision != node.styleRevision || entry.values.empty()) {
        entry.values = parseFloatCsv(node.attribute("values").value_or(fallbackCsv));
        if (entry.values.empty()) {
            entry.values = {0.0f, 1.0f};
        }
        entry.styleRevision = node.styleRevision;
    }
    return entry.values;
}

const std::vector<std::string>& ImGuiRenderer::cachedOptionCsv(
    const FyreNode& node,
    std::string_view attrName,
    std::string_view fallbackCsv) {
    auto& entry = m_optionCsvCache[node.id];
    if (entry.styleRevision != node.styleRevision || entry.options.empty()) {
        entry.options = parseOptionCsv(node.attribute(attrName).value_or(fallbackCsv));
        entry.styleRevision = node.styleRevision;
    }
    return entry.options;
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
        const auto prevIt = m_lastGeometry.find(node.id);
        const bool geomChanged = (prevIt == m_lastGeometry.end())
            || std::abs(prevIt->second.x - box.x) > 0.25
            || std::abs(prevIt->second.y - box.y) > 0.25
            || std::abs(prevIt->second.width - box.width) > 0.25
            || std::abs(prevIt->second.height - box.height) > 0.25;
        if (geomChanged) {
            m_lastGeometry[node.id] = box;
            m_layoutDirtyThisFrame = true;
        }
        const std::optional<std::string_view> txtOpt = renderedText.empty()
            ? std::nullopt
            : std::optional<std::string_view>(renderedText);
        ctx.geometry->updateNode(node.id, box, w > 0.0 && h > 0.0, ctx.nextZOrder++, std::nullopt, txtOpt);
    }

    // Hover tracking (deferred so re-entrant commits cannot invalidate node references!)
    const bool hoveredNow = ImGui::IsItemHovered();
    const bool wasHovered = m_hoveredNodes.contains(node.id);
    if (hoveredNow != wasHovered) {
        if (hoveredNow) {
            m_hoveredNodes.insert(node.id);
        } else {
            m_hoveredNodes.erase(node.id);
        }
        if (ctx.session != nullptr) {
            if (ctx.deferredActions != nullptr) {
                DeferredUiAction act;
                act.kind = DeferredUiAction::Kind::Hover;
                act.nodeId = node.id;
                act.flag = hoveredNow;
                act.isFrozenSnapshot = ctx.isFrozenSnapshot;
                ctx.deferredActions->push_back(std::move(act));
            } else {
                (void)ctx.session->dispatchHover(node.id, hoveredNow, ctx.isFrozenSnapshot);
            }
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

    // Focus tracking (deferred)
    if (ImGui::IsItemFocused()) {
        if (!m_lastFocusedNode.has_value() || *m_lastFocusedNode != node.id) {
            m_lastFocusedNode = node.id;
            if (ctx.session != nullptr) {
                if (ctx.deferredActions != nullptr) {
                    DeferredUiAction act;
                    act.kind = DeferredUiAction::Kind::Focus;
                    act.optionalNodeId = node.id;
                    act.isFrozenSnapshot = ctx.isFrozenSnapshot;
                    ctx.deferredActions->push_back(std::move(act));
                } else {
                    (void)ctx.session->dispatchFocus(node.id, ctx.isFrozenSnapshot);
                }
            }
        }
    }

    // Programmatic ScrollIntoView
    if (ctx.session != nullptr) {
        if (const auto pending = ctx.session->store().takePendingScrollIntoView(node.id); pending.has_value()) {
            float ratio = 0.5f;
            switch (pending->anchor) {
            case bridge::ScrollAnchor::Top:
            case bridge::ScrollAnchor::Leading: ratio = 0.0f; break;
            case bridge::ScrollAnchor::Center:
            case bridge::ScrollAnchor::Nearest: ratio = 0.5f; break;
            case bridge::ScrollAnchor::Bottom:
            case bridge::ScrollAnchor::Trailing: ratio = 1.0f; break;
            }
            ImGui::SetScrollHereY(ratio);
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

    // VML 2.1 Core envelope tags (SPEC.md §3.2): <vml>/<body> pass through to children;
    // non-visual lowercase metadata tags (<head>, <title>, <link>, <style>, <meta>, <script>, <template>) are skipped.
    // Note: PascalCase <Link> and <Title> are distinct dialect elements and render normally below!
    if (node.tagName == "body" || node.tagName == "vml") {
        for (bridge::NodeId cid : node.childIds) {
            if (const FyreNode* ch = ctx.findNode(cid); ch != nullptr && !isTemplateSlotNode(*ch)) {
                renderNode(*ch, ctx);
            }
        }
        return;
    }
    if (bridge::isReservedEnvelopeTag(node.tagName)) {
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

    // 2. Cached WAI-ARIA metadata parsing (re-parsed ONLY when node.styleRevision changes!)
    if (ctx.ariaSnapshotOut != nullptr && !ctx.isLifecycleTemplate) {
        auto it = m_ariaCache.find(node.id);
        if (it == m_ariaCache.end() || it->second.styleRevision != node.styleRevision) {
            CachedAriaEntry entry;
            entry.styleRevision = node.styleRevision;
            entry.aria = SafeAttributes::parseAria(
                node.attributes,
                regPtr->spec.defaultAriaRole,
                ctx.diagnostics,
                node.summary());
            (*ctx.ariaSnapshotOut)[node.id] = entry.aria;
            m_ariaCache.insert_or_assign(node.id, std::move(entry));
        } else if (!ctx.ariaSnapshotOut->contains(node.id)) {
            (*ctx.ariaSnapshotOut)[node.id] = it->second.aria;
        }
    }

    // 3. Resolve VSS & inline modifiers (cached per node.styleRevision + modifierGeneration)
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
        const std::string_view fam = SafeAttributes::trimAscii(*style.fontFamily);
        if (SafeAttributes::equalsIgnoreCaseAscii(fam, "monospace")
            || SafeAttributes::equalsIgnoreCaseAscii(fam, "mono")
            || SafeAttributes::equalsIgnoreCaseAscii(fam, "courier")
            || SafeAttributes::equalsIgnoreCaseAscii(fam, "menlo")
            || SafeAttributes::equalsIgnoreCaseAscii(fam, "cousine")) {
            selectedFont = ctx.uiFonts.monospace;
        } else if (ctx.fontRegistry != nullptr) {
            const uint16_t weight = static_cast<uint16_t>(style.fontWeight.value_or(style.bold ? 700 : 400));
            const auto fstyle = style.italic ? bridge::FontStyle::Italic : bridge::FontStyle::Normal;
            if (const auto match = ctx.fontRegistry->matchFont(fam, weight, fstyle); match.has_value()) {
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

    // Strictly unidirectional .searchable(text: attr(query, "")) bar — emits upward CustomEvent("input")!
    if (style.searchText.has_value()) {
        const std::string& auth = *style.searchText;
        auto& sbuf = m_searchBuffers[node.id];
        char searchIdBuf[48];
        std::snprintf(searchIdBuf, sizeof(searchIdBuf), "##search_%llu", static_cast<unsigned long long>(node.id));
        const ImGuiID swid = ImGui::GetID(searchIdBuf);
        if (ImGui::GetActiveID() != swid && sbuf != auth) {
            sbuf = auth;
        }
        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth("", std::nullopt));
        if (detail::inputTextWithHintStdString(searchIdBuf, "Search...", sbuf)) {
            ctx.dispatchCustomEvent(
                node,
                "input",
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

    // 7. Strictly unidirectional .sheet(isPresented: attr(...), content: :slot) & .fullScreenCover(...)
    // Opens popup ONLY on false->true transition (NEVER calls ImGui::OpenPopup every frame!) and emits "dismiss" CustomEvent!
    auto renderUnidirectionalModalSlot = [&](const std::optional<bool>& presented,
                                             const std::optional<std::string>& slotName,
                                             const char* popupPrefix) {
        if (!presented.has_value()) {
            return;
        }
        auto& pstate = m_popupStates[node.id];
        if (!*presented) {
            pstate.wasPresented = false;
            pstate.dismissedLocally = false;
            return;
        }
        if (pstate.dismissedLocally) {
            return;
        }
        char popupIdBuf[64];
        std::snprintf(popupIdBuf, sizeof(popupIdBuf), "%s##slot_%llu", popupPrefix, static_cast<unsigned long long>(node.id));
        if (!pstate.wasPresented) {
            ImGui::OpenPopup(popupIdBuf);
            pstate.wasPresented = true;
        }
        bool open = true;
        if (ImGui::BeginPopupModal(popupIdBuf, &open, ImGuiWindowFlags_AlwaysAutoResize)) {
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
            pstate.dismissedLocally = true;
            ctx.dispatchCustomEvent(node, "dismiss", "{\"reason\":\"user\"}");
        }
    };
    renderUnidirectionalModalSlot(style.sheetPresented, style.sheetSlotName, "Sheet");
    renderUnidirectionalModalSlot(style.coverPresented, style.coverSlotName, "FullScreenCover");
}

void ImGuiRenderer::renderBuiltInElement(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx) {
    const std::string_view tag = node.tagName;
    const bridge::ControlState& effState = node.displayedControlState();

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

        auto renderNavTitleIfAny = [&]() {
            if (tag == "NavigationStack") {
                if (const auto navTitle = node.attribute("title"); navTitle.has_value() && !navTitle->empty()) {
                    const std::string safeTitle = sanitizeImGuiLabel(*navTitle);
                    ImGui::SeparatorText(safeTitle.c_str());
                }
            }
        };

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
                renderNavTitleIfAny();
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
            const std::string_view alignAttr = !style.alignment.empty()
                ? std::string_view(style.alignment)
                : node.attribute("alignment").value_or("");
            if (!alignAttr.empty() && style.width.has_value()) {
                applyHorizontalAlignment(*style.width, alignAttr);
            }
            ImGui::BeginGroup();
            renderNavTitleIfAny();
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
        const std::string_view alignAttr = !style.alignment.empty()
            ? std::string_view(style.alignment)
            : node.attribute("alignment").value_or("");
        if (!alignAttr.empty() && style.width.has_value()) {
            applyHorizontalAlignment(*style.width, alignAttr);
        }
        ImGui::BeginGroup();
        renderChildrenList(true, spacing, wrap);
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "ZStack") {
        const std::string_view alignAttr = !style.alignment.empty()
            ? std::string_view(style.alignment)
            : node.attribute("alignment").value_or("");
        ImGui::BeginGroup();
        const ImVec2 startPos = ImGui::GetCursorPos();
        ImVec2 maxExtent = startPos;
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
            ImGui::SetCursorPos(startPos);
            if (!alignAttr.empty()) {
                applyHorizontalAlignment(estimateChildWidth(*ch, ctx), alignAttr);
            }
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

    // ---- Virtualized <List> & <LazyVStack> using ImGuiListClipper (60+ fps at 10,000+ rows!) ----
    if (tag == "List" || tag == "LazyVStack") {
        float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), 0.0, ctx.diagnostics, node.summary(), "width"))
                : 0.0f);
        float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 240.0, ctx.diagnostics, node.summary(), "height"))
                : (style.fillHeight ? std::max(120.0f, ImGui::GetContentRegionAvail().y) : 240.0f));
        if (w > 0.0f) w = applyDimConstraints(w, style.minWidth, style.maxWidth);
        if (h > 0.0f) h = applyDimConstraints(h, style.minHeight, style.maxHeight);

        ImGuiChildFlags cflags = ImGuiChildFlags_None;
        if (SafeAttributes::parseExplicitBool(node.attributes, "border", tag == "List")) {
            cflags |= ImGuiChildFlags_Borders;
        }
        const float spacing = node.attribute("spacing").has_value()
            ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("spacing"), 4.0, ctx.diagnostics, node.summary(), "spacing"))
            : 4.0f;

        std::string selectedVal;
        if (tag == "List") {
            if (effState.tag == bridge::ControlStateSchema::Selection && !effState.listValues.empty()) {
                selectedVal = effState.listValues.front();
            } else if (const auto sel = node.attribute("selection"); sel.has_value()) {
                selectedVal = std::string(*sel);
            }
        }

        // Collect visible non-template child IDs
        std::vector<bridge::NodeId> items;
        items.reserve(node.childIds.size());
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch != nullptr && !isTemplateSlotNode(*ch)) {
                items.push_back(cid);
            }
        }

        char cidBuf[48];
        std::snprintf(cidBuf, sizeof(cidBuf), "##%s_%llu", tag == "List" ? "List" : "LazyVStack", static_cast<unsigned long long>(node.id));
        if (ImGui::BeginChild(cidBuf, ImVec2(w, h), cflags)) {
            if (ctx.session != nullptr) {
                if (const auto pending = ctx.session->store().takePendingScrollTo(node.id); pending.has_value()) {
                    ImGui::SetScrollX(static_cast<float>(pending->x));
                    ImGui::SetScrollY(static_cast<float>(pending->y));
                }
            }

            StyleScopeGuard spacingGuard;
            spacingGuard.pushVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, spacing));

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(items.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const FyreNode* ch = ctx.findNode(items[static_cast<size_t>(i)]);
                    if (ch == nullptr) continue;
                    ++m_lastFrameVirtualizedRowsRendered;

                    if (tag == "List" && (!selectedVal.empty() || ch->attribute("value").has_value())) {
                        const std::string itemVal(ch->attribute("value").value_or(std::to_string(ch->id)));
                        const bool isSelected = (!selectedVal.empty() && itemVal == selectedVal);
                        if (isSelected) {
                            const ImVec2 pMin = ImGui::GetCursorScreenPos();
                            const float rowW = ImGui::GetContentRegionAvail().x;
                            const float rowH = ImGui::GetFrameHeight();
                            ImGui::GetWindowDrawList()->AddRectFilled(
                                pMin,
                                ImVec2(pMin.x + rowW, pMin.y + rowH),
                                ImGui::GetColorU32(ImGuiCol_Header),
                                4.0f);
                        }
                        renderNode(*ch, ctx);
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                            ctx.dispatchEditControl(node, bridge::ControlState::selection({itemVal}));
                            ctx.dispatchCustomEvent(
                                node,
                                "select",
                                std::string("{\"value\":") + escapeJsonString(itemVal) + "}");
                        }
                    } else {
                        renderNode(*ch, ctx);
                    }
                }
            }

            if (ctx.geometry != nullptr && !ctx.isLifecycleTemplate) {
                const ImVec2 winSz = ImGui::GetWindowSize();
                const bridge::ScrollMetrics sm{
                    static_cast<double>(ImGui::GetScrollX()),
                    static_cast<double>(ImGui::GetScrollY()),
                    static_cast<double>(winSz.x + ImGui::GetScrollMaxX()),
                    static_cast<double>(winSz.y + ImGui::GetScrollMaxY()),
                    static_cast<double>(winSz.x),
                    static_cast<double>(winSz.y),
                };
                if (const auto pit = m_lastScrollMetrics.find(node.id);
                    pit == m_lastScrollMetrics.end() || !(pit->second == sm)) {
                    m_lastScrollMetrics[node.id] = sm;
                    m_layoutDirtyThisFrame = true;
                }
                ctx.geometry->updateScroll(node.id, sm);
            }
        }
        ImGui::EndChild();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Window" || tag == "Child" || tag == "ScrollView") {
        if (tag == "Window" && !SafeAttributes::parseExplicitBool(node.attributes, "open", true)) {
            return;
        }
        float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), 0.0, ctx.diagnostics, node.summary(), "width"))
                : 0.0f);
        float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 0.0, ctx.diagnostics, node.summary(), "height"))
                : (style.fillHeight ? std::max(120.0f, ImGui::GetContentRegionAvail().y) : (tag == "ScrollView" ? 220.0f : 0.0f)));
        if (w > 0.0f) w = applyDimConstraints(w, style.minWidth, style.maxWidth);
        if (h > 0.0f) h = applyDimConstraints(h, style.minHeight, style.maxHeight);

        ImGuiChildFlags cflags = (h > 0.0f) ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY;
        if (SafeAttributes::parseExplicitBool(node.attributes, "border", tag == "Child" || tag == "Window" || tag == "ScrollView")) {
            cflags |= ImGuiChildFlags_Borders;
        }

        ImGuiWindowFlags wflags = ImGuiWindowFlags_None;
        if (tag == "Window") {
            wflags |= parseWindowFlagsAttr(node.attribute("flags"));
        }
        if (tag == "ScrollView") {
            if (const auto axes = node.attribute("axes"); axes.has_value()) {
                if (SafeAttributes::equalsIgnoreCaseAscii(*axes, "horizontal")
                    || SafeAttributes::equalsIgnoreCaseAscii(*axes, "both")) {
                    wflags |= ImGuiWindowFlags_HorizontalScrollbar;
                }
            }
            if (!SafeAttributes::parseExplicitBool(node.attributes, "showsIndicators", true)) {
                wflags |= ImGuiWindowFlags_NoScrollbar;
            }
        }

        if (style.minWidth.has_value() || style.maxWidth.has_value() || style.minHeight.has_value() || style.maxHeight.has_value()) {
            ImGui::SetNextWindowSizeConstraints(
                ImVec2(style.minWidth.value_or(0.0f), style.minHeight.value_or(0.0f)),
                ImVec2(style.maxWidth.value_or(FLT_MAX), style.maxHeight.value_or(FLT_MAX)));
        }
        char cidBuf[48];
        std::snprintf(cidBuf, sizeof(cidBuf), "##%s_%llu", node.tagName.c_str(), static_cast<unsigned long long>(node.id));
        if (ImGui::BeginChild(cidBuf, ImVec2(w, h), cflags, wflags)) {
            if (ctx.session != nullptr) {
                if (const auto pending = ctx.session->store().takePendingScrollTo(node.id); pending.has_value()) {
                    ImGui::SetScrollX(static_cast<float>(pending->x));
                    ImGui::SetScrollY(static_cast<float>(pending->y));
                }
            }
            if (const auto title = node.attribute("title"); title.has_value() && !title->empty() && tag == "Window") {
                const std::string safeTitle = sanitizeImGuiLabel(*title);
                ImGui::SeparatorText(safeTitle.c_str());
            }
            renderChildrenList(false, 4.0f);

            if (ctx.geometry != nullptr && !ctx.isLifecycleTemplate) {
                const ImVec2 winSz = ImGui::GetWindowSize();
                const bridge::ScrollMetrics sm{
                    static_cast<double>(ImGui::GetScrollX()),
                    static_cast<double>(ImGui::GetScrollY()),
                    static_cast<double>(winSz.x + ImGui::GetScrollMaxX()),
                    static_cast<double>(winSz.y + ImGui::GetScrollMaxY()),
                    static_cast<double>(winSz.x),
                    static_cast<double>(winSz.y),
                };
                if (const auto pit = m_lastScrollMetrics.find(node.id);
                    pit == m_lastScrollMetrics.end() || !(pit->second == sm)) {
                    m_lastScrollMetrics[node.id] = sm;
                    m_layoutDirtyThisFrame = true;
                }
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

            // Render declared header / label template slot if present (1:1 Manifest Truth!)
            const FyreNode* headerSlot = (tag == "GroupBox")
                ? ctx.findTemplateSlot(node, "label")
                : ctx.findTemplateSlot(node, "header");
            if (headerSlot != nullptr) {
                renderNode(*headerSlot, ctx);
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
            } else if (const auto title = node.attribute("title").has_value()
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

            if (const FyreNode* footerSlot = ctx.findTemplateSlot(node, "footer");
                footerSlot != nullptr && (tag == "Card" || tag == "Section")) {
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                renderNode(*footerSlot, ctx);
            } else if (const auto footer = node.attribute("footer"); footer.has_value() && !footer->empty()) {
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
        if (tag == "HGrid") {
            const int rowsCount = std::max(
                1,
                static_cast<int>(SafeAttributes::parseFiniteDouble(
                    node.attribute("rows").value_or("2"), 2.0, ctx.diagnostics, node.summary(), "rows")));
            int visibleChildren = 0;
            for (bridge::NodeId cid : node.childIds) {
                const FyreNode* ch = ctx.findNode(cid);
                if (ch != nullptr && !isTemplateSlotNode(*ch)) ++visibleChildren;
            }
            cols = std::max(1, (visibleChildren + rowsCount - 1) / rowsCount);
        } else if (const auto c = node.attribute("columns"); c.has_value()) {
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
        StyleScopeGuard gridGuard;
        if (const auto spAttr = node.attribute("spacing"); spAttr.has_value()) {
            const float sp = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                *spAttr, 6.0, ctx.diagnostics, node.summary(), "spacing"));
            gridGuard.pushVar(ImGuiStyleVar_CellPadding, ImVec2(sp * 0.5f, sp * 0.5f));
        }
        char tblIdBuf[48];
        std::snprintf(tblIdBuf, sizeof(tblIdBuf), "##Grid_%llu", static_cast<unsigned long long>(node.id));
        if (ImGui::BeginTable(tblIdBuf, cols, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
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
        char sideIdBuf[48];
        char detailIdBuf[48];
        std::snprintf(sideIdBuf, sizeof(sideIdBuf), "##SplitSidebar_%llu", static_cast<unsigned long long>(node.id));
        std::snprintf(detailIdBuf, sizeof(detailIdBuf), "##SplitDetail_%llu", static_cast<unsigned long long>(node.id));
        const float h = style.height.value_or(240.0f);

        ImGui::SetNextWindowSizeConstraints(ImVec2(120.0f, -1.0f), ImVec2(std::max(160.0f, availW - 140.0f), FLT_MAX));
        if (ImGui::BeginChild(sideIdBuf, ImVec2(sideW, h), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
            if (sidebar != nullptr) renderNode(*sidebar, ctx);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild(detailIdBuf, ImVec2(0.0f, h), ImGuiChildFlags_Borders)) {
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
        std::string title(node.attribute("title").value_or(node.attribute("label").value_or("Section")));
        if (tag == "DisclosureGroup") {
            if (const FyreNode* labelSlot = ctx.findTemplateSlot(node, "label")) {
                const std::string slotText = ctx.collectText(*labelSlot);
                if (!slotText.empty()) title = slotText;
            }
        }
        const bool defaultOpen = SafeAttributes::parseExplicitBool(node.attributes, "defaultOpen", false)
            || SafeAttributes::parseExplicitBool(node.attributes, "isExpanded", false)
            || (effState.tag == bridge::ControlStateSchema::Checked && effState.checkedValue);
        const ImGuiTreeNodeFlags flags = defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        const std::string safeTitle = formatSafeWidgetLabel(title, "hdr", node.id);
        const bool isOpen = ImGui::CollapsingHeader(safeTitle.c_str(), flags);
        auto [it, inserted] = m_disclosureOpen.try_emplace(node.id, isOpen);
        if (!inserted && it->second != isOpen) {
            it->second = isOpen;
            ctx.dispatchEditControl(node, bridge::ControlState::checked(isOpen));
        }
        if (isOpen) {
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
            || SafeAttributes::parseExplicitBool(node.attributes, "isExpanded", false)
            || (effState.tag == bridge::ControlStateSchema::Checked && effState.checkedValue);
        const ImGuiTreeNodeFlags flags = defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        const std::string safeLabel = formatSafeWidgetLabel(label, "tree", node.id);
        const bool isOpen = ImGui::TreeNodeEx(safeLabel.c_str(), flags);
        auto [it, inserted] = m_disclosureOpen.try_emplace(node.id, isOpen);
        if (!inserted && it->second != isOpen) {
            it->second = isOpen;
            ctx.dispatchEditControl(node, bridge::ControlState::checked(isOpen));
        }
        if (isOpen) {
            renderChildrenList(false, 2.0f);
            ImGui::TreePop();
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "TabBar" || tag == "TabView") {
        char barIdBuf[48];
        std::snprintf(barIdBuf, sizeof(barIdBuf), "##TabBar_%llu", static_cast<unsigned long long>(node.id));
        std::string controlledSel;
        if (effState.tag == bridge::ControlStateSchema::Selection && !effState.listValues.empty()) {
            controlledSel = effState.listValues.front();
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
        if (ImGui::BeginTabBar(barIdBuf)) {
            for (bridge::NodeId cid : node.childIds) {
                const FyreNode* ch = ctx.findNode(cid);
                if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
                if (ch->tagName == "TabItem" || ch->tagName == "Tab") {
                    NodeIdScopeGuard tabIdGuard(ch->id);
                    const std::string title(ch->attribute("title").value_or(ch->attribute("label").value_or("Tab")));
                    const std::string val(ch->attribute("value").value_or(title));
                    const std::string tabLabel = sanitizeImGuiLabel(title) + "###tab_" + std::to_string(ch->id);
                    ImGuiTabItemFlags tflags = ImGuiTabItemFlags_None;
                    if (applyControlledNow && val == controlledSel) {
                        tflags |= ImGuiTabItemFlags_SetSelected;
                    }
                    const bool isSelected = ImGui::BeginTabItem(tabLabel.c_str(), nullptr, tflags);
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

    // ---- Virtualized <Table> with full manifest flags + ImGuiListClipper ----
    if (tag == "Table") {
        std::vector<const FyreNode*> cols;
        std::vector<const FyreNode*> rows;
        rows.reserve(node.childIds.size());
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

        ImGuiTableFlags tflags = ImGuiTableFlags_SizingStretchProp;
        if (SafeAttributes::parseExplicitBool(node.attributes, "borders", true)) {
            tflags |= ImGuiTableFlags_Borders;
        }
        if (SafeAttributes::parseExplicitBool(node.attributes, "rowBg", true)) {
            tflags |= ImGuiTableFlags_RowBg;
        }
        if (SafeAttributes::parseExplicitBool(node.attributes, "resizable", false)) {
            tflags |= ImGuiTableFlags_Resizable;
        }
        if (SafeAttributes::parseExplicitBool(node.attributes, "sortable", false)) {
            tflags |= ImGuiTableFlags_Sortable;
        }

        const bool hasHeight = style.height.has_value() || node.attribute("height").has_value();
        const bool virtualize = hasHeight || rows.size() > 32u;
        float tableH = 0.0f;
        if (virtualize) {
            tflags |= ImGuiTableFlags_ScrollY;
            tableH = style.height.value_or(
                node.attribute("height").has_value()
                    ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 260.0, ctx.diagnostics, node.summary(), "height"))
                    : 260.0f);
        }

        std::string selectedRowVal;
        if (effState.tag == bridge::ControlStateSchema::Selection && !effState.listValues.empty()) {
            selectedRowVal = effState.listValues.front();
        }

        char tblIdBuf[48];
        std::snprintf(tblIdBuf, sizeof(tblIdBuf), "##Table_%llu", static_cast<unsigned long long>(node.id));
        if (ImGui::BeginTable(tblIdBuf, colCount, tflags, ImVec2(0.0f, tableH))) {
            if (!cols.empty()) {
                for (int i = 0; i < colCount; ++i) {
                    const FyreNode* colNode = cols[static_cast<size_t>(i)];
                    const std::string hTitle = sanitizeImGuiLabel(colNode->attribute("title").value_or("Col"));
                    ImGuiTableColumnFlags cflags = ImGuiTableColumnFlags_None;
                    float colWidth = 0.0f;
                    if (const auto wAttr = colNode->attribute("width"); wAttr.has_value()) {
                        colWidth = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                            *wAttr, 0.0, ctx.diagnostics, colNode->summary(), "width"));
                        if (colWidth > 0.0f) {
                            cflags |= ImGuiTableColumnFlags_WidthFixed;
                        }
                    }
                    ImGui::TableSetupColumn(hTitle.c_str(), cflags, colWidth);
                }
                if (virtualize) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                }
                ImGui::TableHeadersRow();
            }

            auto renderTableRow = [&](const FyreNode* row) {
                ImGui::TableNextRow();
                const std::string rowVal(row->attribute("value").value_or(std::to_string(row->id)));
                const bool rowSelected = SafeAttributes::parseExplicitBool(row->attributes, "selected", false)
                    || (!selectedRowVal.empty() && selectedRowVal == rowVal);
                if (rowSelected) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_Header));
                }
                int ci = 0;
                bool rowClicked = false;
                for (bridge::NodeId cellId : row->childIds) {
                    if (ci >= colCount) break;
                    const FyreNode* cell = ctx.findNode(cellId);
                    if (cell == nullptr || isTemplateSlotNode(*cell)) continue;
                    ImGui::TableSetColumnIndex(ci++);
                    renderNode(*cell, ctx);
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                        rowClicked = true;
                    }
                }
                if (rowClicked) {
                    ctx.dispatchActivate(*row);
                    ctx.dispatchEditControl(node, bridge::ControlState::selection({rowVal}));
                    ctx.dispatchCustomEvent(
                        node,
                        "select",
                        std::string("{\"value\":") + escapeJsonString(rowVal) + "}");
                }
            };

            if (virtualize) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(rows.size()));
                while (clipper.Step()) {
                    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                        ++m_lastFrameVirtualizedRowsRendered;
                        renderTableRow(rows[static_cast<size_t>(r)]);
                    }
                }
            } else {
                for (const FyreNode* row : rows) {
                    renderTableRow(row);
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
        const std::string safeLabel = formatSafeWidgetLabel(label, "menu", node.id);
        if (ImGui::Button(safeLabel.c_str())) {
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
        const std::string safeLabel = formatSafeWidgetLabel(label, "mi", node.id);
        const std::string shortcut(node.attribute("shortcut").value_or(""));
        if (ImGui::MenuItem(safeLabel.c_str(), shortcut.empty() ? nullptr : shortcut.c_str())) {
            ctx.dispatchActivate(node);
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    // ---- Strictly Unidirectional <Popup> / <Modal> / <Dialog> ----
    // Calls ImGui::OpenPopup ONLY on false->true transition; on close emits "dismiss" CustomEvent (NEVER mutates DOM attrs!).
    if (tag == "Popup" || tag == "Modal" || tag == "Dialog") {
        const bool hasOpenAttr = SafeAttributes::parseExplicitBool(node.attributes, "open", false);
        const bool hasIsPresentedAttr = SafeAttributes::parseExplicitBool(node.attributes, "isPresented", false);
        const bool hasControlChecked = (effState.tag == bridge::ControlStateSchema::Checked && effState.checkedValue);
        const bool isOpen = hasOpenAttr || hasIsPresentedAttr || hasControlChecked;

        auto& pstate = m_popupStates[node.id];
        if (!isOpen) {
            pstate.wasPresented = false;
            pstate.dismissedLocally = false;
            return;
        }
        if (pstate.dismissedLocally) {
            return;
        }

        const std::string title(node.attribute("title").value_or("Dialog"));
        const std::string popupId = formatSafeWidgetLabel(title, "Modal", node.id);
        if (!pstate.wasPresented) {
            ImGui::OpenPopup(popupId.c_str());
            pstate.wasPresented = true;
        }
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
            pstate.dismissedLocally = true;
            ctx.dispatchCustomEvent(node, "dismiss", "{\"reason\":\"user\"}");
            if (effState.tag == bridge::ControlStateSchema::Checked) {
                ctx.dispatchEditControl(node, bridge::ControlState::checked(false));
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
            const std::string safeLbl = sanitizeImGuiLabel(lbl);
            ImGui::SeparatorText(safeLbl.c_str());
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
        detail::renderMarkdownBlock(text, style, ctx, m_markdownCache[node.id]);
        drawTextDecorations(style);
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Text") {
        std::string text = ctx.collectText(node);
        if (text.empty() && node.attribute("content").has_value()) {
            text = std::string(*node.attribute("content"));
        }
        if (ctx.isLifecycleTemplate) {
            if (const auto ctxKey = node.attribute("context"); ctxKey.has_value()) {
                text = FyreLifecycleTemplateStore::resolveContextText(*ctxKey, text, ctx.lifecycleValues);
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
        const std::string_view variant = node.attribute("variant").value_or("accent");
        ImU32 bg = IM_COL32(249, 115, 22, 230);
        ImU32 fg = IM_COL32(255, 255, 255, 255);
        if (SafeAttributes::equalsIgnoreCaseAscii(variant, "success") || SafeAttributes::equalsIgnoreCaseAscii(variant, "green")) {
            bg = IM_COL32(22, 163, 74, 230);
        } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "warning") || SafeAttributes::equalsIgnoreCaseAscii(variant, "amber")) {
            bg = IM_COL32(234, 179, 8, 240);
            fg = IM_COL32(15, 23, 42, 255);
        } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "danger")
                   || SafeAttributes::equalsIgnoreCaseAscii(variant, "destructive")
                   || SafeAttributes::equalsIgnoreCaseAscii(variant, "error")) {
            bg = IM_COL32(220, 38, 38, 230);
        } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "info") || SafeAttributes::equalsIgnoreCaseAscii(variant, "blue")) {
            bg = IM_COL32(37, 99, 235, 230);
        } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "neutral") || SafeAttributes::equalsIgnoreCaseAscii(variant, "muted")) {
            bg = IM_COL32(71, 85, 105, 230);
        }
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
        const std::string icon(node.attribute("icon").value_or(""));
        const std::string rawTitle(node.attribute("title").value_or("Content Unavailable"));
        const std::string title = icon.empty() ? rawTitle : ("[" + icon + "] " + rawTitle);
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

    // ---- Buttons & Links (All labels sanitized against ## / ### injection!) ----
    if (tag == "Button" || tag == "SmallButton" || tag == "NavigationLink" || tag == "ShareLink") {
        std::string label = ctx.collectText(node);
        if (label.empty()) {
            label = std::string(node.attribute("title").value_or(node.attribute("label").value_or("Button")));
        }
        const std::string_view variant = node.attribute("variant").value_or(node.attribute("role").value_or(""));

        StyleScopeGuard btnGuard;
        if (!style.buttonColor.has_value()) {
            if (SafeAttributes::equalsIgnoreCaseAscii(variant, "primary") || SafeAttributes::equalsIgnoreCaseAscii(variant, "accent")) {
                const RgbaColor ac = style.accentColor.value_or(RgbaColor{0.95f, 0.42f, 0.10f, 1.0f});
                btnGuard.pushCol(ImGuiCol_Button, ac);
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {std::min(1.0f, ac.r + 0.06f), std::min(1.0f, ac.g + 0.08f), std::min(1.0f, ac.b + 0.08f), 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {std::max(0.0f, ac.r - 0.10f), std::max(0.0f, ac.g - 0.08f), std::max(0.0f, ac.b - 0.04f), 1.0f});
                if (!style.textColor.has_value()) {
                    btnGuard.pushCol(ImGuiCol_Text, {1.0f, 1.0f, 1.0f, 1.0f});
                }
            } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "destructive") || SafeAttributes::equalsIgnoreCaseAscii(variant, "danger")) {
                btnGuard.pushCol(ImGuiCol_Button, {0.82f, 0.20f, 0.22f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {0.92f, 0.28f, 0.28f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {0.68f, 0.16f, 0.18f, 1.0f});
                if (!style.textColor.has_value()) {
                    btnGuard.pushCol(ImGuiCol_Text, {1.0f, 1.0f, 1.0f, 1.0f});
                }
            } else if (SafeAttributes::equalsIgnoreCaseAscii(variant, "plain") || SafeAttributes::equalsIgnoreCaseAscii(variant, "ghost")) {
                btnGuard.pushCol(ImGuiCol_Button, {0.0f, 0.0f, 0.0f, 0.0f});
            }
        }

        const std::string safeLabel = formatSafeWidgetLabel(label, "btn", node.id);
        const float reqW = style.fillWidth ? -FLT_MIN : style.width.value_or(0.0f);
        const float reqH = style.height.value_or(0.0f);
        if (!style.alignment.empty() && reqW >= 0.0f) {
            const float estW = (reqW > 0.0f) ? reqW : (ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f);
            applyHorizontalAlignment(estW, style.alignment);
        }
        const ImVec2 btnSize(reqW, reqH);
        const bool clicked = (tag == "SmallButton")
            ? ImGui::SmallButton(safeLabel.c_str())
            : ImGui::Button(safeLabel.c_str(), btnSize);

        if (clicked) {
            if (tag == "ShareLink" && ctx.session != nullptr) {
                SharePayload sp;
                sp.title = std::string(node.attribute("subject").value_or(node.attribute("title").value_or(label)));
                sp.text = std::string(node.attribute("message").value_or(""));
                sp.url = std::string(node.attribute("item").value_or(node.attribute("href").value_or("")));
                ctx.requestShare(std::move(sp));
            }
            if (tag == "NavigationLink" && ctx.session != nullptr) {
                const auto dest = node.attribute("destination").has_value()
                    ? node.attribute("destination")
                    : node.attribute("href");
                if (dest.has_value()) {
                    if (const auto safe = SafeAttributes::sanitizeUrl(*dest, bridge::UrlContext::Navigation, ctx.diagnostics, node.summary(), "destination")) {
                        ctx.requestNavigate(*safe);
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
        const std::string safeLabel = formatSafeWidgetLabel(label, "lnk", node.id);
        if (ImGui::TextLink(safeLabel.c_str())) {
            if (safeUrl.has_value() && ctx.session != nullptr) {
                ctx.requestNavigate(*safeUrl);
            }
            ctx.dispatchActivate(node);
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    // ---- Form Controls (All read displayedControlState(), all escape labels, strictly unidirectional!) ----
    if (tag == "Checkbox") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        const std::string safeLabel = formatSafeWidgetLabel(label, "chk", node.id);
        bool checked = (effState.tag == bridge::ControlStateSchema::Checked)
            ? effState.checkedValue
            : (SafeAttributes::parseExplicitBool(node.attributes, "checked", false)
               || SafeAttributes::parseExplicitBool(node.attributes, "isOn", false));
        if (ImGui::Checkbox(safeLabel.c_str(), &checked)) {
            ctx.dispatchEditControl(node, bridge::ControlState::checked(checked));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Toggle" || tag == "Switch") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        bool checked = (effState.tag == bridge::ControlStateSchema::Checked)
            ? effState.checkedValue
            : (SafeAttributes::parseExplicitBool(node.attributes, "isOn", false)
               || SafeAttributes::parseExplicitBool(node.attributes, "checked", false));
        auto [it, inserted] = m_toggleAnim.try_emplace(node.id, checked ? 1.0f : 0.0f);
        char swIdBuf[48];
        std::snprintf(swIdBuf, sizeof(swIdBuf), "##toggle_%llu", static_cast<unsigned long long>(node.id));
        if (detail::renderToggleSwitch(swIdBuf, label, checked, it->second, style, ctx)) {
            ctx.dispatchEditControl(node, bridge::ControlState::checked(checked));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "RadioButton") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        const std::string safeLabel = formatSafeWidgetLabel(label, "rad", node.id);
        const std::string group(node.attribute("group").value_or("default"));
        const std::string value(node.attribute("value").value_or(label));
        bool active = (effState.tag == bridge::ControlStateSchema::Checked)
            ? effState.checkedValue
            : SafeAttributes::parseExplicitBool(node.attributes, "checked", false);
        if (const auto it = m_radioGroupSelection.find(group); it != m_radioGroupSelection.end()) {
            active = (it->second == value);
        }
        if (ImGui::RadioButton(safeLabel.c_str(), active)) {
            m_radioGroupSelection[group] = value;
            ctx.dispatchEditControl(node, bridge::ControlState::checked(true));
        }
        recordGeometryAndInteractions(node, style, label, ctx);
        return;
    }

    if (tag == "Slider" || tag == "SliderInt" || tag == "DragFloat" || tag == "Stepper") {
        const std::string label(node.attribute("label").value_or(ctx.collectText(node)));
        const std::string safeLabel = formatSafeWidgetLabel(label, "num", node.id);
        const ClosedRange range = SafeAttributes::parseClosedRange(node.attributes, 0.0, 100.0, ctx.diagnostics, node.summary());
        double val = (effState.tag == bridge::ControlStateSchema::Numeric)
            ? effState.numericValue
            : SafeAttributes::parseFiniteDouble(node.attribute("value").value_or("0"), range.min, ctx.diagnostics, node.summary(), "value");
        const bool hasStepAttr = node.attribute("step").has_value();
        const double step = SafeAttributes::parseNonNegativeExtent(node.attribute("step").value_or("1"), 1.0, ctx.diagnostics, node.summary(), "step");

        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth(label, style.width));
        bool changed = false;
        if (tag == "SliderInt") {
            constexpr double kMinInt = static_cast<double>(std::numeric_limits<int>::min() / 2);
            constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max() / 2);
            const int iMin = static_cast<int>(std::lround(std::clamp(range.min, kMinInt, kMaxInt)));
            const int iMax = static_cast<int>(std::lround(std::clamp(range.max, static_cast<double>(iMin), kMaxInt)));
            int iv = static_cast<int>(std::lround(std::clamp(val, static_cast<double>(iMin), static_cast<double>(iMax))));
            if (ImGui::SliderInt(safeLabel.c_str(), &iv, iMin, iMax)) {
                if (hasStepAttr && step >= 1.0) {
                    const int iStep = std::max(1, static_cast<int>(std::lround(step)));
                    iv = iMin + ((iv - iMin) / iStep) * iStep;
                }
                val = static_cast<double>(iv);
                changed = true;
            }
        } else if (tag == "DragFloat") {
            float fv = static_cast<float>(val);
            const float speed = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
                node.attribute("speed").value_or("0.5"), 0.5, ctx.diagnostics, node.summary(), "speed"));
            const char* fmt = validateSafeFloatFormat(node.attribute("format"), "%.3f", ctx.diagnostics, node);
            if (ImGui::DragFloat(safeLabel.c_str(), &fv, speed, static_cast<float>(range.min), static_cast<float>(range.max), fmt)) {
                val = static_cast<double>(fv);
                changed = true;
            }
        } else if (tag == "Stepper") {
            double dv = val;
            if (ImGui::InputDouble(safeLabel.c_str(), &dv, step > 0.0 ? step : 1.0, step * 5.0, "%.2f")) {
                val = std::clamp(dv, range.min, range.max);
                changed = true;
            }
        } else {
            float fv = static_cast<float>(val);
            const char* fmt = validateSafeFloatFormat(node.attribute("format"), "%.3f", ctx.diagnostics, node);
            if (ImGui::SliderFloat(safeLabel.c_str(), &fv, static_cast<float>(range.min), static_cast<float>(range.max), fmt)) {
                val = static_cast<double>(fv);
                if (hasStepAttr && step > 0.0) {
                    val = std::clamp(range.min + std::round((val - range.min) / step) * step, range.min, range.max);
                }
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
        const std::string safeLabel = formatSafeWidgetLabel(label, "sel", node.id);
        const auto& options = cachedOptionCsv(node, "options", "Option A,Option B,Option C");
        std::string current = (effState.tag == bridge::ControlStateSchema::Selection && !effState.listValues.empty())
            ? effState.listValues.front()
            : std::string(node.attribute("value").value_or(node.attribute("selection").value_or(
                  node.attribute("selected").value_or(options.empty() ? "" : options.front()))));

        const float itemW = detail::computeLabeledItemWidth(label, style.width);
        ImGui::SetNextItemWidth(itemW);
        if (tag == "ListBox") {
            const float listH = style.height.value_or(
                node.attribute("height").has_value()
                    ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 96.0, ctx.diagnostics, node.summary(), "height"))
                    : 96.0f);
            if (ImGui::BeginListBox(safeLabel.c_str(), ImVec2(itemW, listH))) {
                if (options.size() > 32u) {
                    ImGuiListClipper clipper;
                    clipper.Begin(static_cast<int>(options.size()));
                    while (clipper.Step()) {
                        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                            ++m_lastFrameVirtualizedRowsRendered;
                            const auto& opt = options[static_cast<size_t>(i)];
                            const bool selected = (opt == current);
                            const std::string safeOpt = sanitizeImGuiLabel(opt) + "##lb_" + std::to_string(i);
                            if (ImGui::Selectable(safeOpt.c_str(), selected)) {
                                ctx.dispatchEditControl(node, bridge::ControlState::selection({opt}));
                            }
                        }
                    }
                } else {
                    for (size_t i = 0; i < options.size(); ++i) {
                        const auto& opt = options[i];
                        const bool selected = (opt == current);
                        const std::string safeOpt = sanitizeImGuiLabel(opt) + "##lb_" + std::to_string(i);
                        if (ImGui::Selectable(safeOpt.c_str(), selected)) {
                            ctx.dispatchEditControl(node, bridge::ControlState::selection({opt}));
                        }
                    }
                }
                ImGui::EndListBox();
            }
        } else {
            const std::string safePreview = sanitizeImGuiLabel(current);
            if (ImGui::BeginCombo(safeLabel.c_str(), safePreview.c_str())) {
                for (size_t i = 0; i < options.size(); ++i) {
                    const auto& opt = options[i];
                    const bool selected = (opt == current);
                    const std::string safeOpt = sanitizeImGuiLabel(opt) + "##cb_" + std::to_string(i);
                    if (ImGui::Selectable(safeOpt.c_str(), selected)) {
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
        const std::string authoritative = (effState.tag == bridge::ControlStateSchema::Text)
            ? effState.textValue
            : std::string(node.attribute("value").value_or(""));

        const std::string displayLabel = formatSafeWidgetLabel(label, "input", node.id);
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
        const std::string safeLabel = formatSafeWidgetLabel(label, "clr", node.id);
        const std::string rawColor = (effState.tag == bridge::ControlStateSchema::Color)
            ? effState.textValue
            : std::string(node.attribute("value").value_or(node.attribute("color").value_or("#f97316")));

        auto& cbuf = m_colorBuffers[node.id];
        if (cbuf.lastSyncedHex != rawColor) {
            const RgbaColor parsed = ImGuiModifierParser::parseColor(rawColor).value_or(RgbaColor{0.98f, 0.45f, 0.09f, 1.0f});
            cbuf.rgba = {parsed.r, parsed.g, parsed.b, parsed.a};
            cbuf.lastSyncedHex = rawColor;
        }

        ImGui::SetNextItemWidth(detail::computeLabeledItemWidth(label, style.width));
        if (ImGui::ColorEdit4(safeLabel.c_str(), cbuf.rgba.data(), ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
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
        const double rawVal = (effState.tag == bridge::ControlStateSchema::Numeric)
            ? effState.numericValue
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
        const double val = (effState.tag == bridge::ControlStateSchema::Numeric)
            ? effState.numericValue
            : SafeAttributes::parseFiniteDouble(node.attribute("value").value_or("65"), range.min, ctx.diagnostics, node.summary(), "value");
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
        if (tag == "BusyIndicator" && !SafeAttributes::parseExplicitBool(node.attributes, "running", true)) {
            return;
        }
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
            ImGui::TextUnformatted(lbl->data(), lbl->data() + lbl->size());
        }
        recordGeometryAndInteractions(node, style, "Loading", ctx);
        return;
    }

    if (tag == "PlotLines" || tag == "PlotHistogram" || tag == "Sparkline") {
        const auto& vals = cachedFloatCsv(node, "10,24,18,42,35,58,49,72");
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
            ImU32 lineCol = style.accentColor.has_value() ? toImU32(*style.accentColor) : IM_COL32(56, 189, 248, 255);
            if (const auto colAttr = node.attribute("color"); colAttr.has_value()) {
                if (const auto parsed = ImGuiModifierParser::parseColor(*colAttr); parsed.has_value()) {
                    lineCol = toImU32(*parsed);
                }
            }
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), lineCol, 0, 2.0f);
            ImGui::Dummy(ImVec2(w, h));
        } else {
            const std::string safeLbl = formatSafeWidgetLabel(lbl, "plt", node.id);
            const float labelExtra = lbl.empty() ? 0.0f : (ImGui::CalcTextSize(lbl.c_str()).x + ImGui::GetStyle().ItemInnerSpacing.x + 4.0f);
            const float plotW = style.width.has_value()
                ? std::min(*style.width, std::max(60.0f, availW - labelExtra))
                : std::max(60.0f, availW - labelExtra);
            const float scaleMin = node.attribute("min").has_value()
                ? static_cast<float>(SafeAttributes::parseFiniteDouble(*node.attribute("min"), FLT_MAX, ctx.diagnostics, node.summary(), "min"))
                : FLT_MAX;
            const float scaleMax = node.attribute("max").has_value()
                ? static_cast<float>(SafeAttributes::parseFiniteDouble(*node.attribute("max"), FLT_MAX, ctx.diagnostics, node.summary(), "max"))
                : FLT_MAX;

            if (tag == "PlotHistogram") {
                ImGui::PlotHistogram(
                    safeLbl.c_str(),
                    vals.data(),
                    static_cast<int>(vals.size()),
                    0,
                    overlay.empty() ? nullptr : overlay.c_str(),
                    scaleMin,
                    scaleMax,
                    ImVec2(plotW, h));
            } else {
                ImGui::PlotLines(
                    safeLbl.c_str(),
                    vals.data(),
                    static_cast<int>(vals.size()),
                    0,
                    overlay.empty() ? nullptr : overlay.c_str(),
                    scaleMin,
                    scaleMax,
                    ImVec2(plotW, h));
            }
        }
        recordGeometryAndInteractions(node, style, lbl, ctx);
        return;
    }

    // ---- Vector Primitives & Shapes ----
    if (tag == "Canvas" || tag == "Rectangle" || tag == "RoundedRectangle" || tag == "Circle" || tag == "Capsule") {
        const float availW = std::max(40.0f, ImGui::GetContentRegionAvail().x);
        float defaultW = (tag == "Circle") ? 64.0f : (tag == "Canvas" ? 420.0f : 120.0f);
        float defaultH = (tag == "Circle") ? 64.0f : (tag == "Canvas" ? 130.0f : 52.0f);
        if (tag == "Circle") {
            if (const auto diam = node.attribute("diameter"); diam.has_value()) {
                const float d = static_cast<float>(SafeAttributes::parseNonNegativeExtent(*diam, 64.0, ctx.diagnostics, node.summary(), "diameter"));
                defaultW = defaultH = d;
            } else if (const auto rad = node.attribute("radius"); rad.has_value()) {
                const float r = static_cast<float>(SafeAttributes::parseNonNegativeExtent(*rad, 32.0, ctx.diagnostics, node.summary(), "radius"));
                defaultW = defaultH = r * 2.0f;
            }
        }

        float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), defaultW, ctx.diagnostics, node.summary(), "width"))
                : defaultW);
        float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), defaultH, ctx.diagnostics, node.summary(), "height"))
                : defaultH);
        w = applyDimConstraints(style.fillWidth ? availW : std::min(w, availW), style.minWidth, style.maxWidth);
        h = applyDimConstraints(h, style.minHeight, style.maxHeight);

        if (!style.alignment.empty()) {
            applyHorizontalAlignment(w, style.alignment);
        }

        if (tag == "Canvas") {
            detail::renderCanvasWidget(node, style, ctx, m_canvasCache[node.id], w, h);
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

    // ---- Media & Fonts (applying ALL 5 VSS §11 Image Modifiers & atomic GL/main-thread texture handle!) ----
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
            ImTextureID texId = static_cast<ImTextureID>(res.image->loadGpuTextureId());
            if (texId == ImTextureID_Invalid && ctx.textureUploader) {
                texId = ctx.textureUploader(*res.image);
                res.image->storeGpuTextureId(static_cast<uint64_t>(texId));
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
        return;
    }

    // ---- Declarative Animations ----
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
        const std::string_view easing = node.attribute("easing").value_or("ease-in-out");

        float wave = 0.0f;
        if (!ctx.reducedMotion) {
            const float cycles = ctx.timeSeconds / duration;
            if (!repeating && cycles >= 1.0f) {
                wave = 1.0f;
            } else {
                const float pingPong = 1.0f - std::abs(std::fmod(cycles, 2.0f) - 1.0f);
                if (SafeAttributes::equalsIgnoreCaseAscii(easing, "linear")) {
                    wave = pingPong;
                } else {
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
            const auto& phases = cachedOptionCsv(node, "phases", "Idle,Active,Peak");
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

void ImGuiRenderer::renderPendingDialog(FyreTabSession& session, RenderContext& ctx) {
    const auto* req = session.dialogs().front();
    if (req == nullptr) {
        m_openDialogRequestId = 0;
        return;
    }
    const char* title = (req->kind == bridge::DialogKind::Alert)
        ? "Alert"
        : (req->kind == bridge::DialogKind::Confirm ? "Confirm" : "Prompt");
    char popupIdBuf[64];
    std::snprintf(popupIdBuf, sizeof(popupIdBuf), "%s##FyreDialog_%llu", title, static_cast<unsigned long long>(req->id));
    if (m_openDialogRequestId != req->id) {
        ImGui::OpenPopup(popupIdBuf);
        m_openDialogRequestId = req->id;
    }

    if (ImGui::BeginPopupModal(popupIdBuf, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", req->message.c_str());
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        bool submittedByEnter = false;
        if (req->kind == bridge::DialogKind::Prompt) {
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
            DeferredUiAction act;
            act.kind = DeferredUiAction::Kind::RespondDialog;
            act.dialogRequestId = req->id;
            act.dialogResponse = std::move(resp);
            m_openDialogRequestId = 0;
            ImGui::CloseCurrentPopup();
            if (ctx.deferredActions != nullptr) ctx.deferredActions->push_back(std::move(act));
        }
        if (req->kind != bridge::DialogKind::Alert) {
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
                m_promptBuffers.erase(req->id);
                DeferredUiAction act;
                act.kind = DeferredUiAction::Kind::RespondDialog;
                act.dialogRequestId = req->id;
                act.dialogResponse = bridge::DialogResponse{false, std::nullopt};
                m_openDialogRequestId = 0;
                ImGui::CloseCurrentPopup();
                if (ctx.deferredActions != nullptr) ctx.deferredActions->push_back(std::move(act));
            }
        }
        ImGui::EndPopup();
    }
}

void ImGuiRenderer::renderErrorBanner(FyreTabSession& session, RenderContext& ctx) {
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
        if (ImGui::SmallButton("Retry") && ctx.deferredActions != nullptr) {
            DeferredUiAction act;
            act.kind = DeferredUiAction::Kind::RetryLastNavigation;
            ctx.deferredActions->push_back(std::move(act));
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Dismiss") && ctx.deferredActions != nullptr) {
            DeferredUiAction act;
            act.kind = DeferredUiAction::Kind::DismissErrorBanner;
            ctx.deferredActions->push_back(std::move(act));
        }
    }
    ImGui::EndChild();
}

void ImGuiRenderer::renderModalPresentations(FyreTabSession& session, RenderContext& ctx) {
    if (const auto& sheet = session.navigation().activeSheet(); sheet.has_value()) {
        const std::string key = sheet->entryKey.empty() ? sheet->url : sheet->entryKey;
        const std::string safeTitle = sanitizeImGuiLabel(sheet->title.empty() ? sheet->url : sheet->title);
        const std::string id = "Sheet: " + safeTitle + "##FyreNavSheet";
        if (m_openNavSheetKey != key) {
            ImGui::OpenPopup(id.c_str());
            m_openNavSheetKey = key;
        }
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
            m_openNavSheetKey.clear();
            if (ctx.deferredActions != nullptr) {
                DeferredUiAction act;
                act.kind = DeferredUiAction::Kind::DismissSheet;
                ctx.deferredActions->push_back(std::move(act));
            }
        }
    } else {
        m_openNavSheetKey.clear();
    }

    if (const auto& cover = session.navigation().activeFullScreenCover(); cover.has_value()) {
        const std::string key = cover->entryKey.empty() ? cover->url : cover->entryKey;
        const char* id = "Full Screen Cover##FyreNavCover";
        if (m_openNavCoverKey != key) {
            ImGui::OpenPopup(id);
            m_openNavCoverKey = key;
        }
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(24.0f, 24.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, io.DisplaySize.x - 48.0f), std::max(240.0f, io.DisplaySize.y - 48.0f)), ImGuiCond_Always);
        bool open = true;
        if (ImGui::BeginPopupModal(id, &open, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) {
            ImGui::TextUnformatted("Full-Screen Cover Presentation");
            ImGui::TextColored(ImVec4(0.6f, 0.7f, 0.85f, 1.0f), "Route: %s", cover->url.c_str());
            if (ImGui::Button("Dismiss Cover")) {
                open = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (!open) {
            m_openNavCoverKey.clear();
            if (ctx.deferredActions != nullptr) {
                DeferredUiAction act;
                act.kind = DeferredUiAction::Kind::DismissFullScreenCover;
                ctx.deferredActions->push_back(std::move(act));
            }
        }
    } else {
        m_openNavCoverKey.clear();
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
        if (!conn.failure.message.empty()) lcVals.errorMessage = conn.failure.message;
        if (!conn.failure.url.empty()) lcVals.failedUrl = conn.failure.url;
        lcVals.statusCode = conn.failure.statusCode;
    } else if (conn.tag == bridge::ConnectionStateTag::Disconnected) {
        lcVals.errorMessage = conn.reason;
        if (!session.currentUrl().empty()) lcVals.failedUrl = session.currentUrl();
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
            if (lcVals.errorMessage.has_value() && !lcVals.errorMessage->empty()) {
                ImGui::TextWrapped("%s", lcVals.errorMessage->c_str());
            }
            auto queueLifecycle = [&](const char* action) {
                if (ctx.deferredActions != nullptr) {
                    DeferredUiAction act;
                    act.kind = DeferredUiAction::Kind::LifecycleAction;
                    act.text = action;
                    ctx.deferredActions->push_back(std::move(act));
                }
            };
            if (ImGui::Button("Retry")) queueLifecycle("retry");
            ImGui::SameLine();
            if (ImGui::Button("Reload")) queueLifecycle("reload");
            ImGui::SameLine();
            if (ImGui::Button("Back")) queueLifecycle("back");
        }
    }
    ImGui::EndChild();
}

void ImGuiRenderer::renderSession(FyreTabSession& session, float deltaSeconds) {
    const float dt = std::max(0.0f, deltaSeconds);
    m_elapsedSeconds += dt;
    m_layoutDirtyThisFrame = false;
    m_lastFrameVirtualizedRowsRendered = 0;

    // Drain any GPU texture IDs evicted on background decode worker threads strictly on the GL/main thread!
    session.engine().imageLoader().flushPendingTextureDestroys();

    if (session.store().documentGeneration() != m_lastDocumentGeneration) {
        m_lastDocumentGeneration = session.store().documentGeneration();
        prunePerDocumentState();
        m_layoutDirtyThisFrame = true;
    }

    std::vector<DeferredUiAction> deferredActions;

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
    ctx.deferredActions = &deferredActions;
    ctx.ariaSnapshotOut = &m_lastAriaMetadata;

    if (session.store().focusGeneration() != m_lastAppliedFocusGen) {
        m_lastAppliedFocusGen = session.store().focusGeneration();
        ctx.pendingProgrammaticFocus = session.store().focusedNodeId();
    }

    renderErrorBanner(session, ctx);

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

    renderModalPresentations(session, ctx);
    renderPendingDialog(session, ctx);

    // Flush ALL deferred interactive actions strictly AFTER the tree walk unwinds (zero mid-frame UAF!).
    flushDeferredActions(session, deferredActions);

    if (m_layoutDirtyThisFrame) {
        session.engine().host().notifyLayoutUpdated(session.tabId());
    }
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

    std::vector<DeferredUiAction> deferredActions;
    RenderContext ctx;
    ctx.session = &session;
    ctx.registry = &session.engine().registry();
    ctx.styleParser = &session.engine().styleParser();
    ctx.diagnostics = &session.engine().diagnostics();
    ctx.fontRegistry = &session.engine().fontRegistry();
    ctx.imageLoader = &session.engine().imageLoader();
    ctx.geometry = nullptr;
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
    ctx.deferredActions = &deferredActions;

    if (const auto it = snapshot.nodes.find(*snapshot.rootId); it != snapshot.nodes.end()) {
        renderNode(it->second, ctx);
    }
    flushDeferredActions(session, deferredActions);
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
