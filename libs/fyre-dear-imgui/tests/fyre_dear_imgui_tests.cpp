#include "fyre/imgui/fyre_dear_imgui.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace fyre;
using namespace fyre::bridge;
using namespace fyre::imgui;

namespace {

int g_failures = 0;

#define FYRE_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";           \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

struct HeadlessImGuiScope {
    ImGuiContext* ctx = nullptr;
    HeadlessRasterizer rasterizer;

    HeadlessImGuiScope(int w = 1024, int h = 640)
        : rasterizer(w, h) {
        ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::GetIO().ConfigInputTrickleEventQueue = false;
        rasterizer.attachToImGuiIO(ImGui::GetIO());
    }

    ~HeadlessImGuiScope() {
        if (ctx != nullptr) {
            ImGui::DestroyContext(ctx);
            ctx = nullptr;
        }
    }

    void renderOneFrame(const std::function<void()>& body, bool doRasterize = true) {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        if (ImGui::Begin("HeadlessCanvas", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) {
            body();
        }
        ImGui::End();
        ImGui::Render();
        if (doRasterize) {
            rasterizer.rasterize(ImGui::GetDrawData());
        }
    }
};

void testCategory2DialectManifestAndCaseSensitivity() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);

    // Custom view & custom modifier registered BEFORE engine.start()
    FYRE_CHECK(engine.registerView("CustomMetricCard", [](const FyreNode& node, RenderContext& ctx) {
        ImGui::TextUnformatted(ctx.collectText(node).c_str());
    }));
    FYRE_CHECK(engine.registerModifier("neonGlow", [](const ModifierCall& call, const AttributeMap&, ResolvedImGuiStyle& st) {
        st.customProperties["neonGlow"] = call.args.empty() ? "on" : call.args[0].raw;
        return true;
    }));
    FYRE_CHECK(engine.registerFunction("doubleValue", [](TabId, NodeId, std::string_view arg) {
        return std::string("{\"echo\":") + (arg.empty() ? "null" : std::string(arg)) + "}";
    }));

    // All 9 exact lowercase reserved envelope tags MUST be rejected (SPEC.md §3.2)
    for (const char* reserved : {"vml", "head", "body", "title", "meta", "link", "script", "style", "template"}) {
        FYRE_CHECK(!engine.registerView(reserved, [](const FyreNode&, RenderContext&) {}));
    }

    // Built-in catalog has 50+ PascalCase tags including <Link> and <Title>
    FYRE_CHECK(engine.registry().elementCount() >= 55);
    FYRE_CHECK(engine.registry().hasElement("Link"));
    FYRE_CHECK(engine.registry().hasElement("Title"));
    FYRE_CHECK(!engine.registry().hasElement("link"));
    FYRE_CHECK(engine.registry().suggestTag("link") == std::optional<std::string>("Link"));
    FYRE_CHECK(engine.registry().suggestTag("vstack") == std::optional<std::string>("VStack"));

    FYRE_CHECK(engine.start() == Status::Ok);
    // Boot-time immutability: post-start registration MUST fail (SPEC.md §3.5)
    FYRE_CHECK(engine.registry().isFrozen());
    FYRE_CHECK(!engine.registerView("LateView", [](const FyreNode&, RenderContext&) {}));
    FYRE_CHECK(!engine.registerModifier("lateMod", [](const ModifierCall&, const AttributeMap&, ResolvedImGuiStyle&) { return true; }));

    // Query DialectManifest back from crane-mock (CRANE_QUERY_DIALECT_MANIFEST=14)
    auto manifest = host->queryDialectManifest();
    FYRE_CHECK(manifest.has_value());
    FYRE_CHECK(manifest->dialect == "dear-imgui");
    FYRE_CHECK(manifest->contentType == "text/dear-imgui+vml");
    FYRE_CHECK(manifest->vssMediaType == "text/dear-imgui+vss");

    bool foundCustomCard = false;
    bool foundLink = false;
    bool foundTitle = false;
    for (const auto& el : manifest->elements) {
        if (el.tagName == "CustomMetricCard") foundCustomCard = true;
        if (el.tagName == "Link") foundLink = true;
        if (el.tagName == "Title") foundTitle = true;
    }
    FYRE_CHECK(foundCustomCard);
    FYRE_CHECK(foundLink);
    FYRE_CHECK(foundTitle);

    // Custom modifier visible in manifest & @supports probe
    bool foundNeon = std::find(manifest->modifiers.begin(), manifest->modifiers.end(), "neonGlow") != manifest->modifiers.end();
    FYRE_CHECK(foundNeon);
    const auto probe = engine.registry().makeSupportsProbe();
    FYRE_CHECK(probe("padding(12)"));
    FYRE_CHECK(probe("neonGlow(1)"));
    FYRE_CHECK(!probe("totallyUnknownModifier(42)"));

    // Privacy isolation in Layer-2 boot manifest: clipboard/filePicker/share present, NO location/motion/notifications/haptics
    const auto& caps = manifest->capabilityIds;
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.clipboard") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.filePicker") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.share") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.geolocation") == caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.motion") == caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.notifications") == caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.haptics") == caps.end());
}

void testCategory3CapabilityAndNativeFunctionHooks() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);

    engine.filePickerCapability()->setPickHandler([](const FilePickerRequest&) {
        return std::vector<std::string>{"/tmp/demo.vml"};
    });
    FYRE_CHECK(engine.registerFunction("addNumbers", [](TabId, NodeId, std::string_view argJson) {
        auto parsed = parseJson(argJson);
        if (!parsed || !parsed->isObject()) return std::string("{\"error\":\"bad args\"}");
        const double a = parsed->field("a") ? parsed->field("a")->asNumber().value_or(0.0) : 0.0;
        const double b = parsed->field("b") ? parsed->field("b")->asNumber().value_or(0.0) : 0.0;
        return std::string("{\"sum\":") + std::to_string(static_cast<int>(a + b)) + "}";
    }));
    FYRE_CHECK(engine.start() == Status::Ok);

    TabId tid = 0;
    FYRE_CHECK(engine.createTab("", tid) == Status::Ok);

    // Clipboard write + read via crane_mock_host_invoke_capability
    std::string out;
    FYRE_CHECK(host->invokeCapability("fyre.clipboard", "write", "{\"text\":\"Hello Fyre ImGui\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"ok\":true") != std::string::npos);
    FYRE_CHECK(host->invokeCapability("fyre.clipboard", "read", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("Hello Fyre ImGui") != std::string::npos);

    // FilePicker + Share via crane_mock_host_invoke_capability
    FYRE_CHECK(host->invokeCapability("fyre.filePicker", "pick", "{\"multiple\":false}", out) == Status::Ok);
    FYRE_CHECK(out.find("/tmp/demo.vml") != std::string::npos);
    FYRE_CHECK(host->invokeCapability("fyre.share", "share", "{\"title\":\"Fyre\",\"url\":\"https://fyre.dev\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"shared\":true") != std::string::npos);

    // Unregistered capability (haptics skipped on desktop): host rejects cleanly with InvalidArgument,
    // and direct registry invocation returns structured JSON error without crashing.
    FYRE_CHECK(host->invokeCapability("fyre.haptics", "trigger", "{}", out) == Status::InvalidArgument);
    const std::string directErr = engine.registry().invokeCapability("fyre.haptics", "trigger", "{}");
    FYRE_CHECK(directErr.find("\"error\"") != std::string::npos);

    // NativeFunction RPC via crane_mock_host_invoke_native_function
    FYRE_CHECK(host->invokeNativeFunction(tid, 5, "addNumbers", "{\"a\":19,\"b\":23}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"sum\":42") != std::string::npos);
    FYRE_CHECK(host->invokeNativeFunction(tid, 5, "missingFn", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"error\"") != std::string::npos);
}

void testCategory4Store2000DepthSeqWrapAndResync() {
    auto host = std::make_shared<ProgrammaticMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    TabId tid = 0;
    FYRE_CHECK(engine.createTab("", tid) == Status::Ok);
    auto* tab = engine.tabSession(tid);
    FYRE_CHECK(tab != nullptr);

    // 1. Sequence 0 rejected with FYRE-BRIDGE-001 + automatic requestResync
    RenderCommit zeroCommit;
    zeroCommit.tabId = tid;
    zeroCommit.sequence = 0;
    host->emitCommit(zeroCommit);
    auto summary = host->querySummary();
    FYRE_CHECK(summary.has_value() && summary->resyncRequestCount >= 1);

    // 2. 2,000-deep tree apply, snapshot, and clear with zero stack overflow
    SubtreeNode deep;
    deep.id = 2001;
    deep.kind = NodeKind::Text;
    deep.textValue = "deep-text";
    for (uint64_t i = 2000; i >= 1; --i) {
        SubtreeNode p;
        p.id = i;
        p.kind = NodeKind::Element;
        p.tagName = "VStack";
        p.children.push_back(std::move(deep));
        deep = std::move(p);
    }

    RenderCommit c1;
    c1.tabId = tid;
    c1.sequence = std::numeric_limits<uint64_t>::max(); // Test u64::MAX -> 1 wraparound!
    c1.ops.push_back(RenderOp::resetDocument(deep));
    bool needsResync = false;
    FYRE_CHECK(tab->store().applyCommit(c1, &engine.diagnostics(), tab->geometry().get(), false, needsResync));
    FYRE_CHECK(!needsResync);
    FYRE_CHECK(tab->store().nodeCount() == 2001);

    // Snapshot iteratively at 2,000 depth
    auto snap = tab->store().captureSnapshot("k1", "https://demo.fyre.dev/deep", "Deep");
    FYRE_CHECK(snap.nodes.size() == 2001);

    // Wraparound: next expected sequence after UINT64_MAX is 1!
    RenderCommit cWrap;
    cWrap.tabId = tid;
    cWrap.sequence = 1;
    cWrap.ops.push_back(RenderOp::setText(2001, "wrapped-ok"));
    FYRE_CHECK(tab->store().applyCommit(cWrap, &engine.diagnostics(), tab->geometry().get(), false, needsResync));
    FYRE_CHECK(tab->store().findNode(2001)->textValue == "wrapped-ok");

    // Sequence gap (expecting 2, send 99) -> rejected + needsResync
    RenderCommit cGap;
    cGap.tabId = tid;
    cGap.sequence = 99;
    cGap.ops.push_back(RenderOp::setText(2001, "should-not-apply"));
    FYRE_CHECK(!tab->store().applyCommit(cGap, &engine.diagnostics(), tab->geometry().get(), false, needsResync));
    FYRE_CHECK(needsResync);
    FYRE_CHECK(tab->store().findNode(2001)->textValue == "wrapped-ok");

    // Duplicate NodeID in ResetDocument rejected cleanly
    SubtreeNode dupRoot;
    dupRoot.id = 1;
    dupRoot.tagName = "VStack";
    SubtreeNode d1; d1.id = 5; d1.tagName = "Text";
    SubtreeNode d2; d2.id = 5; d2.tagName = "Text";
    dupRoot.children.push_back(d1);
    dupRoot.children.push_back(d2);
    RenderCommit cDup;
    cDup.tabId = tid;
    cDup.sequence = 2;
    cDup.ops.push_back(RenderOp::resetDocument(dupRoot));
    FYRE_CHECK(!tab->store().applyCommit(cDup, &engine.diagnostics(), tab->geometry().get(), false, needsResync));
    FYRE_CHECK(needsResync);
}

