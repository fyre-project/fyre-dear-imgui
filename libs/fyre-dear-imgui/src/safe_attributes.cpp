#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace fyre::imgui {

namespace {

[[nodiscard]] bool hasDotAuthority(std::string_view url) noexcept {
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        return false;
    }
    const std::string_view rest = url.substr(schemeEnd + 3u);
    const size_t authEnd = rest.find_first_of("/?#");
    const std::string_view authority =
        (authEnd == std::string_view::npos) ? rest : rest.substr(0, authEnd);
    return authority == "." || authority == "..";
}

} // namespace

std::string_view SafeAttributes::trimAscii(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string SafeAttributes::toLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool SafeAttributes::equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<char>(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

double SafeAttributes::parseFiniteDouble(
    std::string_view raw,
    double fallback,
    FyreDiagnostics* diag,
    std::string_view nodeSummary,
    std::string_view attrName) {
    const std::string_view trimmed = trimAscii(raw);
    if (trimmed.empty()) {
        return fallback;
    }

    // Fast stack buffer for typical numeric strings to avoid heap allocations on hot paths.
    char stackBuf[64]{};
    std::string heapBuf;
    const char* cstr = nullptr;
    size_t len = trimmed.size();
    if (len < sizeof(stackBuf)) {
        for (size_t i = 0; i < len; ++i) {
            char c = trimmed[i];
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            stackBuf[i] = c;
        }
        stackBuf[len] = '\0';
        cstr = stackBuf;
    } else {
        heapBuf = toLowerAscii(trimmed);
        cstr = heapBuf.c_str();
    }

    const std::string_view lower(cstr, len);
    if (lower.starts_with("0x") || lower.starts_with("-0x") || lower.starts_with("+0x")
        || lower.find("nan") != std::string_view::npos || lower.find("inf") != std::string_view::npos) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Non-finite or invalid numeric attribute '" + std::string(attrName) + "'='" + std::string(trimmed) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return fallback;
    }

    char* endPtr = nullptr;
    const double val = std::strtod(cstr, &endPtr);
    if (endPtr != cstr + len || !std::isfinite(val)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Invalid numeric attribute '" + std::string(attrName) + "'='" + std::string(trimmed) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return fallback;
    }
    return val;
}

double SafeAttributes::parseNonNegativeExtent(
    std::string_view raw,
    double fallback,
    FyreDiagnostics* diag,
    std::string_view nodeSummary,
    std::string_view attrName) {
    const double val = parseFiniteDouble(raw, fallback, diag, nodeSummary, attrName);
    if (!std::isfinite(val) || val < 0.0) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Negative extent for attribute '" + std::string(attrName) + "' clamped to fallback",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return std::max(0.0, fallback);
    }
    return val;
}

ClosedRange SafeAttributes::parseClosedRange(
    const AttributeMap& attrs,
    double defaultMin,
    double defaultMax,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    double minVal = defaultMin;
    double maxVal = defaultMax;

    if (const auto it = attrs.find(std::string_view("in")); it != attrs.end()) {
        const std::string_view sv = trimAscii(it->second);
        size_t sep = sv.find("...");
        size_t sepLen = 3;
        if (sep == std::string_view::npos) {
            sep = sv.find("..");
            sepLen = 2;
        }
        if (sep != std::string_view::npos) {
            minVal = parseFiniteDouble(sv.substr(0, sep), defaultMin, diag, nodeSummary, "in.min");
            maxVal = parseFiniteDouble(sv.substr(sep + sepLen), defaultMax, diag, nodeSummary, "in.max");
        } else if (!sv.empty() && diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Malformed range syntax in attribute 'in'='" + std::string(sv) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
    }

    if (const auto it = attrs.find(std::string_view("min")); it != attrs.end()) {
        minVal = parseFiniteDouble(it->second, minVal, diag, nodeSummary, "min");
    }
    if (const auto it = attrs.find(std::string_view("max")); it != attrs.end()) {
        maxVal = parseFiniteDouble(it->second, maxVal, diag, nodeSummary, "max");
    }

    if (minVal > maxVal) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Inverted numeric range (min > max); normalized safely",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        std::swap(minVal, maxVal);
    }
    return ClosedRange{minVal, maxVal};
}

std::optional<std::string> SafeAttributes::sanitizeUrl(
    std::string_view raw,
    bridge::UrlContext context,
    FyreDiagnostics* diag,
    std::string_view nodeSummary,
    std::string_view attrName) {
    if (raw.empty()) {
        return std::nullopt;
    }

    auto sanitized = bridge::sanitizeUrl(raw, context);
    if (!sanitized.has_value() || hasDotAuthority(*sanitized)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Rejected unsafe or disallowed URL in attribute '" + std::string(attrName) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return std::nullopt;
    }
    return sanitized;
}

