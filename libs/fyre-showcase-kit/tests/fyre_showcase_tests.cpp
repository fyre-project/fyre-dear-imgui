#include "fyre/imgui/headless_rasterizer.hpp"
#include "fyre/showcase/showcase_controller.hpp"

#include <iostream>
#include <string>
#include <vector>

using namespace fyre;
using namespace fyre::imgui;
using namespace fyre::showcase;

namespace {

int g_failures = 0;

#define FYRE_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";           \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

void test16RouteZeroDiagnosticSweep() {
    ShowcaseOptions opts;
    opts.initialRoute = "/counter";
    opts.showInspector = true;
    ShowcaseController controller(opts);
    FYRE_CHECK(controller.boot());

    controller.engine().diagnostics().setMirrorToStderr(false);
    controller.engine().diagnostics().setMinimumSeverity(DiagnosticSeverity::Warning);

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetIO().ConfigInputTrickleEventQueue = false;
    HeadlessRasterizer rasterizer(1280, 800);
    rasterizer.attachToImGuiIO(ImGui::GetIO());
    (void)controller.engine().fontRegistry().loadDefaultUiFonts(16.0f);
    ShowcaseController::applyFyreImGuiTheme(true);
    controller.setTextureUploader([&](DecodedImage& img) {
        return rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
    });
    controller.setTextureDestroyer([&](uint64_t texId) {
        rasterizer.destroyTexture(static_cast<ImTextureID>(texId));
    });

    const auto& routes = allShowcaseRoutes();
    FYRE_CHECK(routes.size() == 16);

    for (const auto& route : routes) {
        controller.engine().diagnostics().clearHistory();
        controller.engine().diagnostics().resetDeduplication();

        controller.navigateToRoute(route.path);
        auto* tab = controller.activeTab();
        FYRE_CHECK(tab != nullptr);
        FYRE_CHECK(tab->store().hasRenderedBody());
        FYRE_CHECK(tab->store().nodeCount() > 0);

        // Render 2 real Dear ImGui frames headless & rasterize pixels
        for (int f = 0; f < 2; ++f) {
            ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            controller.renderShowcaseUi(1.0f / 60.0f);
            ImGui::Render();
        }
        rasterizer.rasterize(ImGui::GetDrawData());
        FYRE_CHECK(rasterizer.countNonBackgroundPixels() > 1000);

        const auto diags = controller.engine().diagnostics().recentEvents();
        if (route.path == "/resiliency") {
            // /resiliency intentionally triggers FYRE-TAG/MOD/ATTR/VIEW diagnostics with 0 crashes!
            FYRE_CHECK(diags.size() >= 4);
        } else {
            if (!diags.empty()) {
                for (const auto& d : diags) {
                    std::cerr << "Unexpected diagnostic on " << route.path << ": [" << d.code << "] " << d.message << "\n";
                }
            }
            FYRE_CHECK(diags.empty());
        }
    }

    // Verify /device-native live RFC 9110 Accept negotiation across desktop, editor, overlay, hud
    controller.navigateToRoute("/device-native");
    for (const char* preset : {"desktop", "editor", "overlay", "hud"}) {
        controller.setTargetPreset(preset);
        const std::string hdr = controller.mockHost().queryLastAcceptHeader(controller.activeTab()->tabId());
        FYRE_CHECK(hdr.find(std::string("target=") + preset) != std::string::npos);
        FYRE_CHECK(hdr.find("text/dear-imgui+vml") != std::string::npos);
    }

    // Verify 3-tab Source Inspector + Copy button (fyre.clipboard)
    controller.navigateToRoute("/vss");
    controller.inspector().setActiveTab(SourceInspector::Tab::DialectVss);
    FYRE_CHECK(controller.inspector().currentTabSource().find("@import url(\"/styles/tokens.vss\")") != std::string::npos);
    controller.inspector().setActiveTab(SourceInspector::Tab::TokensVss);
    FYRE_CHECK(controller.inspector().currentTabSource().find("--fyre-accent") != std::string::npos);
    controller.engine().clipboardCapability()->writeString(controller.inspector().currentTabSource());
    FYRE_CHECK(controller.engine().clipboardCapability()->readString().find("--fyre-accent") != std::string::npos);

    // Verify interactive counter diff via REAL ImGuiIO mouse click on "+ 1" button!
    auto stepShowcaseFrame = [&]() {
        (void)controller.engine().flushPendingFonts();
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        controller.renderShowcaseUi(1.0f / 60.0f);
        ImGui::Render();
    };
    auto clickAt = [&](float x, float y) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        stepShowcaseFrame();
        io.AddMouseButtonEvent(0, true);
        stepShowcaseFrame();
        io.AddMouseButtonEvent(0, false);
        stepShowcaseFrame();
    };