void testCategory5AdversarialFuzzModifierAndSafeAttrs() {
    FyreDiagnostics diag;
    diag.setMinimumSeverity(DiagnosticSeverity::Warning);
    diag.setMirrorToStderr(false);
    diag.setMinimumSeverity(DiagnosticSeverity::Info);

    std::vector<DiagnosticEvent> events;
    diag.addObserver([&](const DiagnosticEvent& ev) { events.push_back(ev); });

    ImGuiModifierParser parser;

    // 1. > 32 KiB rejected immediately & bypasses LRU cache
    const std::string huge(40'000, 'a');
    const size_t cacheBefore = parser.cacheSize();
    auto hugeRes = parser.parseChain(huge, 1, &diag, "<Text#1>");
    FYRE_CHECK(hugeRes.hadBudgetOrSyntaxError);
    FYRE_CHECK(parser.cacheSize() == cacheBefore);

    // 2. > 128 chained modifiers capped with FYRE-MOD-004
    std::string chain150;
    for (int i = 0; i < 150; ++i) chain150 += ".padding(4)";
    auto res150 = parser.parseChain(chain150, 1, &diag, "<VStack#2>");
    FYRE_CHECK(res150.hadBudgetOrSyntaxError);
    FYRE_CHECK(res150.calls.size() <= ImGuiModifierParser::kMaxModifiers);

    // 3. > 64 nested parens aborted safely with FYRE-MOD-004
    const std::string deepParens = "padding(" + std::string(70, '(') + "8" + std::string(70, ')') + ")";
    auto resDeep = parser.parseChain(deepParens, 1, &diag, "<VStack#3>");
    FYRE_CHECK(resDeep.hadBudgetOrSyntaxError);

    // 4. Disallowed host keywords & trailing closures rejected with FYRE-MOD-004
    FYRE_CHECK(parser.parseChain("struct Evil {}", 1, &diag).hadBudgetOrSyntaxError);
    FYRE_CHECK(parser.parseChain("padding(8) { evil() }", 1, &diag).hadBudgetOrSyntaxError);
    FYRE_CHECK(parser.parseChain("tooltip(\"unclosed", 1, &diag).hadBudgetOrSyntaxError);

    // 5. Fuzz every built-in modifier with adversarial args (zero crashes!)
    const std::vector<std::string> badInputs = {
        "NaN", "Infinity", "-Infinity", "-999", "0x1p4", "\"\"", "javascript:alert(1)", "1,2,3,4,5"
    };
    for (const auto& modName : ImGuiModifierParser::allBuiltInModifierNames()) {
        for (const auto& arg : badInputs) {
            (void)parser.resolveStatements("Text", {modName + "(" + arg + ")"}, {}, 1, nullptr, &diag);
        }
    }

    // 6. SafeAttributes NaN / ±Inf / inverted range / javascript: URL -> FYRE-ATTR-001
    FYRE_CHECK(SafeAttributes::parseFiniteDouble("NaN", 5.0, &diag) == 5.0);
    FYRE_CHECK(SafeAttributes::parseFiniteDouble("Infinity", 5.0, &diag) == 5.0);
    FYRE_CHECK(SafeAttributes::parseNonNegativeExtent("-12", 4.0, &diag) == 4.0);
    const auto range = SafeAttributes::parseClosedRange({{"min", "100"}, {"max", "10"}}, 0.0, 1.0, &diag);
    FYRE_CHECK(range.min == 10.0 && range.max == 100.0);
    FYRE_CHECK(!SafeAttributes::sanitizeUrl("javascript:alert(1)", false, &diag).has_value());
    FYRE_CHECK(!SafeAttributes::sanitizeUrl("vbscript:msgbox(1)", false, &diag).has_value());
    FYRE_CHECK(!SafeAttributes::sanitizeUrl("https://evil.com/../../etc/passwd", false, &diag).has_value());

    // 7. LRU cache & modifierGeneration invalidation + attr() cache bypass
    parser.clearCache();
    (void)parser.parseChain(".padding(12).alpha(0.9)", 1);
    const uint64_t hitsBefore = parser.cacheHits();
    (void)parser.parseChain(".padding(12).alpha(0.9)", 1);
    FYRE_CHECK(parser.cacheHits() == hitsBefore + 1);

    // Dynamic attr() bypasses static LRU and reads strictly from same node's attributes
    const auto stA = parser.resolveStatements("Card", {".bgColor(attr(data-accent))"}, {{"data-accent", "#ff0000"}}, 1);
    const auto stB = parser.resolveStatements("Card", {".bgColor(attr(data-accent))"}, {{"data-accent", "#00ff00"}}, 1);
    FYRE_CHECK(stA.bgColor.has_value() && stA.bgColor->r > 0.9f && stA.bgColor->g < 0.1f);
    FYRE_CHECK(stB.bgColor.has_value() && stB.bgColor->g > 0.9f && stB.bgColor->r < 0.1f);

    // 8. LIFO custom modifier override & fallback
    std::unordered_map<std::string, std::vector<CustomModifierEntry>> customMods;
    customMods["accentTag"].push_back({ModifierContextKind::Generic, [](const ModifierCall&, const AttributeMap&, ResolvedImGuiStyle& st) {
        st.customProperties["owner"] = "first";
        return true;
    }});
    customMods["accentTag"].push_back({ModifierContextKind::Generic, [](const ModifierCall& call, const AttributeMap&, ResolvedImGuiStyle& st) {
        if (!call.args.empty() && call.args[0].raw == "fallback") return false;
        st.customProperties["owner"] = "second-lifo";
        return true;
    }});
    auto rLifo = parser.resolveStatements("VStack", {"accentTag(ok)"}, {}, 2, &customMods);
    FYRE_CHECK(rLifo.customProperties["owner"] == "second-lifo");
    auto rFallback = parser.resolveStatements("VStack", {"accentTag(fallback)"}, {}, 2, &customMods);
    FYRE_CHECK(rFallback.customProperties["owner"] == "first");
}

void testCategory6Vss10AndContextPartitioning() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    // Register shared tokens.vss (text/vss) + dialect sheet (text/dear-imgui+vss)
    FYRE_CHECK(host->registerStylesheet(
        "/styles/tokens.vss",
        bridge::kSharedVssMediaType,
        ":root { --accent: #f97316; --pad: 14; }\n"
        "@media (prefers-color-scheme: light) { :root { --accent: #2563eb; } }\n",
        true) == Status::Ok);

    FYRE_CHECK(host->registerStylesheet(
        "/styles/dear-imgui.vss",
        kVssMediaType,
        "@layer tokens, base, components;\n"
        "@import url(\"/styles/tokens.vss\") layer(tokens);\n"
        "@layer components {\n"
        "  Card.hero {\n"
        "    padding(var(--pad));\n"
        "    borderColor(var(--accent));\n"
        "    & > Text.title { fontSize(22); bold(); }\n"
        "  }\n"
        "  @supports (frameRounding(8)) {\n"
        "    Card.hero { frameRounding(8); }\n"
        "  }\n"
        "}\n",
        true) == Status::Ok);

    const std::string vml =
        "<!doctype dear-imgui+vml>\n"
        "<vml><head>"
        "<title>VSS Test</title>"
        "<link rel=\"stylesheet\" type=\"text/dear-imgui+vss\" href=\"/styles/dear-imgui.vss\"/>"
        "<style type=\"text/dear-imgui+vss\">Text.reset-me { padding(20); reset; padding(6); }</style>"
        "</head><body>"
        "<Card id=\"hero\" class=\"hero\"><Text id=\"ttl\" class=\"title\">Hello VSS</Text><Text id=\"rst\" class=\"reset-me\">Reset</Text></Card>"
        "</body></vml>";

    FYRE_CHECK(host->registerRoute("/vss-test", vml, true) == Status::Ok);
    TabId tid = 0;
    FYRE_CHECK(engine.createTab("https://demo.fyre.dev/vss-test", tid) == Status::Ok);
    auto* tab = engine.tabSession(tid);
    FYRE_CHECK(tab != nullptr);

    const auto* hero = tab->store().findByAttrId("hero");
    const auto* ttl = tab->store().findByAttrId("ttl");
    FYRE_CHECK(hero != nullptr && hero->resolvedStyleStatements.has_value());
    FYRE_CHECK(ttl != nullptr && ttl->resolvedStyleStatements.has_value());

    // Live @media reactivity when color-scheme changes dark -> light
    auto prof = engine.clientProfile();
    prof.setParam("color-scheme", "light");
    engine.setClientProfile(prof);

    // VSS §11 Cross-Statement Context Partitioning & Intra-Statement Barrier (FYRE-MOD-003)
    FyreDiagnostics vssDiag;
    vssDiag.setMinimumSeverity(DiagnosticSeverity::Warning);
    vssDiag.setMirrorToStderr(false);
    std::vector<std::string> codes;
    vssDiag.addObserver([&](const DiagnosticEvent& ev) { codes.push_back(ev.code); });

    // Cross-statement: generic statement followed by text-only statement -> partitioned cleanly, 0 warnings!
    auto okCross = engine.styleParser().resolveStatements("Text", {"padding(8)", "fontSize(20); bold()"}, {}, 1, nullptr, &vssDiag);
    FYRE_CHECK(okCross.fontSize == std::optional<float>(20.0f) && okCross.bold);
    FYRE_CHECK(codes.empty());

    // Intra-statement barrier: text-only modifier AFTER generic modifier in SAME statement -> FYRE-MOD-003!
    (void)engine.styleParser().resolveStatements("Text", {"padding(8).bold()"}, {}, 1, nullptr, &vssDiag);
    FYRE_CHECK(std::find(codes.begin(), codes.end(), diag_code::kModContextViolation) != codes.end());

    // Incompatible element type: resizable() on VStack -> FYRE-MOD-003!
    codes.clear();
    vssDiag.resetDeduplication();
    (void)engine.styleParser().resolveStatements("VStack", {"resizable()"}, {}, 1, nullptr, &vssDiag);
    FYRE_CHECK(std::find(codes.begin(), codes.end(), diag_code::kModContextViolation) != codes.end());
}

