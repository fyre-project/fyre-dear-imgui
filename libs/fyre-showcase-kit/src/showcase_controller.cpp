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

std::string routePathFromUrl(std::string_view url) {
    if (url.empty()) {
        return "/";
    }
    std::string_view rest = url;
    if (const size_t sep = rest.find("://"); sep != std::string_view::npos) {
        const size_t slash = rest.find('/', sep + 3);
        rest = (slash == std::string_view::npos) ? std::string_view("/") : rest.substr(slash);
    }
    const size_t q = rest.find_first_of("?#");
    if (q != std::string_view::npos) {
        rest = rest.substr(0, q);
    }
    if (rest.empty()) {
        return "/";
    }
    return std::string(rest);
}

std::string formatControlStateSummary(const bridge::ControlState& st) {
    switch (st.tag) {
    case bridge::ControlStateSchema::Checked:
        return st.checkedValue ? "ON (true)" : "OFF (false)";
    case bridge::ControlStateSchema::Numeric: {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.2f", st.numericValue);
        return std::string(buf);
    }
    case bridge::ControlStateSchema::Text: {
        if (st.textValue.size() > 48) {
            return "\"" + st.textValue.substr(0, 45) + "...\" (" + std::to_string(st.textValue.size()) + " chars)";
        }
        return "\"" + st.textValue + "\"";
    }
    case bridge::ControlStateSchema::Color:
        return st.textValue;
    case bridge::ControlStateSchema::Date:
        return st.textValue;
    case bridge::ControlStateSchema::Selection:
    case bridge::ControlStateSchema::MultiDate: {
        std::string out = "[";
        for (size_t i = 0; i < st.listValues.size(); ++i) {
            if (i > 0) out.append(", ");
            out.append(st.listValues[i]);
        }
        out.push_back(']');
        return out;
    }
    case bridge::ControlStateSchema::None:
        return "none";
    }
    return "updated";
}

} // namespace

ShowcaseController::ShowcaseController(ShowcaseOptions options)
    : m_options(std::move(options))
    , m_currentRoute(m_options.initialRoute.empty() ? "/counter" : m_options.initialRoute) {
    m_inspector.setVisible(m_options.showInspector);
}

ShowcaseController::~ShowcaseController() {
    shutdown();
}

void ShowcaseController::shutdown() {
    if (m_brandTextureId != ImTextureID_Invalid && m_textureDestroyer) {
        m_textureDestroyer(static_cast<uint64_t>(m_brandTextureId));
    }
    m_brandTextureId = ImTextureID_Invalid;
    m_brandImage.reset();
    if (m_mockHost) {
        m_mockHost->setInputHook({});
        m_mockHost->setDialogHook({});
    }
    if (m_engine) {
        m_engine->setNavigationObserver({});
        if (auto* tab = activeTab()) {
            tab->renderer().setTextureUploader({});
        }
        m_engine->imageLoader().clearCache();
        m_engine->imageLoader().flushPendingTextureDestroys();
        m_engine->imageLoader().setTextureDestroyer({});
        m_engine->shutdown();
    }
    m_textureUploader = {};
    m_textureDestroyer = {};
    m_tabId = bridge::kInvalidTabId;
}

