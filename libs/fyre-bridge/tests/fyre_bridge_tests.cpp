#include "fyre/bridge/bridge.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace fyre::bridge;

namespace {

int g_failures = 0;

#define FYRE_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";           \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

struct RecordingDelegate final : public FyreEngineHostDelegate {
    std::vector<RenderCommit> commits;
    std::vector<NavigationEvent> navEvents;
    std::vector<DialogRequest> dialogs;
    std::vector<ConsoleMessage> consoleMessages;
    std::vector<NavigationFailure> failures;
    std::vector<std::pair<TabId, ConnectionState>> connectionStates;
    std::vector<std::pair<TabId, FontFacePayload>> fontFaces;

    void onRenderCommit(const RenderCommit& commit) override { commits.push_back(commit); }
    void onNavigationEvent(const NavigationEvent& event) override { navEvents.push_back(event); }
    void onDialogRequest(const DialogRequest& request) override { dialogs.push_back(request); }
    void onConsoleMessage(const ConsoleMessage& message) override { consoleMessages.push_back(message); }
    void onNavigationFailure(const NavigationFailure& failure) override { failures.push_back(failure); }
    void onConnectionStateChanged(TabId tabId, const ConnectionState& state) override {
        connectionStates.emplace_back(tabId, state);
    }
    void onFontFace(TabId tabId, const FontFacePayload& fontFace) override {
        fontFaces.emplace_back(tabId, fontFace);
    }
};

void testWireParityAllOpsStatesEvents() {
    FYRE_CHECK(craneMockVersion() == "0.2.0");

    // 1. All 8 ControlState schemas round-trip
    const std::vector<ControlState> states = {
        ControlState::none(),
        ControlState::text("Hello ImGui", 2, 7),
        ControlState::checked(true),
        ControlState::selection({"opt-a", "opt-b"}),
        ControlState::numeric(42.5, 0.0, 100.0, 0.5),
        ControlState::date("2026-12-13"),
        ControlState::multiDate({"2026-12-13", "2026-12-14"}),
        ControlState::color("#ff6a00"),
    };
    for (const auto& st : states) {
        WireEncoder enc;
        enc.writeControlState(st);
        WireDecoder dec(enc.span());
        ControlState decoded;
        FYRE_CHECK(dec.readControlState(decoded));
        FYRE_CHECK(decoded == st);
    }

    // 2. All 13 RenderOps in a single RenderCommit including UInt64.max node ID
    SubtreeNode root;
    root.id = 1;
    root.kind = NodeKind::Element;
    root.tagName = "Window";
    root.attributes = {{"title", "Inspector"}};

    SubtreeNode child;
    child.id = std::numeric_limits<uint64_t>::max();
    child.kind = NodeKind::Text;
    child.textValue = "MaxNode";

    RenderCommit commit;
    commit.tabId = 7;
    commit.sequence = 1;
    commit.timestampNs = 123456789ull;
    commit.styleTable = {".padding(12)", ".textColor(#ffffff)"};
    commit.ops.push_back(RenderOp::resetDocument(root));
    commit.ops.push_back(RenderOp::insertSubtree(1, std::nullopt, child));
    commit.ops.push_back(RenderOp::removeNode(99));
    commit.ops.push_back(RenderOp::setAttribute(1, "class", "card"));
    commit.ops.push_back(RenderOp::removeAttribute(1, "class"));
    commit.ops.push_back(RenderOp::setText(child.id, "Updated"));
    commit.ops.push_back(RenderOp::setControlState(1, ControlState::numeric(3.1415926535, 0.0, 10.0, 0.1)));
    commit.ops.push_back(RenderOp::setFocus(child.id));
    commit.ops.push_back(RenderOp::setInteractionStates(1, InteractionBits::kHover | InteractionBits::kFocus));
    commit.ops.push_back(RenderOp::scrollTo(1, 12.5, 48.25, true));
    commit.ops.push_back(RenderOp::scrollIntoView(child.id, ScrollAnchor::Center, false));
    commit.ops.push_back(RenderOp::setResolvedStyles(1, std::vector<std::string>{".alpha(0.9)"}));
    commit.ops.push_back(RenderOp::setInternedStyles(1, {0u, 1u}));

    WireEncoder enc;
    FYRE_CHECK(enc.writeRenderCommit(commit));
    WireDecoder dec(enc.span());
    RenderCommit decodedCommit;
    FYRE_CHECK(dec.readRenderCommit(decodedCommit));
    FYRE_CHECK(decodedCommit.tabId == 7);
    FYRE_CHECK(decodedCommit.sequence == 1);
    FYRE_CHECK(decodedCommit.ops.size() == 13);
    FYRE_CHECK(decodedCommit.ops[1].subtree.id == std::numeric_limits<uint64_t>::max());
    FYRE_CHECK(std::abs(decodedCommit.ops[6].controlState.numericValue - 3.1415926535) < 1e-12);
    FYRE_CHECK(decodedCommit.ops[10].scrollAnchor == ScrollAnchor::Center);
    FYRE_CHECK(decodedCommit.ops[12].styleIndices == (std::vector<uint32_t>{0u, 1u}));

    // Verify crane_wire_to_json on RenderCommit
    auto commitJson = wireToJson(WireJsonKind::RenderCommit, enc.span());
    FYRE_CHECK(commitJson.has_value());
    FYRE_CHECK(commitJson->find("\"opCount\":13") != std::string::npos);

    // 3. All 8 InputEvents round-trip
    const std::vector<InputEvent> inputs = {
        InputEvent::activate(10),
        InputEvent::editControl(11, ControlState::text("hello", 0, 5)),
        InputEvent::keyEvent(12, "Enter", "Enter", true, 0x01),
        InputEvent::imeEvent(13, ImePhase::Update, "nihon"),
        InputEvent::focusEvent(14),
        InputEvent::hoverEvent(15, true),
        InputEvent::customEvent(16, "tap", "{\"x\":10}"),
        InputEvent::attributeMutation(17, "open", "false", "openChanged", "{\"value\":false}"),
    };
    for (const auto& ev : inputs) {
        WireEncoder evEnc;
        evEnc.writeInputEvent(ev);
        WireDecoder evDec(evEnc.span());
        InputEvent evDecOut;
        FYRE_CHECK(evDec.readInputEvent(evDecOut));
        FYRE_CHECK(evDecOut == ev);
        auto evJson = wireToJson(WireJsonKind::InputEvent, evEnc.span());
        FYRE_CHECK(evJson.has_value());
    }
}

void testIterative2000DepthAndDagRejection() {
    // 2,000-deep chain encode, decode, serialize, and destroy with zero stack overflow
    SubtreeNode current;
    current.id = 2001;
    current.kind = NodeKind::Text;
    current.textValue = "leaf-2000";
    for (uint64_t depth = 2000; depth >= 1; --depth) {
        SubtreeNode parent;
        parent.id = depth;
        parent.kind = NodeKind::Element;
        parent.tagName = "VStack";
        parent.children.push_back(std::move(current));
        current = std::move(parent);
    }

    WireEncoder enc;
    FYRE_CHECK(enc.writeSubtreeNode(current));
    WireDecoder dec(enc.span());
    SubtreeNode decoded;
    FYRE_CHECK(dec.readSubtreeNode(decoded));

    const SubtreeNode* cursor = &decoded;
    size_t steps = 0;
    while (!cursor->children.empty()) {
        cursor = &cursor->children[0];
        ++steps;
    }
    FYRE_CHECK(steps == 2000);
    FYRE_CHECK(cursor->id == 2001);
    FYRE_CHECK(cursor->textValue == "leaf-2000");

    // Duplicate ID inside value subtree rejected before encoding
    SubtreeNode dupRoot;
    dupRoot.id = 1;
    dupRoot.tagName = "VStack";
    SubtreeNode dupA;
    dupA.id = 2;
    dupA.tagName = "Text";
    SubtreeNode dupB;
    dupB.id = 2;
    dupB.tagName = "Text";
    dupRoot.children.push_back(std::move(dupA));
    dupRoot.children.push_back(std::move(dupB));
    FYRE_CHECK(!validateSubtreeUniqueIds(dupRoot));
    WireEncoder dupEnc;
    FYRE_CHECK(!dupEnc.writeSubtreeNode(dupRoot));

    // Shared-reference 32-level binary DAG rejected in O(N) without exponential blowup
    auto leaf = std::make_shared<SharedSubtreeNode>();
    leaf->id = 9999;
    leaf->kind = NodeKind::Text;
    leaf->textValue = "shared";
    auto level = leaf;
    for (int i = 0; i < 32; ++i) {
        auto parent = std::make_shared<SharedSubtreeNode>();
        parent->id = static_cast<NodeId>(i + 1);
        parent->tagName = "Group";
        parent->children.push_back(level);
        parent->children.push_back(level);
        level = parent;
    }
    FYRE_CHECK(!validateSharedSubtreeDag(level));
    FYRE_CHECK(!materializeSharedSubtree(level).has_value());
    WireEncoder dagEnc;
    FYRE_CHECK(!dagEnc.writeSharedSubtreeNode(level));
}

void testAcceptAndLegacyAlias() {
    ClientProfile prof = ClientProfile::dearImGuiDefault("editor", "dark", 1440, 900, 2.0);
    auto formatted = formatAcceptHeader(prof);
    FYRE_CHECK(formatted.has_value());
    FYRE_CHECK(formatted->find("text/dear-imgui+vml") != std::string::npos);
    FYRE_CHECK(formatted->find("target=editor") != std::string::npos);
    FYRE_CHECK(formatted->find("docking=true") != std::string::npos);

    auto parsed = parseAcceptHeader(*formatted, kDialectName);
    FYRE_CHECK(parsed.has_value());
    FYRE_CHECK(parsed->profile.dialect == "dear-imgui");
    FYRE_CHECK(parsed->profile.param("target") == std::optional<std::string_view>("editor"));
    FYRE_CHECK(parsed->profile.param("scale") == std::optional<std::string_view>("2"));

    // Legacy application/dear-imgui+vml alias MUST parse cleanly
    auto legacy = parseAcceptHeader("application/dear-imgui+vml; target=hud; color-scheme=light; q=0.8", kDialectName);
    FYRE_CHECK(legacy.has_value());
    FYRE_CHECK(legacy->profile.dialect == "dear-imgui");
    FYRE_CHECK(legacy->profile.param("target") == std::optional<std::string_view>("hud"));
    FYRE_CHECK(std::abs(legacy->quality - 0.8) < 1e-6);
}

void testGeometrySnapshotAll14Ops() {
    GeometrySnapshot geom;
    geom.updateViewport({1280.0, 800.0, 2.0, 120.0});
    const auto vp = geom.viewport();
    FYRE_CHECK(vp.width == 1280.0 && vp.height == 800.0 && vp.scaleFactor == 2.0 && vp.refreshRateHz == 120.0);

    geom.updateNode(10, {0.0, 0.0, 200.0, 100.0}, true, 1, ScrollMetrics{0, 10, 200, 400, 200, 100}, "BackPanel");
    geom.updateNode(20, {20.0, 20.0, 80.0, 40.0}, true, 5, std::nullopt, "TopButton");
    FYRE_CHECK(geom.trackedCount() == 2);
    FYRE_CHECK(geom.isRendered(20));
    FYRE_CHECK(geom.hitTest(30.0, 30.0) == std::optional<NodeId>(20));
    FYRE_CHECK(geom.hitTest(150.0, 80.0) == std::optional<NodeId>(10));
    FYRE_CHECK(geom.layoutBox(20) == std::optional<Rect>(Rect{20.0, 20.0, 80.0, 40.0}));
    FYRE_CHECK(geom.renderedText(20) == std::optional<std::string>("TopButton"));

    geom.updateScroll(10, ScrollMetrics{0, 55, 200, 400, 200, 100});
    const auto sc = geom.scrollMetrics(10);
    FYRE_CHECK(sc.has_value() && sc->offsetY == 55.0);

    geom.removeNode(20);
    FYRE_CHECK(geom.trackedCount() == 1);
    FYRE_CHECK(geom.hitTest(30.0, 30.0) == std::optional<NodeId>(10));

    geom.reset();
    FYRE_CHECK(geom.trackedCount() == 0);
}

void testDialectManifestHooksAndHostEvents() {
    LocalVmlMockHost host(kDialectName);
    RecordingDelegate delegate;
    host.setDelegate(&delegate);
    FYRE_CHECK(host.start() == Status::Ok);

    // 1. Valid manifest accepting PascalCase <Link> & <Title>
    DialectManifest manifest;
    manifest.dialect = std::string(kDialectName);
    manifest.contentType = std::string(kVmlMediaType);
    manifest.vssMediaType = std::string(kVssMediaType);
    manifest.elements = {
        ElementDefinitionSpec{"Link", {"href", "title"}, false, ControlStateSchema::None, "link", {}, false, {}, {}, {"activate"}},
        ElementDefinitionSpec{"Title", {"level"}, false, ControlStateSchema::None, "heading", {}, true, {}, {}, {}},
        ElementDefinitionSpec{"InputText", {"value", "placeholder"}, true, ControlStateSchema::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}},
    };
    manifest.modifiers = {"padding", "textColor", "bgColor"};
    manifest.nativeFunctions = {"pingNative"};
    manifest.capabilityIds = {"fyre.clipboard"};

