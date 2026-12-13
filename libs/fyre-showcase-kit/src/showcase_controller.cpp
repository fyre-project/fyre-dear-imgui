#include "fyre/showcase/showcase_controller.hpp"

#include "fyre/bridge/bridge.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace fyre::showcase {

namespace {

constexpr std::string_view kOrigin = "https://showcase.fyre.dev";

std::string fullUrlForPath(std::string_view path) {
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) {
        return std::string(path);
    }
    std::string out(kOrigin);
    if (path.empty() || path.front() != '/') {
        out.push_back('/');
    }
    out.append(path);
    return out;
}

} // namespace

ShowcaseController::ShowcaseController(ShowcaseOptions options)
    : m_options(std::move(options))
    , m_currentRoute(m_options.initialRoute.empty() ? "/counter" : m_options.initialRoute) {
    m_inspector.setVisible(m_options.showInspector);
}

ShowcaseController::~ShowcaseController() {
    if (m_engine) {
        m_engine->shutdown();
    }
}

void ShowcaseController::applyFyreImGuiTheme(bool darkMode) {
    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    ImGuiStyle& st = ImGui::GetStyle();
    if (darkMode) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }

    st.WindowRounding = 8.0f;
    st.ChildRounding = 8.0f;
    st.FrameRounding = 6.0f;
    st.PopupRounding = 8.0f;
    st.ScrollbarRounding = 8.0f;
    st.GrabRounding = 6.0f;
    st.TabRounding = 6.0f;
    st.WindowPadding = ImVec2(14.0f, 12.0f);
    st.FramePadding = ImVec2(10.0f, 6.0f);
    st.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* c = st.Colors;
    if (darkMode) {
        c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.08f, 0.12f, 1.00f);
        c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.11f, 0.16f, 1.00f);
        c[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.13f, 0.19f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(0.20f, 0.25f, 0.35f, 0.70f);
        c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.23f, 1.00f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.23f, 0.32f, 1.00f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.28f, 0.38f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.95f, 0.44f, 0.12f, 0.26f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.95f, 0.44f, 0.12f, 0.42f);
        c[ImGuiCol_HeaderActive] = ImVec4(0.95f, 0.44f, 0.12f, 0.62f);
        c[ImGuiCol_Button] = ImVec4(0.18f, 0.23f, 0.33f, 1.00f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.25f, 0.31f, 0.44f, 1.00f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.95f, 0.44f, 0.12f, 1.00f);
        c[ImGuiCol_SliderGrab] = ImVec4(0.98f, 0.45f, 0.09f, 1.00f);
        c[ImGuiCol_SliderGrabActive] = ImVec4(0.99f, 0.58f, 0.24f, 1.00f);
        c[ImGuiCol_CheckMark] = ImVec4(0.98f, 0.45f, 0.09f, 1.00f);
        c[ImGuiCol_PlotHistogram] = ImVec4(0.98f, 0.45f, 0.09f, 0.90f);
        c[ImGuiCol_PlotLines] = ImVec4(0.22f, 0.74f, 0.97f, 1.00f);
        c[ImGuiCol_Tab] = ImVec4(0.12f, 0.16f, 0.24f, 1.00f);
        c[ImGuiCol_TabHovered] = ImVec4(0.95f, 0.44f, 0.12f, 0.65f);
        c[ImGuiCol_TabSelected] = ImVec4(0.95f, 0.44f, 0.12f, 0.90f);
        c[ImGuiCol_Text] = ImVec4(0.94f, 0.96f, 0.98f, 1.00f);
    } else {
        c[ImGuiCol_WindowBg] = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
        c[ImGuiCol_ChildBg] = ImVec4(0.99f, 0.99f, 1.00f, 1.00f);
        c[ImGuiCol_Border] = ImVec4(0.78f, 0.82f, 0.88f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.92f, 0.38f, 0.08f, 0.18f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.92f, 0.38f, 0.08f, 0.32f);
        c[ImGuiCol_HeaderActive] = ImVec4(0.92f, 0.38f, 0.08f, 0.48f);
        c[ImGuiCol_SliderGrab] = ImVec4(0.92f, 0.38f, 0.08f, 1.00f);
        c[ImGuiCol_CheckMark] = ImVec4(0.92f, 0.38f, 0.08f, 1.00f);
        c[ImGuiCol_Text] = ImVec4(0.08f, 0.11f, 0.18f, 1.00f);
    }
}