void ShowcaseController::applyFyreImGuiTheme(bool darkMode) {
    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    ImGuiStyle& st = ImGui::GetStyle();
    const float preservedFontBase = st.FontSizeBase;
    if (darkMode) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }
    if (preservedFontBase > 0.0f) {
        st.FontSizeBase = preservedFontBase;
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
        c[ImGuiCol_WindowBg] = ImVec4(0.94f, 0.96f, 0.98f, 1.00f);
        c[ImGuiCol_ChildBg] = ImVec4(0.99f, 0.99f, 1.00f, 1.00f);
        c[ImGuiCol_PopupBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(0.76f, 0.81f, 0.88f, 1.00f);
        c[ImGuiCol_FrameBg] = ImVec4(0.92f, 0.94f, 0.97f, 1.00f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.86f, 0.90f, 0.95f, 1.00f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.81f, 0.86f, 0.93f, 1.00f);
        c[ImGuiCol_Button] = ImVec4(0.88f, 0.91f, 0.96f, 1.00f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.82f, 0.86f, 0.93f, 1.00f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.92f, 0.38f, 0.08f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.92f, 0.38f, 0.08f, 0.18f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.92f, 0.38f, 0.08f, 0.32f);
        c[ImGuiCol_HeaderActive] = ImVec4(0.92f, 0.38f, 0.08f, 0.48f);
        c[ImGuiCol_SliderGrab] = ImVec4(0.92f, 0.38f, 0.08f, 1.00f);
        c[ImGuiCol_SliderGrabActive] = ImVec4(0.82f, 0.30f, 0.04f, 1.00f);
        c[ImGuiCol_CheckMark] = ImVec4(0.92f, 0.38f, 0.08f, 1.00f);
        c[ImGuiCol_Tab] = ImVec4(0.88f, 0.91f, 0.95f, 1.00f);
        c[ImGuiCol_TabHovered] = ImVec4(0.92f, 0.38f, 0.08f, 0.45f);
        c[ImGuiCol_TabSelected] = ImVec4(0.92f, 0.38f, 0.08f, 0.85f);
        c[ImGuiCol_Text] = ImVec4(0.08f, 0.11f, 0.18f, 1.00f);
    }
}

void ShowcaseController::loadBrandLogoIfAvailable() {
    // Decode brand mark independently of FyreImageLoader LRU so memory-pressure eviction never frees it.
    if (!m_options.brandIconPath.empty()) {
        if (auto img = imgui::FyreImageLoader::decodePngFile(m_options.brandIconPath); img.has_value() && img->valid()) {
            m_brandImage = std::make_shared<imgui::DecodedImage>(std::move(*img));
            return;
        }
    }
    if (auto fallback = imgui::FyreImageLoader::generateProcedural("fyre://brand"); fallback.has_value()) {
        m_brandImage = std::make_shared<imgui::DecodedImage>(std::move(*fallback));
    }
}

void ShowcaseController::registerAllRoutesAndStylesheets() {
    (void)m_mockHost->registerStylesheet(
        "/styles/tokens.vss",
        bridge::kSharedVssMediaType,
        sharedTokensVss(),
        /*offlineCached=*/true);
    (void)m_mockHost->registerStylesheet(
        "/styles/dear-imgui.vss",
        imgui::kVssMediaType,
        dearImGuiDialectVss(),
        /*offlineCached=*/true);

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
    m_mockHost = std::make_shared<bridge::LocalVmlMockHost>(imgui::kDialectName);

    imgui::FyreEngineConfig cfg;
    cfg.initialProfile = imgui::makeDearImGuiDefaultProfile(
        m_options.initialTarget,
        m_options.initialTheme,
        m_options.viewportWidth,
        m_options.viewportHeight,
        m_options.scale);
    cfg.initialPreferences.colorScheme = (m_options.initialTheme == "light")
        ? bridge::ColorScheme::Light
        : bridge::ColorScheme::Dark;

    m_engine = std::make_unique<imgui::FyreEngine>(m_mockHost, cfg);

    if (m_textureDestroyer) {
        m_engine->imageLoader().setTextureDestroyer(m_textureDestroyer);
    }

    // Sync m_currentRoute & SourceInspector automatically on ALL navigations (<Link>, Back/Forward/PopToRoot!)
    m_engine->setNavigationObserver([this](const bridge::NavigationEvent& ev) {
        handleNavigationObserved(ev);
    });

    // Wire ShareLink & Dialog toast feedback
    if (auto shareCap = m_engine->shareCapability()) {
        shareCap->setAdapter([this](const imgui::SharePayload& payload) {
            std::string msg = "Shared: " + (payload.title.empty() ? payload.url : payload.title);
            if (!payload.url.empty() && payload.url != payload.title) {
                msg += " (" + payload.url + ")";
            }
            showToast(std::move(msg));
            return true;
        });
    }
    m_mockHost->setDialogHook([this](uint64_t, const bridge::DialogResponse& resp) {
        if (!resp.accepted) {
            showToast("Dialog cancelled");
        } else if (resp.text.has_value()) {
            showToast("Prompt submitted: \"" + *resp.text + "\"");
        } else {
            showToast("Dialog confirmed (OK)");
        }
    });

    // Register intentional throwing view used on /resiliency BEFORE engine.start()
    (void)m_engine->registerThrowingView("ShowcaseThrowingView", [](const imgui::FyreNode&, imgui::RenderContext&) {
        throw std::runtime_error("Intentional resiliency test exception (FYRE-VIEW-001)");
    });

    // Register Tier-3 bundled lifecycle templates
    (void)m_engine->lifecycleStore().registerBundledVml(bundledLifecycleVml());

    // Register all 16 showcase routes & VSS stylesheets
    registerAllRoutesAndStylesheets();

    // Wire interactive input hook so buttons & form controls mutate live DOM via crane-mock RenderCommits!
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
        tab->setCssEnv(bridge::CSSEnv{0.0, 0.0, 0.0, 0.0, 0.0});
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
    if (m_brandTextureId != ImTextureID_Invalid && m_textureDestroyer) {
        m_textureDestroyer(static_cast<uint64_t>(m_brandTextureId));
    }
    m_textureUploader = std::move(uploader);
    m_brandTextureId = ImTextureID_Invalid;
    if (auto* tab = activeTab()) {
        tab->renderer().setTextureUploader(m_textureUploader);
    }
}

