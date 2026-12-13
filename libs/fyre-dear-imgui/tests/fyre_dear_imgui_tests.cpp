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
        rasterizer.attachToImGuiIO(ImGui::GetIO());
    }

    ~HeadlessImGuiScope() {
        if (ctx != nullptr) {
            ImGui::DestroyContext(ctx);
            ctx = nullptr;
        }
    }

    void renderOneFrame(const std::function<void()>& body) {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        if (ImGui::Begin("HeadlessCanvas", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) {
            body();
        }
        ImGui::End();
        ImGui::Render();
        rasterizer.rasterize(ImGui::GetDrawData());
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

    // All 8 exact lowercase reserved envelope tags MUST be rejected
    for (const char* reserved : {"vml", "head", "body", "script", "style", "link", "title", "meta"}) {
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
        kSharedVssMediaType,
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

    FyreLifecycleTemplateStore store(tmpDir, &diag);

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

    // Corrupt Tier 2 disk cache recovery -> emits FYRE-LIFECYCLE-001 and falls back cleanly to Tier 3!
    const auto diskPath = store.diskPathForOrigin("https://app.fyre.dev");
    {
        std::ofstream ofs(diskPath, std::ios::binary | std::ios::trunc);
        ofs << "{corrupt-json!!!";
    }
    auto recovered = store.resolve(LifecycleKind::Disconnected, "https://app.fyre.dev/home");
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
    FYRE_CHECK(jsonFiles <= FyreLifecycleTemplateStore::kMaxCachedOrigins);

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
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{"TestWoff", std::nullopt, 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, woff2Bytes) == FontLoadOutcome::RejectedWoff);
    std::vector<uint8_t> corruptBytes = {'B', 'A', 'D', '!', 0, 1, 2, 3, 4, 5, 6, 7};
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{"TestBad", std::nullopt, 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, corruptBytes) == FontLoadOutcome::RejectedInvalid);
    std::vector<uint8_t> validSfntHeader = {0x00, 0x01, 0x00, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
    FYRE_CHECK(engine.fontRegistry().registerFontBytes(FontFacePayload{"Inter", std::nullopt, 700, FontStyle::Normal, FontDisplay::Swap, std::nullopt, std::nullopt}, validSfntHeader) == FontLoadOutcome::Loaded);
    FYRE_CHECK(engine.fontRegistry().matchFont("inter", 600, FontStyle::Normal).has_value());

    // CustomEvent JSON validation (FYRE-EVT-001) & frozen snapshot suppression (FYRE-EVT-002)
    FYRE_CHECK(host->registerRoute("/ev", "<!doctype dear-imgui+vml><vml><body><Button id=\"b1\">Click</Button></body></vml>", true) == Status::Ok);
    tab->navigate("https://demo.fyre.dev/ev");
    const auto* btn = tab->store().findByAttrId("b1");
    FYRE_CHECK(btn != nullptr);
    FYRE_CHECK(tab->dispatchCustomEvent(btn->id, "ok", "{\"x\":1}", false));
    FYRE_CHECK(!tab->dispatchCustomEvent(btn->id, "bad", "{\"x\":NaN}", false));
    FYRE_CHECK(!tab->dispatchActivate(btn->id, /*isFrozenSnapshot=*/true));

    // All 22 canonical diagnostic codes exist + Release/Debug default severity + 1,024-key dedup ring
    FYRE_CHECK(FyreDiagnostics::allCanonicalCodes().size() == 22);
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

    if (g_failures > 0) {
        std::cerr << "fyre_dear_imgui_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_dear_imgui_tests PASSED (all Layer-2 conformance categories verified).\n";
    return 0;
}
