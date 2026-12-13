#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fyre::bridge {

// Canonical 100%-normalized dialect constants (SPEC.md §2.1)
inline constexpr std::string_view kDialectName = "dear-imgui";
inline constexpr std::string_view kVmlMediaType = "text/dear-imgui+vml";
inline constexpr std::string_view kLegacyVmlMediaType = "application/dear-imgui+vml";
inline constexpr std::string_view kVssMediaType = "text/dear-imgui+vss";
inline constexpr std::string_view kSharedVssMediaType = "text/vss";
inline constexpr std::string_view kVmlDoctype = "dear-imgui+vml";

inline constexpr uint32_t kWireMagic = 0x46595201u; // "FYR\x01"
inline constexpr uint32_t kMaxWireTreeNodes = 500'000u;
inline constexpr uint32_t kMaxWireListItems = 500'000u;
inline constexpr uint32_t kMaxWireStringBytes = 32u * 1024u * 1024u;

using NodeId = uint64_t;
using TabId = uint64_t;

inline constexpr NodeId kInvalidNodeId = 0;
inline constexpr TabId kInvalidTabId = 0;

enum class Status : int32_t {
    Ok = 0,
    InvalidArgument = 1,
    NoSuchTab = 2,
    OutOfMemory = 3,
    ParseFailed = 4,
    NavigationFailed = 5,
    Shutdown = 6,
    Internal = 7,
};

enum class NodeKind : uint8_t {
    Document = 0,
    Element = 1,
    Text = 2,
    Comment = 3,
    DocumentType = 4,
    DocumentFragment = 5,
    Template = 6,
};

struct InteractionBits {
    static constexpr uint32_t kHover = 1u << 0;
    static constexpr uint32_t kActive = 1u << 1;
    static constexpr uint32_t kFocus = 1u << 2;
    static constexpr uint32_t kFocusVisible = 1u << 3;
    static constexpr uint32_t kDisabled = 1u << 4;
    static constexpr uint32_t kChecked = 1u << 5;
};

enum class ScrollAnchor : uint8_t {
    Top = 0,
    Center = 1,
    Bottom = 2,
    Leading = 3,
    Trailing = 4,
    Nearest = 5,
};

enum class ControlStateSchema : uint8_t {
    None = 0,
    Text = 1,
    Checked = 2,
    Selection = 3,
    Numeric = 4,
    Date = 5,
    MultiDate = 6,
    Color = 7,
};

struct KeyValue {
    std::string key;
    std::string value;

    bool operator==(const KeyValue&) const = default;
};

struct ControlState {
    ControlStateSchema tag = ControlStateSchema::None;
    std::string textValue; // Text, Date (ISO8601), Color (CSS)
    std::optional<int32_t> selectionStart;
    std::optional<int32_t> selectionEnd;
    bool checkedValue = false;
    std::vector<std::string> listValues; // Selection, MultiDate
    double numericValue = 0.0;
    std::optional<double> numericMin;
    std::optional<double> numericMax;
    std::optional<double> numericStep;

    static ControlState none() { return {}; }

    static ControlState text(
        std::string value,
        std::optional<int32_t> selStart = std::nullopt,
        std::optional<int32_t> selEnd = std::nullopt) {
        ControlState cs;
        cs.tag = ControlStateSchema::Text;
        cs.textValue = std::move(value);
        cs.selectionStart = selStart;
        cs.selectionEnd = selEnd;
        return cs;
    }

    static ControlState checked(bool value) {
        ControlState cs;
        cs.tag = ControlStateSchema::Checked;
        cs.checkedValue = value;
        return cs;
    }

    static ControlState selection(std::vector<std::string> values) {
        ControlState cs;
        cs.tag = ControlStateSchema::Selection;
        cs.listValues = std::move(values);
        return cs;
    }

    static ControlState numeric(
        double value,
        std::optional<double> min = std::nullopt,
        std::optional<double> max = std::nullopt,
        std::optional<double> step = std::nullopt) {
        ControlState cs;
        cs.tag = ControlStateSchema::Numeric;
        cs.numericValue = value;
        cs.numericMin = min;
        cs.numericMax = max;
        cs.numericStep = step;
        return cs;
    }