    controller.navigateToRoute("/counter");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* incBtn = controller.activeTab()->store().findByAttrId("counter-inc");
    FYRE_CHECK(incBtn != nullptr);
    const auto incBox = controller.activeTab()->geometry()->layoutBox(incBtn->id);
    FYRE_CHECK(incBox.has_value() && incBox->width > 10.0);
    clickAt(static_cast<float>(incBox->x + incBox->width * 0.5), static_cast<float>(incBox->y + incBox->height * 0.5));
    FYRE_CHECK(controller.counterValue() == 1);
    const auto* counterValNode = controller.activeTab()->store().findByAttrId("counter-value");
    FYRE_CHECK(counterValNode != nullptr && controller.activeTab()->store().collectText(counterValNode->id) == "Count: 1");

    // Verify <Link href="/vss"> click syncs ShowcaseController::currentRoute() AND SourceInspector!
    controller.navigateToRoute("/buttons");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* linkVss = controller.activeTab()->store().findByAttrId("btn-link-vss");
    FYRE_CHECK(linkVss != nullptr);
    const auto linkBox = controller.activeTab()->geometry()->layoutBox(linkVss->id);
    FYRE_CHECK(linkBox.has_value());
    clickAt(static_cast<float>(linkBox->x + linkBox->width * 0.5), static_cast<float>(linkBox->y + linkBox->height * 0.5));
    stepShowcaseFrame();
    FYRE_CHECK(controller.currentRoute() == "/vss");
    controller.inspector().setActiveTab(SourceInspector::Tab::Vml);
    FYRE_CHECK(controller.inspector().currentTabSource().find("VSS 1.1 Cascade") != std::string::npos);

    // Verify /forms live EditControl summary updates on typing into InputText & MultiDatePicker!
    controller.navigateToRoute("/forms");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* formName = controller.activeTab()->store().findByAttrId("form-name");
    FYRE_CHECK(formName != nullptr);
    const auto fnBox = controller.activeTab()->geometry()->layoutBox(formName->id);
    FYRE_CHECK(fnBox.has_value());
    clickAt(static_cast<float>(fnBox->x + 30.0), static_cast<float>(fnBox->y + fnBox->height * 0.5));
    ImGui::GetIO().AddInputCharactersUTF8("-ok");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* liveSummary = controller.activeTab()->store().findByAttrId("forms-live-summary");
    FYRE_CHECK(liveSummary != nullptr);
    FYRE_CHECK(controller.activeTab()->store().collectText(liveSummary->id).find("#form-name") != std::string::npos);

    // Verify /collections add + remove row and TabBar switch!
    controller.navigateToRoute("/collections");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* tbl = controller.activeTab()->store().findByAttrId("coll-table");
    FYRE_CHECK(tbl != nullptr);
    const size_t initialChildren = tbl->childIds.size();
    const auto* addBtn = controller.activeTab()->store().findByAttrId("coll-add-row");
    const auto* remBtn = controller.activeTab()->store().findByAttrId("coll-remove-row");
    FYRE_CHECK(addBtn != nullptr && remBtn != nullptr);
    const auto addBox = controller.activeTab()->geometry()->layoutBox(addBtn->id);
    FYRE_CHECK(addBox.has_value());
    clickAt(static_cast<float>(addBox->x + addBox->width * 0.5), static_cast<float>(addBox->y + addBox->height * 0.5));
    FYRE_CHECK(controller.activeTab()->store().findByAttrId("coll-table")->childIds.size() == initialChildren + 1);
    const auto remBox = controller.activeTab()->geometry()->layoutBox(remBtn->id);
    FYRE_CHECK(remBox.has_value());
    clickAt(static_cast<float>(remBox->x + remBox->width * 0.5), static_cast<float>(remBox->y + remBox->height * 0.5));
    FYRE_CHECK(controller.activeTab()->store().findByAttrId("coll-table")->childIds.size() == initialChildren);

    // Switch /collections TabBar to ScrollView tab via real ImGuiIO mouse click
    const auto* scrollTab = controller.activeTab()->store().findByAttrId("coll-tab-scroll");
    const auto* collTabs = controller.activeTab()->store().findByAttrId("coll-tabs");
    FYRE_CHECK(scrollTab != nullptr && collTabs != nullptr);
    const auto stBox = controller.activeTab()->geometry()->layoutBox(scrollTab->id);
    FYRE_CHECK(stBox.has_value());
    clickAt(static_cast<float>(stBox->x + stBox->width * 0.5), static_cast<float>(stBox->y + stBox->height * 0.5));
    FYRE_CHECK(collTabs->controlState.tag == bridge::ControlStateSchema::Selection);
    FYRE_CHECK(!collTabs->controlState.listValues.empty() && collTabs->controlState.listValues.front() == "scroll");