void ShowcaseController::loadBrandLogoIfAvailable() {
    if (!m_engine) {
        return;
    }
    if (!m_options.brandIconPath.empty()) {
        const auto res = m_engine->imageLoader().load(m_options.brandIconPath.string());
        if (res.phase == imgui::AsyncImagePhase::Success && res.image && res.image->valid()) {
            m_brandImage = res.image;
            return;
        }
    }
    const auto fallback = m_engine->imageLoader().load("fyre://brand");
    if (fallback.phase == imgui::AsyncImagePhase::Success && fallback.image) {
        m_brandImage = fallback.image;
    }
}

void ShowcaseController::registerAllRoutesAndStylesheets() {
    // Shared dialect-agnostic tokens (text/vss) + Dear ImGui dialect sheet (text/dear-imgui+vss)
    (void)m_mockHost->registerStylesheet(
        "/styles/tokens.vss",
        bridge::kSharedVssMediaType,
        sharedTokensVss(),
        /*offlineCached=*/true);
    (void)m_mockHost->registerStylesheet(
        "/styles/dear-imgui.vss",
        bridge::kVssMediaType,
        dearImGuiDialectVss(),
        /*offlineCached=*/true);

    // Dynamic routes: /counter & /device-native (live RFC 9110 Accept negotiation!)
    (void)m_mockHost->registerDynamicRoute(
        "/counter",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            return vmlForCounterRoute(m_counter);
        },
        /*offlineCached=*/true);

    (void)m_mockHost->registerDynamicRoute(
        "/device-native",
        [](std::string_view, std::string_view acceptHeader, const bridge::ClientProfile& profile) {
            return vmlForDeviceNativeRoute(acceptHeader, profile);
        },
        /*offlineCached=*/true);

    // Static routes for remaining 14 canonical showcase screens + sub-routes
    for (const auto& r : allShowcaseRoutes()) {
        if (r.path == "/counter" || r.path == "/device-native") {
            continue;
        }
        (void)m_mockHost->registerRoute(r.path, vmlForStaticRoute(r.path), /*offlineCached=*/true);
    }

    (void)m_mockHost->registerRoute("/navigation/detail-1", vmlForNavigationSubRoute("/navigation/detail-1"), true);
    (void)m_mockHost->registerRoute("/navigation/detail-2", vmlForNavigationSubRoute("/navigation/detail-2"), true);
    (void)m_mockHost->registerFailingRoute("/offline-uncached", 503, "Service Unavailable (Uncached Route)", true);
}

bool ShowcaseController::boot() {
    m_mockHost = std::make_shared<bridge::LocalVmlMockHost>(bridge::kDialectName);

    imgui::FyreEngineConfig cfg;
    cfg.initialProfile = bridge::ClientProfile::dearImGuiDefault(
        m_options.initialTarget,
        m_options.initialTheme,
        m_options.viewportWidth,
        m_options.viewportHeight,
        m_options.scale);
    cfg.initialPreferences.colorScheme = (m_options.initialTheme == "light")
        ? bridge::ColorScheme::Light
        : bridge::ColorScheme::Dark;

    m_engine = std::make_unique<imgui::FyreEngine>(m_mockHost, cfg);

    // Register intentional throwing view used on /resiliency BEFORE engine.start()
    (void)m_engine->registerThrowingView("ShowcaseThrowingView", [](const imgui::FyreNode&, imgui::RenderContext&) {
        throw std::runtime_error("Intentional resiliency test exception (FYRE-VIEW-001)");
    });

    // Register Tier-3 bundled lifecycle templates
    (void)m_engine->lifecycleStore().registerBundledVml(bundledLifecycleVml());

    // Register all 16 showcase routes & VSS stylesheets
    registerAllRoutesAndStylesheets();

    // Wire interactive input hook so buttons mutate live DOM via crane-mock RenderCommits!
    m_mockHost->setInputHook([this](bridge::TabId tid, const bridge::InputEvent& ev) {
        handleInteractiveInput(tid, ev);
    });

    if (m_engine->start() != bridge::Status::Ok) {
        return false;
    }

    loadBrandLogoIfAvailable();

    if (m_engine->createTab(fullUrlForPath(m_currentRoute), m_tabId) != bridge::Status::Ok) {
        return false;
    }

    if (auto* tab = activeTab()) {
        tab->setViewport({
            static_cast<double>(m_options.viewportWidth),
            static_cast<double>(m_options.viewportHeight),
            m_options.scale,
            60.0,
        });
        if (m_textureUploader) {
            tab->renderer().setTextureUploader(m_textureUploader);
        }
    }

    updateInspectorForRoute(m_currentRoute);
    return true;
}