    static ControlState date(std::string iso8601) {
        ControlState cs;
        cs.tag = ControlStateSchema::Date;
        cs.textValue = std::move(iso8601);
        return cs;
    }

    static ControlState multiDate(std::vector<std::string> iso8601Values) {
        ControlState cs;
        cs.tag = ControlStateSchema::MultiDate;
        cs.listValues = std::move(iso8601Values);
        return cs;
    }

    static ControlState color(std::string cssValue) {
        ControlState cs;
        cs.tag = ControlStateSchema::Color;
        cs.textValue = std::move(cssValue);
        return cs;
    }

    bool operator==(const ControlState&) const = default;
};

struct SubtreeNode {
    NodeId id = kInvalidNodeId;
    NodeKind kind = NodeKind::Element;
    std::string tagName;
    std::string textValue;
    std::vector<KeyValue> attributes;
    ControlState controlState;
    uint32_t interactionStates = 0;
    std::optional<std::vector<std::string>> resolvedStyleStatements;
    std::vector<SubtreeNode> children;

    SubtreeNode() = default;
    SubtreeNode(const SubtreeNode& other);
    SubtreeNode& operator=(const SubtreeNode& other);
    SubtreeNode(SubtreeNode&&) noexcept = default;
    SubtreeNode& operator=(SubtreeNode&&) noexcept = default;
    ~SubtreeNode(); // Iterative teardown (safe at 2,000+ depth!)

    [[nodiscard]] std::optional<std::string_view> attribute(std::string_view name) const noexcept {
        for (const auto& kv : attributes) {
            if (kv.key == name) {
                return kv.value;
            }
        }
        return std::nullopt;
    }
};

// Shared-reference graph node used to test DAG/cycle rejection before wire encoding.
struct SharedSubtreeNode {
    NodeId id = kInvalidNodeId;
    NodeKind kind = NodeKind::Element;
    std::string tagName;
    std::string textValue;
    std::vector<KeyValue> attributes;
    ControlState controlState;
    uint32_t interactionStates = 0;
    std::optional<std::vector<std::string>> resolvedStyleStatements;
    std::vector<std::shared_ptr<SharedSubtreeNode>> children;
};

enum class RenderOpTag : uint8_t {
    ResetDocument = 0,
    InsertSubtree = 1,
    RemoveNode = 2,
    SetAttribute = 3,
    RemoveAttribute = 4,
    SetText = 5,
    SetControlState = 6,
    SetFocus = 7,
    SetInteractionStates = 8,
    ScrollTo = 9,
    ScrollIntoView = 10,
    SetResolvedStyles = 11,
    SetInternedStyles = 12,
};

struct RenderOp {
    RenderOpTag tag = RenderOpTag::RemoveNode;
    NodeId nodeId = kInvalidNodeId;
    NodeId parentId = kInvalidNodeId;
    std::optional<NodeId> optionalNodeId;
    std::string name;
    std::string value;
    SubtreeNode subtree;
    ControlState controlState;
    uint32_t interactionStates = 0;
    double scrollX = 0.0;
    double scrollY = 0.0;
    ScrollAnchor scrollAnchor = ScrollAnchor::Top;
    bool animated = false;
    std::optional<std::vector<std::string>> styleStatements;
    std::vector<uint32_t> styleIndices;

    static RenderOp resetDocument(SubtreeNode root) {
        RenderOp op;
        op.tag = RenderOpTag::ResetDocument;
        op.subtree = std::move(root);
        return op;
    }

    static RenderOp insertSubtree(NodeId parent, std::optional<NodeId> prevSib, SubtreeNode node) {
        RenderOp op;
        op.tag = RenderOpTag::InsertSubtree;
        op.parentId = parent;
        op.optionalNodeId = prevSib;
        op.subtree = std::move(node);
        return op;
    }

    static RenderOp removeNode(NodeId id) {
        RenderOp op;
        op.tag = RenderOpTag::RemoveNode;
        op.nodeId = id;
        return op;
    }

    static RenderOp setAttribute(NodeId id, std::string attrName, std::string attrValue) {
        RenderOp op;
        op.tag = RenderOpTag::SetAttribute;
        op.nodeId = id;
        op.name = std::move(attrName);
        op.value = std::move(attrValue);
        return op;
    }

