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
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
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

#ifdef FYRE_HAS_SDL2_GL3
std::filesystem::path locateAppIcon() {
#ifdef FYRE_APP_ICON_PATH
    std::error_code ec;
    if (std::filesystem::exists(FYRE_APP_ICON_PATH, ec)) {
        return FYRE_APP_ICON_PATH;
    }
#endif
    return locateBrandIcon();
}
#endif

int runHeadless(const CliOptions& cli, fyre::showcase::ShowcaseController& controller) {
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#ifdef ImGuiConfigFlags_DockingEnable
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif

    fyre::imgui::HeadlessRasterizer rasterizer(cli.width, cli.height);
    rasterizer.attachToImGuiIO(io);

    // Load crisp TTF fonts (Roboto-Medium + Bold/Italic + Cousine-Regular) BEFORE NewFrame()
    (void)controller.engine().fontRegistry().loadDefaultUiFonts(16.0f);
    fyre::showcase::ShowcaseController::applyFyreImGuiTheme(cli.theme != "light");

    controller.setTextureUploader([&](fyre::imgui::DecodedImage& img) {
        return rasterizer.registerRgbaTexture(img.width, img.height, img.rgbaPixels);
    });
    controller.setTextureDestroyer([&](uint64_t texId) {
        rasterizer.destroyTexture(static_cast<ImTextureID>(texId));
    });

    const int totalFrames = std::max(cli.headlessFrames, cli.screenshotPath.empty() ? 1 : 3);
    for (int f = 0; f < totalFrames; ++f) {
        (void)controller.engine().flushPendingFonts();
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

    // Tear down all texture callbacks and shutdown engine BEFORE stack-local `rasterizer` dies!
    controller.engine().imageLoader().clearCache();
    controller.engine().imageLoader().flushPendingTextureDestroys();
    controller.setTextureUploader({});
    controller.setTextureDestroyer({});
    controller.engine().fontRegistry().resetUiFonts();
    controller.shutdown();
    ImGui::DestroyContext(ctx);
    return rc;
}

#ifdef FYRE_HAS_SDL2_GL3
int runInteractiveWindow(const CliOptions& cli, fyre::showcase::ShowcaseController& controller) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

    const char* glslVersion = "#version 150";
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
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
    SDL_SetWindowMinimumSize(window, 480, 360);

    // Apply Fyre app icon (fyre-appicon-256.png)
    if (const auto iconPath = locateAppIcon(); !iconPath.empty()) {
        if (auto iconImg = fyre::imgui::FyreImageLoader::decodePngFile(iconPath); iconImg.has_value() && iconImg->valid()) {
            SDL_Surface* iconSurface = SDL_CreateRGBSurfaceWithFormatFrom(
                iconImg->rgbaPixels.data(),
                iconImg->width,
                iconImg->height,
                32,
                iconImg->width * 4,
                SDL_PIXELFORMAT_RGBA32);
            if (iconSurface != nullptr) {
                SDL_SetWindowIcon(window, iconSurface);
                SDL_FreeSurface(iconSurface);
            }
        }
    }

    SDL_GLContext glContext = SDL_GL_CreateContext(window);
    if (glContext == nullptr) {
        std::cerr << "SDL_GL_CreateContext failed: " << SDL_GetError() << "\n";
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, glContext);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#ifdef ImGuiConfigFlags_DockingEnable
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif

    // Load crisp TTF fonts BEFORE first NewFrame() (ImGui v1.93.1 auto-scales rasterizer density for Retina DisplayFramebufferScale!)
    (void)controller.engine().fontRegistry().loadDefaultUiFonts(16.0f);
    fyre::showcase::ShowcaseController::applyFyreImGuiTheme(cli.theme != "light");

    ImGui_ImplSDL2_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init(glslVersion);

    // Sync initial logical viewport + HiDPI Retina drawable scale + refresh rate into ClientProfile & GeometrySnapshot
    auto syncWindowMetrics = [&]() {
        int winW = cli.width;
        int winH = cli.height;
        int drawW = cli.width;
        int drawH = cli.height;
        SDL_GetWindowSize(window, &winW, &winH);
        SDL_GL_GetDrawableSize(window, &drawW, &drawH);
        const double scale = (winW > 0) ? std::max(1.0, static_cast<double>(drawW) / static_cast<double>(winW)) : 1.0;
        double refreshHz = 60.0;
        SDL_DisplayMode mode{};
        const int displayIdx = SDL_GetWindowDisplayIndex(window);
        if (displayIdx >= 0 && SDL_GetCurrentDisplayMode(displayIdx, &mode) == 0 && mode.refresh_rate > 0) {
            refreshHz = static_cast<double>(mode.refresh_rate);
        }
        controller.updateViewport(winW, winH, scale, refreshHz);
    };
    syncWindowMetrics();

    // Thread-safe GL texture lifetime tracking + eviction deletion queue
    std::mutex texMutex;
    std::unordered_set<GLuint> liveTextures;
    std::vector<GLuint> pendingDeleteTextures;

    auto flushPendingGlDeletes = [&]() {
        std::vector<GLuint> toDelete;
        {
            std::lock_guard lock(texMutex);
            if (pendingDeleteTextures.empty()) {
                return;
            }
            toDelete.swap(pendingDeleteTextures);
            for (GLuint t : toDelete) {
                liveTextures.erase(t);
            }
        }
        if (!toDelete.empty()) {
            glDeleteTextures(static_cast<GLsizei>(toDelete.size()), toDelete.data());
        }
    };

    controller.setTextureUploader([&](fyre::imgui::DecodedImage& img) -> ImTextureID {
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // Reset unpack state cleanly (ImGui/OpenGL3 backends may leave GL_UNPACK_ROW_LENGTH non-zero!)
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgbaPixels.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        {
            std::lock_guard lock(texMutex);
            liveTextures.insert(tex);
        }
        return static_cast<ImTextureID>(tex);
    });

    controller.setTextureDestroyer([&](uint64_t texId) {
        if (texId == 0) {
            return;
        }
        std::lock_guard lock(texMutex);
        pendingDeleteTextures.push_back(static_cast<GLuint>(texId));
    });

    const Uint32 mainWindowId = SDL_GetWindowID(window);
    bool done = false;
    bool isMinimized = false;

    while (!done) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                done = true;
            } else if (event.type == SDL_WINDOWEVENT && event.window.windowID == mainWindowId) {
                switch (event.window.event) {
                case SDL_WINDOWEVENT_CLOSE:
                    done = true;
                    break;
                case SDL_WINDOWEVENT_SIZE_CHANGED:
                case SDL_WINDOWEVENT_RESIZED:
                case SDL_WINDOWEVENT_DISPLAY_CHANGED:
                    syncWindowMetrics();
                    break;
                case SDL_WINDOWEVENT_MINIMIZED:
                    isMinimized = true;
                    if (auto* tab = controller.activeTab()) {
                        tab->setVisibility(false);
                    }
                    break;
                case SDL_WINDOWEVENT_RESTORED:
                case SDL_WINDOWEVENT_SHOWN:
                    isMinimized = false;
                    if (auto* tab = controller.activeTab()) {
                        tab->setVisibility(true);
                    }
                    syncWindowMetrics();
                    break;
                default:
                    break;
                }
            } else if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