    FYRE_CHECK(host.registerDialectManifest(manifest) == Status::Ok);
    auto queried = host.queryDialectManifest();
    FYRE_CHECK(queried.has_value());
    FYRE_CHECK(queried->dialect == "dear-imgui");
    FYRE_CHECK(queried->elements.size() == 3);
    FYRE_CHECK(queried->elements[0].tagName == "Link");
    FYRE_CHECK(queried->elements[1].tagName == "Title");

    WireEncoder mEnc;
    mEnc.writeDialectManifest(*queried);
    auto mJson = wireToJson(WireJsonKind::DialectManifest, mEnc.span());
    FYRE_CHECK(mJson.has_value());
    FYRE_CHECK(mJson->find("\"tagName\":\"Link\"") != std::string::npos);

    // 2. All 8 exact lowercase reserved envelope tags MUST fail with CRANE_MOCK_ERR_INVALID_ARGUMENT
    const std::vector<std::string> reserved = {"vml", "head", "body", "script", "style", "link", "title", "meta"};
    for (const auto& badTag : reserved) {
        DialectManifest bad = manifest;
        bad.elements.push_back(ElementDefinitionSpec{badTag, {}, false, ControlStateSchema::None, "", {}, false, {}, {}, {}});
        FYRE_CHECK(host.registerDialectManifest(bad) == Status::InvalidArgument);
    }