imgui::FyreTabSession* ShowcaseController::activeTab() noexcept {
    return m_engine ? m_engine->tabSession(m_tabId) : nullptr;
}

void ShowcaseController::setTextureUploader(imgui::TextureUploadFn uploader) {
    m_textureUploader = std::move(uploader);
    m_brandTextureId = ImTextureID_Invalid;
    if (auto* tab = activeTab()) {
        tab->renderer().setTextureUploader(m_textureUploader);
    }
}

void ShowcaseController::navigateToRoute(std::string_view path) {
    m_currentRoute = std::string(path);
    if (auto* tab = activeTab()) {
        tab->setLifecyclePresentationOverride(std::nullopt);
        tab->navigate(fullUrlForPath(path));
    }
    updateInspectorForRoute(path);
}

void ShowcaseController::setTargetPreset(std::string_view target) {
    if (!m_engine) return;
    auto prof = m_engine->clientProfile();
    prof.setParam("target", std::string(target));
    m_engine->setClientProfile(prof);
    if (m_currentRoute == "/device-native") {
        navigateToRoute("/device-native");
    }
}

void ShowcaseController::setColorScheme(std::string_view scheme) {
    if (!m_engine) return;
    auto prof = m_engine->clientProfile();
    prof.setParam("color-scheme", std::string(scheme));
    m_engine->setClientProfile(prof);
    applyFyreImGuiTheme(scheme != "light");
    if (m_currentRoute == "/device-native") {
        navigateToRoute("/device-native");
    }
}

void ShowcaseController::setScale(double scale) {
    if (!m_engine) return;
    auto prof = m_engine->clientProfile();
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2g", scale);
    prof.setParam("scale", buf);
    prof.setParam("dpi", std::to_string(static_cast<int>(std::lround(96.0 * scale))));
    m_engine->setClientProfile(prof);
    if (m_currentRoute == "/device-native") {
        navigateToRoute("/device-native");
    }
}

void ShowcaseController::setReducedMotion(bool reduced) {
    if (!m_engine) return;
    auto prefs = m_engine->preferences();
    prefs.reducedMotion = reduced;
    m_engine->setPreferences(prefs);
}

void ShowcaseController::updateInspectorForRoute(std::string_view routePath) {
    std::string vml;
    if (routePath == "/counter") {
        vml = vmlForCounterRoute(m_counter);
    } else if (routePath == "/device-native") {
        const std::string hdr = m_mockHost->queryLastAcceptHeader(m_tabId);
        vml = vmlForDeviceNativeRoute(hdr, m_engine->clientProfile());
    } else if (routePath.rfind("/navigation/detail", 0) == 0) {
        vml = vmlForNavigationSubRoute(routePath);
    } else {
        vml = vmlForStaticRoute(routePath);
    }
    m_inspector.setSources(std::move(vml), dearImGuiDialectVss(), sharedTokensVss());
}