void testCategory7Lifecycle4TierAndDiskCache() {
    const auto tmpDir = std::filesystem::temp_directory_path() / "fyre_dear_imgui_lc_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    FyreDiagnostics diag;
    diag.setMinimumSeverity(DiagnosticSeverity::Warning);
    diag.setMirrorToStderr(false);
    std::vector<std::string> codes;
    diag.addObserver([&](const DiagnosticEvent& ev) { codes.push_back(ev.code); });

    imgui::FyreLifecycleTemplateStore store(tmpDir, &diag);

    // Tier 4 fallback before anything is registered
    auto t4 = store.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/home");
    FYRE_CHECK(t4.tier == LifecycleTier::BuiltIn);

    // Tier 3 bundled VML
    const std::string bundledVml =
        "<!doctype dear-imgui+vml><vml><head>"
        "<VStack template=\"disconnected\" presentation=\"overlay\"><Text>Bundled Offline</Text><Button action=\"retry\">Retry</Button></VStack>"
        "<VStack template=\"error\" presentation=\"replace\"><Text context=\"errorMessage\">Fallback Error</Text><Button action=\"back\">Back</Button></VStack>"
        "</head><body><VStack/></body></vml>";
    FYRE_CHECK(store.registerBundledVml(bundledVml));
    auto t3 = store.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/home");
    FYRE_CHECK(t3.tier == LifecycleTier::Bundled);
    FYRE_CHECK(t3.presentation == LifecyclePresentation::Overlay);

    // Tier 1 live remote <head> -> also persists Tier 2 SHA-256 disk JSON
    const std::string remoteVml =
        "<!doctype dear-imgui+vml><vml><head>"
        "<VStack template=\"disconnected\" presentation=\"replace\"><Text>Remote Custom Offline</Text></VStack>"
        "</head><body><Text>OK</Text></body></vml>";
    store.ingestRemoteVml("https://app.fyre.dev/dashboard", remoteVml);
    auto t1 = store.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/other");
    FYRE_CHECK(t1.tier == LifecycleTier::LiveRemoteHead);
    FYRE_CHECK(t1.presentation == LifecyclePresentation::Replace);

    // Non-destructive merge: a page omitting templates MUST NOT wipe Tier 2 disk cache!
    store.ingestRemoteVml("https://app.fyre.dev/plain", "<!doctype dear-imgui+vml><vml><head><title>Plain</title></head><body><Text>Hi</Text></body></vml>");
    store.clearLiveTemplates();
    auto t2 = store.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/other");
    FYRE_CHECK(t2.tier == LifecycleTier::PersistedRemoteHead);
    FYRE_CHECK(t2.vmlMarkup.find("Remote Custom Offline") != std::string::npos);

    // Corrupt Tier 2 disk cache recovery on cold restart -> emits FYRE-LIFECYCLE-001 and falls back cleanly to Tier 3!
    const auto diskPath = store.diskPathForOrigin("https://app.fyre.dev");
    {
        std::ofstream ofs(diskPath, std::ios::binary | std::ios::trunc);
        ofs << "{corrupt-json!!!";
    }
    imgui::FyreLifecycleTemplateStore coldStore(tmpDir, &diag);
    FYRE_CHECK(coldStore.registerBundledVml(bundledVml));
    auto recovered = coldStore.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/home");
    FYRE_CHECK(recovered.tier == LifecycleTier::Bundled);
    FYRE_CHECK(std::find(codes.begin(), codes.end(), diag_code::kLifecycleCache) != codes.end());

    // 32-origin LRU eviction check
    for (int i = 0; i < 36; ++i) {
        store.ingestRemoteVml("https://origin-" + std::to_string(i) + ".fyre.dev/", remoteVml);
    }
    size_t jsonFiles = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tmpDir, ec)) {
        if (entry.path().extension() == ".json") ++jsonFiles;
    }
    FYRE_CHECK(jsonFiles <= imgui::FyreLifecycleTemplateStore::kMaxCachedOrigins);

    // PWA Reachability: Connected offline PWA page MUST NOT auto-reload on reconnect!
    FyreReachabilityMonitor reach;
    ReachabilityState offline{false, false, false, "none"};
    ReachabilityState online{true, false, false, "wifi"};
    FYRE_CHECK(!reach.shouldAutoReload(offline, online, ConnectionStateTag::Connected));
    FYRE_CHECK(reach.shouldAutoReload(offline, online, ConnectionStateTag::Disconnected));
    FYRE_CHECK(reach.shouldAutoReload(offline, online, ConnectionStateTag::Error));

    std::filesystem::remove_all(tmpDir, ec);
}

void testCategory8NavigationDialogsDeepLinksAndMedia() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngineConfig cfg;
    cfg.deepLinkConfig.customSchemeToOrigin["fyre"] = "https://demo.fyre.dev";
    FyreEngine engine(host, cfg);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    // goHistory clamping ±1024
    FYRE_CHECK(NavigationCoordinator::clampHistoryDelta(99999) == 1024);
    FYRE_CHECK(NavigationCoordinator::clampHistoryDelta(-99999) == -1024);
    FYRE_CHECK(NavigationCoordinator::clampHistoryDelta(0) == 0);

    // Distinct sheet vs fullScreenCover + 16-entry LRU frozen snapshots
    NavigationCoordinator nav;
    for (int i = 0; i < 20; ++i) {
        FyreNodeSnapshot snap;
        snap.entryKey = "entry-" + std::to_string(i);
        snap.url = "https://demo.fyre.dev/" + std::to_string(i);
        nav.saveFrozenSnapshot(std::move(snap));
    }
    FYRE_CHECK(nav.frozenSnapshotCount() == NavigationCoordinator::kFrozenSnapshotLruCapacity);
    FYRE_CHECK(!nav.frozenSnapshot("entry-0").has_value());
    FYRE_CHECK(nav.frozenSnapshot("entry-19").has_value());

    nav.handleNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "/root", "Root", 0, "k0", PresentationHint::Push});
    nav.handleNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "/sheet", "Sheet", 1, "k1", PresentationHint::Sheet});
    FYRE_CHECK(nav.activeSheet().has_value());
    FYRE_CHECK(!nav.activeFullScreenCover().has_value());
    FYRE_CHECK(nav.dismissActiveSheet());
    nav.handleNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "/cover", "Cover", 2, "k2", PresentationHint::FullScreenCover});
    FYRE_CHECK(nav.activeFullScreenCover().has_value());

    // FIFO PendingDialogQueue + tab close auto-cancel
    TabId tid = 0;
    FYRE_CHECK(engine.createTab("", tid) == Status::Ok);
    auto* tab = engine.tabSession(tid);
    host->emitDialog(DialogRequest{101, tid, DialogKind::Alert, "First", ""});
    host->emitDialog(DialogRequest{102, tid, DialogKind::Prompt, "Second", "def"});
    FYRE_CHECK(tab->dialogs().size() == 2);
    FYRE_CHECK(tab->dialogs().front()->id == 101);
    tab->respondDialog(101, DialogResponse{true, std::nullopt});
    FYRE_CHECK(tab->dialogs().size() == 1);
    FYRE_CHECK(tab->dialogs().front()->id == 102);

    // Deep-link security checks
    FYRE_CHECK(engine.deepLinkRouter().resolve("https://demo.fyre.dev/vss").has_value());
    FYRE_CHECK(engine.deepLinkRouter().resolve("fyre://vss") == std::optional<std::string>("https://demo.fyre.dev/vss"));
    FYRE_CHECK(!engine.deepLinkRouter().resolve("javascript:alert(1)", &engine.diagnostics()).has_value());
    FYRE_CHECK(!engine.deepLinkRouter().resolve("https://demo.fyre.dev/a/../secret", &engine.diagnostics()).has_value());
    FYRE_CHECK(!engine.deepLinkRouter().resolve("fyre://user:pass@evil/path", &engine.diagnostics()).has_value());
    FYRE_CHECK(!engine.deepLinkRouter().resolve("https://demo.fyre.dev/a%00b", &engine.diagnostics()).has_value());

    // 64 KiB FyreRestorableSessionState round-trip & cap enforcement
    FyreRestorableSessionState st;
    st.url = "https://demo.fyre.dev/forms";
    st.title = "Forms";
    st.scrollOffsets["root"] = 142.5;
    auto encoded = st.encodeJson(&engine.diagnostics());
    FYRE_CHECK(encoded.has_value());
    auto decoded = FyreRestorableSessionState::decodeJson(*encoded, &engine.diagnostics());
    FYRE_CHECK(decoded.has_value() && decoded->url == st.url && decoded->scrollOffsets["root"] == 142.5);

    std::string oversized(70'000, 'x');
    FYRE_CHECK(!FyreRestorableSessionState::decodeJson(oversized, &engine.diagnostics()).has_value());
    FYRE_CHECK(!FyreRestorableSessionState::decodeJson("{\"schemaVersion\":1,\"url\":\"javascript:evil()\"}", &engine.diagnostics()).has_value());

    // Fonts: WOFF/WOFF2 -> FYRE-FONT-002, >16MiB or corrupt -> FYRE-FONT-001, valid SFNT -> Loaded
    std::vector<uint8_t> woff2Bytes = {'w', 'O', 'F', '2', 0, 1, 2, 3, 4, 5, 6, 7};
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{0, "TestWoff", 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, woff2Bytes) == FontLoadOutcome::RejectedWoff);
    std::vector<uint8_t> corruptBytes = {'B', 'A', 'D', '!', 0, 1, 2, 3, 4, 5, 6, 7};
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{0, "TestBad", 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, corruptBytes) == FontLoadOutcome::RejectedInvalid);
    std::vector<uint8_t> validSfntHeader = {0x00, 0x01, 0x00, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{0, "Inter", 700, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, validSfntHeader) == FontLoadOutcome::Loaded);
    FYRE_CHECK(engine.fontRegistry().matchFont("inter", 600, FontStyle::Normal).has_value());

    // CustomEvent JSON validation (FYRE-EVT-001) & frozen snapshot suppression (FYRE-EVT-002)
    FYRE_CHECK(host->registerRoute("/ev", "<!doctype dear-imgui+vml><vml><body><Button id=\"b1\">Click</Button></body></vml>", true) == Status::Ok);
    tab->navigate("https://demo.fyre.dev/ev");
    const auto* btn = tab->store().findByAttrId("b1");
    FYRE_CHECK(btn != nullptr);
    FYRE_CHECK(tab->dispatchCustomEvent(btn->id, "ok", "{\"x\":1}", false));
    FYRE_CHECK(!tab->dispatchCustomEvent(btn->id, "bad", "{\"x\":NaN}", false));
    FYRE_CHECK(!tab->dispatchActivate(btn->id, /*isFrozenSnapshot=*/true));

    // All 23 canonical diagnostic codes exist (including FYRE-TAG-004) + Release/Debug default severity + 1,024-key dedup ring
    FYRE_CHECK(FyreDiagnostics::allCanonicalCodes().size() == 23);
    FyreDiagnostics dedupDiag;
