#include "fyre/showcase/showcase_routes.hpp"

namespace fyre::showcase {

const std::vector<ShowcaseRouteInfo>& allShowcaseRoutes() {
    static const std::vector<ShowcaseRouteInfo> kRoutes = {
        {1, "/counter", "Counter & Overview", "Core", "Live incremental RenderOp diffs & architecture summary"},
        {2, "/device-native", "Device-Native (Accept)", "Core", "Dynamic RFC 9110 Accept negotiation across desktop, editor, overlay & HUD"},
        {3, "/vss", "View Style Sheets (VSS 1.1)", "Styling", "External text/dear-imgui+vss + @import tokens.vss + @layer/@media/@supports/var()/attr()/reset;"},
        {4, "/typography", "Typography & Fonts", "Content", "Heading hierarchy, weights, badges, Markdown & FyreFontRegistry"},
        {5, "/buttons", "Buttons, Menus & Actions", "Controls", "Button variants, links, menus, disabled & hover states"},
        {6, "/forms", "Forms & Controls", "Controls", "Unidirectional inputs, toggles, sliders, steppers, combos, color & date pickers"},
        {7, "/indicators", "Indicators & Feedback", "Controls", "Progress bars, gauges, spinners, badges & ARIA live status/alert regions"},
        {8, "/layout", "Layout & Grids", "Layout", "VStack, HStack, ZStack, Grid, Cards, CollapsingHeader & TreeNode"},
        {9, "/collections", "Lists, Tables & Collections", "Layout", "TabBar, multi-column Table, ScrollView & dynamic row insert/remove"},
        {10, "/graphics", "Graphics, Shapes & Charts", "Visuals", "ImDrawList vector Canvas, shapes, PlotLines, PlotHistogram & Sparkline"},
        {11, "/animations", "Motion & Animations", "Visuals", "AnimatedBox, PhaseAnimator, KeyframeAnimator & reduced-motion sync"},
        {12, "/media", "Images & Symbols", "Visuals", "Bundled Fyre mark & AsyncImage phase.empty / phase.success / phase.failure"},
        {13, "/navigation", "Navigation, Sheets & Dialogs", "Flows", "History stack push/pop, sheet vs fullScreenCover & FIFO Alert/Confirm/Prompt"},
        {14, "/lifecycle", "Lifecycle & Offline", "Flows", "4-tier <head> templates, overlay vs replace, action=retry|reload|back & context=..."},
        {15, "/resiliency", "Resiliency & Diagnostics", "Quality", "Intentional FYRE-TAG/MOD/ATTR/VIEW fault isolation & WAI-ARIA checks"},
        {16, "/benchmark", "Benchmark & Diff Stress", "Quality", "200-op live RenderCommit burst & microsecond telemetry"},
    };
    return kRoutes;
}

const ShowcaseRouteInfo* findShowcaseRoute(std::string_view path) {
    for (const auto& r : allShowcaseRoutes()) {
        if (r.path == path) {
            return &r;
        }
    }
    return nullptr;
}

} // namespace fyre::showcase