void ShowcaseController::handleInteractiveInput(bridge::TabId tabId, const bridge::InputEvent& ev) {
    auto* tab = activeTab();
    if (tab == nullptr || tabId != m_tabId || ev.tag != bridge::InputEventTag::Activate) {
        return;
    }
    const auto* node = tab->store().findNode(ev.nodeId);
    if (node == nullptr) {
        return;
    }
    const std::string_view idAttr = node->attribute("id").value_or("");
    if (idAttr.empty()) {
        return;
    }

    // /counter incremental SetText diff
    if (idAttr == "counter-inc" || idAttr == "counter-dec" || idAttr == "counter-plus10" || idAttr == "counter-reset") {
        if (idAttr == "counter-inc") ++m_counter;
        else if (idAttr == "counter-dec") --m_counter;
        else if (idAttr == "counter-plus10") m_counter += 10;
        else m_counter = 0;

        if (const auto* valNode = tab->store().findByAttrId("counter-value")) {
            if (!valNode->childIds.empty()) {
                (void)m_mockHost->emitOps(
                    m_tabId,
                    {bridge::RenderOp::setText(valNode->childIds.front(), "Count: " + std::to_string(m_counter))});
            }
        }
        updateInspectorForRoute("/counter");
        return;
    }

    // /device-native preset switchers
    if (idAttr == "preset-desktop") { setTargetPreset("desktop"); return; }
    if (idAttr == "preset-editor") { setTargetPreset("editor"); return; }
    if (idAttr == "preset-overlay") { setTargetPreset("overlay"); return; }
    if (idAttr == "preset-hud") { setTargetPreset("hud"); return; }
    if (idAttr == "preset-dark") { setColorScheme("dark"); return; }
    if (idAttr == "preset-light") { setColorScheme("light"); return; }
    if (idAttr == "preset-scale1") { setScale(1.0); return; }
    if (idAttr == "preset-scale2") { setScale(2.0); return; }

    // /vss live attr() & @media toggles
    if (idAttr == "vss-toggle-accent") {
        m_vssAccentAlt = !m_vssAccentAlt;
        if (const auto* card = tab->store().findByAttrId("vss-attr-card")) {
            (void)m_mockHost->emitOps(
                m_tabId,
                {bridge::RenderOp::setAttribute(card->id, "data-accent", m_vssAccentAlt ? "#22c55e" : "#38bdf8")});
        }
        return;
    }
    if (idAttr == "vss-toggle-scheme") {
        const bool isDark = m_engine->preferences().colorScheme != bridge::ColorScheme::Light;
        setColorScheme(isDark ? "light" : "dark");
        return;
    }

    // /buttons feedback
    if (idAttr.rfind("btn-", 0) == 0 || idAttr.rfind("menu-", 0) == 0) {
        if (const auto* statusNode = tab->store().findByAttrId("btn-status");
            statusNode != nullptr && !statusNode->childIds.empty()) {
            (void)m_mockHost->emitOps(
                m_tabId,
                {bridge::RenderOp::setText(
                    statusNode->childIds.front(),
                    "Last activated control: #" + std::string(idAttr))});
        }
        return;
    }

    // /collections dynamic InsertSubtree row
    if (idAttr == "coll-add-row") {
        if (const auto* tbl = tab->store().findByAttrId("coll-table")) {
            bridge::NodeId baseId = 0;
            if (m_mockHost->allocateNodeIds(m_tabId, 7, baseId) == bridge::Status::Ok) {
                ++m_collectionCounter;
                bridge::SubtreeNode row;
                row.id = baseId;
                row.tagName = "TableRow";

                auto makeTextEl = [&](bridge::NodeId elId, bridge::NodeId txtId, std::string txt) {
                    bridge::SubtreeNode el;
                    el.id = elId;
                    el.tagName = "Text";
                    bridge::SubtreeNode t;
                    t.id = txtId;
                    t.kind = bridge::NodeKind::Text;
                    t.textValue = std::move(txt);
                    el.children.push_back(std::move(t));
                    return el;
                };
                row.children.push_back(makeTextEl(baseId + 1, baseId + 2, "DynamicItem_" + std::to_string(m_collectionCounter)));
                row.children.push_back(makeTextEl(baseId + 3, baseId + 4, "Selection"));
                row.children.push_back(makeTextEl(baseId + 5, baseId + 6, "row"));

                const std::optional<bridge::NodeId> prevSib = tbl->childIds.empty()
                    ? std::nullopt
                    : std::optional<bridge::NodeId>(tbl->childIds.back());
                (void)m_mockHost->emitOps(m_tabId, {bridge::RenderOp::insertSubtree(tbl->id, prevSib, std::move(row))});
            }
        }
        return;
    }

    // /animations reduced motion toggle
    if (idAttr == "anim-toggle-rm") {
        setReducedMotion(!m_engine->preferences().reducedMotion);
        return;
    }

    // /navigation stack, sheets, covers & dialogs
    if (idAttr == "nav-push-1") { navigateToRoute("/navigation/detail-1"); return; }
    if (idAttr == "nav-push-2") { navigateToRoute("/navigation/detail-2"); return; }
    if (idAttr == "nav-back") { tab->goBack(); return; }
    if (idAttr == "nav-forward") { tab->goForward(); return; }
    if (idAttr == "nav-pop-root") { tab->popToRoot(); return; }
    if (idAttr == "nav-sheet") {
        m_mockHost->emitNavigation(bridge::NavigationEvent{
            m_tabId,
            bridge::NavigationKind::Committed,
            fullUrlForPath("/navigation/sheet"),
            "Inspector Sheet",
            10,
            "sheet-1",
            bridge::PresentationHint::Sheet,
        });
        return;
    }
    if (idAttr == "nav-cover") {
        m_mockHost->emitNavigation(bridge::NavigationEvent{
            m_tabId,
            bridge::NavigationKind::Committed,
            fullUrlForPath("/navigation/cover"),
            "Full-Screen Cover",
            11,
            "cover-1",
            bridge::PresentationHint::FullScreenCover,
        });
        return;
    }
    if (idAttr == "dlg-alert") {
        m_mockHost->emitDialog(bridge::DialogRequest{501, m_tabId, bridge::DialogKind::Alert, "Hello from Fyre FIFO Alert dialog!", ""});
        return;
    }
    if (idAttr == "dlg-confirm") {
        m_mockHost->emitDialog(bridge::DialogRequest{502, m_tabId, bridge::DialogKind::Confirm, "Apply immediate-mode changes?", ""});
        return;
    }
    if (idAttr == "dlg-prompt") {
        m_mockHost->emitDialog(bridge::DialogRequest{503, m_tabId, bridge::DialogKind::Prompt, "Enter workspace title:", "Fyre Studio"});
        return;
    }

    // /lifecycle controls
    if (idAttr == "lc-launch") {
        tab->setLifecyclePresentationOverride(bridge::LifecyclePresentation::Overlay);
        m_mockHost->simulateConnectionState(m_tabId, bridge::ConnectionState::launch());
        return;
    }
    if (idAttr == "lc-connecting") {
        tab->setLifecyclePresentationOverride(bridge::LifecyclePresentation::Overlay);
        m_mockHost->simulateConnectionState(m_tabId, bridge::ConnectionState::connecting());
        return;
    }
    if (idAttr == "lc-disconnected") {
        tab->setLifecyclePresentationOverride(bridge::LifecyclePresentation::Overlay);
        m_mockHost->simulateConnectionState(m_tabId, bridge::ConnectionState::disconnected("Simulated network drop"));
        return;
    }
    if (idAttr == "lc-error") {
        tab->setLifecyclePresentationOverride(bridge::LifecyclePresentation::Replace);
        m_mockHost->simulateConnectionState(
            m_tabId,
            bridge::ConnectionState::error(bridge::NavigationFailure{m_tabId, "/offline-uncached", "503 Service Unavailable", 503, true}));
        return;
    }
    if (idAttr == "lc-connected") {
        tab->setLifecyclePresentationOverride(std::nullopt);
        m_mockHost->simulateConnectionState(m_tabId, bridge::ConnectionState::connected());
        return;
    }
    if (idAttr == "lc-toggle-offline") {
        const bool nextOffline = !m_mockHost->isSimulatedOffline();
        m_mockHost->setSimulatedOffline(nextOffline);
        m_engine->setNetworkReachability(bridge::ReachabilityState{!nextOffline, false, false, nextOffline ? "none" : "wifi"});
        return;
    }
    if (idAttr == "lc-failing-route") {
        tab->navigate(fullUrlForPath("/offline-uncached"));
        return;
    }

    // /benchmark 200-op burst
    if (idAttr == "bench-run") {
        (void)runBenchmark200OpBurst();
        return;
    }
}