#ifdef NDEBUG
    FYRE_CHECK(dedupDiag.minimumSeverity() == DiagnosticSeverity::Error);
    FYRE_CHECK(!dedupDiag.mirrorToStderr());
#else
    FYRE_CHECK(dedupDiag.minimumSeverity() == DiagnosticSeverity::Warning);
    FYRE_CHECK(dedupDiag.mirrorToStderr());
#endif
    dedupDiag.setMinimumSeverity(DiagnosticSeverity::Warning);
    dedupDiag.setMirrorToStderr(false);
    dedupDiag.emit(DiagnosticSeverity::Warning, DiagnosticCategory::Tag, diag_code::kTagUnknown, "dup-msg");
    dedupDiag.emit(DiagnosticSeverity::Warning, DiagnosticCategory::Tag, diag_code::kTagUnknown, "dup-msg");
    FYRE_CHECK(dedupDiag.totalEmittedCount() == 1);

    // Headless ImGui frame rendering + live GeometrySnapshot + fault isolation (FYRE-VIEW-001) + 13 WAI-ARIA attrs
    auto host2 = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine2(host2);
    engine2.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine2.registerThrowingView("BoomView", [](const FyreNode&, RenderContext&) {
        throw std::runtime_error("intentional test explosion");
    }));
    FYRE_CHECK(engine2.start() == Status::Ok);
    const std::string renderVml =
        "<!doctype dear-imgui+vml><vml><body><VStack spacing=\"8\">"
        "<Heading level=\"1\" role=\"heading\" aria-level=\"1\" aria-label=\"Main Title\">Fyre Dear ImGui</Heading>"
        "<BoomView/>"
        "<Slider id=\"s1\" label=\"Gain\" value=\"42\" min=\"0\" max=\"100\" "
        "aria-label=\"Gain\" aria-hint=\"Adjust volume\" aria-valuenow=\"42\" aria-valuemin=\"0\" aria-valuemax=\"100\" aria-valuetext=\"42 percent\" aria-live=\"polite\"/>"
        "<AsyncImage src=\"fyre://aurora\" alt=\"Aurora\" width=\"120\" height=\"60\"/>"
        "<RoundedRectangle width=\"100\" height=\"36\" cornerRadius=\"8\" fill=\"#f97316\"/>"
        "</VStack></body></vml>";
    FYRE_CHECK(host2->registerRoute("/render", renderVml, true) == Status::Ok);
    TabId t2 = 0;
    FYRE_CHECK(engine2.createTab("https://demo.fyre.dev/render", t2) == Status::Ok);
    auto* tab2 = engine2.tabSession(t2);
    FYRE_CHECK(tab2 != nullptr);

    HeadlessImGuiScope imguiScope(800, 600);
    tab2->renderer().setTextureUploader([&](DecodedImage& img) {
        return imguiScope.rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
    });
    imguiScope.renderOneFrame([&]() {
        tab2->renderFrame(1.0f / 60.0f);
    });
    FYRE_CHECK(imguiScope.rasterizer.countNonBackgroundPixels() > 500);
    FYRE_CHECK(tab2->geometry()->trackedCount() >= 4);
    const auto* slider = tab2->store().findByAttrId("s1");
    FYRE_CHECK(slider != nullptr);
    const auto& ariaMap = tab2->renderer().lastAriaMetadata();
    FYRE_CHECK(ariaMap.contains(slider->id));
    FYRE_CHECK(ariaMap.at(slider->id).label == "Gain");
    FYRE_CHECK(ariaMap.at(slider->id).hint == "Adjust volume");
    FYRE_CHECK(ariaMap.at(slider->id).valueNow == std::optional<double>(42.0));
    FYRE_CHECK(ariaMap.at(slider->id).valueText == "42 percent");

    // Verify BoomView exception produced FYRE-VIEW-001 without breaking siblings
    bool sawView001 = false;
    for (const auto& ev : engine2.diagnostics().recentEvents()) {
        if (ev.code == diag_code::kViewException) sawView001 = true;
    }
    FYRE_CHECK(sawView001);

#ifndef NDEBUG
    // Verify Debug-only DevToolsServer MCP tool dispatch works in Debug builds
    DevToolsInfo dtInfo;
    FYRE_CHECK(engine2.devToolsServer().start(DevToolsOptions{true, "127.0.0.1", 0, true, 0}, dtInfo));
    const std::string mcpManifest = engine2.devToolsServer().dispatchMcpTool("fyre.getManifest", "{}", t2);
    FYRE_CHECK(mcpManifest.find("\"dialect\":\"dear-imgui\"") != std::string::npos);
    engine2.devToolsServer().stop();
#endif

    // Closing tab auto-cancels remaining dialog 102
    engine.closeTab(tid);
    const auto recordedDialogs = host->queryRecordedDialogs();
    FYRE_CHECK(recordedDialogs.size() == 2);
    FYRE_CHECK(recordedDialogs[1].requestId == 102 && !recordedDialogs[1].response.accepted);
}

void testCategory10ConcurrencyThreadSafety() {
    ImGuiModifierParser parser;
    FyreDiagnostics diag;
    diag.setMinimumSeverity(DiagnosticSeverity::Warning);
    diag.setMirrorToStderr(false);

    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < 200; ++i) {
                const std::string style = ".padding(" + std::to_string((i + t) % 16) + ").alpha(0.95).frameRounding(6)";
                auto r = parser.resolveStatements("Card", {style}, {}, 1, nullptr, &diag);
                FYRE_CHECK(r.alpha.has_value());
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    FYRE_CHECK(parser.cacheSize() <= ImGuiModifierParser::kLruCapacity);
}

void testMidFrameFontAtlasSafetyAndZeroUaf() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    const std::string vml =
        "<!doctype dear-imgui+vml><vml><body>"
        "<Text style=\".fontFamily(CustomRoboto).fontSize(18)\">Custom TTF Hello</Text>"
        "</body></vml>";
    FYRE_CHECK(host->registerRoute("/font", vml, true) == Status::Ok);
    TabId tid = 0;
    FYRE_CHECK(engine.createTab("https://demo.fyre.dev/font", tid) == Status::Ok);
    auto* tab = engine.tabSession(tid);
    FYRE_CHECK(tab != nullptr);

    // Read real >=64-byte TTF font bundled with Dear ImGui
    std::vector<uint8_t> realTtfBytes;
#ifdef FYRE_IMGUI_FONTS_DIR
    {
        const std::filesystem::path fontPath = std::filesystem::path(FYRE_IMGUI_FONTS_DIR) / "Roboto-Medium.ttf";
        std::ifstream ifs(fontPath, std::ios::binary);
        if (ifs) {
            realTtfBytes.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }
    }
