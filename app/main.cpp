#include "fyre/imgui/headless_rasterizer.hpp"
#include "fyre/showcase/showcase_controller.hpp"
#include "imgui.h"

#ifdef FYRE_HAS_SDL2_GL3
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include <SDL.h>
#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct CliOptions {
    std::string route = "/counter";
    std::string target = "desktop";
    std::string theme = "dark";
    int width = 1280;
    int height = 800;
    bool inspector = false;
    int headlessFrames = 0;
    std::string screenshotPath;
    bool showHelp = false;
};

void printUsage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " [options]\n"
              << "  --route /path          Launch directly onto a showcase route (e.g. /vss, /device-native)\n"
              << "  --inspector            Open the 3-tab Source Inspector (VML | dear-imgui.vss | tokens.vss)\n"
              << "  --target <preset>      desktop | editor | overlay | hud (default: desktop)\n"
              << "  --theme <scheme>       dark | light (default: dark)\n"
              << "  --width <px>           Logical viewport width (default: 1280)\n"
              << "  --height <px>          Logical viewport height (default: 800)\n"
              << "  --headless-frames <N>  Render N real Dear ImGui frames offscreen via software rasterizer\n"
              << "  --screenshot <file>    Render offscreen via software rasterizer and save PNG screenshot\n"
              << "  --help                 Show this help message\n";
}

bool parseCli(int argc, char** argv, CliOptions& out) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto nextVal = [&](std::string_view prefix) -> std::optional<std::string_view> {
            if (arg == prefix && i + 1 < argc) {
                return std::string_view(argv[++i]);
            }
            if (arg.rfind(prefix, 0) == 0 && arg.size() > prefix.size() && arg[prefix.size()] == '=') {
                return arg.substr(prefix.size() + 1);
            }
            return std::nullopt;
        };

        if (arg == "--help" || arg == "-h") {
            out.showHelp = true;
            return true;
        }
        if (arg == "--inspector") {
            out.inspector = true;
            continue;
        }
        if (auto v = nextVal("--route")) { out.route = std::string(*v); continue; }
        if (auto v = nextVal("--target")) { out.target = std::string(*v); continue; }
        if (auto v = nextVal("--theme")) { out.theme = std::string(*v); continue; }
        if (auto v = nextVal("--screenshot")) { out.screenshotPath = std::string(*v); continue; }
        if (auto v = nextVal("--width")) { out.width = std::max(320, std::atoi(std::string(*v).c_str())); continue; }
        if (auto v = nextVal("--height")) { out.height = std::max(240, std::atoi(std::string(*v).c_str())); continue; }
        if (auto v = nextVal("--headless-frames")) {
            out.headlessFrames = std::max(1, std::atoi(std::string(*v).c_str()));
            continue;
        }
        std::cerr << "Unknown option: " << arg << "\n";
        return false;
    }
    return true;
}

std::filesystem::path locateBrandIcon() {
#ifdef FYRE_BRAND_ICON_PATH
    std::error_code ec;
    if (std::filesystem::exists(FYRE_BRAND_ICON_PATH, ec)) {
        return FYRE_BRAND_ICON_PATH;
    }
#endif
    return {};
}