BenchmarkTelemetry ShowcaseController::runBenchmark200OpBurst() {
    BenchmarkTelemetry tel;
    using Clock = std::chrono::steady_clock;

    // 1. Modifier cold-parse benchmark
    m_engine->styleParser().clearCache();
    const std::string sampleChain = ".padding(16).bgColor(#1e293b).cornerRadius(12).alpha(0.95)";
    {
        const auto t0 = Clock::now();
        for (int i = 0; i < 100; ++i) {
            m_engine->styleParser().clearCache();
            (void)m_engine->styleParser().parseChain(sampleChain, 1);
        }
        const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
        tel.modifierColdParseUs = static_cast<double>(dt) / (100.0 * 1000.0);
    }

    // 2. Modifier LRU hit benchmark
    (void)m_engine->styleParser().parseChain(sampleChain, 1);
    {
        const auto t0 = Clock::now();
        for (int i = 0; i < 1000; ++i) {
            (void)m_engine->styleParser().parseChain(sampleChain, 1);
        }
        const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
        tel.modifierLruHitUs = static_cast<double>(dt) / (1000.0 * 1000.0);
    }

    // 3. 200-op live RenderCommit burst on /benchmark
    if (m_currentRoute != "/benchmark") {
        navigateToRoute("/benchmark");
    }
    auto* tab = activeTab();
    std::vector<double> opTimesUs;
    opTimesUs.reserve(200);
    if (tab != nullptr) {
        std::vector<bridge::NodeId> targetTextIds;
        for (int i = 0; i < 5; ++i) {
            if (const auto* row = tab->store().findByAttrId("bench-row-" + std::to_string(i));
                row != nullptr && !row->childIds.empty()) {
                targetTextIds.push_back(row->childIds.front());
            }
        }
        const auto burstStart = Clock::now();
        for (int op = 0; op < 200; ++op) {
            const auto t0 = Clock::now();
            if (!targetTextIds.empty()) {
                const bridge::NodeId nid = targetTextIds[static_cast<size_t>(op) % targetTextIds.size()];
                (void)m_mockHost->emitOps(
                    m_tabId,
                    {bridge::RenderOp::setText(
                        nid,
                        "Row " + std::to_string(op % 5) + ": commit #" + std::to_string(op + 1))});
            }
            const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
            opTimesUs.push_back(static_cast<double>(dt) / 1000.0);
        }
        const auto totalNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - burstStart).count();
        tel.commitBurstTotalMs = static_cast<double>(totalNs) / 1'000'000.0;
        tel.opsApplied = static_cast<int>(opTimesUs.size());
        if (!opTimesUs.empty()) {
            std::sort(opTimesUs.begin(), opTimesUs.end());
            tel.commitBurstP50Us = opTimesUs[opTimesUs.size() / 2];
            tel.commitBurstP95Us = opTimesUs[(opTimesUs.size() * 95) / 100];
        }

        if (const auto* resNode = tab->store().findByAttrId("bench-result");
            resNode != nullptr && !resNode->childIds.empty()) {
            char summary[160];
            std::snprintf(
                summary,
                sizeof(summary),
                "200 ops in %.2f ms (p50=%.1f us, p95=%.1f us) | mod cold=%.2f us, LRU=%.2f us",
                tel.commitBurstTotalMs,
                tel.commitBurstP50Us,
                tel.commitBurstP95Us,
                tel.modifierColdParseUs,
                tel.modifierLruHitUs);
            (void)m_mockHost->emitOps(m_tabId, {bridge::RenderOp::setText(resNode->childIds.front(), summary)});
        }
    }

    // 4. 2,000-depth FYRE_WIRE_V1 round-trip benchmark
    {
        bridge::SubtreeNode deep;
        deep.id = 2001;
        deep.kind = bridge::NodeKind::Text;
        deep.textValue = "bench-leaf";
        for (uint64_t i = 2000; i >= 1; --i) {
            bridge::SubtreeNode p;
            p.id = i;
            p.tagName = "VStack";
            p.children.push_back(std::move(deep));
            deep = std::move(p);
        }
        const auto t0 = Clock::now();
        bridge::WireEncoder enc;
        (void)enc.writeSubtreeNode(deep);
        bridge::WireDecoder dec(enc.span());
        bridge::SubtreeNode out;
        (void)dec.readSubtreeNode(out);
        const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
        tel.wire2000DepthUs = static_cast<double>(dt) / 1000.0;
    }

    m_lastBenchmark = tel;
    return tel;
}

