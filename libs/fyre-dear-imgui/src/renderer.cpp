#include "fyre/imgui/renderer.hpp"

#include "fyre/imgui/engine.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace fyre::imgui {

namespace {

ImVec4 toImVec4(const RgbaColor& c) noexcept {
    return ImVec4(c.r, c.g, c.b, c.a);
}

ImU32 toImU32(const RgbaColor& c) noexcept {
    return ImGui::ColorConvertFloat4ToU32(toImVec4(c));
}

struct StyleScopeGuard {
    int pushedCols = 0;
    int pushedVars = 0;
    bool pushedFont = false;
    bool pushedDisabled = false;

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

    ~StyleScopeGuard() {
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

std::string rgbaToHex(const float rgba[4]) {
    const auto toByte = [](float f) -> unsigned {
        return static_cast<unsigned>(std::clamp(std::lround(f * 255.0f), 0l, 255l));
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", toByte(rgba[0]), toByte(rgba[1]), toByte(rgba[2]));
    return std::string(buf);
}

bool isTemplateSlotNode(const FyreNode& node) {
    return node.attribute("template").has_value();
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

    if (ctx.styleParser != nullptr && !statements.empty()) {
        node.cachedStyle = ctx.styleParser->resolveStatements(
            node.tagName,
            statements,
            node.attributes,
            ctx.modifierGeneration,
            &ctx.customModifiers,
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

void ImGuiRenderer::recordGeometryAndInteractions(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    const std::string& renderedText,
    RenderContext& ctx) {
    if (ctx.isLifecycleTemplate) {
        return;
    }
    const ImVec2 rMin = ImGui::GetItemRectMin();
    const ImVec2 rMax = ImGui::GetItemRectMax();
    const double w = std::max(0.0, static_cast<double>(rMax.x - rMin.x));
    const double h = std::max(0.0, static_cast<double>(rMax.y - rMin.y));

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

    // 1. Lookup exact case-sensitive element registration (SPEC.md §5.4)
    std::optional<RegisteredViewEntry> regEntry;
    if (ctx.registry != nullptr) {
        regEntry = ctx.registry->lookupExact(node.tagName);
    }

    if (!regEntry.has_value()) {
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
        // Render child elements transparently inside neutral group without applying parent modifiers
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
            regEntry->spec.defaultAriaRole,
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

    // Optional font family / fontSize resolution
    ImFont* matchedFont = nullptr;
    if (style.fontFamily.has_value() && ctx.fontRegistry != nullptr) {
        const uint16_t weight = static_cast<uint16_t>(style.fontWeight.value_or(style.bold ? 700 : 400));
        const auto fstyle = style.italic ? bridge::FontStyle::Italic : bridge::FontStyle::Normal;
        if (const auto match = ctx.fontRegistry->matchFont(*style.fontFamily, weight, fstyle); match.has_value()) {
            matchedFont = match->imguiFont;
        }
    }
    if (matchedFont != nullptr || style.fontSize.has_value()) {
        styleGuard.pushFont(matchedFont, style.fontSize.value_or(0.0f));
    }

    // Programmatic focus hand-off (SetFocus)
    if (ctx.pendingProgrammaticFocus.has_value() && *ctx.pendingProgrammaticFocus == node.id) {
        ImGui::SetKeyboardFocusHere();
        ctx.pendingProgrammaticFocus.reset();
    }

    // 5. Custom View Builder with Fault Isolation (FYRE-VIEW-001)
    if (regEntry->isCustom && regEntry->customBuilder) {
        ImGui::BeginGroup();
        try {
            regEntry->customBuilder(node, ctx);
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

    auto renderChildrenList = [&](bool horizontal, float spacing) {
        bool first = true;
        for (bridge::NodeId cid : node.childIds) {
            const FyreNode* ch = ctx.findNode(cid);
            if (ch == nullptr || isTemplateSlotNode(*ch)) {
                continue;
            }
            if (!first) {
                if (horizontal) {
                    ImGui::SameLine(0.0f, spacing >= 0.0f ? spacing : -1.0f);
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
        const bool drawBox = style.bgColor.has_value() || style.borderColor.has_value() || style.paddingTop.has_value();
        const float padX = style.paddingLeft.value_or(drawBox ? 10.0f : 0.0f);
        const float padY = style.paddingTop.value_or(drawBox ? 8.0f : 0.0f);

        if (drawBox) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImDrawListSplitter splitter;
            splitter.Split(dl, 2);
            splitter.SetCurrentChannel(dl, 1);
            ImGui::BeginGroup();
            if (padY > 0.0f) ImGui::Dummy(ImVec2(0.0f, padY));
            if (padX > 0.0f) ImGui::Indent(padX);
            renderChildrenList(false, spacing);
            if (padX > 0.0f) ImGui::Unindent(padX);
            if (padY > 0.0f) ImGui::Dummy(ImVec2(0.0f, padY));
            ImGui::EndGroup();

            ImVec2 bMin = ImGui::GetItemRectMin();
            ImVec2 bMax = ImGui::GetItemRectMax();
            if (style.fillWidth) {
                bMax.x = std::max(bMax.x, ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x);
            } else if (style.width.has_value()) {
                bMax.x = std::max(bMax.x, bMin.x + *style.width);
            }
            bMax.x += padX;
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

    if (tag == "HStack" || tag == "Flow") {
        const float spacing = node.attribute("spacing").has_value()
            ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("spacing"), 8.0, ctx.diagnostics, node.summary(), "spacing"))
            : 8.0f;
        ImGui::BeginGroup();
        renderChildrenList(true, spacing);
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
            const ImVec2 end = ImGui::GetCursorPos();
            maxExtent.x = std::max(maxExtent.x, end.x);
            maxExtent.y = std::max(maxExtent.y, end.y);
        }
        ImGui::SetCursorPos(ImVec2(startPos.x, maxExtent.y));
        ImGui::EndGroup();
        recordGeometryAndInteractions(node, style, {}, ctx);
        return;
    }

    if (tag == "Window" || tag == "Child" || tag == "ScrollView" || tag == "List") {
        const float w = style.width.value_or(
            node.attribute("width").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("width"), 0.0, ctx.diagnostics, node.summary(), "width"))
                : 0.0f);
        const float h = style.height.value_or(
            node.attribute("height").has_value()
                ? static_cast<float>(SafeAttributes::parseNonNegativeExtent(*node.attribute("height"), 0.0, ctx.diagnostics, node.summary(), "height"))
                : (tag == "ScrollView" || tag == "List" ? 220.0f : 0.0f));

        ImGuiChildFlags cflags = ImGuiChildFlags_AutoResizeY;
        if (h > 0.0f) {
            cflags = ImGuiChildFlags_None;
        }
        if (SafeAttributes::parseExplicitBool(node.attributes, "border", tag == "Child" || tag == "Window")) {
            cflags |= ImGuiChildFlags_Borders;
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
        const float cardW = style.width.has_value() ? std::min(*style.width, availW) : availW;
        const ImVec2 startScreen = ImGui::GetCursorScreenPos();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImDrawListSplitter splitter;
        splitter.Split(dl, 2);
        splitter.SetCurrentChannel(dl, 1);

        const float padX = style.paddingLeft.value_or(14.0f);
        const float padY = style.paddingTop.value_or(12.0f);
        // PushTextWrapPos uses WINDOW-LOCAL X coordinates (not screen coordinates!)
        const float wrapLocalX = ImGui::GetCursorPosX() + std::max(40.0f, cardW - padX);

        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(wrapLocalX);
        ImGui::Dummy(ImVec2(cardW, padY));
        ImGui::Indent(padX);

        if (const auto title = node.attribute("title").has_value()
                ? node.attribute("title")
                : (node.attribute("header").has_value() ? node.attribute("header") : node.attribute("label"));
            title.has_value() && !title->empty()) {
            ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.12f);
            ImGui::TextColored(
                ctx.darkMode ? ImVec4(0.95f, 0.97f, 1.0f, 1.0f) : ImVec4(0.10f, 0.14f, 0.22f, 1.0f),
                "%s",
                std::string(*title).c_str());
            ImGui::PopFont();
            if (const auto sub = node.attribute("subtitle"); sub.has_value() && !sub->empty()) {
                ImGui::TextColored(ImVec4(0.58f, 0.65f, 0.76f, 1.0f), "%s", std::string(*sub).c_str());
            }
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
        }

        renderChildrenList(false, 6.0f);

        if (const auto footer = node.attribute("footer"); footer.has_value() && !footer->empty()) {
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.72f, 1.0f), "%s", std::string(*footer).c_str());
        }

        ImGui::Unindent(padX);
        ImGui::Dummy(ImVec2(0.0f, padY));
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        const ImVec2 itemMin = ImGui::GetItemRectMin();
        const ImVec2 itemMax = ImGui::GetItemRectMax();
        const ImVec2 pMin(startScreen.x, itemMin.y);
        const ImVec2 pMax(startScreen.x + cardW, itemMax.y);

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
        const float sideW = static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("sidebarWidth").value_or("220"), 220.0, ctx.diagnostics, node.summary(), "sidebarWidth"));
        const FyreNode* sidebar = ctx.findTemplateSlot(node, "sidebar");
        const FyreNode* detail = ctx.findTemplateSlot(node, "detail");
        if (ImGui::BeginChild("##SplitSidebar", ImVec2(sideW, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
            if (sidebar != nullptr) renderNode(*sidebar, ctx);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("##SplitDetail", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY)) {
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
        if (ImGui::BeginTabBar(barId.c_str())) {
            for (bridge::NodeId cid : node.childIds) {
                const FyreNode* ch = ctx.findNode(cid);
                if (ch == nullptr || isTemplateSlotNode(*ch)) continue;
                if (ch->tagName == "TabItem" || ch->tagName == "Tab") {
                    const std::string title(ch->attribute("title").value_or(ch->attribute("label").value_or("Tab")));
                    const std::string val(ch->attribute("value").value_or(title));
                    if (ImGui::BeginTabItem(title.c_str())) {
                        for (bridge::NodeId gcid : ch->childIds) {
                            if (const FyreNode* gch = ctx.findNode(gcid); gch != nullptr && !isTemplateSlotNode(*gch)) {
                                renderNode(*gch, ctx);
                            }
                        }
                        ImGui::EndTabItem();
                    }
                    if (ImGui::IsItemClicked()) {
                        ctx.dispatchEditControl(node, bridge::ControlState::selection({val}));
                    }
                } else {
                    renderNode(*ch, ctx);
                }
            }
            ImGui::EndTabBar();
        }
        recordGeometryAndInteractions(node, style, {}, ctx);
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
        const bool isOpen = SafeAttributes::parseExplicitBool(node.attributes, "open", false)
            || SafeAttributes::parseExplicitBool(node.attributes, "isPresented", false)
            || (node.controlState.tag == bridge::ControlStateSchema::Checked && node.controlState.checkedValue);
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
                ImGui::EndPopup();
            }
            if (!openFlag) {
                ctx.dispatchAttributeMutation(node, "open", "false", "openChanged", "{\"value\":false}");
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
    if (tag == "Text" || tag == "Markdown") {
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
        if (style.wrapText || tag == "Markdown" || text.size() > 64) {
            ImGui::TextWrapped("%s", text.c_str());
        } else {
            ImGui::TextUnformatted(text.c_str());
        }
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Heading" || tag == "Title") {
        const std::string text = ctx.collectText(node);
        int level = 1;
        if (const auto lv = node.attribute("level"); lv.has_value()) {
            level = std::clamp(
                static_cast<int>(SafeAttributes::parseFiniteDouble(*lv, 1.0, ctx.diagnostics, node.summary(), "level")),
                1,
                6);
        }
        const float base = ImGui::GetFontSize();
        const float scale = (level == 1) ? 1.55f : (level == 2 ? 1.30f : (level == 3 ? 1.15f : 1.05f));
        const float targetSz = style.fontSize.value_or(base * scale);
        ImGui::PushFont(nullptr, targetSz);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopFont();
        recordGeometryAndInteractions(node, style, text, ctx);
        return;
    }

    if (tag == "Label") {
        const std::string icon(node.attribute("icon").value_or(node.attribute("systemName").value_or("")));
        const std::string title(node.attribute("title").value_or(ctx.collectText(node)));
        const std::string combined = icon.empty() ? title : ("[" + icon + "] " + title);
        ImGui::TextUnformatted(combined.c_str());
        recordGeometryAndInteractions(node, style, combined, ctx);
        return;
    }

    if (tag == "Badge") {
        const std::string text(node.attribute("text").value_or(ctx.collectText(node)));
        const std::string variant = SafeAttributes::toLowerAscii(node.attribute("variant").value_or("accent"));
        ImU32 bg = IM_COL32(249, 115, 22, 225);
        ImU32 fg = IM_COL32(255, 255, 255, 255);
        if (variant == "success" || variant == "green") bg = IM_COL32(22, 163, 74, 225);
        else if (variant == "warning" || variant == "amber") { bg = IM_COL32(234, 179, 8, 235); fg = IM_COL32(15, 23, 42, 255); }
        else if (variant == "danger" || variant == "destructive" || variant == "error") bg = IM_COL32(220, 38, 38, 225);
        else if (variant == "info" || variant == "blue") bg = IM_COL32(37, 99, 235, 225);
        else if (variant == "neutral" || variant == "muted") bg = IM_COL32(71, 85, 105, 225);
        if (style.bgColor.has_value()) bg = toImU32(*style.bgColor);
        if (style.textColor.has_value()) fg = toImU32(*style.textColor);

        const ImVec2 tsz = ImGui::CalcTextSize(text.c_str());
        const ImVec2 pad(8.0f, 3.0f);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 sz(tsz.x + pad.x * 2.0f, tsz.y + pad.y * 2.0f);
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
        ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.25f);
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
                btnGuard.pushCol(ImGuiCol_Button, {0.95f, 0.42f, 0.10f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {0.98f, 0.52f, 0.18f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {0.82f, 0.34f, 0.08f, 1.0f});
            } else if (variant == "destructive" || variant == "danger") {
                btnGuard.pushCol(ImGuiCol_Button, {0.82f, 0.20f, 0.22f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonHovered, {0.92f, 0.28f, 0.28f, 1.0f});
                btnGuard.pushCol(ImGuiCol_ButtonActive, {0.68f, 0.16f, 0.18f, 1.0f});
            } else if (variant == "plain" || variant == "ghost") {
                btnGuard.pushCol(ImGuiCol_Button, {0.0f, 0.0f, 0.0f, 0.0f});
            }
        }

        const ImVec2 btnSize(
            style.fillWidth ? -FLT_MIN : style.width.value_or(0.0f),
            style.height.value_or(0.0f));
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
    if (tag == "Checkbox" || tag == "Toggle" || tag == "Switch") {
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

        if (style.width.has_value()) ImGui::SetNextItemWidth(*style.width);
        bool changed = false;
        if (tag == "SliderInt") {
            int iv = static_cast<int>(std::lround(val));
            if (ImGui::SliderInt(label.c_str(), &iv, static_cast<int>(range.min), static_cast<int>(range.max))) {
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

        if (style.width.has_value()) ImGui::SetNextItemWidth(*style.width);
        if (tag == "ListBox") {
            if (ImGui::BeginListBox(label.c_str(), ImVec2(style.width.value_or(0.0f), style.height.value_or(96.0f)))) {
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

        auto& bufStr = m_textBuffers[node.id];
        if (!ImGui::IsItemActive() && bufStr != authoritative) {
            bufStr = authoritative;
        }
        char buf[1024];
        std::strncpy(buf, bufStr.c_str(), sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';

        if (style.width.has_value()) ImGui::SetNextItemWidth(*style.width);
        const std::string displayLabel = label.empty() ? ("##input_" + std::to_string(node.id)) : label;
        bool changed = false;
        if (tag == "TextEditor") {
            const float h = style.height.value_or(100.0f);
            changed = ImGui::InputTextMultiline(displayLabel.c_str(), buf, sizeof(buf), ImVec2(style.width.value_or(-FLT_MIN), h));
        } else if (tag == "SecureField") {
            changed = ImGui::InputTextWithHint(displayLabel.c_str(), placeholder.c_str(), buf, sizeof(buf), ImGuiInputTextFlags_Password);
        } else {
            changed = ImGui::InputTextWithHint(displayLabel.c_str(), placeholder.c_str(), buf, sizeof(buf));
        }
        if (changed) {
            bufStr = buf;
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
        const RgbaColor parsed = ImGuiModifierParser::parseColor(rawColor).value_or(RgbaColor{0.98f, 0.45f, 0.09f, 1.0f});
        float col[4] = {parsed.r, parsed.g, parsed.b, parsed.a};
        if (ImGui::ColorEdit4(label.c_str(), col)) {
            ctx.dispatchEditControl(node, bridge::ControlState::color(rgbaToHex(col)));
        }
        recordGeometryAndInteractions(node, style, rawColor, ctx);
        return;
    }

    if (tag == "DatePicker" || tag == "MultiDatePicker") {
        const std::string label(node.attribute("label").value_or("Date"));
        const std::string iso = (node.controlState.tag == bridge::ControlStateSchema::Date)
            ? node.controlState.textValue
            : std::string(node.attribute("value").value_or("2026-12-13"));
        char buf[64];
        std::strncpy(buf, iso.c_str(), sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        if (style.width.has_value()) ImGui::SetNextItemWidth(*style.width);
        if (ImGui::InputText(label.c_str(), buf, sizeof(buf))) {
            if (tag == "MultiDatePicker") {
                ctx.dispatchEditControl(node, bridge::ControlState::multiDate(parseOptionCsv(buf)));
            } else {
                ctx.dispatchEditControl(node, bridge::ControlState::date(buf));
            }
        }
        recordGeometryAndInteractions(node, style, iso, ctx);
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
        float fraction = indeterminate
            ? (ctx.reducedMotion ? 0.5f : static_cast<float>(0.5 + 0.45 * std::sin(ctx.timeSeconds * 3.0f)))
            : std::clamp(static_cast<float>(rawVal / total), 0.0f, 1.0f);
        const std::string overlay(node.attribute("overlay").value_or(node.attribute("label").value_or("")));
        ImGui::ProgressBar(
            fraction,
            ImVec2(style.width.value_or(-FLT_MIN), style.height.value_or(0.0f)),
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
        dl->PathStroke(IM_COL32(55, 65, 85, 220), 0, 7.0f);
        dl->PathArcTo(center, r, aMin, aMin + (aMax - aMin) * t, 28);
        const ImU32 accent = style.accentColor.has_value() ? toImU32(*style.accentColor) : IM_COL32(249, 115, 22, 255);
        dl->PathStroke(accent, 0, 7.0f);

        char valBuf[32];
        std::snprintf(valBuf, sizeof(valBuf), "%.0f%%", static_cast<double>(t * 100.0f));
        const ImVec2 tsz = ImGui::CalcTextSize(valBuf);
        dl->AddText(ImVec2(center.x - tsz.x * 0.5f, center.y - tsz.y * 0.5f), IM_COL32(240, 244, 252, 255), valBuf);
        const ImVec2 lsz = ImGui::CalcTextSize(lbl.c_str());
        dl->AddText(ImVec2(center.x - lsz.x * 0.5f, center.y + r * 0.65f), IM_COL32(156, 168, 188, 255), lbl.c_str());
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
        dl->PathArcTo(center, radius, start, start + 4.2f, 20);
        dl->PathStroke(IM_COL32(56, 189, 248, 255), 0, 3.0f);
        ImGui::Dummy(ImVec2((radius + 4.0f) * 2.0f, (radius + 4.0f) * 2.0f));
        if (const auto lbl = node.attribute("label"); lbl.has_value() && !lbl->empty()) {
            ImGui::SameLine();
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
        const float w = style.width.value_or(std::max(120.0f, ImGui::GetContentRegionAvail().x));

        if (tag == "Sparkline") {
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(18, 24, 36, 220), 6.0f);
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
        } else if (tag == "PlotHistogram") {
            ImGui::PlotHistogram(
                lbl.c_str(),
                vals.data(),
                static_cast<int>(vals.size()),
                0,
                overlay.empty() ? nullptr : overlay.c_str(),
                FLT_MAX,
                FLT_MAX,
                ImVec2(w, h));
        } else {
            ImGui::PlotLines(
                lbl.c_str(),
                vals.data(),
                static_cast<int>(vals.size()),
                0,
                overlay.empty() ? nullptr : overlay.c_str(),
                FLT_MAX,
                FLT_MAX,
                ImVec2(w, h));
        }
        recordGeometryAndInteractions(node, style, lbl, ctx);
        return;
    }

    // ---- Vector Primitives & Shapes ----
    if (tag == "Canvas" || tag == "Rectangle" || tag == "RoundedRectangle" || tag == "Circle" || tag == "Capsule") {
        const float w = style.width.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("width").value_or(tag == "Circle" ? "64" : "120"), 96.0, ctx.diagnostics, node.summary(), "width")));
        const float h = style.height.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("height").value_or(tag == "Circle" ? "64" : "52"), 52.0, ctx.diagnostics, node.summary(), "height")));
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
        } else if (tag == "Canvas") {
            dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(18, 24, 38, 255), 8.0f);
            dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(72, 88, 118, 220), 8.0f, 0, 1.5f);
            // Draw crisp geometric wave + faceted planes preview inside Canvas
            const ImVec2 p1(pos.x + 16.0f, pos.y + h - 16.0f);
            const ImVec2 p2(pos.x + w * 0.45f, pos.y + 18.0f);
            const ImVec2 p3(pos.x + w * 0.72f, pos.y + h * 0.55f);
            const ImVec2 p4(pos.x + w - 16.0f, pos.y + 14.0f);
            dl->AddTriangleFilled(p1, p2, p3, IM_COL32(249, 115, 22, 160));
            dl->AddTriangleFilled(p2, p4, p3, IM_COL32(56, 189, 248, 160));
            dl->AddLine(p1, p2, IM_COL32(255, 220, 150, 240), 2.0f);
            dl->AddLine(p2, p4, IM_COL32(160, 230, 255, 240), 2.0f);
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

    // ---- Media & Fonts ----
    if (tag == "Image" || tag == "AsyncImage") {
        const std::string src(node.attribute("src").value_or(node.attribute("url").value_or("")));
        const std::string alt(node.attribute("alt").value_or("Image"));
        const float w = style.width.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("width").value_or("160"), 160.0, ctx.diagnostics, node.summary(), "width")));
        const float h = style.height.value_or(static_cast<float>(SafeAttributes::parseNonNegativeExtent(
            node.attribute("height").value_or("96"), 96.0, ctx.diagnostics, node.summary(), "height")));

        ImageLoadResult res;
        if (ctx.imageLoader != nullptr && !src.empty()) {
            res = ctx.imageLoader->load(src, node.summary());
        } else {
            res.phase = AsyncImagePhase::Failure;
        }

        if (res.phase == AsyncImagePhase::Success && res.image && res.image->valid()) {
            ImTextureID texId = static_cast<ImTextureID>(res.image->gpuTextureId);
            if (texId == ImTextureID_Invalid && ctx.textureUploader) {
                texId = ctx.textureUploader(*res.image);
                res.image->gpuTextureId = static_cast<uint64_t>(texId);
            }
            if (texId != ImTextureID_Invalid) {
                ImGui::Image(ImTextureRef(texId), ImVec2(w, h));
            } else {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(36, 56, 84, 255), 6.0f);
                ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + 8.0f, pos.y + 8.0f), IM_COL32(230, 240, 255, 255), alt.c_str());
                ImGui::Dummy(ImVec2(w, h));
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

    // ---- Declarative Animations (Honoring reducedMotion — SPEC.md §10.3) ----
    if (tag == "AnimatedBox" || tag == "PhaseAnimator" || tag == "KeyframeAnimator") {
        const float phase = ctx.reducedMotion ? 0.0f : (0.5f + 0.5f * std::sin(ctx.timeSeconds * 3.0f));
        const float offsetX = ctx.reducedMotion ? 0.0f : (phase * 18.0f);
        ImGui::BeginGroup();
        if (offsetX > 0.5f) {
            ImGui::Indent(offsetX);
        }
        renderChildrenList(false, 4.0f);
        if (offsetX > 0.5f) {
            ImGui::Unindent(offsetX);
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

        static std::unordered_map<uint64_t, std::string> s_promptBuffers;
        if (req->kind == bridge::DialogKind::Prompt) {
            auto& pbuf = s_promptBuffers[req->id];
            if (pbuf.empty() && !req->defaultText.empty()) {
                pbuf = req->defaultText;
            }
            char tmp[256];
            std::strncpy(tmp, pbuf.c_str(), sizeof(tmp) - 1);
            tmp[sizeof(tmp) - 1] = '\0';
            if (ImGui::InputText("##PromptInput", tmp, sizeof(tmp))) {
                pbuf = tmp;
            }
        }

        if (ImGui::Button("OK", ImVec2(90.0f, 0.0f))) {
            bridge::DialogResponse resp;
            resp.accepted = true;
            if (req->kind == bridge::DialogKind::Prompt) {
                resp.text = s_promptBuffers[req->id];
                s_promptBuffers.erase(req->id);
            }
            const uint64_t idCopy = req->id;
            ImGui::CloseCurrentPopup();
            session.respondDialog(idCopy, resp);
        }
        if (req->kind != bridge::DialogKind::Alert) {
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f))) {
                s_promptBuffers.erase(req->id);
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

    const auto resolved = session.engine().lifecycleStore().resolve(kind, session.currentUrl());
    const bridge::LifecyclePresentation pres = session.lifecyclePresentationOverride().value_or(resolved.presentation);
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

    if (ImGui::BeginChild("##FyreLifecycleOverlay", ImVec2(0.0f, fullCover ? 260.0f : 120.0f), ImGuiChildFlags_Borders)) {
        if (resolved.rootNode.has_value()) {
            FyreNodeStore tmplStore;
            bridge::RenderCommit synthetic;
            synthetic.sequence = 1;
            synthetic.ops.push_back(bridge::RenderOp::resetDocument(*resolved.rootNode));
            bool resync = false;
            if (tmplStore.applyCommit(synthetic, nullptr, nullptr, ctx.reducedMotion, resync)
                && tmplStore.rootId().has_value()) {
                RenderContext tmplCtx = ctx;
                tmplCtx.activeNodes = &tmplStore.nodes();
                tmplCtx.isLifecycleTemplate = true;
                tmplCtx.lifecycleValues = lcVals;
                if (const auto* r = tmplStore.findNode(*tmplStore.rootId())) {
                    renderNode(*r, tmplCtx);
                }
            }
        } else {
            // Tier 4 built-in Dear ImGui fallback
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
    m_elapsedSeconds += std::max(0.0f, deltaSeconds);
    m_lastAriaMetadata.clear();

    RenderContext ctx;
    ctx.session = &session;
    ctx.registry = &session.engine().registry();
    ctx.styleParser = &session.engine().styleParser();
    ctx.diagnostics = &session.engine().diagnostics();
    ctx.fontRegistry = &session.engine().fontRegistry();
    ctx.imageLoader = &session.engine().imageLoader();
    ctx.geometry = session.geometry().get();
    ctx.textureUploader = m_textureUploader;
    ctx.activeNodes = &session.store().nodes();
    ctx.isFrozenSnapshot = false;
    ctx.reducedMotion = session.engine().preferences().reducedMotion;
    ctx.darkMode = (session.engine().preferences().colorScheme != bridge::ColorScheme::Light);
    ctx.timeSeconds = m_elapsedSeconds;
    ctx.customModifiers = ctx.registry->customModifiersSnapshot();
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
    m_elapsedSeconds += std::max(0.0f, deltaSeconds);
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
    ctx.activeNodes = &snapshot.nodes;
    ctx.isFrozenSnapshot = true; // Suppresses interactive events with FYRE-EVT-002!
    ctx.reducedMotion = session.engine().preferences().reducedMotion;
    ctx.darkMode = (session.engine().preferences().colorScheme != bridge::ColorScheme::Light);
    ctx.timeSeconds = m_elapsedSeconds;
    ctx.customModifiers = ctx.registry->customModifiersSnapshot();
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
    ctx.customModifiers = registry.customModifiersSnapshot();
    ctx.modifierGeneration = registry.modifierGeneration();
    renderNode(root, ctx);
}

} // namespace fyre::imgui