    static RenderOp removeAttribute(NodeId id, std::string attrName) {
        RenderOp op;
        op.tag = RenderOpTag::RemoveAttribute;
        op.nodeId = id;
        op.name = std::move(attrName);
        return op;
    }

    static RenderOp setText(NodeId id, std::string text) {
        RenderOp op;
        op.tag = RenderOpTag::SetText;
        op.nodeId = id;
        op.value = std::move(text);
        return op;
    }

    static RenderOp setControlState(NodeId id, ControlState state) {
        RenderOp op;
        op.tag = RenderOpTag::SetControlState;
        op.nodeId = id;
        op.controlState = std::move(state);
        return op;
    }

    static RenderOp setFocus(std::optional<NodeId> id) {
        RenderOp op;
        op.tag = RenderOpTag::SetFocus;
        op.optionalNodeId = id;
        return op;
    }

    static RenderOp setInteractionStates(NodeId id, uint32_t bits) {
        RenderOp op;
        op.tag = RenderOpTag::SetInteractionStates;
        op.nodeId = id;
        op.interactionStates = bits;
        return op;
    }

    static RenderOp scrollTo(NodeId id, double x, double y, bool isAnimated) {
        RenderOp op;
        op.tag = RenderOpTag::ScrollTo;
        op.nodeId = id;
        op.scrollX = x;
        op.scrollY = y;
        op.animated = isAnimated;
        return op;
    }

    static RenderOp scrollIntoView(NodeId id, ScrollAnchor anchor, bool isAnimated) {
        RenderOp op;
        op.tag = RenderOpTag::ScrollIntoView;
        op.nodeId = id;
        op.scrollAnchor = anchor;
        op.animated = isAnimated;
        return op;
    }

    static RenderOp setResolvedStyles(NodeId id, std::optional<std::vector<std::string>> stmts) {
        RenderOp op;
        op.tag = RenderOpTag::SetResolvedStyles;
        op.nodeId = id;
        op.styleStatements = std::move(stmts);
        return op;
    }

    static RenderOp setInternedStyles(NodeId id, std::vector<uint32_t> indices) {
        RenderOp op;
        op.tag = RenderOpTag::SetInternedStyles;
        op.nodeId = id;
        op.styleIndices = std::move(indices);
        return op;
    }
};

struct RenderCommit {
    TabId tabId = kInvalidTabId;
    uint64_t sequence = 0;
    uint64_t timestampNs = 0;
    std::vector<std::string> styleTable;
    std::vector<RenderOp> ops;
};

enum class InputEventTag : uint8_t {
    Activate = 0,
    EditControl = 1,
    Key = 2,
    Ime = 3,
    Focus = 4,
    Hover = 5,
    CustomEvent = 6,
    AttributeMutation = 7,
};

enum class ImePhase : uint8_t {
    Start = 0,
    Update = 1,
    End = 2,
};

struct InputEvent {
    InputEventTag tag = InputEventTag::Activate;
    NodeId nodeId = kInvalidNodeId;
    std::optional<NodeId> optionalNodeId;
    ControlState controlState;
    std::string key;
    std::string code;
    bool flag = false; // isDown (Key) or isHovering (Hover)
    uint32_t modifiers = 0;
    ImePhase imePhase = ImePhase::Start;
    std::string name; // text (Ime), event name (CustomEvent), attr name (AttributeMutation)
    std::optional<std::string> value; // AttributeMutation value
    std::string eventName; // AttributeMutation eventName
    std::optional<std::string> detailJson;

    static InputEvent activate(NodeId id) {
        InputEvent ev;
        ev.tag = InputEventTag::Activate;
        ev.nodeId = id;
        return ev;
    }

    static InputEvent editControl(NodeId id, ControlState state) {
        InputEvent ev;
        ev.tag = InputEventTag::EditControl;
        ev.nodeId = id;
        ev.controlState = std::move(state);
        return ev;
    }

    static InputEvent keyEvent(
        std::optional<NodeId> id,
        std::string keyStr,
        std::string codeStr,
        bool isDown,
        uint32_t mods) {
        InputEvent ev;
        ev.tag = InputEventTag::Key;
        ev.optionalNodeId = id;
        ev.key = std::move(keyStr);
        ev.code = std::move(codeStr);
        ev.flag = isDown;
        ev.modifiers = mods;
        return ev;
    }

