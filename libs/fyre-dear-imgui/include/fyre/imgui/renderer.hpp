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

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fyre::imgui {

class FyreTabSession;

using TextureUploadFn = std::function<ImTextureID(DecodedImage& img)>;

// Deferred interactive UI actions buffered during the immediate-mode tree walk and flushed
// strictly AFTER renderNode() unwinds so synchronous commits/navigations can never cause UAF!
struct DeferredUiAction {
    enum class Kind : uint8_t {
        Activate = 0,
        EditControl = 1,
        CustomEvent = 2,
        Focus = 3,
        Hover = 4,
        Navigate = 5,
        LifecycleAction = 6,
        RespondDialog = 7,
        DismissSheet = 8,
        DismissFullScreenCover = 9,
        RetryLastNavigation = 10,
        DismissErrorBanner = 11,
        SharePayloadAction = 12,
    };

    Kind kind = Kind::Activate;
    bridge::NodeId nodeId = bridge::kInvalidNodeId;
    std::optional<bridge::NodeId> optionalNodeId;
    bridge::ControlState controlState;
    std::string text;
    std::optional<std::string> detailJson;
    bool flag = false;
    bool isFrozenSnapshot = false;
    uint64_t dialogRequestId = 0;
    bridge::DialogResponse dialogResponse;
    SharePayload sharePayload;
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
    UiFontSet uiFonts{};

    const std::unordered_map<bridge::NodeId, FyreNode>* activeNodes = nullptr;
    bool isFrozenSnapshot = false;
    bool isLifecycleTemplate = false;
    bool reducedMotion = false;
    bool darkMode = true;
    float timeSeconds = 0.0f;
    float deltaSeconds = 1.0f / 60.0f;
    int64_t nextZOrder = 1;
    LifecycleContextValues lifecycleValues;

    // Zero-copy pointer to frozen registry modifiers (fallback map populated only if registry isn't frozen)
    const std::unordered_map<std::string, std::vector<CustomModifierEntry>>* customModifiersPtr = nullptr;
    std::unordered_map<std::string, std::vector<CustomModifierEntry>> customModifiers;
    uint64_t modifierGeneration = 1;
    std::optional<bridge::NodeId> pendingProgrammaticFocus;

    // Deferred action buffer populated during tree walk and flushed safely after renderNode() returns.
    std::vector<DeferredUiAction>* deferredActions = nullptr;

    // Strictly unidirectional helpers for custom views registered via FyreElementRegistry::registerView
    void renderChildren(const FyreNode& node);
    void dispatchActivate(const FyreNode& node);
    void dispatchEditControl(const FyreNode& node, const bridge::ControlState& state);
    void dispatchCustomEvent(
        const FyreNode& node,
        std::string_view eventName,
        std::optional<std::string> detailJson = std::nullopt);
    void requestNavigate(std::string url);
    void requestShare(SharePayload payload);

    [[nodiscard]] const FyreNode* findNode(bridge::NodeId id) const noexcept;
    [[nodiscard]] std::string collectText(const FyreNode& node) const;
    [[nodiscard]] const FyreNode* findTemplateSlot(const FyreNode& parent, std::string_view slotName) const;

    // Last recorded ARIA snapshot per node for verification & accessibility inspection
    std::unordered_map<bridge::NodeId, AriaMetadata>* ariaSnapshotOut = nullptr;
};

struct ColorBufferState {
    std::array<float, 4> rgba = {0.98f, 0.45f, 0.09f, 1.0f};
    std::string lastSyncedHex;
};

struct TabBarState {
    std::string activeValue;
    std::string lastControlledValue;
    bool initialized = false;
};

struct DatePickerPopupState {
    int viewYear = 2026;
    int viewMonth = 1; // 1..12
    bool initialized = false;
    std::string validationError;
};

struct PopupPresentationState {
    bool wasPresented = false;
    bool dismissedLocally = false;
};

struct ParsedCanvasCommand {
    enum class Kind : uint8_t {
        Rect = 0,
        Circle = 1,
        Line = 2,
        Polyline = 3,
        Bars = 4,
        Text = 5,
    };
    Kind kind = Kind::Rect;
    float x = 0.0f;
    float y = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float radius = 0.0f;
    float strokeWidth = 1.5f;
    bool hasFill = false;
    bool hasStroke = false;
    bool closed = false;
    bool defaultX2ToWidth = false;
    bool defaultY2ToHeight = false;
    bool defaultCenterToHalf = false;
    ImU32 fillCol = 0;
    ImU32 strokeCol = 0;
    std::vector<ImVec2> points;
    std::vector<float> barValues;
    std::string text;
};

struct CachedCanvasData {
    uint64_t styleRevision = 0;
    bool valid = false;
    std::vector<ParsedCanvasCommand> commands;
};

struct ParsedMarkdownSpan {
    enum class Kind : uint8_t { Plain = 0, Bold = 1, Italic = 2, Code = 3 };
    Kind kind = Kind::Plain;
    std::string text;
};

struct ParsedMarkdownBlock {
    enum class Kind : uint8_t { Blank = 0, Separator = 1, Heading = 2, Bullet = 3, Paragraph = 4 };
    Kind kind = Kind::Paragraph;
    int level = 0;
    std::string headingText;
    std::vector<ParsedMarkdownSpan> spans;
};

struct CachedMarkdownData {
    size_t contentHash = 0;
    bool valid = false;
    std::vector<ParsedMarkdownBlock> blocks;
};

// Immediate-Mode Tree-Walk Renderer for Dear ImGui (SPEC.md §5–§10)
class ImGuiRenderer {
public:
    ImGuiRenderer() = default;

    void setTextureUploader(TextureUploadFn uploader) { m_textureUploader = std::move(uploader); }

    // Escapes '##' / '###' sequences in user-controlled text so untrusted strings cannot hijack ImGui widget IDs.
    [[nodiscard]] static std::string sanitizeLabel(std::string_view raw);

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

    // Prune stale per-node UI state & render caches on RemoveNode or ResetDocument (prevents memory leaks!).
    void pruneNodes(std::span<const bridge::NodeId> removedIds);
    void prunePerDocumentState();

    [[nodiscard]] const std::unordered_map<bridge::NodeId, AriaMetadata>& lastAriaMetadata() const noexcept {
        return m_lastAriaMetadata;
    }

    // Telemetry getters for verification tests (virtualization row counts & bounded state maps).
    [[nodiscard]] size_t lastFrameVirtualizedRowsRendered() const noexcept {
        return m_lastFrameVirtualizedRowsRendered;
    }
    [[nodiscard]] size_t trackedUiStateCount() const noexcept;

    // Internal recursive node renderer (invoked via RenderContext::renderChildren too)
    void renderNode(const FyreNode& node, RenderContext& ctx);

private:
    struct CachedStyleEntry {
        uint64_t styleRevision = 0;
        uint64_t modifierGeneration = 0;
        ResolvedImGuiStyle style;
    };

    struct CachedAriaEntry {
        uint64_t styleRevision = 0;
        AriaMetadata aria;
    };

    struct CachedFloatCsvEntry {
        uint64_t styleRevision = 0;
        std::vector<float> values;
    };

    struct CachedOptionCsvEntry {
        uint64_t styleRevision = 0;
        std::vector<std::string> options;
    };

    struct CachedLifecycleState {
        bool valid = false;
        bridge::LifecycleKind kind = bridge::LifecycleKind::Launch;
        std::string url;
        uint64_t storeVersion = 0;
        ResolvedLifecycleTemplate resolved;
        FyreNodeStore parsedStore;
        bool hasParsedStore = false;
    };

    void flushDeferredActions(FyreTabSession& session, std::vector<DeferredUiAction>& actions);
    void renderBuiltInElement(const FyreNode& node, const ResolvedImGuiStyle& style, RenderContext& ctx);
    void renderLifecycleOverlay(FyreTabSession& session, RenderContext& ctx);
    void renderPendingDialog(FyreTabSession& session, RenderContext& ctx);
    void renderErrorBanner(FyreTabSession& session, RenderContext& ctx);
    void renderModalPresentations(FyreTabSession& session, RenderContext& ctx);

    const ResolvedImGuiStyle& resolveNodeStyle(const FyreNode& node, RenderContext& ctx);
    const std::vector<float>& cachedFloatCsv(const FyreNode& node, std::string_view fallbackCsv);
    const std::vector<std::string>& cachedOptionCsv(const FyreNode& node, std::string_view attrName, std::string_view fallbackCsv);
    float estimateChildWidth(const FyreNode& child, const RenderContext& ctx) const;
    void recordGeometryAndInteractions(
        const FyreNode& node,
        const ResolvedImGuiStyle& style,
        const std::string& renderedText,
        RenderContext& ctx);

    TextureUploadFn m_textureUploader;
    float m_elapsedSeconds = 0.0f;
    uint64_t m_lastAppliedFocusGen = 0;
    uint64_t m_lastDocumentGeneration = 0;
    bool m_layoutDirtyThisFrame = false;
    size_t m_lastFrameVirtualizedRowsRendered = 0;

    std::unordered_set<bridge::NodeId> m_hoveredNodes;
    std::optional<bridge::NodeId> m_lastFocusedNode;
    std::unordered_map<bridge::NodeId, std::string> m_textBuffers;
    std::unordered_map<bridge::NodeId, std::string> m_searchBuffers;
    std::unordered_map<bridge::NodeId, ColorBufferState> m_colorBuffers;
    std::unordered_map<bridge::NodeId, TabBarState> m_tabStates;
    std::unordered_map<bridge::NodeId, DatePickerPopupState> m_datePopupStates;
    std::unordered_map<bridge::NodeId, float> m_toggleAnim;
    std::unordered_map<bridge::NodeId, float> m_lastNodeWidths;
    std::unordered_map<bridge::NodeId, PopupPresentationState> m_popupStates;
    std::unordered_map<bridge::NodeId, bool> m_disclosureOpen;

    // Revision-keyed render caches (zero per-frame reparsing on steady frames, pruned on node removal/reset!)
    std::unordered_map<bridge::NodeId, CachedStyleEntry> m_styleCache;
    std::unordered_map<bridge::NodeId, CachedAriaEntry> m_ariaCache;
    std::unordered_map<bridge::NodeId, AriaMetadata> m_lastAriaMetadata;
    std::unordered_map<bridge::NodeId, CachedCanvasData> m_canvasCache;
    std::unordered_map<bridge::NodeId, CachedMarkdownData> m_markdownCache;
    std::unordered_map<bridge::NodeId, CachedFloatCsvEntry> m_floatCsvCache;
    std::unordered_map<bridge::NodeId, CachedOptionCsvEntry> m_optionCsvCache;
    std::unordered_map<bridge::NodeId, bridge::Rect> m_lastGeometry;
    std::unordered_map<bridge::NodeId, bridge::ScrollMetrics> m_lastScrollMetrics;

    // Popup open tracking for nav sheets/covers/dialogs (prevents calling ImGui::OpenPopup every frame!)
    std::string m_openNavSheetKey;
    std::string m_openNavCoverKey;
    uint64_t m_openDialogRequestId = 0;

    std::unordered_map<std::string, std::string> m_radioGroupSelection;
    std::unordered_map<uint64_t, std::string> m_promptBuffers;
    CachedLifecycleState m_cachedLifecycle;
};

} // namespace fyre::imgui
