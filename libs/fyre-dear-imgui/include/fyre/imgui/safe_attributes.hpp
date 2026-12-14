#pragma once

#include "fyre/bridge/node_store.hpp"
#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace fyre::imgui {

// Transparent zero-allocation std::string_view lookup map shared with fyre::bridge::NodeStore.
using AttributeMap = bridge::AttributeMap;

struct ClosedRange {
    double min = 0.0;
    double max = 1.0;
};

// All 13 WAI-ARIA attributes + aria-live (SPEC.md §10.4)
struct AriaMetadata {
    std::string role;
    std::string label;
    std::string hint;
    bool hidden = false;
    std::optional<int> level; // 1..6
    std::string checked;      // "", "true", "false", "mixed"
    std::optional<bool> selected;
    std::optional<bool> expanded;
    std::optional<bool> disabled;
    std::optional<double> valueNow;
    std::optional<double> valueMin;
    std::optional<double> valueMax;
    std::string valueText;
    std::string live;         // "off", "polite", "assertive"
};

class SafeAttributes {
public:
    static double parseFiniteDouble(
        std::string_view raw,
        double fallback,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {},
        std::string_view attrName = {});

    static double parseNonNegativeExtent(
        std::string_view raw,
        double fallback,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {},
        std::string_view attrName = {});

    static ClosedRange parseClosedRange(
        const AttributeMap& attrs,
        double defaultMin,
        double defaultMax,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Canonical per-context URL sanitizer backed by fyre::bridge::sanitizeUrl (SPEC.md §5.3).
    static std::optional<std::string> sanitizeUrl(
        std::string_view raw,
        bridge::UrlContext context,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {},
        std::string_view attrName = "href");

    // Convenience overload mapping allowDataScheme -> Image else Navigation.
    static std::optional<std::string> sanitizeUrl(
        std::string_view raw,
        bool allowDataScheme = false,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {},
        std::string_view attrName = "href");

    // VML 2.1 §3.4 boolean semantics (zero-allocation transparent map lookups).
    static bool parsePresenceBool(const AttributeMap& attrs, std::string_view attrName);
    static bool parseExplicitBool(const AttributeMap& attrs, std::string_view attrName, bool fallback);

    // Parses all 13 WAI-ARIA attributes + aria-live from element attributes.
    static AriaMetadata parseAria(
        const AttributeMap& attrs,
        std::string_view defaultRole = {},
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    static std::string_view trimAscii(std::string_view sv) noexcept;
    static std::string toLowerAscii(std::string_view sv);
    static bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept;
};

} // namespace fyre::imgui