    static InputEvent imeEvent(NodeId id, ImePhase phase, std::string text) {
        InputEvent ev;
        ev.tag = InputEventTag::Ime;
        ev.nodeId = id;
        ev.imePhase = phase;
        ev.name = std::move(text);
        return ev;
    }

    static InputEvent focusEvent(std::optional<NodeId> id) {
        InputEvent ev;
        ev.tag = InputEventTag::Focus;
        ev.optionalNodeId = id;
        return ev;
    }

    static InputEvent hoverEvent(NodeId id, bool isHovering) {
        InputEvent ev;
        ev.tag = InputEventTag::Hover;
        ev.nodeId = id;
        ev.flag = isHovering;
        return ev;
    }

    static InputEvent customEvent(NodeId id, std::string evName, std::optional<std::string> json = std::nullopt) {
        InputEvent ev;
        ev.tag = InputEventTag::CustomEvent;
        ev.nodeId = id;
        ev.name = std::move(evName);
        ev.detailJson = std::move(json);
        return ev;
    }

    static InputEvent attributeMutation(
        NodeId id,
        std::string attrName,
        std::optional<std::string> attrValue,
        std::string evName,
        std::optional<std::string> json = std::nullopt) {
        InputEvent ev;
        ev.tag = InputEventTag::AttributeMutation;
        ev.nodeId = id;
        ev.name = std::move(attrName);
        ev.value = std::move(attrValue);
        ev.eventName = std::move(evName);
        ev.detailJson = std::move(json);
        return ev;
    }

    bool operator==(const InputEvent&) const = default;
};

enum class NavigationKind : uint8_t {
    Committed = 0,
    SameDocumentPush = 1,
    SameDocumentReplace = 2,
    SameDocumentTraverse = 3,
};

enum class PresentationHint : uint8_t {
    None = 0,
    Push = 1,
    Replace = 2,
    Sheet = 3,
    FullScreenCover = 4,
    PopToRoot = 5,
};

struct NavigationEvent {
    TabId tabId = kInvalidTabId;
    NavigationKind kind = NavigationKind::Committed;
    std::string url;
    std::optional<std::string> title;
    int32_t entryIndex = 0;
    std::string entryKey;
    PresentationHint presentationHint = PresentationHint::None;

    bool operator==(const NavigationEvent&) const = default;
};

struct NavigationFailure {
    TabId tabId = kInvalidTabId;
    std::string url;
    std::string message;
    std::optional<int32_t> statusCode;
    bool isOffline = false;

    bool operator==(const NavigationFailure&) const = default;
};

enum class ConnectionStateTag : uint8_t {
    Launch = 0,
    Connecting = 1,
    Connected = 2,
    Disconnected = 3,
    Error = 4,
};

struct ConnectionState {
    ConnectionStateTag tag = ConnectionStateTag::Launch;
    std::optional<std::string> reason;
    NavigationFailure failure;

    static ConnectionState launch() { return {ConnectionStateTag::Launch, std::nullopt, {}}; }
    static ConnectionState connecting() { return {ConnectionStateTag::Connecting, std::nullopt, {}}; }
    static ConnectionState connected() { return {ConnectionStateTag::Connected, std::nullopt, {}}; }
    static ConnectionState disconnected(std::optional<std::string> why = std::nullopt) {
        return {ConnectionStateTag::Disconnected, std::move(why), {}};
    }
    static ConnectionState error(NavigationFailure fail) {
        return {ConnectionStateTag::Error, std::nullopt, std::move(fail)};
    }

    bool operator==(const ConnectionState&) const = default;
};

enum class DialogKind : uint8_t {
    Alert = 0,
    Confirm = 1,
    Prompt = 2,
};

struct DialogRequest {
    uint64_t id = 0;
    TabId tabId = kInvalidTabId;
    DialogKind kind = DialogKind::Alert;
    std::string message;
    std::string defaultText;

    bool operator==(const DialogRequest&) const = default;
};

struct DialogResponse {
    bool accepted = false;
    std::optional<std::string> text;

    bool operator==(const DialogResponse&) const = default;
};

enum class ConsoleLevel : uint8_t {
    Debug = 0,
    Log = 1,
    Info = 2,
    Warning = 3,
    Error = 4,
};

