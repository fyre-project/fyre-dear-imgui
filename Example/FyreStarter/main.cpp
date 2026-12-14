#include "fyre/imgui/fyre_dear_imgui.hpp"

#include <iostream>
#include <memory>
#include <string>

int main(int argc, char** argv) {
    std::string screenshotPath;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--screenshot") {
            screenshotPath = argv[++i];
        }
    }

    // 1. Create Layer-1 crane-mock v0.3.0 host & Layer-2 FyreEngine (ZERO Layer-3 privacy linkage!)
    auto host = std::make_shared<fyre::bridge::LocalVmlMockHost>(fyre::imgui::kDialectName);
    fyre::imgui::FyreEngine engine(host);

    // 2. Register a custom PascalCase element & custom modifier BEFORE engine.start()
    engine.registerView("StatusPill", [](const fyre::imgui::FyreNode& node, fyre::imgui::RenderContext& ctx) {
        const std::string text = ctx.collectText(node);
        ImGui::TextColored(ImVec4(0.98f, 0.45f, 0.09f, 1.0f), "[%s]", text.c_str());
    });
    engine.registerModifier("accentFrame", [](
                                               const fyre::imgui::ModifierCall&,
                                               const fyre::imgui::AttributeMap&,
                                               fyre::imgui::ResolvedImGuiStyle& st) {
        st.cornerRadius = 10.0f;
        st.borderColor = fyre::imgui::RgbaColor{0.98f, 0.45f, 0.09f, 1.0f};
        return true;
    });

    // 3. Register a VML 2.1 + VSS 1.1 starter route
    const std::string starterVml =
        "<!doctype dear-imgui+vml>\n"
        "<vml>\n"
        "  <head><title>Fyre Dear ImGui Starter</title></head>\n"
        "  <body>\n"
        "    <VStack spacing=\"10\">\n"
        "      <Card title=\"FyreStarter (Layer 2 Only)\" style=\".accentFrame()\">\n"
        "        <Heading level=\"1\">Hello Fyre + Dear ImGui!</Heading>\n"
        "        <StatusPill>Boot-time DialectManifest active</StatusPill>\n"
        "        <Text>Clean C++20 immediate-mode runtime with zero privacy module linkage.</Text>\n"
        "      </Card>\n"
        "    </VStack>\n"
        "  </body>\n"
        "</vml>\n";
    (void)host->registerRoute("/", starterVml, true);

    // 4. Boot engine (freezes registry, publishes DialectManifest + @supports probe) & open tab
    if (engine.start() != fyre::bridge::Status::Ok) {
        std::cerr << "Failed to start FyreEngine\n";
        return 1;
    }

    fyre::bridge::TabId tabId = 0;
    if (engine.createTab("https://starter.fyre.dev/", tabId) != fyre::bridge::Status::Ok) {
        std::cerr << "Failed to create initial tab\n";
        return 1;
    }

    // 5. Render a real Dear ImGui frame headlessly via HeadlessRasterizer
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGui::GetIO().IniFilename = nullptr;
    fyre::imgui::HeadlessRasterizer rasterizer(800, 480);
    rasterizer.attachToImGuiIO(ImGui::GetIO());
    (void)engine.fontRegistry().loadDefaultUiFonts(16.0f);
    engine.imageLoader().setTextureDestroyer([&](uint64_t texId) {
        rasterizer.destroyTexture(static_cast<ImTextureID>(texId));
    });
    ImGui::StyleColorsDark();

    for (int frame = 0; frame < 2; ++frame) {
        (void)engine.flushPendingFonts();
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        if (ImGui::Begin("FyreStarter", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) {
            if (auto* tab = engine.tabSession(tabId)) {
                tab->renderFrame(1.0f / 60.0f);
            }
        }
        ImGui::End();
        ImGui::Render();
    }
    rasterizer.rasterize(ImGui::GetDrawData());

    if (!screenshotPath.empty()) {
        (void)rasterizer.writePng(screenshotPath);
    }

    const auto manifest = host->queryDialectManifest();
    std::cout << "FyreStarter rendered cleanly: dialect=" << (manifest ? manifest->dialect : "unknown")
              << ", elements=" << (manifest ? manifest->elements.size() : 0)
              << ", pixels=" << rasterizer.countNonBackgroundPixels() << "\n";

    // Clear all callbacks & shutdown engine BEFORE stack-local `rasterizer` goes out of scope!
    engine.imageLoader().clearCache();
    engine.imageLoader().flushPendingTextureDestroys();
    engine.imageLoader().setTextureDestroyer({});
    engine.fontRegistry().resetUiFonts();
    engine.shutdown();
    ImGui::DestroyContext(ctx);
    return 0;
}