    // Verify /navigation Sheet dismiss never hijacks goBack() to previous route!
    controller.navigateToRoute("/navigation");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* sheetBtn = controller.activeTab()->store().findByAttrId("nav-sheet");
    FYRE_CHECK(sheetBtn != nullptr);
    const auto shBox = controller.activeTab()->geometry()->layoutBox(sheetBtn->id);
    FYRE_CHECK(shBox.has_value());
    clickAt(static_cast<float>(shBox->x + shBox->width * 0.5), static_cast<float>(shBox->y + shBox->height * 0.5));
    FYRE_CHECK(controller.activeTab()->navigation().activeSheet().has_value());
    controller.activeTab()->dismissSheet();
    stepShowcaseFrame();
    FYRE_CHECK(!controller.activeTab()->navigation().activeSheet().has_value());
    FYRE_CHECK(controller.currentRoute() == "/navigation");

    // Verify /animations Reduced Motion badge updates live on click
    controller.navigateToRoute("/animations");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* rmBtn = controller.activeTab()->store().findByAttrId("anim-toggle-rm");
    FYRE_CHECK(rmBtn != nullptr);
    const auto rmBox = controller.activeTab()->geometry()->layoutBox(rmBtn->id);
    FYRE_CHECK(rmBox.has_value());
    clickAt(static_cast<float>(rmBox->x + rmBox->width * 0.5), static_cast<float>(rmBox->y + rmBox->height * 0.5));
    const auto* rmBadge = controller.activeTab()->store().findByAttrId("anim-rm-badge");
    FYRE_CHECK(rmBadge != nullptr && rmBadge->attribute("text") == std::optional<std::string_view>("Reduced Motion: ON"));

    // Verify /lifecycle online/offline badge updates live on click
    controller.navigateToRoute("/lifecycle");
    stepShowcaseFrame();
    stepShowcaseFrame();
    const auto* offBtn = controller.activeTab()->store().findByAttrId("lc-toggle-offline");
    FYRE_CHECK(offBtn != nullptr);
    const auto offBox = controller.activeTab()->geometry()->layoutBox(offBtn->id);
    FYRE_CHECK(offBox.has_value());
    clickAt(static_cast<float>(offBox->x + offBox->width * 0.5), static_cast<float>(offBox->y + offBox->height * 0.5));
    const auto* netBadge = controller.activeTab()->store().findByAttrId("lc-net-badge");
    FYRE_CHECK(netBadge != nullptr && netBadge->attribute("text") == std::optional<std::string_view>("Network: Offline"));

    controller.engine().imageLoader().clearCache();
    controller.engine().imageLoader().flushPendingTextureDestroys();
    controller.setTextureUploader({});
    controller.setTextureDestroyer({});
    controller.engine().fontRegistry().resetUiFonts();
    controller.shutdown();
    ImGui::DestroyContext(ctx);
}

void testBenchmark200OpBurst() {
    ShowcaseOptions opts;
    opts.initialRoute = "/benchmark";
    ShowcaseController controller(opts);
    FYRE_CHECK(controller.boot());
    controller.engine().diagnostics().setMirrorToStderr(false);

    const auto tel = controller.runBenchmark200OpBurst();
    FYRE_CHECK(tel.opsApplied == 200);
    FYRE_CHECK(tel.commitBurstTotalMs > 0.0);
    FYRE_CHECK(tel.wire2000DepthUs > 0.0);

    std::cout << "BENCHMARK TELEMETRY:\n"
              << "  modifier_cold_parse_us : " << tel.modifierColdParseUs << " us\n"
              << "  modifier_lru_hit_us    : " << tel.modifierLruHitUs << " us\n"
              << "  commit_200op_total_ms  : " << tel.commitBurstTotalMs << " ms\n"
              << "  commit_200op_p50_us    : " << tel.commitBurstP50Us << " us\n"
              << "  commit_200op_p95_us    : " << tel.commitBurstP95Us << " us\n"
              << "  wire_2000_depth_us     : " << tel.wire2000DepthUs << " us\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "testBenchmark200OpBurst") {
        testBenchmark200OpBurst();
    } else {
        test16RouteZeroDiagnosticSweep();
        testBenchmark200OpBurst();
    }

    if (g_failures > 0) {
        std::cerr << "fyre_showcase_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_showcase_tests PASSED (16-route zero-diagnostic sweep + 200-op benchmark).\n";
    return 0;
}
