#pragma once

#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"
#include "fyre/imgui/element_registry.hpp"
#include "fyre/imgui/lifecycle.hpp"
#include "fyre/imgui/media.hpp"
#include "fyre/imgui/navigation.hpp"
#include "fyre/imgui/store.hpp"
#include "fyre/imgui/style_parser.hpp"
#include "imgui.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace fyre::imgui {

class FyreTabSession;

using TextureUploadFn = std::function<ImTextureID(DecodedImage& img)>;

struct LifecycleContextValues {
    std::string errorMessage;
    std::string statusCode;
    std::string failedUrl;
};

struct RenderContext {
    FyreTabSession* session = nullptr; // nullptr triggers FYRE-ENV-001 on detached interactions
    FyreElementRegistry* registry = nullptr;
    const ImGuiModifierParser* styleParser = nullptr;
    FyreDiagnostics* diagnostics = nullptr;
    FyreFontRegistry* fontRegistry = nullptr;
    FyreImageLoader* imageLoader = nullptr;
    bridge::GeometrySnapshot* geometry = nullptr;
    TextureUploadFn textureUploader;

    const std::unordered_map<bridge::NodeId, FyreNode>* activeNodes = nullptr;
    bool isFrozenSnapshot = false;
    bool isLifecycleTemplate = false;
    bool reducedMotion = false;
    bool darkMode = true;
    float timeSeconds = 0.0f;
    int64_t nextZOrder = 1;
    LifecycleContextValues lifecycleValues;

    std::unordered_map<std::string, std::vector<CustomModifierEntry>> customModifiers;
    uint64_t modifierGeneration = 1;
    std::optional<bridge::NodeId> pendingProgrammaticFocus;

    // Helpers for custom views registered via FyreElementRegistry::registerView
    void renderChildren(const FyreNode& node);
    void dispatchActivate(const FyreNode& node);
    void dispatchEditControl(const FyreNode& node, const bridge::ControlState& state);
    void dispatchCustomEvent(const FyreNode& node, std::string_view eventName, std::optional<std::string> detailJson = std::nullopt);
    void dispatchAttributeMutation(
        const FyreNode& node,
        std::string_view attrName,
        std::optional<std::string> value,
        std::string_view eventName,
        std::optional<std::string> detailJson = std::nullopt);

    [[nodiscard]] const FyreNode* findNode(bridge::NodeId id) const noexcept;
    [[nodiscard]] std::string collectText(const FyreNode& node) const;
    [[nodiscard]] const FyreNode* findTemplateSlot(const FyreNode& parent, std::string_view slotName) const;

    // Last recorded ARIA snapshot per node for verification & accessibility inspection
    std::unordered_map<bridge::NodeId, AriaMetadata>* ariaSnapshotOut = nullptr;
};

// Immediate-Mode Tree-Walk Renderer for Dear ImGui (SPEC.md §5–§10)
class ImGuiRenderer {
public:
    ImGuiRenderer() = default;

    void setTextureUploader(TextureUploadFn uploader) { m_textureUploader = std::move(uploader); }

    // Renders the active tab session (live tree, sheets/covers, dialogs, error banner, lifecycle overlay).
    void renderSession(FyreTabSession& session, float deltaSeconds = 1.0f / 60.0f);

    // Renders an immutable frozen snapshot with isFrozenSnapshot = true (suppresses events with FYRE-EVT-002).
    void renderFrozenSnapshot(
        FyreTabSession& session,
        const FyreNodeSnapshot& snapshot,
        float deltaSeconds = 1.0f / 60.0f);

    // Renders a standalone FyreNode without an active session (emits FYRE-ENV-001 on detached interactions).
    void renderDetached(
        const FyreNode& root,
        const std::unordered_map<bridge::NodeId, FyreNode>& nodes,
        FyreElementRegistry& registry,
        const ImGuiModifierParser& styleParser,
        FyreDiagnostics& diagnostics);

    [[nodiscard]] const std::unordered_map<bridge::NodeId, AriaMetadata>& lastAriaMetadata() const noexcept {
        return m_lastAriaMetadata;
    }

    // Internal recursive node renderer (invoked via RenderContext::renderChildren too)
    void renderNode(const FyreNode& node, RenderContext& ctx);

private:
    void renderBuiltInElement(const FyreNode& node, const ResolvedImGuiStyle& style, RenderContext& ctx);
    void renderLifecycleOverlay(FyreTabSession& session, RenderContext& ctx);
    void renderPendingDialog(FyreTabSession& session);
    void renderErrorBanner(FyreTabSession& session);
    void renderModalPresentations(FyreTabSession& session);

    const ResolvedImGuiStyle& resolveNodeStyle(const FyreNode& node, RenderContext& ctx);
    void recordGeometryAndInteractions(
        const FyreNode& node,
        const ResolvedImGuiStyle& style,
        const std::string& renderedText,
        RenderContext& ctx);

    TextureUploadFn m_textureUploader;
    float m_elapsedSeconds = 0.0f;
    uint64_t m_lastAppliedFocusGen = 0;
    std::unordered_set<bridge::NodeId> m_hoveredNodes;
    std::optional<bridge::NodeId> m_lastFocusedNode;
    std::unordered_map<bridge::NodeId, std::string> m_textBuffers;
    std::unordered_map<bridge::NodeId, AriaMetadata> m_lastAriaMetadata;
    std::unordered_map<std::string, std::string> m_radioGroupSelection;
};

} // namespace fyre::imgui