struct ConsoleMessage {
    ConsoleLevel level = ConsoleLevel::Log;
    std::string message;

    bool operator==(const ConsoleMessage&) const = default;
};

enum class FontStyle : uint8_t {
    Normal = 0,
    Italic = 1,
    Oblique = 2,
};

enum class FontDisplay : uint8_t {
    Auto = 0,
    Block = 1,
    Swap = 2,
    Fallback = 3,
    Optional = 4,
};

struct FontFacePayload {
    std::string family;
    std::optional<std::string> sourceUrl;
    uint16_t weight = 400;
    FontStyle style = FontStyle::Normal;
    FontDisplay display = FontDisplay::Swap;
    std::optional<std::string> data;
    std::optional<std::string> fileExtension;

    bool operator==(const FontFacePayload&) const = default;
};

struct ClientProfile {
    std::string dialect = std::string(kDialectName);
    std::string mediaType = std::string(kVmlMediaType);
    std::vector<KeyValue> params;

    [[nodiscard]] std::optional<std::string_view> param(std::string_view key) const noexcept {
        for (const auto& kv : params) {
            if (kv.key == key) {
                return kv.value;
            }
        }
        return std::nullopt;
    }

    void setParam(std::string key, std::string value) {
        for (auto& kv : params) {
            if (kv.key == key) {
                kv.value = std::move(value);
                return;
            }
        }
        params.push_back(KeyValue{std::move(key), std::move(value)});
    }

    static ClientProfile dearImGuiDefault(
        std::string target = "desktop",
        std::string colorScheme = "dark",
        int width = 1280,
        int height = 800,
        double scale = 1.0);

    bool operator==(const ClientProfile&) const = default;
};

enum class ColorScheme : uint8_t {
    Light = 0,
    Dark = 1,
    System = 2,
};

struct UserPreferences {
    ColorScheme colorScheme = ColorScheme::Dark;
    bool reducedMotion = false;
    bool highContrast = false;

    bool operator==(const UserPreferences&) const = default;
};

struct CssEnv {
    double safeAreaTop = 0.0;
    double safeAreaBottom = 0.0;
    double safeAreaLeading = 0.0;
    double safeAreaTrailing = 0.0;
    double keyboardInsetBottom = 0.0;
    double preferredTextScale = 1.0;

    bool operator==(const CssEnv&) const = default;
};

struct ReachabilityState {
    bool isConnected = true;
    bool isExpensive = false;
    bool isConstrained = false;
    std::string interfaceKind = "wifi";

    bool operator==(const ReachabilityState&) const = default;
};

struct DialectCapabilities {
    std::string dialect = std::string(kDialectName);
    std::vector<std::string> supportedElements;
    std::vector<std::string> supportedModifiers;
    bool hasSignatureProbe = true;

    bool operator==(const DialectCapabilities&) const = default;
};

struct ElementDefinitionSpec {
    std::string tagName;
    std::vector<std::string> observedAttributes;
    bool formAssociated = false;
    ControlStateSchema controlStateSchema = ControlStateSchema::None;
    std::string defaultAriaRole;
    std::vector<std::string> templateSlots;
    bool contextSpecificModifiers = false;
    std::vector<std::string> jsProperties;
    std::vector<std::string> jsMethods;
    std::vector<std::string> dispatchedEvents;

    bool operator==(const ElementDefinitionSpec&) const = default;
};

struct DialectManifest {
    std::string dialect = std::string(kDialectName);
    std::string contentType = std::string(kVmlMediaType);
    std::string vssMediaType = std::string(kVssMediaType);
    std::vector<ElementDefinitionSpec> elements;
    std::vector<std::string> modifiers;
    std::vector<std::string> nativeFunctions;
    std::vector<std::string> capabilityIds;

    bool operator==(const DialectManifest&) const = default;
};

struct DevToolsOptions {
    bool enabled = true;
    std::string host = "127.0.0.1";
    uint16_t port = 9222;
    bool enableMcp = false;
    uint16_t mcpPort = 0;

    bool operator==(const DevToolsOptions&) const = default;
};

struct DevToolsInfo {
    bool active = false;
    std::string inspectorUrl;
    std::string frontendUrl;
    std::string mcpUrl;
    uint16_t port = 0;

    bool operator==(const DevToolsInfo&) const = default;
};