int runHeadless(const CliOptions& cli, fyre::showcase::ShowcaseController& controller) {
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#ifdef ImGuiConfigFlags_DockingEnable
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif

    fyre::imgui::HeadlessRasterizer rasterizer(cli.width, cli.height);
    rasterizer.attachToImGuiIO(io);
    fyre::showcase::ShowcaseController::applyFyreImGuiTheme(cli.theme != "light");

    controller.setTextureUploader([&](fyre::imgui::DecodedImage& img) {
        return rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
    });

    const int totalFrames = std::max(cli.headlessFrames, cli.screenshotPath.empty() ? 1 : 3);
    for (int f = 0; f < totalFrames; ++f) {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        controller.renderShowcaseUi(1.0f / 60.0f);
        ImGui::Render();
    }

    const ImU32 clearCol = (cli.theme == "light")
        ? IM_COL32(242, 245, 250, 255)
        : IM_COL32(15, 18, 26, 255);
    rasterizer.rasterize(ImGui::GetDrawData(), clearCol);

    int rc = 0;
    if (!cli.screenshotPath.empty()) {
        if (!rasterizer.writePng(cli.screenshotPath)) {
            std::cerr << "Failed to write screenshot PNG to " << cli.screenshotPath << "\n";
            rc = 1;
        } else {
            std::cout << "Captured headless ImGui screenshot (" << cli.width << "x" << cli.height
                      << ", route=" << cli.route << ") -> " << cli.screenshotPath << "\n";
        }
    } else {
        std::cout << "Rendered " << totalFrames << " headless ImGui frame(s) on route " << cli.route
                  << " (" << rasterizer.countNonBackgroundPixels(clearCol) << " active pixels).\n";
    }

    ImGui::DestroyContext(ctx);
    return rc;
}

#ifdef FYRE_HAS_SDL2_GL3
int runInteractiveWindow(const CliOptions& cli, fyre::showcase::ShowcaseController& controller) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

#if defined(__APPLE__)
    const char* glslVersion = "#version 150";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    const char* glslVersion = "#version 130";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window* window = SDL_CreateWindow(
        "Fyre Dear ImGui Showcase",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        cli.width,
        cli.height,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (window == nullptr) {
        std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }

    SDL_GLContext glContext = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, glContext);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#ifdef ImGuiConfigFlags_DockingEnable
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif

    fyre::showcase::ShowcaseController::applyFyreImGuiTheme(cli.theme != "light");

    ImGui_ImplSDL2_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init(glslVersion);

    std::vector<GLuint> ownedTextures;
    controller.setTextureUploader([&](fyre::imgui::DecodedImage& img) -> ImTextureID {
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgbaPixels.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        ownedTextures.push_back(tex);
        return static_cast<ImTextureID>(tex);
    });

    bool done = false;
    while (!done) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                done = true;
            }
            if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE
                && event.window.windowID == SDL_GetWindowID(window)) {
                done = true;
            }
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        controller.renderShowcaseUi(io.DeltaTime);

        ImGui::Render();
        glViewport(0, 0, static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x),
                   static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        const bool isLight = (controller.engine().preferences().colorScheme == fyre::bridge::ColorScheme::Light);
        glClearColor(isLight ? 0.95f : 0.06f, isLight ? 0.96f : 0.08f, isLight ? 0.98f : 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }

    if (!ownedTextures.empty()) {
        glDeleteTextures(static_cast<GLsizei>(ownedTextures.size()), ownedTextures.data());
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(glContext);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
#endif

} // namespace

int main(int argc, char** argv) {
    CliOptions cli;
    if (!parseCli(argc, argv, cli)) {
        printUsage(argv[0]);
        return 1;
    }
    if (cli.showHelp) {
        printUsage(argv[0]);
        return 0;
    }

    fyre::showcase::ShowcaseOptions opts;
    opts.initialRoute = cli.route;
    opts.initialTarget = cli.target;
    opts.initialTheme = cli.theme;
    opts.viewportWidth = cli.width;
    opts.viewportHeight = cli.height;
    opts.showInspector = cli.inspector;
    opts.brandIconPath = locateBrandIcon();

    fyre::showcase::ShowcaseController controller(opts);
    if (!controller.boot()) {
        std::cerr << "Failed to boot Fyre Dear ImGui showcase controller.\n";
        return 1;
    }

    const bool forceHeadless = (cli.headlessFrames > 0 || !cli.screenshotPath.empty()
                                || std::getenv("FYRE_HEADLESS") != nullptr);
    if (forceHeadless) {
        return runHeadless(cli, controller);
    }

#ifdef FYRE_HAS_SDL2_GL3
    return runInteractiveWindow(cli, controller);
#else
    return runHeadless(cli, controller);
#endif
}