    // 3. Create tab + Capability & NativeFunction C ABI invocation hooks
    TabId tabId = 0;
    FYRE_CHECK(host.registerRoute("/home", "<!doctype dear-imgui+vml><vml><head><title>Home</title></head><body><VStack><Text>Hi</Text></VStack></body></vml>", true) == Status::Ok);
    FYRE_CHECK(host.createTab("https://demo.fyre.dev/home", tabId) == Status::Ok);
    FYRE_CHECK(!delegate.commits.empty());
    FYRE_CHECK(!delegate.navEvents.empty());

    host.setCapabilityHook([](std::string_view capId, std::string_view method, std::string_view payload) {
        return std::string("{\"cap\":\"") + std::string(capId) + "\",\"method\":\"" + std::string(method)
            + "\",\"echo\":" + (payload.empty() ? "null" : std::string(payload)) + "}";
    });
    std::string capResult;
    FYRE_CHECK(host.invokeCapability("fyre.clipboard", "read", "{}", capResult) == Status::Ok);
    FYRE_CHECK(capResult.find("\"cap\":\"fyre.clipboard\"") != std::string::npos);

    host.setNativeFunctionHook([](TabId tid, NodeId nid, std::string_view fn, std::string_view arg) {
        return std::string("{\"tab\":") + std::to_string(tid) + ",\"node\":" + std::to_string(nid)
            + ",\"fn\":\"" + std::string(fn) + "\",\"arg\":" + (arg.empty() ? "null" : std::string(arg)) + "}";
    });
    std::string fnResult;
    FYRE_CHECK(host.invokeNativeFunction(tabId, 42, "pingNative", "{\"v\":1}", fnResult) == Status::Ok);
    FYRE_CHECK(fnResult.find("\"fn\":\"pingNative\"") != std::string::npos);