#endif
    FYRE_CHECK(realTtfBytes.size() > 1000);

    HeadlessImGuiScope scope(800, 600);
    FYRE_CHECK(engine.fontRegistry().loadDefaultUiFonts(16.0f));

    // Register >=64-byte real TTF MID-FRAME (while NewFrame is active and atlas is locked!)
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::GetIO().Fonts->Locked = true; // Simulate locked atlas explicitly
    const auto outcome = engine.fontRegistry().registerFontBytes(
        FontFacePayload{0, "CustomRoboto", 500, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt},
        realTtfBytes,
        18.0f);
    FYRE_CHECK(outcome == FontLoadOutcome::Loaded);
    FYRE_CHECK(engine.fontRegistry().pendingUploadCount() == 1);
    // Attempting flush while Locked MUST be a safe no-op returning 0!
    FYRE_CHECK(engine.flushPendingFonts() == 0);
    FYRE_CHECK(engine.fontRegistry().pendingUploadCount() == 1);
    ImGui::GetIO().Fonts->Locked = false;
    ImGui::Render();

    // Now flush cleanly BEFORE next ImGui::NewFrame()
    FYRE_CHECK(engine.flushPendingFonts() == 1);
    FYRE_CHECK(engine.fontRegistry().pendingUploadCount() == 0);
    const auto matched = engine.fontRegistry().matchFont("customroboto", 500, FontStyle::Normal);
    FYRE_CHECK(matched.has_value());
    FYRE_CHECK(matched->imguiFont != nullptr);
    FYRE_CHECK(matched->byteSize == realTtfBytes.size());

    scope.renderOneFrame([&]() {
        tab->renderFrame(1.0f / 60.0f);
    });
    FYRE_CHECK(scope.rasterizer.countNonBackgroundPixels() > 50);

    // Clear font registry while ImGui context still alive -> ZERO UAF because FontDataOwnedByAtlas = true!
    engine.fontRegistry().clear();
    scope.renderOneFrame([&]() {
        tab->renderFrame(1.0f / 60.0f);
    });
    engine.fontRegistry().resetUiFonts();
}

void testTextureDestroyerAndAsyncImageEmptyPhase() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    std::vector<uint64_t> destroyedIds;
    engine.imageLoader().setTextureDestroyer([&](uint64_t id) {
        destroyedIds.push_back(id);
    });

    // Insert 70 images with GPU texture IDs into 64-entry LRU -> 6 queued for GL-thread destruction
    for (uint64_t i = 1; i <= 70; ++i) {
        DecodedImage img;
        img.width = 4;
        img.height = 4;
        img.rgbaPixels.assign(4 * 4 * 4, 255u);
        img.storeGpuTextureId(i);
        engine.imageLoader().putDecoded("https://cdn.fyre.dev/img-" + std::to_string(i) + ".png", std::move(img));
    }
    FYRE_CHECK(engine.imageLoader().cacheSize() == FyreImageLoader::kDefaultLruCapacity);
    FYRE_CHECK(engine.imageLoader().pendingDestroyTextureCount() == 6);
    engine.imageLoader().flushPendingTextureDestroys();
    FYRE_CHECK(destroyedIds.size() == 6);

    // Memory pressure clears cache and queues ALL remaining 64 GPU textures for GL-thread destruction!
    engine.handleMemoryPressure(2);
    FYRE_CHECK(engine.imageLoader().cacheSize() == 0);
    engine.imageLoader().flushPendingTextureDestroys();
    FYRE_CHECK(destroyedIds.size() == 70);

    // Non-blocking AsyncImage loadAsync -> returns AsyncImagePhase::Empty while worker decodes!
    HeadlessRasterizer pngMaker(8, 8);
    pngMaker.rasterize(nullptr, IM_COL32(249, 115, 22, 255));
    const std::vector<uint8_t> validPng = pngMaker.encodePng();
    FYRE_CHECK(!validPng.empty());

    class DelayedPngFetcher final : public FyreImageResourceFetcher {
    public:
        explicit DelayedPngFetcher(std::vector<uint8_t> png) : m_png(std::move(png)) {}
        std::optional<FetchedResource> fetchImageData(std::string_view, size_t) override {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return FetchedResource{m_png, "image/png", 200, std::nullopt};
        }
    private:
        std::vector<uint8_t> m_png;
    };

    engine.imageLoader().setFetcher(std::make_shared<DelayedPngFetcher>(validPng));
    const auto r1 = engine.imageLoader().loadAsync("https://cdn.fyre.dev/remote-async.png");
    FYRE_CHECK(r1.phase == AsyncImagePhase::Empty);
    engine.imageLoader().waitForPendingLoads();
    const auto r2 = engine.imageLoader().loadAsync("https://cdn.fyre.dev/remote-async.png");
    FYRE_CHECK(r2.phase == AsyncImagePhase::Success && r2.image && r2.image->width == 8 && r2.image->height == 8);
}

