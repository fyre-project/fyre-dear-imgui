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
    HeadlessRasterizer rasterizer(1280, 800);
    rasterizer.attachToImGuiIO(ImGui::GetIO());
    ShowcaseController::applyFyreImGuiTheme(true);
    controller.setTextureUploader([&](DecodedImage& img) {
        return rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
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

    // Verify interactive counter diff via InputEvent.Activate
    controller.navigateToRoute("/counter");
    const auto* incBtn = controller.activeTab()->store().findByAttrId("counter-inc");
    FYRE_CHECK(incBtn != nullptr);
    FYRE_CHECK(controller.activeTab()->dispatchActivate(incBtn->id));
    FYRE_CHECK(controller.counterValue() == 1);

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