std::optional<std::string> SafeAttributes::sanitizeUrl(
    std::string_view raw,
    bool allowDataScheme,
    FyreDiagnostics* diag,
    std::string_view nodeSummary,
    std::string_view attrName) {
    if (allowDataScheme) {
        return sanitizeUrl(raw, bridge::UrlContext::Image, diag, nodeSummary, attrName);
    }
    // For navigation/link contexts, allow http/https/fyre/relative via Navigation or mailto/tel via Link.
    if (auto nav = bridge::sanitizeUrl(raw, bridge::UrlContext::Navigation);
        nav.has_value() && !hasDotAuthority(*nav)) {
        return nav;
    }
    if (auto link = bridge::sanitizeUrl(raw, bridge::UrlContext::Link);
        link.has_value() && !hasDotAuthority(*link)) {
        return link;
    }
    if (diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Attribute,
            diag_code::kAttrInvalid,
            "Rejected unsafe or disallowed URL in attribute '" + std::string(attrName) + "'",
            nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
    }
    return std::nullopt;
}

bool SafeAttributes::parsePresenceBool(const AttributeMap& attrs, std::string_view attrName) {
    const auto it = attrs.find(attrName);
    if (it == attrs.end()) {
        return false;
    }
    const std::string_view val = trimAscii(it->second);
    if (equalsIgnoreCaseAscii(val, "false") || val == "0") {
        return false;
    }
    return val.empty()
        || equalsIgnoreCaseAscii(val, "true")
        || val == "1"
        || equalsIgnoreCaseAscii(val, attrName);
}

bool SafeAttributes::parseExplicitBool(const AttributeMap& attrs, std::string_view attrName, bool fallback) {
    const auto it = attrs.find(attrName);
    if (it == attrs.end()) {
        return fallback;
    }
    const std::string_view val = trimAscii(it->second);
    if (equalsIgnoreCaseAscii(val, "true")) {
        return true;
    }
    if (equalsIgnoreCaseAscii(val, "false")) {
        return false;
    }
    return fallback;
}

AriaMetadata SafeAttributes::parseAria(
    const AttributeMap& attrs,
    std::string_view defaultRole,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    AriaMetadata aria;
    aria.role = std::string(defaultRole);

    if (const auto it = attrs.find(std::string_view("role")); it != attrs.end()) {
        const std::string r = toLowerAscii(trimAscii(it->second));
        if (!r.empty()) {
            aria.role = r;
        }
    }
    if (const auto it = attrs.find(std::string_view("aria-label")); it != attrs.end()) {
        aria.label = it->second;
    }
    if (const auto it = attrs.find(std::string_view("aria-hint")); it != attrs.end()) {
        aria.hint = it->second;
    } else if (const auto dit = attrs.find(std::string_view("aria-description")); dit != attrs.end()) {
        aria.hint = dit->second;
    }
    aria.hidden = parseExplicitBool(attrs, "aria-hidden", false);

    if (const auto it = attrs.find(std::string_view("aria-level")); it != attrs.end()) {
        const double lvl = parseFiniteDouble(it->second, 0.0, diag, nodeSummary, "aria-level");
        if (lvl >= 1.0 && lvl <= 6.0) {
            aria.level = static_cast<int>(std::lround(lvl));
        }
    }
    if (const auto it = attrs.find(std::string_view("aria-checked")); it != attrs.end()) {
        const std::string c = toLowerAscii(trimAscii(it->second));
        if (c == "true" || c == "false" || c == "mixed") {
            aria.checked = c;
        }
    }
    if (attrs.contains(std::string_view("aria-selected"))) {
        aria.selected = parseExplicitBool(attrs, "aria-selected", false);
    }
    if (attrs.contains(std::string_view("aria-expanded"))) {
        aria.expanded = parseExplicitBool(attrs, "aria-expanded", false);
    }
    if (attrs.contains(std::string_view("aria-disabled"))) {
        aria.disabled = parseExplicitBool(attrs, "aria-disabled", false);
    }
    if (const auto it = attrs.find(std::string_view("aria-valuenow")); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuenow");
        if (std::isfinite(v)) {
            aria.valueNow = v;
        }
    }
    if (const auto it = attrs.find(std::string_view("aria-valuemin")); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuemin");
        if (std::isfinite(v)) {
            aria.valueMin = v;
        }
    }
    if (const auto it = attrs.find(std::string_view("aria-valuemax")); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuemax");
        if (std::isfinite(v)) {
            aria.valueMax = v;
        }
    }
    if (const auto it = attrs.find(std::string_view("aria-valuetext")); it != attrs.end()) {
        aria.valueText = it->second;
    }
    if (const auto it = attrs.find(std::string_view("aria-live")); it != attrs.end()) {
        const std::string l = toLowerAscii(trimAscii(it->second));
        if (l == "off" || l == "polite" || l == "assertive") {
            aria.live = l;
        }
    } else if (aria.role == "alert") {
        aria.live = "assertive";
    } else if (aria.role == "status") {
        aria.live = "polite";
    }

    return aria;
}

} // namespace fyre::imgui