enum class LifecycleKind : uint8_t {
    Launch = 0,
    Connecting = 1,
    Disconnected = 2,
    Error = 3,
};

enum class LifecyclePresentation : uint8_t {
    Automatic = 0,
    Overlay = 1,
    Replace = 2,
};

struct VmlStylesheetLink {
    std::string href;
    std::optional<std::string> mediaType;
    std::optional<std::string> mediaQuery;
};

struct VmlInlineStyleBlock {
    std::optional<std::string> mediaType;
    std::string body;
};

struct VmlLifecycleTemplate {
    LifecycleKind kind = LifecycleKind::Launch;
    LifecyclePresentation presentation = LifecyclePresentation::Automatic;
    SubtreeNode node;
};

struct VmlEnvelopeResult {
    SubtreeNode root;
    std::optional<std::string> title;
    std::vector<VmlStylesheetLink> stylesheetLinks;
    std::vector<VmlInlineStyleBlock> inlineStyles;
    std::vector<FontFacePayload> fontFaces;
    std::vector<VmlLifecycleTemplate> lifecycleTemplates;
};

struct VssDiagnostic {
    uint8_t severity = 0; // 0=warning, 1=error
    std::string message;
};

struct VssParsedStylesheet {
    uint32_t itemCount = 0;
    uint32_t totalRules = 0;
    std::vector<FontFacePayload> fontFaces;
    std::vector<VssDiagnostic> diagnostics;
};

struct VssInlineStyle {
    std::vector<KeyValue> customProperties;
    std::vector<std::pair<bool, std::string>> statements; // true=reset, false=modifier
    std::vector<VssDiagnostic> diagnostics;
};

struct VssStylesheetSource {
    std::string url;
    std::optional<std::string> contentType;
    std::string body;
};

struct VssResolveRequest {
    SubtreeNode root;
    std::vector<VssStylesheetSource> stylesheets;
    std::vector<std::pair<std::string, VssStylesheetSource>> registry;
    std::vector<VmlInlineStyleBlock> inlineBlocks;
    double viewportWidth = 1280.0;
    double viewportHeight = 800.0;
    double scaleFactor = 1.0;
    ColorScheme colorScheme = ColorScheme::Dark;
    bool reducedMotion = false;
    bool highContrast = false;
    std::optional<ClientProfile> profile;
    DialectCapabilities capabilities;
};

struct VssResolveResult {
    std::vector<std::string> styleTable;
    std::vector<std::pair<NodeId, std::vector<uint32_t>>> nodeStyleIndices;
    std::vector<FontFacePayload> fontFaces;
    std::vector<VssDiagnostic> diagnostics;
};

struct HostQuerySummary {
    bool isStarted = false;
    bool isShutdown = false;
    bool isOffline = false;
    uint32_t openTabCount = 0;
    uint32_t recordedInputs = 0;
    uint32_t recordedNavs = 0;
    uint32_t recordedDialogs = 0;
    uint32_t recordedProfiles = 0;
    uint32_t recordedReachability = 0;
    uint32_t recordedPrefs = 0;
    uint32_t recordedMemory = 0;
    uint32_t capabilityCount = 0;
    uint64_t layoutUpdateCount = 0;
    uint64_t flushStorageCount = 0;
    uint64_t resyncRequestCount = 0;
};

struct TabHistory {
    int32_t currentIndex = -1;
    int32_t baseIndex = 0;
    std::vector<std::string> urls;
};

struct RecordedInput {
    TabId tabId = kInvalidTabId;
    InputEvent event;
};

enum class RecordedNavActionKind : uint8_t {
    Navigate = 0,
    Reload = 1,
    GoHistory = 2,
};

struct RecordedNavigation {
    TabId tabId = kInvalidTabId;
    RecordedNavActionKind kind = RecordedNavActionKind::Navigate;
    std::string url;
    int64_t historyDelta = 0;
};

struct RecordedDialog {
    uint64_t requestId = 0;
    DialogResponse response;
};

enum class WireJsonKind : uint32_t {
    SubtreeNode = 1,
    RenderCommit = 2,
    InputEvent = 3,
    NavigationEvent = 4,
    ClientProfile = 5,
    DialectManifest = 6,
};

} // namespace fyre::bridge