#if defined(__APPLE__)
                const bool primaryMod = (event.key.keysym.mod & KMOD_GUI) != 0;
#else
                const bool primaryMod = (event.key.keysym.mod & KMOD_CTRL) != 0;
#endif
                if (primaryMod) {
                    const SDL_Keycode sym = event.key.keysym.sym;
                    if (sym == SDLK_w) {
                        done = true;
                    } else if (sym == SDLK_r) {
                        if (auto* tab = controller.activeTab()) {
                            tab->reload();
                        }
                    } else if (sym == SDLK_LEFTBRACKET) {
                        if (auto* tab = controller.activeTab()) {
                            tab->goBack();
                        }
                    } else if (sym == SDLK_RIGHTBRACKET) {
                        if (auto* tab = controller.activeTab()) {
                            tab->goForward();
                        }
                    } else if (sym == SDLK_i) {
                        controller.inspector().toggle();
                    }
                }
            }
        }

        if (isMinimized) {
            SDL_Delay(50);
            continue;
        }

        // Flush queued SFNT fonts & evicted GL textures cleanly BEFORE ImGui::NewFrame()!
        (void)controller.engine().flushPendingFonts();
        controller.engine().imageLoader().flushPendingTextureDestroys();
        flushPendingGlDeletes();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        controller.renderShowcaseUi(io.DeltaTime);

        ImGui::Render();
        glViewport(0, 0, static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x),
                   static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        const bool isLight = (controller.engine().preferences().colorScheme == fyre::bridge::ColorScheme::Light);
        glClearColor(isLight ? 0.94f : 0.06f, isLight ? 0.96f : 0.08f, isLight ? 0.98f : 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }

    // Quiesce callbacks and destroy GPU textures strictly BEFORE stack locals (`texMutex`, `liveTextures`, etc.) die!
    controller.engine().imageLoader().clearCache();
    controller.engine().imageLoader().flushPendingTextureDestroys();
    controller.setTextureUploader({});
    controller.setTextureDestroyer({});
    flushPendingGlDeletes();
    {
        std::vector<GLuint> remaining;
        {
            std::lock_guard lock(texMutex);
            remaining.assign(liveTextures.begin(), liveTextures.end());
            liveTextures.clear();
        }
        if (!remaining.empty()) {
            glDeleteTextures(static_cast<GLsizei>(remaining.size()), remaining.data());
        }
    }
    controller.engine().fontRegistry().resetUiFonts();
    controller.shutdown();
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