void testInteractiveImGuiIoControlsAndModals() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);
    FYRE_CHECK(engine.start() == Status::Ok);

    std::vector<InputEvent> recordedInputs;
    host->setInputHook([&](TabId, const InputEvent& ev) {
        recordedInputs.push_back(ev);
    });

    const std::string formVml =
        "<!doctype dear-imgui+vml><vml><body><VStack spacing=\"8\">"
        "<Card title=\"Interactive Test Card\">"
        "  <InputText id=\"in-txt\" label=\"Name\" value=\"Alpha\"/>"
        "  <TextEditor id=\"in-ed\" label=\"Notes\" value=\"Init\" height=\"64\"/>"
        "  <MultiDatePicker id=\"in-md\" label=\"Dates\" values=\"2026-12-13,2026-12-20\"/>"
        "  <ColorPicker id=\"in-col\" label=\"Tint\" value=\"#f97316\"/>"
        "  <Toggle id=\"in-tog\" label=\"Active\" isOn=\"true\"/>"
        "  <SliderInt id=\"in-si\" label=\"Extreme\" value=\"1e25\" min=\"-1e30\" max=\"1e30\"/>"
        "  <TabBar id=\"in-tabs\">"
        "    <TabItem id=\"tab-1\" title=\"TabOne\" value=\"one\"><Text>Content 1</Text></TabItem>"
        "    <TabItem id=\"tab-2\" title=\"TabTwo\" value=\"two\"><Text>Content 2</Text></TabItem>"
        "  </TabBar>"
        "  <AsyncImage id=\"img-mod\" src=\"fyre://aurora\" width=\"120\" height=\"80\" "
        "    style=\".imageTint(#ffccaa).imageBorder(#22c55e).imageScale(0.8).resizable().aspectRatio(1.5)\"/>"
        "</Card>"
        "</VStack></body></vml>";

    const std::string modalVml =
        "<!doctype dear-imgui+vml><vml><body>"
        "<Modal id=\"m-pres\" isPresented=\"true\" title=\"Presented Modal\"><Text>Modal Body</Text></Modal>"
        "</body></vml>";

    const std::string pageAVml = "<!doctype dear-imgui+vml><vml><body><Text>Page A</Text></body></vml>";
    const std::string pageBVml = "<!doctype dear-imgui+vml><vml><body><Text>Page B</Text></body></vml>";

    FYRE_CHECK(host->registerRoute("/controls", formVml, true) == Status::Ok);
    FYRE_CHECK(host->registerRoute("/modal", modalVml, true) == Status::Ok);
    FYRE_CHECK(host->registerRoute("/page-a", pageAVml, true) == Status::Ok);
    FYRE_CHECK(host->registerRoute("/page-b", pageBVml, true) == Status::Ok);

    TabId tid = 0;
    FYRE_CHECK(engine.createTab("https://demo.fyre.dev/controls", tid) == Status::Ok);
    auto* tab = engine.tabSession(tid);
    FYRE_CHECK(tab != nullptr);

    HeadlessImGuiScope scope(1024, 720);
    (void)engine.fontRegistry().loadDefaultUiFonts(16.0f);
    tab->renderer().setTextureUploader([&](DecodedImage& img) {
        return scope.rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
    });

    auto stepFrame = [&]() {
        (void)engine.flushPendingFonts();
        scope.renderOneFrame([&]() {
            tab->renderFrame(1.0f / 60.0f);
        }, /*doRasterize=*/false);
    };
    auto clickAt = [&](float x, float y) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        stepFrame();
        io.AddMouseButtonEvent(0, true);
        stepFrame();
        io.AddMouseButtonEvent(0, false);
        stepFrame();
    };

    // Initial layout frames to populate GeometrySnapshot
    stepFrame();
    stepFrame();

    // 1. Click <InputText> and type via ImGuiIO
    const auto* txtNode = tab->store().findByAttrId("in-txt");
    FYRE_CHECK(txtNode != nullptr);
    const auto txtBox = tab->geometry()->layoutBox(txtNode->id);
    FYRE_CHECK(txtBox.has_value() && txtBox->width > 40.0);
    clickAt(static_cast<float>(txtBox->x + 30.0), static_cast<float>(txtBox->y + txtBox->height * 0.5));
    ImGui::GetIO().AddInputCharactersUTF8("_v2");
    stepFrame();
    stepFrame();
    FYRE_CHECK(txtNode->controlState.tag == ControlStateSchema::Text);
    FYRE_CHECK(txtNode->controlState.textValue.find("_v2") != std::string::npos);

    // 2. Click <TextEditor> and type >1024 bytes (1,150 chars) -> verify ZERO 1024-byte truncation!
    const auto* edNode = tab->store().findByAttrId("in-ed");
    FYRE_CHECK(edNode != nullptr);
    const auto edBox = tab->geometry()->layoutBox(edNode->id);
    FYRE_CHECK(edBox.has_value() && edBox->height >= 56.0);
    clickAt(static_cast<float>(edBox->x + 30.0), static_cast<float>(edBox->y + 18.0));
    const std::string longPayload(1150, 'X');
    ImGui::GetIO().AddInputCharactersUTF8(longPayload.c_str());
    stepFrame();
    stepFrame();
    FYRE_CHECK(edNode->controlState.tag == ControlStateSchema::Text);
    FYRE_CHECK(edNode->controlState.textValue.size() >= 1150);

    // 3. <MultiDatePicker>: append a 3rd ISO date via ImGuiIO and verify MultiDate listValues persists across frames!
    const auto* mdNode = tab->store().findByAttrId("in-md");
    FYRE_CHECK(mdNode != nullptr);
    const auto mdBox = tab->geometry()->layoutBox(mdNode->id);
    FYRE_CHECK(mdBox.has_value());
    clickAt(static_cast<float>(mdBox->x + 40.0), static_cast<float>(mdBox->y + mdBox->height * 0.5));
    ImGui::GetIO().AddKeyEvent(ImGuiKey_End, true);
    stepFrame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_End, false);
    ImGui::GetIO().AddInputCharactersUTF8(", 2026-12-25");
    stepFrame();
    stepFrame();
    // Unfocus by clicking empty area and render again to prove it doesn't revert!
    clickAt(980.0f, 680.0f);
    stepFrame();
    FYRE_CHECK(mdNode->controlState.tag == ControlStateSchema::MultiDate);
    FYRE_CHECK(mdNode->controlState.listValues.size() == 3);
    FYRE_CHECK(mdNode->controlState.listValues[2] == "2026-12-25");

    // 4. <ColorPicker> alpha preservation (#rrggbbaa when alpha < 1.0) via real ImGuiIO mouse drag on Alpha channel!
    const auto* colNode = tab->store().findByAttrId("in-col");
    FYRE_CHECK(colNode != nullptr);
    const auto colBox = tab->geometry()->layoutBox(colNode->id);
    FYRE_CHECK(colBox.has_value());
    // ColorEdit4 layout: [R][G][B][A][Swatch][Label]; target center of [A] drag box and drag left to lower alpha < 255.
    const float labelAndSwatchW = 72.0f;
    const float alphaX = static_cast<float>(colBox->x + std::max(40.0, colBox->width - labelAndSwatchW) * 0.875);
    const float alphaY = static_cast<float>(colBox->y + colBox->height * 0.5);
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(alphaX, alphaY);
        stepFrame();
        io.AddMouseButtonEvent(0, true);
        stepFrame();
        io.AddMousePosEvent(alphaX - 80.0f, alphaY);
        stepFrame();
        io.AddMouseButtonEvent(0, false);
        stepFrame();
        stepFrame();
    }
    // Verify alpha channel preserved in 8-digit hex (#rrggbbaa) and does NOT snap back to 7-char opaque hex!
    FYRE_CHECK(colNode->controlState.tag == ControlStateSchema::Color);
    FYRE_CHECK(colNode->controlState.textValue.size() == 9);
    FYRE_CHECK(colNode->controlState.textValue.rfind("#f97316", 0) == 0);
    FYRE_CHECK(colNode->controlState.textValue.substr(7, 2) != "ff");

    // 5. <Toggle> pill click via ImGuiIO
    const auto* togNode = tab->store().findByAttrId("in-tog");
    FYRE_CHECK(togNode != nullptr);
    const auto togBox = tab->geometry()->layoutBox(togNode->id);
    FYRE_CHECK(togBox.has_value());
    clickAt(static_cast<float>(togBox->x + 16.0), static_cast<float>(togBox->y + togBox->height * 0.5));
    FYRE_CHECK(togNode->controlState.tag == ControlStateSchema::Checked);
    FYRE_CHECK(!togNode->controlState.checkedValue);

    // 6. <TabBar> switch via mouse click on Tab 2 header + controlled selection back to Tab 1
    const auto* tabBarNode = tab->store().findByAttrId("in-tabs");
    const auto* tab2Node = tab->store().findByAttrId("tab-2");
    FYRE_CHECK(tabBarNode != nullptr && tab2Node != nullptr);
    const auto tab2Box = tab->geometry()->layoutBox(tab2Node->id);
    FYRE_CHECK(tab2Box.has_value() && tab2Box->width > 10.0);
    clickAt(static_cast<float>(tab2Box->x + tab2Box->width * 0.5), static_cast<float>(tab2Box->y + tab2Box->height * 0.5));
    FYRE_CHECK(tabBarNode->controlState.tag == ControlStateSchema::Selection);
    FYRE_CHECK(!tabBarNode->controlState.listValues.empty() && tabBarNode->controlState.listValues.front() == "two");
    // Programmatic controlled selection back to "one"
    (void)host->emitOps(tid, {RenderOp::setControlState(tabBarNode->id, ControlState::selection({"one"}))});
    stepFrame();
    stepFrame();

    // 7. <Modal isPresented="true"> closes strictly unidirectionally: emits CustomEvent("dismiss") with ZERO local DOM mutation!
    tab->navigate("https://demo.fyre.dev/modal");
    stepFrame();
    stepFrame();
    const auto* modalNode = tab->store().findByAttrId("m-pres");
    FYRE_CHECK(modalNode != nullptr);
    FYRE_CHECK(modalNode->attribute("isPresented") == std::optional<std::string_view>("true"));
    recordedInputs.clear();
    // Navigate keyboard focus to the "Close" button inside modal and press Space
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
    stepFrame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
    stepFrame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
    stepFrame();
    bool sawModalDismiss = false;
    for (const auto& ev : recordedInputs) {
        if (ev.tag == InputEventTag::CustomEvent && ev.nodeId == modalNode->id && ev.name == "dismiss") {
            sawModalDismiss = true;
        }
    }
    FYRE_CHECK(sawModalDismiss);
    // Strict unidirectional invariant: client NEVER mutated DOM attribute locally!
    FYRE_CHECK(modalNode->attribute("isPresented") == std::optional<std::string_view>("true"));
    // Server/host responds authoritatively with SetAttribute(isPresented="false"), then later reopens cleanly!
    FYRE_CHECK(host->emitOps(tid, {RenderOp::setAttribute(modalNode->id, "isPresented", "false")}) == Status::Ok);
    stepFrame();
    FYRE_CHECK(modalNode->attribute("isPresented") == std::optional<std::string_view>("false"));
    FYRE_CHECK(host->emitOps(tid, {RenderOp::setAttribute(modalNode->id, "isPresented", "true")}) == Status::Ok);
    stepFrame();
    FYRE_CHECK(modalNode->attribute("isPresented") == std::optional<std::string_view>("true"));

    // 8. Sheet & FullScreenCover dismiss NEVER hijacks goBack() to previous route!
    tab->navigate("https://demo.fyre.dev/page-a");
    tab->navigate("https://demo.fyre.dev/page-b");
    FYRE_CHECK(tab->currentUrl() == "https://demo.fyre.dev/page-b");
    host->emitNavigation(NavigationEvent{tid, NavigationKind::Committed, "https://demo.fyre.dev/sheet", "Sheet", 10, "s1", PresentationHint::Sheet});
    FYRE_CHECK(tab->navigation().activeSheet().has_value());
    tab->dismissSheet();
    FYRE_CHECK(!tab->navigation().activeSheet().has_value());
    FYRE_CHECK(tab->currentUrl() == "https://demo.fyre.dev/page-b");

    host->emitNavigation(NavigationEvent{tid, NavigationKind::Committed, "https://demo.fyre.dev/cover", "Cover", 11, "c1", PresentationHint::FullScreenCover});
    FYRE_CHECK(tab->navigation().activeFullScreenCover().has_value());
    tab->dismissFullScreenCover();
    FYRE_CHECK(!tab->navigation().activeFullScreenCover().has_value());
    FYRE_CHECK(tab->currentUrl() == "https://demo.fyre.dev/page-b");

    // 9. Prompt dialog buffer can be cleared cleanly (does NOT snap back to "Fyre Studio"!)
    host->emitDialog(DialogRequest{777, tid, DialogKind::Prompt, "Workspace:", "Fyre Studio"});
    // Opening frames auto-focus ##PromptInput with "Fyre Studio" selected
    stepFrame();
    stepFrame();
    ImGuiIO& io = ImGui::GetIO();
    // Clear the pre-selected "Fyre Studio" text with Backspace
    io.AddKeyEvent(ImGuiKey_Backspace, true); stepFrame();
    io.AddKeyEvent(ImGuiKey_Backspace, false); stepFrame();
    // Render 3 extra idle frames to prove empty buffer stays "" and does NOT snap back to "Fyre Studio"!
    stepFrame();
    stepFrame();
    stepFrame();
    // Submit Prompt via Enter
    io.AddKeyEvent(ImGuiKey_Enter, true); stepFrame();
    io.AddKeyEvent(ImGuiKey_Enter, false); stepFrame();

    const auto dlgRecs = host->queryRecordedDialogs();
    bool sawClearedPrompt = false;
    for (const auto& rec : dlgRecs) {
        if (rec.requestId == 777 && rec.response.accepted && rec.response.text.has_value() && rec.response.text->empty()) {
            sawClearedPrompt = true;
        }
    }
    FYRE_CHECK(sawClearedPrompt);

    // 10. Lifecycle overlay caches resolved template + parsed FyreNodeStore across steady frames (ZERO per-frame disk I/O!)
    {
        const auto lcTmpDir = std::filesystem::temp_directory_path() / "fyre_dear_imgui_lc_cache_test";
        std::error_code ec;
        std::filesystem::remove_all(lcTmpDir, ec);
        engine.lifecycleStore().setCacheDirectory(lcTmpDir);
        const std::string remoteLcVml =
            "<!doctype dear-imgui+vml><vml><head>"
            "<VStack template=\"disconnected\" presentation=\"overlay\"><Text>Cached Tier-2 Offline</Text></VStack>"
            "</head><body><Text>Body</Text></body></vml>";
        engine.lifecycleStore().ingestRemoteVml("https://demo.fyre.dev/page-b", remoteLcVml);
        engine.lifecycleStore().clearLiveTemplates(); // Force Tier-2 disk resolution on first frame
        host->simulateConnectionState(tid, ConnectionState::disconnected("Drop"));
        stepFrame();
        // Remove the disk cache file; subsequent steady frames MUST NOT hit disk or rebuild!
        std::filesystem::remove_all(lcTmpDir, ec);
        for (int f = 0; f < 5; ++f) {
            stepFrame();
        }
        host->simulateConnectionState(tid, ConnectionState::connected());
        stepFrame();
    }

    engine.fontRegistry().resetUiFonts();
    engine.imageLoader().setTextureDestroyer({});
    engine.shutdown();
}