    // 4. DevTools lifecycle + CRANE_QUERY_DEVTOOLS_INFO (15)
    DevToolsInfo dtInfo;
    FYRE_CHECK(host.startDevTools(DevToolsOptions{true, "127.0.0.1", 0, true, 0}, dtInfo) == Status::Ok);
    FYRE_CHECK(dtInfo.active);
    auto queriedDt = host.queryDevToolsInfo();
    FYRE_CHECK(queriedDt.has_value() && queriedDt->active);
    host.stopDevTools();
    queriedDt = host.queryDevToolsInfo();
    FYRE_CHECK(queriedDt.has_value() && !queriedDt->active);

    // 5. All 7 Host Events delivered via delegate

    host.emitDialog(DialogRequest{99, tabId, DialogKind::Confirm, "Continue?", ""});
    host.emitConsole(ConsoleLevel::Warning, "bridge-warn");
    host.emitNavigationFailure(tabId, NavigationFailure{tabId, "https://demo.fyre.dev/fail", "503", 503, false});
    host.simulateConnectionState(tabId, ConnectionState::disconnected("offline"));
    host.emitFontFace(FontFacePayload{"Inter", "https://demo.fyre.dev/Inter.ttf", 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt});

    FYRE_CHECK(delegate.dialogs.size() == 1);
    FYRE_CHECK(!delegate.consoleMessages.empty());
    FYRE_CHECK(delegate.failures.size() == 1);
    FYRE_CHECK(!delegate.connectionStates.empty());
    FYRE_CHECK(delegate.fontFaces.size() == 1);

    // 6. ProgrammaticMockHost test
    ProgrammaticMockHost prog(kDialectName);
    RecordingDelegate progDelegate;
    prog.setDelegate(&progDelegate);
    FYRE_CHECK(prog.start() == Status::Ok);
    TabId progTab = 0;
    FYRE_CHECK(prog.createTab("", progTab) == Status::Ok);
    SubtreeNode pRoot;
    pRoot.id = 1;
    pRoot.tagName = "Window";
    FYRE_CHECK(prog.emitOps(progTab, {RenderOp::resetDocument(pRoot)}) == Status::Ok);
    FYRE_CHECK(progDelegate.commits.size() == 1);
}

} // namespace

int main() {
    testWireParityAllOpsStatesEvents();
    testIterative2000DepthAndDagRejection();
    testAcceptAndLegacyAlias();
    testGeometrySnapshotAll14Ops();
    testDialectManifestHooksAndHostEvents();

    if (g_failures > 0) {
        std::cerr << "fyre_bridge_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_bridge_tests PASSED (all Layer-1 wire/host/manifest/geometry checks).\n";
    return 0;
}