void ShowcaseController::renderShowcaseUi(float deltaSeconds) {
    if (!m_engine || ImGui::GetCurrentContext() == nullptr) {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);

    const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;

    if (ImGui::Begin("##FyreShowcaseRoot", nullptr, rootFlags)) {
        const float sidebarW = io.DisplaySize.x >= 900.0f ? 248.0f : 196.0f;

        // ---- Left Sidebar: Brand Mark + 16 Canonical Routes + Controls ----
        if (ImGui::BeginChild("##FyreSidebar", ImVec2(sidebarW, 0.0f), ImGuiChildFlags_Borders)) {
            if (m_brandImage && m_brandImage->valid()) {
                if (m_brandTextureId == ImTextureID_Invalid && m_textureUploader) {
                    m_brandTextureId = m_textureUploader(*m_brandImage);
                }
                if (m_brandTextureId != ImTextureID_Invalid) {
                    ImGui::Image(ImTextureRef(m_brandTextureId), ImVec2(28.0f, 28.0f));
                    ImGui::SameLine();
                }
            }
            ImGui::BeginGroup();
            ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.18f);
            ImGui::TextColored(ImVec4(0.98f, 0.45f, 0.09f, 1.0f), "Fyre Dear ImGui");
            ImGui::PopFont();
            ImGui::TextColored(ImVec4(0.58f, 0.65f, 0.76f, 1.0f), "text/dear-imgui+vml");
            ImGui::EndGroup();

            ImGui::Separator();

            const bool darkNow = m_engine->preferences().colorScheme != bridge::ColorScheme::Light;
            if (ImGui::SmallButton(darkNow ? "Light Theme" : "Dark Theme")) {
                setColorScheme(darkNow ? "light" : "dark");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(m_inspector.isVisible() ? "Hide Source" : "Inspector")) {
                m_inspector.toggle();
            }
#ifndef NDEBUG
            ImGui::SameLine();
            if (ImGui::SmallButton("DX")) {
                m_engine->diagnosticsOverlay().toggle();
            }
#endif
            ImGui::Separator();

            std::string lastCat;
            for (const auto& route : allShowcaseRoutes()) {
                if (route.category != lastCat) {
                    lastCat = route.category;
                    ImGui::Dummy(ImVec2(0.0f, 2.0f));
                    ImGui::TextColored(ImVec4(0.54f, 0.62f, 0.74f, 1.0f), "%s", lastCat.c_str());
                }
                char itemLabel[96];
                std::snprintf(itemLabel, sizeof(itemLabel), "%02d  %s", route.number, route.title.c_str());
                const bool selected = (m_currentRoute == route.path);
                if (ImGui::Selectable(itemLabel, selected)) {
                    navigateToRoute(route.path);
                }
            }
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // ---- Main VML Viewport + Optional 3-Tab Source Inspector ----
        const float availW = ImGui::GetContentRegionAvail().x;
        const float inspectorW = m_inspector.isVisible() ? std::clamp(availW * 0.40f, 320.0f, 520.0f) : 0.0f;
        const float canvasW = m_inspector.isVisible() ? std::max(260.0f, availW - inspectorW - 8.0f) : 0.0f;

        if (ImGui::BeginChild("##FyreVmlCanvas", ImVec2(canvasW, 0.0f), ImGuiChildFlags_Borders)) {
            if (const auto* info = findShowcaseRoute(m_currentRoute)) {
                ImGui::TextColored(ImVec4(0.98f, 0.52f, 0.18f, 1.0f), "%02d / %s", info->number, info->title.c_str());
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.74f, 1.0f), "(%s)", info->path.c_str());
                ImGui::Separator();
            }
            if (auto* tab = activeTab()) {
                tab->renderFrame(deltaSeconds);
            }
        }
        ImGui::EndChild();

        if (m_inspector.isVisible()) {
            ImGui::SameLine();
            if (ImGui::BeginChild("##FyreInspectorPane", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
                m_inspector.render(m_engine->clipboardCapability());
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();

#ifndef NDEBUG
    m_engine->diagnosticsOverlay().render(m_engine->diagnostics());
    if (const auto* tab = activeTab()) {
        m_engine->nodeHighlightOverlay().render(*tab);
    }
#endif
}

} // namespace fyre::showcase