void ShowcaseController::setTextureDestroyer(imgui::TextureDestroyFn destroyer) {
    if (!destroyer && m_brandTextureId != ImTextureID_Invalid && m_textureDestroyer) {
        m_textureDestroyer(static_cast<uint64_t>(m_brandTextureId));
        m_brandTextureId = ImTextureID_Invalid;
    }
    m_textureDestroyer = std::move(destroyer);
    if (m_engine) {
        m_engine->imageLoader().setTextureDestroyer(m_textureDestroyer);
    }
}

void ShowcaseController::showToast(std::string message, float durationSeconds) {
    m_toastMessage = std::move(message);
    m_toastTimer = std::max(0.1f, durationSeconds);
}

void ShowcaseController::handleNavigationObserved(const bridge::NavigationEvent& ev) {
    if (ev.tabId != m_tabId) {
        return;
    }
    if (ev.presentationHint == bridge::PresentationHint::Sheet
        || ev.presentationHint == bridge::PresentationHint::FullScreenCover) {
        return;
    }
    const std::string routePath = routePathFromUrl(ev.url);
    if (!routePath.empty()) {
        m_currentRoute = routePath;
        updateInspectorForRoute(m_currentRoute);
    }
}

void ShowcaseController::navigateToRoute(std::string_view path) {
    m_currentRoute = std::string(path);
    if (auto* tab = activeTab()) {
        tab->setLifecyclePresentationOverride(std::nullopt);
        tab->navigate(fullUrlForPath(path));
    }
    updateInspectorForRoute(m_currentRoute);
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
    const double clampedScale = std::max(1.0, scale);
    auto prof = m_engine->clientProfile();
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2g", clampedScale);
    prof.setParam("scale", buf);
    prof.setParam("dpi", std::to_string(static_cast<int>(std::lround(96.0 * clampedScale))));
    m_engine->setClientProfile(prof);
    if (m_currentRoute == "/device-native") {
        navigateToRoute("/device-native");
    }
}

