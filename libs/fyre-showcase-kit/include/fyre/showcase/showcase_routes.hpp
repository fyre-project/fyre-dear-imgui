#pragma once

#include "fyre/bridge/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace fyre::showcase {

struct ShowcaseRouteInfo {
    int number = 1;
    std::string path;
    std::string title;
    std::string category;
    std::string subtitle;
};

// Returns all 16 canonical showcase routes (SPEC.md §12.2).
[[nodiscard]] const std::vector<ShowcaseRouteInfo>& allShowcaseRoutes();
[[nodiscard]] const ShowcaseRouteInfo* findShowcaseRoute(std::string_view path);

// Canonical stylesheets & VML documents for all 16 routes (100% text/dear-imgui+vml & text/dear-imgui+vss).
[[nodiscard]] std::string sharedTokensVss();
[[nodiscard]] std::string dearImGuiDialectVss();
[[nodiscard]] std::string bundledLifecycleVml();

[[nodiscard]] std::string vmlForStaticRoute(std::string_view path);
[[nodiscard]] std::string vmlForCounterRoute(int count);
[[nodiscard]] std::string vmlForDeviceNativeRoute(
    std::string_view acceptHeader,
    const bridge::ClientProfile& profile);
[[nodiscard]] std::string vmlForNavigationSubRoute(std::string_view path);

} // namespace fyre::showcase