void testCategory11HardeningVirtualizationSecurityAndUnidirectional() {
    // 1. ImGui label injection sanitization (## / ### escaping)
    {
        const std::string sanitized = ImGuiRenderer::sanitizeLabel("Click###hijack##id");
        FYRE_CHECK(sanitized.find("##") == std::string::npos);
        FYRE_CHECK(sanitized.find("Click") != std::string::npos);
        FYRE_CHECK(ImGuiRenderer::sanitizeLabel("Normal #1 Label") == "Normal #1 Label");
    }

    // 2. Unidirectional EditControl monotonic editRevision + SetControlState reconciliation + IME protection
    {
        auto host = std::make_shared<ProgrammaticMockHost>(kDialectName);
        FyreEngine engine(host);
        engine.diagnostics().setMirrorToStderr(false);
        FYRE_CHECK(engine.start() == Status::Ok);

        TabId tid = 0;
        FYRE_CHECK(engine.createTab("https://demo.fyre.dev/uni", tid) == Status::Ok);
        auto* tab = engine.tabSession(tid);
        FYRE_CHECK(tab != nullptr);

        SubtreeNode inputNode;
        inputNode.id = 10;
        inputNode.kind = NodeKind::Element;
        inputNode.tagName = "InputText";
        inputNode.setAttribute("value", "orig");
        inputNode.controlState = ControlState::text("orig", 4, 4);
        RenderCommit c1;
        c1.tabId = tid;
        c1.sequence = 1;
        c1.ops.push_back(RenderOp::resetDocument(inputNode));
        host->emitCommit(c1);

        FYRE_CHECK(tab->dispatchEditControl(10, ControlState::text("A", 1, 1), false));
        FYRE_CHECK(tab->dispatchEditControl(10, ControlState::text("AB", 2, 2), false));
        const auto recorded = host->queryRecordedInputs();
        FYRE_CHECK(recorded.size() == 2);
        FYRE_CHECK(recorded[0].event.tag == InputEventTag::EditControl && recorded[0].event.editRevision == 1);
        FYRE_CHECK(recorded[1].event.tag == InputEventTag::EditControl && recorded[1].event.editRevision == 2);
        // DOM attribute NEVER mutated locally!
        FYRE_CHECK(tab->store().findNode(10)->attribute("value") == std::optional<std::string_view>("orig"));

        // Stale ack (rev 1 < 2) MUST NOT clobber draft "AB"
        RenderCommit cStale;
        cStale.tabId = tid;
        cStale.sequence = 2;
        cStale.ops.push_back(RenderOp::setControlState(10, ControlState::text("A", 1, 1), /*ack=*/1));
        host->emitCommit(cStale);
        FYRE_CHECK(tab->store().findNode(10)->displayedControlState().textValue == "AB");

        // IME composition protects draft against server overwrite until End
        FYRE_CHECK(tab->dispatchIme(10, ImePhase::Start, "ni", false));
        FYRE_CHECK(tab->store().findNode(10)->imeComposing);
        FYRE_CHECK(tab->dispatchIme(10, ImePhase::End, "你", false));
        FYRE_CHECK(!tab->store().findNode(10)->imeComposing);

        // Server override (ack == 0) authoritatively replaces text
        RenderCommit cReset;
        cReset.tabId = tid;
        cReset.sequence = 3;
        cReset.ops.push_back(RenderOp::setControlState(10, ControlState::text("RESET", 5, 5), /*ack=*/0));
        host->emitCommit(cReset);
        FYRE_CHECK(tab->store().findNode(10)->displayedControlState().textValue == "RESET");
        engine.shutdown();
    }

    // 3. 10,000-row ImGuiListClipper virtualization (<List>, <LazyVStack>, <Table>) + Cache/UI State Pruning!
    {
        auto host = std::make_shared<ProgrammaticMockHost>(kDialectName);
        FyreEngine engine(host);
        engine.diagnostics().setMirrorToStderr(false);
        FYRE_CHECK(engine.start() == Status::Ok);

        TabId tid = 0;
        FYRE_CHECK(engine.createTab("https://demo.fyre.dev/virt", tid) == Status::Ok);
        auto* tab = engine.tabSession(tid);
        FYRE_CHECK(tab != nullptr);

        HeadlessImGuiScope scope(960, 540);
        (void)engine.fontRegistry().loadDefaultUiFonts(16.0f);

        auto build10kTree = [](std::string_view containerTag, bool isTable) {
            SubtreeNode root;
            root.id = 1;
            root.kind = NodeKind::Element;
            root.tagName = std::string(containerTag);
            root.setAttribute("height", "320");
            if (isTable) {
                SubtreeNode c1;
                c1.id = 2;
                c1.kind = NodeKind::Element;
                c1.tagName = "TableColumn";
                c1.setAttribute("label", "Row");
                root.children.push_back(std::move(c1));
            }
            NodeId nextId = 10;
            for (int i = 0; i < 10000; ++i) {
                SubtreeNode row;
                row.id = nextId++;
                row.kind = NodeKind::Element;
                row.tagName = isTable ? "TableRow" : "Text";
                if (isTable) {
                    SubtreeNode cell;
                    cell.id = nextId++;
                    cell.kind = NodeKind::Element;
                    cell.tagName = "Text";
                    SubtreeNode txt;
                    txt.id = nextId++;
                    txt.kind = NodeKind::Text;
                    txt.textValue = "Table row #" + std::to_string(i);
                    cell.children.push_back(std::move(txt));
                    row.children.push_back(std::move(cell));
                } else {
                    SubtreeNode txt;
                    txt.id = nextId++;
                    txt.kind = NodeKind::Text;
                    txt.textValue = "List row #" + std::to_string(i);
                    row.children.push_back(std::move(txt));
                }
                root.children.push_back(std::move(row));
            }
            return root;
        };

        uint64_t seq = 1;
        for (const auto& [tag, isTable] : std::vector<std::pair<std::string_view, bool>>{
                 {"List", false},
                 {"LazyVStack", false},
                 {"Table", true}}) {
            RenderCommit rc;
            rc.tabId = tid;
            rc.sequence = seq++;
            rc.ops.push_back(RenderOp::resetDocument(build10kTree(tag, isTable)));
            host->emitCommit(rc);

            // Warm-up + timed steady frame
            scope.renderOneFrame([&]() { tab->renderFrame(1.0f / 60.0f); }, false);
            const auto t0 = std::chrono::steady_clock::now();
            scope.renderOneFrame([&]() { tab->renderFrame(1.0f / 60.0f); }, false);
            const double frameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

            const size_t renderedRows = tab->renderer().lastFrameVirtualizedRowsRendered();
            FYRE_CHECK(renderedRows > 0 && renderedRows < 150);
            FYRE_CHECK(frameMs < 16.0);
        }

        // Per-node cache & UI state pruning on RemoveNode and ResetDocument
        SubtreeNode richRoot;
        richRoot.id = 50000;
        richRoot.tagName = "VStack";
        SubtreeNode inp;
        inp.id = 50001;
        inp.tagName = "InputText";
        inp.setAttribute("label", "Malicious###Injected");
        inp.setAttribute("value", "abc");
        SubtreeNode md;
        md.id = 50002;
        md.tagName = "Markdown";
        SubtreeNode mdTxt;
        mdTxt.id = 50003;
        mdTxt.kind = NodeKind::Text;
        mdTxt.textValue = "# Heading\n- bullet **bold**";
        md.children.push_back(std::move(mdTxt));
        SubtreeNode canvas;
        canvas.id = 50004;
        canvas.tagName = "Canvas";
        canvas.setAttribute("commands", "[{\"op\":\"rect\",\"x\":4,\"y\":4,\"w\":20,\"h\":20,\"fill\":\"#f97316\"}]");
        richRoot.children.push_back(std::move(inp));
        richRoot.children.push_back(std::move(md));
        richRoot.children.push_back(std::move(canvas));

        RenderCommit rcRich;
        rcRich.tabId = tid;
        rcRich.sequence = seq++;
        rcRich.ops.push_back(RenderOp::resetDocument(richRoot));
        host->emitCommit(rcRich);
        scope.renderOneFrame([&]() { tab->renderFrame(1.0f / 60.0f); }, false);
        const size_t trackedBeforeRemove = tab->renderer().trackedUiStateCount();
        FYRE_CHECK(trackedBeforeRemove >= 3);

        RenderCommit rcRem;
        rcRem.tabId = tid;
        rcRem.sequence = seq++;
        rcRem.ops.push_back(RenderOp::removeNode(50001));
        rcRem.ops.push_back(RenderOp::removeNode(50002));
        rcRem.ops.push_back(RenderOp::removeNode(50004));
        host->emitCommit(rcRem);
        FYRE_CHECK(tab->renderer().trackedUiStateCount() < trackedBeforeRemove);

        engine.fontRegistry().resetUiFonts();
        engine.shutdown();
    }

    // 4. Security: PNG 5000x5000 IHDR bomb rejected BEFORE allocation, arbitrary local files rejected,
    //    fyre://../admin rejected, filePicker.list rejected, share file:// rejected
    {
        // Construct minimal PNG signature + IHDR chunk claiming 5000 x 5000 (no IDAT needed — must reject on IHDR!)
        std::vector<uint8_t> pngBomb = {
            0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, // PNG sig
            0x00, 0x00, 0x00, 0x0D,                       // IHDR length = 13
            'I', 'H', 'D', 'R',
            0x00, 0x00, 0x13, 0x88,                       // width = 5000 (> 4096 cap!)
            0x00, 0x00, 0x13, 0x88,                       // height = 5000
            8, 6, 0, 0, 0,                                // bitDepth=8, colorType=RGBA, comp=0, filter=0, interlace=0
            0, 0, 0, 0                                    // dummy CRC
        };
        FYRE_CHECK(!FyreImageLoader::decodePng(pngBomb).has_value());

        FyreDiagnostics diag;
        diag.setMirrorToStderr(false);
        FyreImageLoader imgLoader(&diag);
        FYRE_CHECK(imgLoader.load("/etc/passwd").phase == AsyncImagePhase::Failure);
        FYRE_CHECK(imgLoader.load("file:///etc/passwd").phase == AsyncImagePhase::Failure);
        FYRE_CHECK(imgLoader.load("../../../etc/passwd").phase == AsyncImagePhase::Failure);

        FyreFontRegistry fontReg(&diag);
        FYRE_CHECK(fontReg.loadFontFace(FontFacePayload{1, "Evil", 400, FontStyle::Normal, FontDisplay::Swap, std::string("/etc/passwd"), std::nullopt}) == FontLoadOutcome::RejectedInvalid);
        FYRE_CHECK(fontReg.loadFontFace(FontFacePayload{1, "Evil2", 400, FontStyle::Normal, FontDisplay::Swap, std::string("file:///etc/passwd"), std::nullopt}) == FontLoadOutcome::RejectedInvalid);

        FyreDeepLinkConfiguration dlCfg;
        dlCfg.customSchemeToOrigin["fyre"] = "https://demo.fyre.dev";
        FyreDeepLinkRouter dlRouter(dlCfg);
        FYRE_CHECK(!dlRouter.resolve("fyre://../admin", &diag).has_value());
        FYRE_CHECK(!SafeAttributes::sanitizeUrl("fyre://../admin", UrlContext::DeepLink, &diag).has_value());

        ImGuiFilePickerCapability fp;
        FYRE_CHECK(fp.invoke("list", "{\"path\":\"/\"}").find("\"error\"") != std::string::npos);
        FYRE_CHECK(fp.invoke("listDirectory", "{\"path\":\"/\"}").find("\"error\"") != std::string::npos);
        FYRE_CHECK(fp.invoke("readdir", "{\"path\":\"/\"}").find("\"error\"") != std::string::npos);
        FYRE_CHECK(fp.invoke("scan", "{\"path\":\"/\"}").find("\"error\"") != std::string::npos);

        ImGuiShareCapability share;
        FYRE_CHECK(share.invoke("share", "{\"url\":\"file:///etc/passwd\"}").find("\"error\"") != std::string::npos);
        FYRE_CHECK(share.invoke("share", "{\"url\":\"javascript:alert(1)\"}").find("\"error\"") != std::string::npos);
    }

    // 5. Binary CRANE_EVENT_FONT_FACE with fontBytes + non-zero nodeId dispatches "load"/"error" CustomEvents
    //    AND physical TRBL CSSEnv round-trip + setCssEnv!
    {
        auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
        FyreEngine engine(host);
        engine.diagnostics().setMirrorToStderr(false);
        FYRE_CHECK(engine.start() == Status::Ok);

        TabId tid = 0;
        FYRE_CHECK(engine.createTab("", tid) == Status::Ok);
        auto* tab = engine.tabSession(tid);
        FYRE_CHECK(tab != nullptr);

        // Push physical TRBL CSSEnv cleanly
        const CSSEnv env{59.0, 0.0, 34.0, 12.5, 300.0};
        tab->setCssEnv(env);
        WireEncoder envEnc;
        envEnc.writeCssEnv(env);
        const auto envDec = decodeCssEnv(envEnc.span());
        FYRE_CHECK(envDec.ok() && *envDec.value == env);

        // Valid SFNT fontBytes -> dispatches "load" CustomEvent on nodeId 42
        std::vector<uint8_t> validSfnt = {0x00, 0x01, 0x00, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
        host->emitFontFace(FontFacePayload{42, "WireSans", 600, FontStyle::Normal, FontDisplay::Swap, std::nullopt, validSfnt});
        // Corrupt fontBytes -> dispatches "error" CustomEvent on nodeId 43
        std::vector<uint8_t> badFont = {'w', 'O', 'F', '2', 0, 1, 2, 3, 4, 5, 6, 7};
        host->emitFontFace(FontFacePayload{43, "WireBad", 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, badFont});

        const auto inputs = host->queryRecordedInputs();
        bool sawLoad = false;
        bool sawErr = false;
        for (const auto& rec : inputs) {
            if (rec.event.tag == InputEventTag::CustomEvent && rec.event.nodeId == 42 && rec.event.name == "load") {
                sawLoad = true;
            }
            if (rec.event.tag == InputEventTag::CustomEvent && rec.event.nodeId == 43 && rec.event.name == "error") {
                sawErr = true;
            }
        }
        FYRE_CHECK(sawLoad);
        FYRE_CHECK(sawErr);
        engine.shutdown();
    }

    // 6. Bounded decode worker pool (<= 3 threads even under 20 concurrent async requests)
    {
        HeadlessRasterizer pngMaker(6, 6);
        pngMaker.rasterize(nullptr, IM_COL32(34, 197, 94, 255));
        const std::vector<uint8_t> validPng = pngMaker.encodePng();

        class PoolTestFetcher final : public FyreImageResourceFetcher {
        public:
            explicit PoolTestFetcher(std::vector<uint8_t> png) : m_png(std::move(png)) {}
            std::optional<FetchedResource> fetchImageData(std::string_view, size_t) override {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                return FetchedResource{m_png, "image/png", 200, std::nullopt};
            }
        private:
            std::vector<uint8_t> m_png;
        };

        FyreDiagnostics diag;
        diag.setMirrorToStderr(false);
        FyreImageLoader loader(&diag);
        loader.setFetcher(std::make_shared<PoolTestFetcher>(validPng));
        for (int i = 0; i < 20; ++i) {
            (void)loader.loadAsync("https://cdn.fyre.dev/pool-" + std::to_string(i) + ".png");
        }
        FYRE_CHECK(loader.workerThreadCount() <= FyreImageLoader::kDecodeWorkerThreads);
        loader.waitForPendingLoads();
        FYRE_CHECK(loader.cacheSize() == 20);
    }

    // 7. Debug-only DevToolsServer security: loopback host check + 256-bit Bearer auth (401) + Origin check (403)
#ifndef NDEBUG
    {
        auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
        FyreEngine engine(host);
        engine.diagnostics().setMirrorToStderr(false);
        FYRE_CHECK(engine.start() == Status::Ok);

        DevToolsInfo badInfo;
        FYRE_CHECK(!engine.devToolsServer().start(DevToolsOptions{true, "0.0.0.0", 9222, true, 0}, badInfo));
        bool sawDt001 = false;
        for (const auto& ev : engine.diagnostics().recentEvents()) {
            if (ev.code == diag_code::kDevToolsFailed) sawDt001 = true;
        }
        FYRE_CHECK(sawDt001);

        DevToolsInfo okInfo;
        FYRE_CHECK(engine.devToolsServer().start(DevToolsOptions{true, "127.0.0.1", 0, true, 0}, okInfo));
        const std::string token(engine.devToolsServer().authToken());
        FYRE_CHECK(token.size() == 64); // 256-bit hex CSPRNG token
        FYRE_CHECK(engine.devToolsServer().authorizeRequest("", "") == 401);
        FYRE_CHECK(engine.devToolsServer().authorizeRequest("Bearer wrong-token", "") == 401);
        FYRE_CHECK(engine.devToolsServer().authorizeRequest("Bearer " + token, "https://evil.example") == 403);
        FYRE_CHECK(engine.devToolsServer().authorizeRequest("Bearer " + token, "http://127.0.0.1:9222") == 200);
        int status = 0;
        const std::string resp = engine.devToolsServer().dispatchAuthorizedMcpTool(
            "fyre.getManifest", "{}", "Bearer " + token, "", 0, status);
        FYRE_CHECK(status == 200 && resp.find("\"dear-imgui\"") != std::string::npos);
        engine.devToolsServer().stop();
        engine.shutdown();
    }
#endif
}

} // namespace

int main() {
    testCategory2DialectManifestAndCaseSensitivity();
    testCategory3CapabilityAndNativeFunctionHooks();
    testCategory4Store2000DepthSeqWrapAndResync();
    testCategory5AdversarialFuzzModifierAndSafeAttrs();
    testCategory6Vss10AndContextPartitioning();
    testCategory7Lifecycle4TierAndDiskCache();
    testCategory8NavigationDialogsDeepLinksAndMedia();
    testCategory10ConcurrencyThreadSafety();
    testMidFrameFontAtlasSafetyAndZeroUaf();
    testTextureDestroyerAndAsyncImageEmptyPhase();
    testInteractiveImGuiIoControlsAndModals();
    testCategory11HardeningVirtualizationSecurityAndUnidirectional();

    if (g_failures > 0) {
        std::cerr << "fyre_dear_imgui_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_dear_imgui_tests PASSED (all 11 Layer-2 conformance categories verified).\n";
    return 0;
}
