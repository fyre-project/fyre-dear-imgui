#include "fyre/imgui/safe_attributes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace fyre::imgui {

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

    // Reject hex floats (0x / 0X), NaN, Inf explicitly
    const std::string lower = toLowerAscii(trimmed);
    if (lower.rfind("0x", 0) == 0 || lower.rfind("-0x", 0) == 0 || lower.rfind("+0x", 0) == 0
        || lower.find("nan") != std::string::npos || lower.find("inf") != std::string::npos) {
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
    const double val = std::strtod(lower.c_str(), &endPtr);
    if (endPtr != lower.c_str() + lower.size() || !std::isfinite(val)) {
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

    if (const auto it = attrs.find("in"); it != attrs.end()) {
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

    if (const auto it = attrs.find("min"); it != attrs.end()) {
        minVal = parseFiniteDouble(it->second, minVal, diag, nodeSummary, "min");
    }
    if (const auto it = attrs.find("max"); it != attrs.end()) {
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
    bool allowDataScheme,
    FyreDiagnostics* diag,
    std::string_view nodeSummary,
    std::string_view attrName) {
    const std::string_view trimmed = trimAscii(raw);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    // Reject control bytes, null bytes, backslashes, %00, %5c, and dot-segment path traversal
    for (unsigned char c : trimmed) {
        if (c < 0x20u || c == 0x7Fu || c == '\\') {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Attribute,
                    diag_code::kAttrInvalid,
                    "Unsafe control character or backslash in URL attribute '" + std::string(attrName) + "'",
                    nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
            }
            return std::nullopt;
        }
    }

    const std::string lower = toLowerAscii(trimmed);
    if (lower.find("%00") != std::string::npos || lower.find("%5c") != std::string::npos
        || lower.find("/../") != std::string::npos || lower.find("/./") != std::string::npos
        || lower.rfind("../", 0) == 0 || lower.ends_with("/..") || lower == "..") {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Path traversal or encoded null/backslash rejected in URL attribute '" + std::string(attrName) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return std::nullopt;
    }

    // Allow relative paths starting with '/' or '#'
    if (trimmed.front() == '/' || trimmed.front() == '#') {
        if (trimmed.size() >= 2 && trimmed[0] == '/' && trimmed[1] == '/') {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Attribute,
                    diag_code::kAttrInvalid,
                    "Protocol-relative URL rejected in attribute '" + std::string(attrName) + "'",
                    nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
            }
            return std::nullopt;
        }
        return std::string(trimmed);
    }

    const size_t colon = lower.find(':');
    if (colon == std::string::npos) {
        return std::string(trimmed); // relative path
    }

    const std::string scheme = lower.substr(0, colon);
    const bool allowed = (scheme == "http" || scheme == "https" || scheme == "fyre"
                          || (allowDataScheme && scheme == "data"));
    if (!allowed) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                diag_code::kAttrInvalid,
                "Forbidden URL scheme '" + scheme + ":' in attribute '" + std::string(attrName) + "'",
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
        return std::nullopt;
    }
    return std::string(trimmed);
}

bool SafeAttributes::parsePresenceBool(const AttributeMap& attrs, std::string_view attrName) {
    const auto it = attrs.find(std::string(attrName));
    if (it == attrs.end()) {
        return false;
    }
    const std::string lower = toLowerAscii(trimAscii(it->second));
    if (lower == "false" || lower == "0") {
        return false;
    }
    return lower.empty() || lower == "true" || lower == "1" || lower == toLowerAscii(attrName);
}

bool SafeAttributes::parseExplicitBool(const AttributeMap& attrs, std::string_view attrName, bool fallback) {
    const auto it = attrs.find(std::string(attrName));
    if (it == attrs.end()) {
        return fallback;
    }
    const std::string lower = toLowerAscii(trimAscii(it->second));
    if (lower == "true") {
        return true;
    }
    if (lower == "false") {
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

    if (const auto it = attrs.find("role"); it != attrs.end()) {
        const std::string r = toLowerAscii(trimAscii(it->second));
        if (!r.empty()) {
            aria.role = r;
        }
    }
    if (const auto it = attrs.find("aria-label"); it != attrs.end()) {
        aria.label = it->second;
    }
    if (const auto it = attrs.find("aria-hint"); it != attrs.end()) {
        aria.hint = it->second;
    } else if (const auto dit = attrs.find("aria-description"); dit != attrs.end()) {
        aria.hint = dit->second;
    }
    aria.hidden = parseExplicitBool(attrs, "aria-hidden", false);

    if (const auto it = attrs.find("aria-level"); it != attrs.end()) {
        const double lvl = parseFiniteDouble(it->second, 0.0, diag, nodeSummary, "aria-level");
        if (lvl >= 1.0 && lvl <= 6.0) {
            aria.level = static_cast<int>(std::lround(lvl));
        }
    }
    if (const auto it = attrs.find("aria-checked"); it != attrs.end()) {
        const std::string c = toLowerAscii(trimAscii(it->second));
        if (c == "true" || c == "false" || c == "mixed") {
            aria.checked = c;
        }
    }
    if (attrs.contains("aria-selected")) {
        aria.selected = parseExplicitBool(attrs, "aria-selected", false);
    }
    if (attrs.contains("aria-expanded")) {
        aria.expanded = parseExplicitBool(attrs, "aria-expanded", false);
    }
    if (attrs.contains("aria-disabled")) {
        aria.disabled = parseExplicitBool(attrs, "aria-disabled", false);
    }
    if (const auto it = attrs.find("aria-valuenow"); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuenow");
        if (std::isfinite(v)) {
            aria.valueNow = v;
        }
    }
    if (const auto it = attrs.find("aria-valuemin"); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuemin");
        if (std::isfinite(v)) {
            aria.valueMin = v;
        }
    }
    if (const auto it = attrs.find("aria-valuemax"); it != attrs.end()) {
        const double v = parseFiniteDouble(it->second, std::nan(""), diag, nodeSummary, "aria-valuemax");
        if (std::isfinite(v)) {
            aria.valueMax = v;
        }
    }
    if (const auto it = attrs.find("aria-valuetext"); it != attrs.end()) {
        aria.valueText = it->second;
    }
    if (const auto it = attrs.find("aria-live"); it != attrs.end()) {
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
