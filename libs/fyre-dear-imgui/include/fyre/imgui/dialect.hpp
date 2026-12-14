#pragma once

#include "fyre/bridge/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace fyre::imgui {

// Canonical 100%-normalized dialect constants (SPEC.md §2.1)
inline constexpr std::string_view kDialectName = "dear-imgui";
inline constexpr std::string_view kVmlMediaType = "text/dear-imgui+vml";
inline constexpr std::string_view kLegacyVmlMediaType = "application/dear-imgui+vml";
inline constexpr std::string_view kVssMediaType = "text/dear-imgui+vss";
inline constexpr std::string_view kSharedVssMediaType = bridge::kSharedVssMediaType;
inline constexpr std::string_view kVmlDoctype = "dear-imgui+vml";

[[nodiscard]] inline std::string formatScaleParam(double scale) {
    const double clamped = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
    const double rounded = std::round(clamped);
    if (std::abs(clamped - rounded) < 1e-6) {
        return std::to_string(static_cast<int>(rounded));
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2g", clamped);
    return std::string(buf);
}

[[nodiscard]] inline std::string resolveConcreteColorScheme(std::string_view raw) {
    if (raw == "light" || raw == "Light") {
        return "light";
    }
    return "dark";
}

[[nodiscard]] inline bridge::ClientProfile makeDearImGuiDefaultProfile(
    std::string target =
#if defined(__APPLE__)
        "macos",
#elif defined(_WIN32)
        "windows",
#else
        "linux",
#endif
    std::string colorScheme = "dark",
    int width = 1280,
    int height = 800,
    double scale = 1.0) {
    bridge::ClientProfile p;
    p.dialect = std::string(kDialectName);
    p.mediaType = std::string(kVmlMediaType);
    const int dpi = static_cast<int>(
        std::lround(96.0 * ((std::isfinite(scale) && scale > 0.0) ? scale : 1.0)));
    p.params = {
        {"target", std::move(target)},
        {"input", "pointer"},
        {"scale", formatScaleParam(scale)},
        {"width", std::to_string(std::max(0, width))},
        {"height", std::to_string(std::max(0, height))},
        {"color-scheme", resolveConcreteColorScheme(colorScheme)},
        {"contrast", "standard"},
        {"reduced-motion", "false"},
        {"locale", "en-US"},
        {"dir", "ltr"},
#if defined(__APPLE__)
        {"os", "15.0"},
#elif defined(_WIN32)
        {"os", "11.0"},
#else
        {"os", "6.12"},
#endif
        {"docking", "true"},
        {"dpi", std::to_string(dpi)},
    };
    return p;
}

} // namespace fyre::imgui