void ShowcaseController::updateViewport(int width, int height, double scale, double refreshHz) {
    if (!m_engine) return;
    const int w = std::max(320, width);
    const int h = std::max(240, height);
    const double s = std::max(1.0, scale);
    const double hz = std::max(30.0, refreshHz);

    auto prof = m_engine->clientProfile();
    prof.setParam("width", std::to_string(w));
    prof.setParam("height", std::to_string(h));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2g", s);
    prof.setParam("scale", buf);
    prof.setParam("dpi", std::to_string(static_cast<int>(std::lround(96.0 * s))));
    m_engine->setClientProfile(prof);

    if (auto* tab = activeTab()) {
        tab->setViewport({static_cast<double>(w), static_cast<double>(h), s, hz});
        tab->setCssEnv(bridge::CSSEnv{0.0, 0.0, 0.0, 0.0, 0.0});
    }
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
    if (tab == nullptr || tabId != m_tabId) {
        return;
    }

    // Live EditControl telemetry on /forms (and any route with #forms-live-summary)
    if (ev.tag == bridge::InputEventTag::EditControl) {
        const auto* node = tab->store().findNode(ev.nodeId);
        const std::string ctrlId = (node != nullptr && node->attribute("id").has_value())
            ? ("#" + std::string(*node->attribute("id")))
            : ("node#" + std::to_string(ev.nodeId));
        if (const auto* summaryNode = tab->store().findByAttrId("forms-live-summary");
            summaryNode != nullptr && !summaryNode->childIds.empty()) {
            const std::string msg = "Live EditControl: " + ctrlId + " = " + formatControlStateSummary(ev.controlState);
            (void)m_mockHost->emitOps(m_tabId, {bridge::RenderOp::setText(summaryNode->childIds.front(), msg)});
        }
        return;
    }

    if (ev.tag != bridge::InputEventTag::Activate) {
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

    // /collections dynamic InsertSubtree & RemoveNode rows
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
    if (idAttr == "coll-remove-row") {
        if (const auto* tbl = tab->store().findByAttrId("coll-table")) {
            for (auto it = tbl->childIds.rbegin(); it != tbl->childIds.rend(); ++it) {
                if (const auto* child = tab->store().findNode(*it); child != nullptr && child->tagName == "TableRow") {
                    (void)m_mockHost->emitOps(m_tabId, {bridge::RenderOp::removeNode(child->id)});
                    break;
                }
            }
        }
        return;
    }

    // /animations reduced motion toggle + badge update
    if (idAttr == "anim-toggle-rm") {
        const bool nextRm = !m_engine->preferences().reducedMotion;
        setReducedMotion(nextRm);
        if (const auto* badge = tab->store().findByAttrId("anim-rm-badge")) {
            (void)m_mockHost->emitOps(
                m_tabId,
                {
                    bridge::RenderOp::setAttribute(badge->id, "text", nextRm ? "Reduced Motion: ON" : "Reduced Motion: OFF"),
                    bridge::RenderOp::setAttribute(badge->id, "variant", nextRm ? "warning" : "info"),
                });
        }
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
        if (const auto* badge = tab->store().findByAttrId("lc-net-badge")) {
            (void)m_mockHost->emitOps(
                m_tabId,
                {
                    bridge::RenderOp::setAttribute(badge->id, "text", nextOffline ? "Network: Offline" : "Network: Online"),
                    bridge::RenderOp::setAttribute(badge->id, "variant", nextOffline ? "danger" : "success"),
                });
        }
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

    // 1. Modifier cold-parse benchmark (100 distinct style chains so clearCache() isn't inside timed loop!)
    m_engine->styleParser().clearCache();
    std::vector<std::string> coldChains;
    coldChains.reserve(100);
    for (int i = 0; i < 100; ++i) {
        coldChains.push_back(
            ".padding(" + std::to_string(4 + (i % 24)) + ").bgColor(#1e293b).cornerRadius("
            + std::to_string(4 + (i % 16)) + ").alpha(0.95)");
    }
    {
        const auto t0 = Clock::now();
        for (int i = 0; i < 100; ++i) {
            (void)m_engine->styleParser().parseChain(coldChains[static_cast<size_t>(i)], static_cast<uint64_t>(i + 1));
        }
        const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
        tel.modifierColdParseUs = static_cast<double>(dt) / (100.0 * 1000.0);
    }

    // 2. Modifier LRU hit benchmark
    const std::string& hotChain = coldChains.front();
    (void)m_engine->styleParser().parseChain(hotChain, 1);
    {
        const auto t0 = Clock::now();
        for (int i = 0; i < 1000; ++i) {
            (void)m_engine->styleParser().parseChain(hotChain, 1);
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
        if (!targetTextIds.empty()) {
            std::vector<std::string> payloads;
            payloads.reserve(200);
            for (int op = 0; op < 200; ++op) {
                payloads.push_back("Row " + std::to_string(op % 5) + ": commit #" + std::to_string(op + 1));
            }
            const auto burstStart = Clock::now();
            for (int op = 0; op < 200; ++op) {
                const bridge::NodeId nid = targetTextIds[static_cast<size_t>(op) % targetTextIds.size()];
                const auto t0 = Clock::now();
                if (m_mockHost->emitOps(m_tabId, {bridge::RenderOp::setText(nid, payloads[static_cast<size_t>(op)])})
                    == bridge::Status::Ok) {
                    ++tel.opsApplied;
                }
                const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
                opTimesUs.push_back(static_cast<double>(dt) / 1000.0);
            }
            const auto totalNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - burstStart).count();
            tel.commitBurstTotalMs = static_cast<double>(totalNs) / 1'000'000.0;
            if (!opTimesUs.empty()) {
                std::sort(opTimesUs.begin(), opTimesUs.end());
                tel.commitBurstP50Us = opTimesUs[opTimesUs.size() / 2];
                tel.commitBurstP95Us = opTimesUs[(opTimesUs.size() * 95) / 100];
            }
        }

        if (const auto* resNode = tab->store().findByAttrId("bench-result");
            resNode != nullptr && !resNode->childIds.empty()) {
            char summary[160];
            std::snprintf(
                summary,
                sizeof(summary),
                "%d ops in %.2f ms (p50=%.1f us, p95=%.1f us) | mod cold=%.2f us, LRU=%.2f us",
                tel.opsApplied,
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

    if (m_toastTimer > 0.0f) {
        m_toastTimer = std::max(0.0f, m_toastTimer - std::max(0.0f, deltaSeconds));
    }

    const ImGuiIO& io = ImGui::GetIO();
    const bool darkNow = m_engine->preferences().colorScheme != bridge::ColorScheme::Light;
    const auto uiFonts = m_engine->fontRegistry().uiFonts();

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);

    const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;

    if (ImGui::Begin("##FyreShowcaseRoot", nullptr, rootFlags)) {
        const float maxSidebarW = std::max(180.0f, io.DisplaySize.x * 0.42f);
        const float minSidebarW = std::min(160.0f, maxSidebarW);
        const float initSidebarW = std::clamp(m_sidebarWidth, minSidebarW, maxSidebarW);

        // ---- Left Sidebar (Draggable ResizeX Splitter): Brand Mark + 16 Canonical Routes + Controls ----
        ImGui::SetNextWindowSizeConstraints(ImVec2(minSidebarW, -1.0f), ImVec2(maxSidebarW, FLT_MAX));
        if (ImGui::BeginChild("##FyreSidebar", ImVec2(initSidebarW, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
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
            ImGui::PushFont(uiFonts.bold, ImGui::GetStyle().FontSizeBase * 1.12f);
            ImGui::TextColored(
                darkNow ? ImVec4(0.98f, 0.45f, 0.09f, 1.0f) : ImVec4(0.84f, 0.32f, 0.04f, 1.0f),
                "Fyre Dear ImGui");
            ImGui::PopFont();
            ImGui::TextColored(
                darkNow ? ImVec4(0.58f, 0.65f, 0.76f, 1.0f) : ImVec4(0.36f, 0.43f, 0.54f, 1.0f),
                "text/dear-imgui+vml");
            ImGui::EndGroup();

            ImGui::Separator();

            const auto sidebarBtnFits = [&](const char* lbl) {
                const float btnW = ImGui::CalcTextSize(lbl).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                const float maxX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                return ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxX;
            };
            const char* themeLbl = darkNow ? "Light" : "Dark";
            if (ImGui::SmallButton(themeLbl)) {
                setColorScheme(darkNow ? "light" : "dark");
            }
            const char* inspLbl = m_inspector.isVisible() ? "Hide Source" : "Inspector";
            if (sidebarBtnFits(inspLbl)) ImGui::SameLine();
            if (ImGui::SmallButton(inspLbl)) {
                m_inspector.toggle();
            }
#ifndef NDEBUG
            if (sidebarBtnFits("DX")) ImGui::SameLine();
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
                    ImGui::TextColored(
                        darkNow ? ImVec4(0.54f, 0.62f, 0.74f, 1.0f) : ImVec4(0.38f, 0.45f, 0.56f, 1.0f),
                        "%s",
                        lastCat.c_str());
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
        m_sidebarWidth = ImGui::GetItemRectSize().x;

        ImGui::SameLine();

        // ---- Main VML Viewport + Optional 3-Tab Source Inspector (Draggable Splitter + Narrow-Window Stack) ----
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const bool showInsp = m_inspector.isVisible();
        const bool stackVertically = showInsp && (avail.x < 560.0f);

        auto renderCanvasContents = [&]() {
            if (const auto* info = findShowcaseRoute(m_currentRoute)) {
                ImGui::PushFont(uiFonts.bold, ImGui::GetStyle().FontSizeBase);
                ImGui::TextColored(
                    darkNow ? ImVec4(0.98f, 0.52f, 0.18f, 1.0f) : ImVec4(0.84f, 0.32f, 0.04f, 1.0f),
                    "%02d / %s",
                    info->number,
                    info->title.c_str());
                ImGui::PopFont();
                ImGui::SameLine();
                ImGui::TextColored(
                    darkNow ? ImVec4(0.55f, 0.62f, 0.74f, 1.0f) : ImVec4(0.38f, 0.45f, 0.56f, 1.0f),
                    "(%s)",
                    info->path.c_str());
                ImGui::Separator();
            } else {
                ImGui::TextColored(
                    darkNow ? ImVec4(0.98f, 0.52f, 0.18f, 1.0f) : ImVec4(0.84f, 0.32f, 0.04f, 1.0f),
                    "%s",
                    m_currentRoute.c_str());
                ImGui::Separator();
            }
            if (auto* tab = activeTab()) {
                tab->renderFrame(deltaSeconds);
            }
        };

        if (!showInsp) {
            if (ImGui::BeginChild("##FyreVmlCanvas", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
                renderCanvasContents();
            }
            ImGui::EndChild();
        } else if (stackVertically) {
            ImGui::BeginGroup();
            const float topH = std::max(140.0f, avail.y * 0.56f);
            if (ImGui::BeginChild("##FyreVmlCanvasStack", ImVec2(avail.x, topH), ImGuiChildFlags_Borders)) {
                renderCanvasContents();
            }
            ImGui::EndChild();
            if (ImGui::BeginChild("##FyreInspectorPaneStack", ImVec2(avail.x, 0.0f), ImGuiChildFlags_Borders)) {
                m_inspector.render(m_engine->clipboardCapability(), uiFonts.monospace, darkNow);
            }
            ImGui::EndChild();
            ImGui::EndGroup();
        } else {
            const float defaultCanvasW = std::max(260.0f, avail.x - std::clamp(avail.x * 0.40f, 300.0f, 500.0f) - 8.0f);
            const float minCanvasW = 240.0f;
            const float maxCanvasW = std::max(minCanvasW + 20.0f, avail.x - 240.0f);
            const float initCanvasW = (m_canvasSplitWidth > 0.0f)
                ? std::clamp(m_canvasSplitWidth, minCanvasW, maxCanvasW)
                : std::clamp(defaultCanvasW, minCanvasW, maxCanvasW);

            ImGui::SetNextWindowSizeConstraints(ImVec2(minCanvasW, -1.0f), ImVec2(maxCanvasW, FLT_MAX));
            if (ImGui::BeginChild("##FyreVmlCanvasSplit", ImVec2(initCanvasW, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
                renderCanvasContents();
            }
            ImGui::EndChild();
            m_canvasSplitWidth = ImGui::GetItemRectSize().x;

            ImGui::SameLine();
            if (ImGui::BeginChild("##FyreInspectorPane", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
                m_inspector.render(m_engine->clipboardCapability(), uiFonts.monospace, darkNow);
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();

    // Crisp transient toast overlay (ShareLink / Dialog confirmation feedback)
    if (m_toastTimer > 0.0f && !m_toastMessage.empty()) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 24.0f), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.92f);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.98f, 0.45f, 0.09f, 0.90f));
        const ImGuiWindowFlags toastFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##FyreToastBanner", nullptr, toastFlags)) {
            ImGui::TextColored(
                darkNow ? ImVec4(0.98f, 0.65f, 0.25f, 1.0f) : ImVec4(0.84f, 0.32f, 0.04f, 1.0f),
                "%s",
                m_toastMessage.c_str());
        }
        ImGui::End();
        ImGui::PopStyleColor();
    }

#ifndef NDEBUG
    m_engine->diagnosticsOverlay().render(m_engine->diagnostics());
    if (const auto* tab = activeTab()) {
        m_engine->nodeHighlightOverlay().render(*tab);
    }
#endif
}

} // namespace fyre::showcase
