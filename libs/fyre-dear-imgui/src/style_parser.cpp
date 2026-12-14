#include "fyre/imgui/style_parser.hpp"

#include "fyre/bridge/url_sanitizer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace fyre::imgui {

namespace {

bool isIdentStart(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentChar(char c) noexcept {
    return isIdentStart(c) || (c >= '0' && c <= '9') || c == '-';
}

bool isDisallowedHostKeyword(std::string_view tok) noexcept {
    return tok == "struct" || tok == "class" || tok == "func" || tok == "fn"
        || tok == "let" || tok == "var" || tok == "if" || tok == "else"
        || tok == "for" || tok == "while" || tok == "switch" || tok == "return"
        || tok == "import" || tok == "enum" || tok == "protocol" || tok == "extension";
}

bool parseHexDigit(char c, int& out) noexcept {
    if (c >= '0' && c <= '9') {
        out = c - '0';
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        out = 10 + (c - 'a');
        return true;
    }
    if (c >= 'A' && c <= 'F') {
        out = 10 + (c - 'A');
        return true;
    }
    return false;
}

bool parseFloatStrict(std::string_view sv, float& out) {
    sv = SafeAttributes::trimAscii(sv);
    if (sv.empty()) {
        return false;
    }
    char stackBuf[64]{};
    std::string heapBuf;
    const char* cstr = nullptr;
    const size_t len = sv.size();
    if (len < sizeof(stackBuf)) {
        for (size_t i = 0; i < len; ++i) {
            char c = sv[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            stackBuf[i] = c;
        }
        stackBuf[len] = '\0';
        cstr = stackBuf;
    } else {
        heapBuf = SafeAttributes::toLowerAscii(sv);
        cstr = heapBuf.c_str();
    }

    const std::string_view lower(cstr, len);
    if (lower.starts_with("0x") || lower.starts_with("-0x") || lower.starts_with("+0x")
        || lower.find("nan") != std::string_view::npos
        || lower.find("inf") != std::string_view::npos) {
        return false;
    }
    char* end = nullptr;
    const double v = std::strtod(cstr, &end);
    if (end != cstr + len || !std::isfinite(v)) {
        return false;
    }
    out = static_cast<float>(v);
    return true;
}

bool parseIntegerStrict(std::string_view sv, int64_t& out) noexcept {
    sv = SafeAttributes::trimAscii(sv);
    if (sv.empty()) {
        return false;
    }
    size_t i = 0;
    bool neg = false;
    if (sv[i] == '+' || sv[i] == '-') {
        neg = (sv[i] == '-');
        ++i;
    }
    if (i >= sv.size()) {
        return false;
    }
    int64_t acc = 0;
    for (; i < sv.size(); ++i) {
        if (sv[i] < '0' || sv[i] > '9') {
            return false;
        }
        const int digit = sv[i] - '0';
        if (acc > (INT64_MAX - digit) / 10) {
            return false;
        }
        acc = acc * 10 + digit;
    }
    out = neg ? -acc : acc;
    return true;
}

bool parseAngleStrict(std::string_view sv) {
    sv = SafeAttributes::trimAscii(sv);
    if (sv.empty()) {
        return false;
    }
    if (sv.ends_with("deg")) sv.remove_suffix(3);
    else if (sv.ends_with("rad")) sv.remove_suffix(3);
    else if (sv.ends_with("grad")) sv.remove_suffix(4);
    else if (sv.ends_with("turn")) sv.remove_suffix(4);
    else return false;
    float v = 0.0f;
    return parseFloatStrict(sv, v);
}

bool parseBoolStrict(std::string_view sv, bool& out) noexcept {
    sv = SafeAttributes::trimAscii(sv);
    if (SafeAttributes::equalsIgnoreCaseAscii(sv, "true") || sv == "1"
        || SafeAttributes::equalsIgnoreCaseAscii(sv, "yes")) {
        out = true;
        return true;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(sv, "false") || sv == "0"
        || SafeAttributes::equalsIgnoreCaseAscii(sv, "no")) {
        out = false;
        return true;
    }
    return false;
}

bool isAttrExpression(std::string_view sv) noexcept {
    sv = SafeAttributes::trimAscii(sv);
    return sv.size() >= 6 && sv.starts_with("attr(") && sv.back() == ')';
}

RgbaColor hslToRgba(float hDeg, float sPct, float lPct, float a) {
    float h = std::fmod(hDeg, 360.0f);
    if (h < 0.0f) {
        h += 360.0f;
    }
    const float s = std::clamp(sPct / 100.0f, 0.0f, 1.0f);
    const float l = std::clamp(lPct / 100.0f, 0.0f, 1.0f);
    const float c = (1.0f - std::abs(2.0f * l - 1.0f)) * s;
    const float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = l - c / 2.0f;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) { r = c; g = x; }
    else if (h < 120.0f) { r = x; g = c; }
    else if (h < 180.0f) { g = c; b = x; }
    else if (h < 240.0f) { g = x; b = c; }
    else if (h < 300.0f) { r = x; b = c; }
    else { r = c; b = x; }
    return {r + m, g + m, b + m, std::clamp(a, 0.0f, 1.0f)};
}

std::vector<std::string_view> splitCommaTopLevel(std::string_view sv) {
    std::vector<std::string_view> out;
    int depth = 0;
    char quote = 0;
    size_t start = 0;
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        if (quote != 0) {
            if (c == '\\' && i + 1 < sv.size()) {
                ++i;
            } else if (c == quote) {
                quote = 0;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            --depth;
        } else if (c == ',' && depth == 0) {
            out.push_back(SafeAttributes::trimAscii(sv.substr(start, i - start)));
            start = i + 1;
        }
    }
    const std::string_view tail = SafeAttributes::trimAscii(sv.substr(start));
    if (!tail.empty() || !out.empty()) {
        out.push_back(tail);
    }
    return out;
}

std::string stripQuotes(std::string_view sv) {
    sv = SafeAttributes::trimAscii(sv);
    if (sv.size() >= 2 && ((sv.front() == '"' && sv.back() == '"') || (sv.front() == '\'' && sv.back() == '\''))) {
        return std::string(sv.substr(1, sv.size() - 2));
    }
    return std::string(sv);
}

using ModifierTable = std::unordered_map<
    std::string,
    ModifierContextKind,
    bridge::TransparentStringHash,
    std::equal_to<>>;

const ModifierTable& builtInModifierTable() {
    static const ModifierTable kTable = {
        // Generic layout & sizing
        {"padding", ModifierContextKind::Generic},
        {"framePadding", ModifierContextKind::Generic},
        {"windowPadding", ModifierContextKind::Generic},
        {"itemSpacing", ModifierContextKind::Generic},
        {"itemInnerSpacing", ModifierContextKind::Generic},
        {"indentSpacing", ModifierContextKind::Generic},
        {"width", ModifierContextKind::Generic},
        {"height", ModifierContextKind::Generic},
        {"minWidth", ModifierContextKind::Generic},
        {"minHeight", ModifierContextKind::Generic},
        {"maxWidth", ModifierContextKind::Generic},
        {"maxHeight", ModifierContextKind::Generic},
        {"size", ModifierContextKind::Generic},
        {"frame", ModifierContextKind::Generic},
        {"fillWidth", ModifierContextKind::Generic},
        {"fillMaxWidth", ModifierContextKind::Generic},
        {"fillHeight", ModifierContextKind::Generic},
        {"fillMaxSize", ModifierContextKind::Generic},
        {"align", ModifierContextKind::Generic},
        {"alignment", ModifierContextKind::Generic},

        // ImGui colors
        {"textColor", ModifierContextKind::Generic},
        {"foregroundColor", ModifierContextKind::Generic},
        {"foregroundStyle", ModifierContextKind::Generic},
        {"bgColor", ModifierContextKind::Generic},
        {"background", ModifierContextKind::Generic},
        {"childBg", ModifierContextKind::Generic},
        {"windowBg", ModifierContextKind::Generic},
        {"popupBg", ModifierContextKind::Generic},
        {"buttonColor", ModifierContextKind::Generic},
        {"buttonHoveredColor", ModifierContextKind::Generic},
        {"buttonActiveColor", ModifierContextKind::Generic},
        {"frameBg", ModifierContextKind::Generic},
        {"frameBgHovered", ModifierContextKind::Generic},
        {"frameBgActive", ModifierContextKind::Generic},
        {"headerColor", ModifierContextKind::Generic},
        {"headerHoveredColor", ModifierContextKind::Generic},
        {"headerActiveColor", ModifierContextKind::Generic},
        {"accentColor", ModifierContextKind::Generic},
        {"tint", ModifierContextKind::Generic},
        {"borderColor", ModifierContextKind::Generic},

        // ImGui rounding, borders & opacity
        {"borderSize", ModifierContextKind::Generic},
        {"frameBorderSize", ModifierContextKind::Generic},
        {"windowBorderSize", ModifierContextKind::Generic},
        {"childBorderSize", ModifierContextKind::Generic},
        {"cornerRadius", ModifierContextKind::Generic},
        {"frameRounding", ModifierContextKind::Generic},
        {"windowRounding", ModifierContextKind::Generic},
        {"childRounding", ModifierContextKind::Generic},
        {"popupRounding", ModifierContextKind::Generic},
        {"grabRounding", ModifierContextKind::Generic},
        {"tabRounding", ModifierContextKind::Generic},
        {"alpha", ModifierContextKind::Generic},
        {"opacity", ModifierContextKind::Generic},

        // Behavior & interaction
        {"disabled", ModifierContextKind::Generic},
        {"hidden", ModifierContextKind::Generic},
        {"tooltip", ModifierContextKind::Generic},
        {"onTapGesture", ModifierContextKind::Generic},
        {"onHover", ModifierContextKind::Generic},
        {"sheet", ModifierContextKind::Generic},
        {"fullScreenCover", ModifierContextKind::Generic},
        {"searchable", ModifierContextKind::Generic},
        {"id", ModifierContextKind::Generic},

        // Text-specific (VSS §11)
        {"fontSize", ModifierContextKind::Text},
        {"fontFamily", ModifierContextKind::Text},
        {"fontWeight", ModifierContextKind::Text},
        {"bold", ModifierContextKind::Text},
        {"italic", ModifierContextKind::Text},
        {"underline", ModifierContextKind::Text},
        {"strikethrough", ModifierContextKind::Text},
        {"monospace", ModifierContextKind::Text},
        {"lineLimit", ModifierContextKind::Text},
        {"textAlign", ModifierContextKind::Text},
        {"wrapText", ModifierContextKind::Text},

        // Image-specific (VSS §11)
        {"imageTint", ModifierContextKind::Image},
        {"imageBorder", ModifierContextKind::Image},
        {"imageScale", ModifierContextKind::Image},
        {"resizable", ModifierContextKind::Image},
        {"aspectRatio", ModifierContextKind::Image},

        // Shape/Canvas-specific (VSS §11)
        {"fill", ModifierContextKind::Shape},
        {"stroke", ModifierContextKind::Shape},
        {"strokeWidth", ModifierContextKind::Shape},
        {"lineWidth", ModifierContextKind::Shape},
    };
    return kTable;
}

} // namespace

ImGuiModifierParser::ImGuiModifierParser() = default;

ModifierContextKind ImGuiModifierParser::builtInContextKind(std::string_view modName) noexcept {
    const auto& tbl = builtInModifierTable();
    const auto it = tbl.find(modName);
    return it != tbl.end() ? it->second : ModifierContextKind::Generic;
}

bool ImGuiModifierParser::isBuiltInModifier(std::string_view modName) noexcept {
    const auto& tbl = builtInModifierTable();
    return tbl.find(modName) != tbl.end();
}

std::vector<std::string> ImGuiModifierParser::allBuiltInModifierNames() {
    const auto& tbl = builtInModifierTable();
    std::vector<std::string> out;
    out.reserve(tbl.size());
    for (const auto& [name, _] : tbl) {
        out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

ModifierContextKind ImGuiModifierParser::elementContextKind(std::string_view tagName) noexcept {
    if (tagName == "Text" || tagName == "Heading" || tagName == "Title"
        || tagName == "Label" || tagName == "Badge" || tagName == "Markdown") {
        return ModifierContextKind::Text;
    }
    if (tagName == "Image" || tagName == "AsyncImage") {
        return ModifierContextKind::Image;
    }
    if (tagName == "Canvas" || tagName == "Rectangle" || tagName == "RoundedRectangle"
        || tagName == "Circle" || tagName == "Capsule") {
        return ModifierContextKind::Shape;
    }
    return ModifierContextKind::Generic;
}

std::optional<float> ImGuiModifierParser::parseLength(std::string_view raw) {
    raw = SafeAttributes::trimAscii(raw);
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.ends_with("px") || raw.ends_with("pt") || raw.ends_with("dp")) {
        raw.remove_suffix(2);
    }
    float val = 0.0f;
    if (!parseFloatStrict(raw, val)) {
        return std::nullopt;
    }
    return val;
}

std::optional<RgbaColor> ImGuiModifierParser::parseColor(std::string_view raw) {
    raw = SafeAttributes::trimAscii(raw);
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.front() == '.') {
        raw.remove_prefix(1);
    }
    if (raw.front() == '#') {
        const std::string_view hex = raw.substr(1);
        auto byteAt = [&](size_t idx, float& out) -> bool {
            int hi = 0, lo = 0;
            if (!parseHexDigit(hex[idx], hi) || !parseHexDigit(hex[idx + 1], lo)) {
                return false;
            }
            out = static_cast<float>((hi << 4) | lo) / 255.0f;
            return true;
        };
        if (hex.size() == 3 || hex.size() == 4) {
            int r = 0, g = 0, b = 0, a = 15;
            if (!parseHexDigit(hex[0], r) || !parseHexDigit(hex[1], g) || !parseHexDigit(hex[2], b)) {
                return std::nullopt;
            }
            if (hex.size() == 4 && !parseHexDigit(hex[3], a)) {
                return std::nullopt;
            }
            return RgbaColor{r / 15.0f, g / 15.0f, b / 15.0f, a / 15.0f};
        }
        if (hex.size() == 6 || hex.size() == 8) {
            float r = 0, g = 0, b = 0, a = 1.0f;
            if (!byteAt(0, r) || !byteAt(2, g) || !byteAt(4, b)) {
                return std::nullopt;
            }
            if (hex.size() == 8 && !byteAt(6, a)) {
                return std::nullopt;
            }
            return RgbaColor{r, g, b, a};
        }
        return std::nullopt;
    }

    const std::string lower = SafeAttributes::toLowerAscii(raw);
    if (lower.starts_with("rgb(") && lower.back() == ')') {
        const auto parts = splitCommaTopLevel(raw.substr(4, raw.size() - 5));
        if (parts.size() != 3) {
            return std::nullopt;
        }
        float r = 0, g = 0, b = 0;
        if (!parseFloatStrict(parts[0], r) || !parseFloatStrict(parts[1], g) || !parseFloatStrict(parts[2], b)) {
            return std::nullopt;
        }
        return RgbaColor{
            std::clamp(r / 255.0f, 0.0f, 1.0f),
            std::clamp(g / 255.0f, 0.0f, 1.0f),
            std::clamp(b / 255.0f, 0.0f, 1.0f),
            1.0f,
        };
    }
    if (lower.starts_with("rgba(") && lower.back() == ')') {
        const auto parts = splitCommaTopLevel(raw.substr(5, raw.size() - 6));
        if (parts.size() != 4) {
            return std::nullopt;
        }
        float r = 0, g = 0, b = 0, a = 1.0f;
        if (!parseFloatStrict(parts[0], r) || !parseFloatStrict(parts[1], g)
            || !parseFloatStrict(parts[2], b) || !parseFloatStrict(parts[3], a)) {
            return std::nullopt;
        }
        return RgbaColor{
            std::clamp(r / 255.0f, 0.0f, 1.0f),
            std::clamp(g / 255.0f, 0.0f, 1.0f),
            std::clamp(b / 255.0f, 0.0f, 1.0f),
            std::clamp(a, 0.0f, 1.0f),
        };
    }
    if ((lower.starts_with("hsl(") || lower.starts_with("hsla(")) && lower.back() == ')') {
        const bool hasAlpha = lower.starts_with("hsla(");
        const size_t open = hasAlpha ? 5 : 4;
        const auto parts = splitCommaTopLevel(raw.substr(open, raw.size() - open - 1));
        if ((!hasAlpha && parts.size() != 3) || (hasAlpha && parts.size() != 4)) {
            return std::nullopt;
        }
        auto stripPct = [](std::string_view sv) {
            sv = SafeAttributes::trimAscii(sv);
            if (sv.ends_with('%')) {
                sv.remove_suffix(1);
            }
            return sv;
        };
        float h = 0, s = 0, l = 0, a = 1.0f;
        if (!parseFloatStrict(parts[0], h)
            || !parseFloatStrict(stripPct(parts[1]), s)
            || !parseFloatStrict(stripPct(parts[2]), l)) {
            return std::nullopt;
        }
        if (hasAlpha && !parseFloatStrict(parts[3], a)) {
            return std::nullopt;
        }
        return hslToRgba(h, s, l, a);
    }
    if (lower.starts_with("imvec4(") && lower.back() == ')') {
        const auto parts = splitCommaTopLevel(raw.substr(7, raw.size() - 8));
        if (parts.size() != 4) {
            return std::nullopt;
        }
        float r = 0, g = 0, b = 0, a = 1.0f;
        if (!parseFloatStrict(parts[0], r) || !parseFloatStrict(parts[1], g)
            || !parseFloatStrict(parts[2], b) || !parseFloatStrict(parts[3], a)) {
            return std::nullopt;
        }
        return RgbaColor{
            std::clamp(r, 0.0f, 1.0f),
            std::clamp(g, 0.0f, 1.0f),
            std::clamp(b, 0.0f, 1.0f),
            std::clamp(a, 0.0f, 1.0f),
        };
    }

    using NamedColorMap = std::unordered_map<
        std::string,
        RgbaColor,
        bridge::TransparentStringHash,
        std::equal_to<>>;
    static const NamedColorMap kNamed = {
        {"white", {1.0f, 1.0f, 1.0f, 1.0f}},
        {"black", {0.0f, 0.0f, 0.0f, 1.0f}},
        {"transparent", {0.0f, 0.0f, 0.0f, 0.0f}},
        {"clear", {0.0f, 0.0f, 0.0f, 0.0f}},
        {"red", {0.94f, 0.27f, 0.27f, 1.0f}},
        {"destructive", {0.94f, 0.27f, 0.27f, 1.0f}},
        {"green", {0.13f, 0.77f, 0.37f, 1.0f}},
        {"emerald", {0.06f, 0.73f, 0.51f, 1.0f}},
        {"blue", {0.23f, 0.51f, 0.96f, 1.0f}},
        {"cyan", {0.02f, 0.71f, 0.83f, 1.0f}},
        {"teal", {0.08f, 0.72f, 0.65f, 1.0f}},
        {"amber", {0.96f, 0.62f, 0.04f, 1.0f}},
        {"yellow", {0.92f, 0.70f, 0.03f, 1.0f}},
        {"orange", {0.98f, 0.45f, 0.09f, 1.0f}},
        {"purple", {0.66f, 0.33f, 0.97f, 1.0f}},
        {"indigo", {0.39f, 0.40f, 0.95f, 1.0f}},
        {"pink", {0.93f, 0.28f, 0.60f, 1.0f}},
        {"gray", {0.58f, 0.64f, 0.72f, 1.0f}},
        {"grey", {0.58f, 0.64f, 0.72f, 1.0f}},
        {"slate", {0.20f, 0.25f, 0.33f, 1.0f}},
        {"primary", {0.95f, 0.96f, 0.98f, 1.0f}},
        {"secondary", {0.64f, 0.69f, 0.77f, 1.0f}},
        {"accent", {0.98f, 0.45f, 0.09f, 1.0f}},
        {"fyre", {0.98f, 0.45f, 0.09f, 1.0f}},
    };
    if (const auto it = kNamed.find(lower); it != kNamed.end()) {
        return it->second;
    }
    return std::nullopt;
}

ParseChainResult ImGuiModifierParser::parseUncached(
    std::string_view input,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    ParseChainResult result;

    auto emitBudget = [&](std::string_view msg, size_t& issueCount) {
        result.hadBudgetOrSyntaxError = true;
        if (diag == nullptr) {
            return;
        }
        if (issueCount < kMaxIssues) {
            ++issueCount;
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Modifier,
                diag_code::kModSyntaxOrBudget,
                msg,
                nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
        }
    };

    size_t issues = 0;
    if (input.size() > kMaxStyleBytes) {
        emitBudget("Style string exceeded 32 KiB security budget; rejected", issues);
        return result;
    }

    if (input.find("attr(") != std::string_view::npos) {
        result.containsDynamicAttr = true;
    }

    size_t pos = 0;
    size_t astNodes = 0;
    const size_t n = input.size();

    while (pos < n) {
        while (pos < n && (input[pos] == ' ' || input[pos] == '\t' || input[pos] == '\r'
                           || input[pos] == '\n' || input[pos] == ';' || input[pos] == '.')) {
            ++pos;
        }
        if (pos >= n) {
            break;
        }

        if (input[pos] == '{' || input[pos] == '}') {
            emitBudget("Disallowed brace/closure syntax in modifier chain", issues);
            return result;
        }

        if (!isIdentStart(input[pos])) {
            emitBudget("Unexpected token while parsing modifier name", issues);
            while (pos < n && input[pos] != ';' && input[pos] != '\n') {
                ++pos;
            }
            continue;
        }

        const size_t nameStart = pos;
        while (pos < n && isIdentChar(input[pos])) {
            ++pos;
        }
        const std::string_view name = input.substr(nameStart, pos - nameStart);
        if (isDisallowedHostKeyword(name)) {
            emitBudget("Disallowed host-language keyword '" + std::string(name) + "' in style", issues);
            return result;
        }

        if (result.calls.size() >= kMaxModifiers) {
            emitBudget("Modifier count exceeded 128-call security budget", issues);
            return result;
        }
        if (++astNodes > kMaxAstNodes) {
            emitBudget("Modifier AST exceeded 1,024-node security budget", issues);
            return result;
        }

        ModifierCall call;
        call.name = std::string(name);

        while (pos < n && (input[pos] == ' ' || input[pos] == '\t')) {
            ++pos;
        }

        if (pos < n && input[pos] == '{') {
            emitBudget("Trailing closure syntax '{ ... }' is forbidden in VSS modifiers", issues);
            return result;
        }

        if (pos < n && input[pos] == '(') {
            ++pos;
            const size_t argStart = pos;
            int depth = 1;
            char quote = 0;
            bool closed = false;
            while (pos < n) {
                const char c = input[pos];
                if (quote != 0) {
                    if (c == '\\' && pos + 1 < n) {
                        pos += 2;
                        continue;
                    }
                    if (c == quote) {
                        quote = 0;
                    }
                    ++pos;
                    continue;
                }
                if (c == '"' || c == '\'') {
                    quote = c;
                    ++pos;
                    continue;
                }
                if (c == '{' || c == '}') {
                    emitBudget("Disallowed brace syntax inside modifier arguments", issues);
                    return result;
                }
                if (c == '(') {
                    ++depth;
                    if (static_cast<size_t>(depth) > kMaxNestingDepth) {
                        emitBudget("Modifier expression nesting exceeded 64-level depth budget", issues);
                        return result;
                    }
                    if (++astNodes > kMaxAstNodes) {
                        emitBudget("Modifier AST exceeded 1,024-node security budget", issues);
                        return result;
                    }
                } else if (c == ')') {
                    --depth;
                    if (depth == 0) {
                        closed = true;
                        break;
                    }
                }
                ++pos;
            }
            if (!closed || quote != 0) {
                emitBudget("Unbalanced parentheses or quote in modifier '" + call.name + "'", issues);
                return result;
            }

            const std::string_view argListRaw = SafeAttributes::trimAscii(input.substr(argStart, pos - argStart));
            ++pos;

            if (!argListRaw.empty()) {
                const auto rawArgs = splitCommaTopLevel(argListRaw);
                for (std::string_view rawArg : rawArgs) {
                    if (++astNodes > kMaxAstNodes) {
                        emitBudget("Modifier AST exceeded 1,024-node security budget", issues);
                        return result;
                    }
                    rawArg = SafeAttributes::trimAscii(rawArg);
                    if (rawArg.empty()) {
                        emitBudget("Empty argument in modifier '" + call.name + "'", issues);
                        continue;
                    }

                    ModifierArg arg;
                    if (isIdentStart(rawArg.front())) {
                        size_t k = 0;
                        while (k < rawArg.size() && isIdentChar(rawArg[k])) {
                            ++k;
                        }
                        size_t colon = k;
                        while (colon < rawArg.size() && rawArg[colon] == ' ') {
                            ++colon;
                        }
                        if (colon < rawArg.size() && rawArg[colon] == ':' && colon + 1 < rawArg.size()
                            && rawArg[colon + 1] != ':') {
                            arg.label = std::string(rawArg.substr(0, k));
                            rawArg = SafeAttributes::trimAscii(rawArg.substr(colon + 1));
                        }
                    }

                    if (rawArg.size() >= 2
                        && ((rawArg.front() == '"' && rawArg.back() == '"')
                            || (rawArg.front() == '\'' && rawArg.back() == '\''))) {
                        arg.isString = true;
                        std::string unescaped;
                        const std::string_view inner = rawArg.substr(1, rawArg.size() - 2);
                        for (size_t i = 0; i < inner.size(); ++i) {
                            if (inner[i] == '\\' && i + 1 < inner.size()) {
                                const char next = inner[++i];
                                switch (next) {
                                case 'n': unescaped.push_back('\n'); break;
                                case 't': unescaped.push_back('\t'); break;
                                case 'r': unescaped.push_back('\r'); break;
                                default: unescaped.push_back(next); break;
                                }
                            } else {
                                unescaped.push_back(inner[i]);
                            }
                        }
                        arg.raw = std::move(unescaped);
                    } else {
                        // Strictly reject legacy '$' two-way binding syntax (SPEC.md §1.2 & §7.4)!
                        if (!rawArg.empty() && rawArg.front() == '$') {
                            emitBudget(
                                "Forbidden '$' two-way binding syntax in modifier '" + call.name
                                    + "'; use one-way attr(...) + upward CustomEvent",
                                issues);
                            return result;
                        }
                        if (!rawArg.empty() && rawArg.front() == ':') {
                            arg.isSlot = true;
                            arg.raw = std::string(rawArg.substr(1));
                        } else {
                            arg.raw = std::string(rawArg);
                        }
                    }
                    call.args.push_back(std::move(arg));
                }
            }
        }

        result.calls.push_back(std::move(call));

        while (pos < n && (input[pos] == ' ' || input[pos] == '\t')) {
            ++pos;
        }
        if (pos < n && input[pos] == '{') {
            emitBudget("Trailing closure syntax '{ ... }' is forbidden in VSS modifiers", issues);
            return result;
        }
    }

    return result;
}

ParseChainResult ImGuiModifierParser::parseChain(
    std::string_view input,
    uint64_t modifierGeneration,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) const {
    if (input.size() > kMaxStyleBytes) {
        m_cacheMisses.fetch_add(1, std::memory_order_relaxed);
        return parseUncached(input, diag, nodeSummary);
    }

    const bool hasDynamicAttr = input.find("attr(") != std::string_view::npos;
    if (hasDynamicAttr) {
        m_cacheMisses.fetch_add(1, std::memory_order_relaxed);
        return parseUncached(input, diag, nodeSummary);
    }

    CacheKey key{std::string(input), modifierGeneration};
    {
        std::lock_guard lock(m_cacheMutex);
        const auto it = m_lruMap.find(key);
        if (it != m_lruMap.end()) {
            m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
            m_cacheHits.fetch_add(1, std::memory_order_relaxed);
            return it->second->second;
        }
    }

    m_cacheMisses.fetch_add(1, std::memory_order_relaxed);
    ParseChainResult parsed = parseUncached(input, diag, nodeSummary);
    if (!parsed.hadBudgetOrSyntaxError) {
        std::lock_guard lock(m_cacheMutex);
        if (const auto it = m_lruMap.find(key); it != m_lruMap.end()) {
            m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
            return parsed;
        }
        if (m_lruList.size() >= kLruCapacity) {
            const auto& back = m_lruList.back();
            m_lruMap.erase(back.first);
            m_lruList.pop_back();
        }
        m_lruList.emplace_front(std::move(key), parsed);
        m_lruMap.emplace(m_lruList.front().first, m_lruList.begin());
    }
    return parsed;
}

std::string ImGuiModifierParser::expandDynamicAttr(
    std::string_view rawExpr,
    const AttributeMap& nodeAttributes) {
    const std::string_view trimmed = SafeAttributes::trimAscii(rawExpr);
    if (!isAttrExpression(trimmed)) {
        return std::string(rawExpr);
    }
    const std::string_view inner = SafeAttributes::trimAscii(trimmed.substr(5, trimmed.size() - 6));
    const auto parts = splitCommaTopLevel(inner);
    if (parts.empty()) {
        return {};
    }

    const std::string_view attrSpec = SafeAttributes::trimAscii(parts[0]);
    const std::string fallback = (parts.size() >= 2) ? stripQuotes(parts[1]) : std::string{};

    // Parse `attrName [type(<type>) | <typeKeyword>]`
    const size_t space = attrSpec.find_first_of(" \t");
    const std::string_view attrName = (space == std::string_view::npos) ? attrSpec : attrSpec.substr(0, space);
    std::string_view typeSpec = (space == std::string_view::npos)
        ? std::string_view{}
        : SafeAttributes::trimAscii(attrSpec.substr(space + 1u));

    // Unwrap CSS Values 5 `type(<...>)`
    if (typeSpec.size() >= 6 && SafeAttributes::equalsIgnoreCaseAscii(typeSpec.substr(0, 5), "type(")
        && typeSpec.back() == ')') {
        typeSpec = SafeAttributes::trimAscii(typeSpec.substr(5, typeSpec.size() - 6));
    }
    // Strip optional angle brackets around `<type>`
    if (typeSpec.size() >= 2 && typeSpec.front() == '<' && typeSpec.back() == '>') {
        typeSpec = SafeAttributes::trimAscii(typeSpec.substr(1, typeSpec.size() - 2));
    }

    const auto it = nodeAttributes.find(attrName);
    if (it == nodeAttributes.end()) {
        return fallback;
    }
    const std::string_view val = SafeAttributes::trimAscii(it->second);
    if (val.empty() && !SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "string")
        && !SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "boolean")
        && typeSpec != "*") {
        return fallback;
    }

    // Validate against all 10 canonical CSS Values 5 attr() types (SPEC.md §7.4 & vss_conformance.json)
    if (typeSpec.empty() || SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "string") || typeSpec == "*") {
        return it->second;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "number")) {
        float f = 0.0f;
        return parseFloatStrict(val, f) ? std::string(val) : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "integer")) {
        int64_t iv = 0;
        return parseIntegerStrict(val, iv) ? std::string(val) : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "length")) {
        return parseLength(val).has_value() ? std::string(val) : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "angle")) {
        return parseAngleStrict(val) ? std::string(val) : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "color")) {
        return parseColor(val).has_value() ? std::string(val) : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "url")) {
        const auto safe = bridge::sanitizeUrl(val, bridge::UrlContext::Link);
        return safe.has_value() ? *safe : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "boolean")) {
        bool b = false;
        if (val.empty()) {
            return "true"; // HTML/VML presence attribute
        }
        return parseBoolStrict(val, b) ? (b ? "true" : "false") : fallback;
    }
    if (SafeAttributes::equalsIgnoreCaseAscii(typeSpec, "ident")) {
        if (val.empty() || !isIdentStart(val.front())) {
            return fallback;
        }
        for (char c : val) {
            if (!isIdentChar(c)) {
                return fallback;
            }
        }
        return std::string(val);
    }

    // Unknown type token -> fallback safely
    return fallback;
}

bool ImGuiModifierParser::applyBuiltInModifier(
    const ModifierCall& call,
    ResolvedImGuiStyle& style,
    bool validateOnly) {
    const std::string_view name = call.name;
    const auto& args = call.args;

    auto requireColor = [&](std::optional<RgbaColor>& dst) -> bool {
        if (args.size() != 1) {
            return false;
        }
        if (validateOnly && isAttrExpression(args[0].raw)) {
            return true;
        }
        const auto c = parseColor(args[0].raw);
        if (!c.has_value()) {
            return false;
        }
        if (!validateOnly) {
            dst = *c;
        }
        return true;
    };

    auto requireNonNegLength = [&](std::optional<float>& dst) -> bool {
        if (args.size() != 1) {
            return false;
        }
        if (validateOnly && isAttrExpression(args[0].raw)) {
            return true;
        }
        const auto len = parseLength(args[0].raw);
        if (!len.has_value() || *len < 0.0f) {
            return false;
        }
        if (!validateOnly) {
            dst = *len;
        }
        return true;
    };

    auto requireVec2 = [&](std::optional<Vec2>& dst) -> bool {
        if (args.size() == 1) {
            if (validateOnly && isAttrExpression(args[0].raw)) {
                return true;
            }
            const auto v = parseLength(args[0].raw);
            if (!v.has_value() || *v < 0.0f) {
                return false;
            }
            if (!validateOnly) {
                dst = Vec2{*v, *v};
            }
            return true;
        }
        if (args.size() == 2) {
            if (validateOnly && (isAttrExpression(args[0].raw) || isAttrExpression(args[1].raw))) {
                return true;
            }
            const auto x = parseLength(args[0].raw);
            const auto y = parseLength(args[1].raw);
            if (!x.has_value() || !y.has_value() || *x < 0.0f || *y < 0.0f) {
                return false;
            }
            if (!validateOnly) {
                dst = Vec2{*x, *y};
            }
            return true;
        }
        return false;
    };

    // Layout & padding
    if (name == "padding") {
        if (args.empty()) {
            if (!validateOnly) {
                style.paddingTop = style.paddingRight = style.paddingBottom = style.paddingLeft = 8.0f;
            }
            return true;
        }
        if (args.size() == 1) {
            if (validateOnly && isAttrExpression(args[0].raw)) return true;
            const auto v = parseLength(args[0].raw);
            if (!v.has_value() || *v < 0.0f) return false;
            if (!validateOnly) {
                style.paddingTop = style.paddingRight = style.paddingBottom = style.paddingLeft = *v;
            }
            return true;
        }
        if (args.size() == 2) {
            if (validateOnly && (isAttrExpression(args[0].raw) || isAttrExpression(args[1].raw))) return true;
            const auto v = parseLength(args[0].raw);
            const auto h = parseLength(args[1].raw);
            if (!v.has_value() || !h.has_value() || *v < 0.0f || *h < 0.0f) return false;
            if (!validateOnly) {
                style.paddingTop = style.paddingBottom = *v;
                style.paddingLeft = style.paddingRight = *h;
            }
            return true;
        }
        if (args.size() == 4) {
            const auto t = parseLength(args[0].raw);
            const auto r = parseLength(args[1].raw);
            const auto b = parseLength(args[2].raw);
            const auto l = parseLength(args[3].raw);
            if (!t || !r || !b || !l || *t < 0 || *r < 0 || *b < 0 || *l < 0) return false;
            if (!validateOnly) {
                style.paddingTop = *t;
                style.paddingRight = *r;
                style.paddingBottom = *b;
                style.paddingLeft = *l;
            }
            return true;
        }
        return false;
    }
    if (name == "framePadding") return requireVec2(style.framePadding);
    if (name == "windowPadding") return requireVec2(style.windowPadding);
    if (name == "itemSpacing") return requireVec2(style.itemSpacing);
    if (name == "itemInnerSpacing") return requireVec2(style.itemInnerSpacing);
    if (name == "indentSpacing") return requireNonNegLength(style.indentSpacing);
    if (name == "width") return requireNonNegLength(style.width);
    if (name == "height") return requireNonNegLength(style.height);
    if (name == "minWidth") return requireNonNegLength(style.minWidth);
    if (name == "minHeight") return requireNonNegLength(style.minHeight);
    if (name == "maxWidth") return requireNonNegLength(style.maxWidth);
    if (name == "maxHeight") return requireNonNegLength(style.maxHeight);
    if (name == "size" || name == "frame") {
        if (args.empty() || args.size() > 4) return false;
        bool matchedNamed = false;
        for (const auto& a : args) {
            if (!a.label.empty()) {
                matchedNamed = true;
                if (validateOnly && isAttrExpression(a.raw)) {
                    if (a.label == "width" || a.label == "height" || a.label == "minWidth"
                        || a.label == "minHeight" || a.label == "maxWidth" || a.label == "maxHeight") {
                        continue;
                    }
                    return false;
                }
                const auto v = parseLength(a.raw);
                if (!v.has_value() || *v < 0.0f) return false;
                if (!validateOnly) {
                    if (a.label == "width") style.width = *v;
                    else if (a.label == "height") style.height = *v;
                    else if (a.label == "minWidth") style.minWidth = *v;
                    else if (a.label == "minHeight") style.minHeight = *v;
                    else if (a.label == "maxWidth") style.maxWidth = *v;
                    else if (a.label == "maxHeight") style.maxHeight = *v;
                    else return false;
                }
            }
        }
        if (matchedNamed) return true;
        if (args.size() == 2) {
            if (validateOnly && (isAttrExpression(args[0].raw) || isAttrExpression(args[1].raw))) return true;
            const auto w = parseLength(args[0].raw);
            const auto h = parseLength(args[1].raw);
            if (!w || !h || *w < 0.0f || *h < 0.0f) return false;
            if (!validateOnly) {
                style.width = *w;
                style.height = *h;
            }
            return true;
        }
        return false;
    }
    if (name == "fillWidth" || name == "fillMaxWidth") {
        if (!args.empty()) return false;
        if (!validateOnly) style.fillWidth = true;
        return true;
    }
    if (name == "fillHeight") {
        if (!args.empty()) return false;
        if (!validateOnly) style.fillHeight = true;
        return true;
    }
    if (name == "fillMaxSize") {
        if (!args.empty()) return false;
        if (!validateOnly) {
            style.fillWidth = true;
            style.fillHeight = true;
        }
        return true;
    }
    if (name == "align" || name == "alignment") {
        if (args.size() != 1) return false;
        if (!validateOnly) style.alignment = args[0].raw;
        return true;
    }

    // Colors
    if (name == "textColor" || name == "foregroundColor" || name == "foregroundStyle") {
        return requireColor(style.textColor);
    }
    if (name == "bgColor" || name == "background") return requireColor(style.bgColor);
    if (name == "childBg") return requireColor(style.childBg);
    if (name == "windowBg") return requireColor(style.windowBg);
    if (name == "popupBg") return requireColor(style.popupBg);
    if (name == "buttonColor") return requireColor(style.buttonColor);
    if (name == "buttonHoveredColor") return requireColor(style.buttonHoveredColor);
    if (name == "buttonActiveColor") return requireColor(style.buttonActiveColor);
    if (name == "frameBg") return requireColor(style.frameBg);
    if (name == "frameBgHovered") return requireColor(style.frameBgHovered);
    if (name == "frameBgActive") return requireColor(style.frameBgActive);
    if (name == "headerColor") return requireColor(style.headerColor);
    if (name == "headerHoveredColor") return requireColor(style.headerHoveredColor);
    if (name == "headerActiveColor") return requireColor(style.headerActiveColor);
    if (name == "accentColor" || name == "tint") return requireColor(style.accentColor);
    if (name == "borderColor") return requireColor(style.borderColor);

    // Rounding, borders & alpha
    if (name == "borderSize") return requireNonNegLength(style.borderSize);
    if (name == "frameBorderSize") return requireNonNegLength(style.frameBorderSize);
    if (name == "windowBorderSize") return requireNonNegLength(style.windowBorderSize);
    if (name == "childBorderSize") return requireNonNegLength(style.childBorderSize);
    if (name == "cornerRadius") return requireNonNegLength(style.cornerRadius);
    if (name == "frameRounding") return requireNonNegLength(style.frameRounding);
    if (name == "windowRounding") return requireNonNegLength(style.windowRounding);
    if (name == "childRounding") return requireNonNegLength(style.childRounding);
    if (name == "popupRounding") return requireNonNegLength(style.popupRounding);
    if (name == "grabRounding") return requireNonNegLength(style.grabRounding);
    if (name == "tabRounding") return requireNonNegLength(style.tabRounding);
    if (name == "alpha" || name == "opacity") {
        if (args.size() != 1) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        float v = 1.0f;
        if (!parseFloatStrict(args[0].raw, v) || v < 0.0f || v > 1.0f) return false;
        if (!validateOnly) style.alpha = v;
        return true;
    }

    // Behavior & interaction (strictly unidirectional!)
    if (name == "disabled") {
        if (args.empty()) {
            if (!validateOnly) style.disabled = true;
            return true;
        }
        if (args.size() == 1) {
            if (validateOnly && isAttrExpression(args[0].raw)) return true;
            bool b = false;
            if (!parseBoolStrict(args[0].raw, b)) return false;
            if (!validateOnly) style.disabled = b;
            return true;
        }
        return false;
    }
    if (name == "hidden") {
        if (args.empty()) {
            if (!validateOnly) style.hidden = true;
            return true;
        }
        if (args.size() == 1) {
            if (validateOnly && isAttrExpression(args[0].raw)) return true;
            bool b = false;
            if (!parseBoolStrict(args[0].raw, b)) return false;
            if (!validateOnly) style.hidden = b;
            return true;
        }
        return false;
    }
    if (name == "tooltip") {
        if (args.size() != 1) return false;
        if (!validateOnly) style.tooltip = args[0].raw;
        return true;
    }
    if (name == "onTapGesture") {
        if (args.size() > 1) return false;
        if (!validateOnly) style.tapEventName = args.empty() ? "tap" : args[0].raw;
        return true;
    }
    if (name == "onHover") {
        if (args.size() > 1) return false;
        if (!validateOnly) style.hoverEventName = args.empty() ? "hover" : args[0].raw;
        return true;
    }
    if (name == "sheet" || name == "fullScreenCover") {
        bool hasPresented = false;
        bool presentedVal = false;
        std::string slot;
        for (const auto& a : args) {
            if (a.label == "isPresented" || (!a.isSlot && a.label.empty() && !hasPresented)) {
                if (validateOnly && isAttrExpression(a.raw)) {
                    hasPresented = true;
                } else {
                    if (!parseBoolStrict(a.raw, presentedVal)) {
                        return false;
                    }
                    hasPresented = true;
                }
            } else if (a.isSlot || a.label == "content") {
                slot = a.raw;
            }
        }
        if (!hasPresented) return false;
        if (!validateOnly) {
            if (name == "sheet") {
                style.sheetPresented = presentedVal;
                if (!slot.empty()) style.sheetSlotName = slot;
            } else {
                style.coverPresented = presentedVal;
                if (!slot.empty()) style.coverSlotName = slot;
            }
        }
        return true;
    }
    if (name == "searchable") {
        if (args.size() != 1) return false;
        if (!args[0].label.empty() && args[0].label != "text") return false;
        if (!validateOnly) style.searchText = args[0].raw;
        return true;
    }
    if (name == "id") {
        if (args.size() != 1 || args[0].raw.empty()) return false;
        if (!validateOnly) style.explicitId = args[0].raw;
        return true;
    }

    // Text-specific (VSS §11)
    if (name == "fontSize") {
        if (args.size() != 1) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        const auto sz = parseLength(args[0].raw);
        if (!sz.has_value() || *sz <= 0.0f || *sz > 256.0f) return false;
        if (!validateOnly) style.fontSize = *sz;
        return true;
    }
    if (name == "fontFamily") {
        if (args.size() != 1 || args[0].raw.empty()) return false;
        if (!validateOnly) style.fontFamily = args[0].raw;
        return true;
    }
    if (name == "fontWeight") {
        if (args.size() != 1) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        const std::string w = SafeAttributes::toLowerAscii(args[0].raw);
        int weight = 400;
        if (w == "bold" || w == ".bold") weight = 700;
        else if (w == "semibold" || w == ".semibold") weight = 600;
        else if (w == "medium" || w == ".medium") weight = 500;
        else if (w == "regular" || w == "normal" || w == ".regular") weight = 400;
        else if (w == "light" || w == ".light") weight = 300;
        else {
            float num = 0.0f;
            if (!parseFloatStrict(w, num) || num < 100.0f || num > 900.0f) return false;
            weight = static_cast<int>(std::lround(num));
        }
        if (!validateOnly) {
            style.fontWeight = weight;
            if (weight >= 600) style.bold = true;
        }
        return true;
    }
    if (name == "bold") {
        bool b = true;
        if (args.size() == 1 && !(validateOnly && isAttrExpression(args[0].raw)) && !parseBoolStrict(args[0].raw, b)) return false;
        if (args.size() > 1) return false;
        if (!validateOnly) style.bold = b;
        return true;
    }
    if (name == "italic") {
        bool b = true;
        if (args.size() == 1 && !(validateOnly && isAttrExpression(args[0].raw)) && !parseBoolStrict(args[0].raw, b)) return false;
        if (args.size() > 1) return false;
        if (!validateOnly) style.italic = b;
        return true;
    }
    if (name == "underline") {
        bool b = true;
        if (args.size() == 1 && !(validateOnly && isAttrExpression(args[0].raw)) && !parseBoolStrict(args[0].raw, b)) return false;
        if (args.size() > 1) return false;
        if (!validateOnly) style.underline = b;
        return true;
    }
    if (name == "strikethrough") {
        bool b = true;
        if (args.size() == 1 && !(validateOnly && isAttrExpression(args[0].raw)) && !parseBoolStrict(args[0].raw, b)) return false;
        if (args.size() > 1) return false;
        if (!validateOnly) style.strikethrough = b;
        return true;
    }
    if (name == "monospace") {
        if (!args.empty()) return false;
        if (!validateOnly) style.monospace = true;
        return true;
    }
    if (name == "wrapText") {
        bool b = true;
        if (args.size() == 1 && !(validateOnly && isAttrExpression(args[0].raw)) && !parseBoolStrict(args[0].raw, b)) return false;
        if (args.size() > 1) return false;
        if (!validateOnly) style.wrapText = b;
        return true;
    }
    if (name == "lineLimit") {
        if (args.size() != 1) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        float v = 0.0f;
        if (!parseFloatStrict(args[0].raw, v) || v < 1.0f) return false;
        if (!validateOnly) style.lineLimit = static_cast<int>(std::lround(v));
        return true;
    }
    if (name == "textAlign") {
        if (args.size() != 1) return false;
        if (!validateOnly) style.textAlign = args[0].raw;
        return true;
    }

    // Image-specific (VSS §11)
    if (name == "imageTint") return requireColor(style.imageTint);
    if (name == "imageBorder") return requireColor(style.imageBorder);
    if (name == "imageScale") {
        if (args.size() != 1) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        float v = 0.0f;
        if (!parseFloatStrict(args[0].raw, v) || v <= 0.0f) return false;
        if (!validateOnly) style.imageScale = v;
        return true;
    }
    if (name == "resizable") {
        if (!args.empty()) return false;
        if (!validateOnly) style.resizable = true;
        return true;
    }
    if (name == "aspectRatio") {
        if (args.empty() || args.size() > 2) return false;
        if (validateOnly && isAttrExpression(args[0].raw)) return true;
        float v = 1.0f;
        if (!parseFloatStrict(args[0].raw, v) || v <= 0.0f) return false;
        if (!validateOnly) style.aspectRatio = v;
        return true;
    }

    // Shape-specific (VSS §11)
    if (name == "fill") return requireColor(style.shapeFill);
    if (name == "stroke") {
        if (args.size() == 1) {
            return requireColor(style.shapeStroke);
        }
        if (args.size() == 2) {
            if (validateOnly && (isAttrExpression(args[0].raw) || isAttrExpression(args[1].raw))) return true;
            const auto c = parseColor(args[0].raw);
            const auto w = parseLength(args[1].raw);
            if (!c || !w || *w < 0.0f) return false;
            if (!validateOnly) {
                style.shapeStroke = *c;
                style.shapeStrokeWidth = *w;
            }
            return true;
        }
        return false;
    }
    if (name == "strokeWidth" || name == "lineWidth") return requireNonNegLength(style.shapeStrokeWidth);

    return false;
}

ResolvedImGuiStyle ImGuiModifierParser::resolveStatements(
    std::string_view elementTag,
    const std::vector<std::string>& statements,
    const AttributeMap& nodeAttributes,
    uint64_t modifierGeneration,
    const std::unordered_map<std::string, std::vector<CustomModifierEntry>>* customModifiers,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) const {
    ResolvedImGuiStyle resolved;
    const ModifierContextKind elemCtx = elementContextKind(elementTag);

    struct ParsedStatement {
        std::vector<ModifierCall> calls;
        bool isPureContextSpecific = false;
    };

    std::vector<ParsedStatement> contextBucket;
    std::vector<ParsedStatement> genericBucket;

    auto lookupContextKind = [&](const std::string& modName) -> ModifierContextKind {
        if (customModifiers != nullptr) {
            if (const auto it = customModifiers->find(modName); it != customModifiers->end() && !it->second.empty()) {
                return it->second.back().contextKind;
            }
        }
        return builtInContextKind(modName);
    };

    for (const auto& stmt : statements) {
        if (SafeAttributes::trimAscii(stmt).empty()) {
            continue;
        }
        ParseChainResult parsed = parseChain(stmt, modifierGeneration, diag, nodeSummary);
        if (parsed.calls.empty()) {
            continue;
        }

        // Expand any one-way dynamic attr(...) arguments from SAME node's attributes only (SPEC.md §7.4)
        if (parsed.containsDynamicAttr) {
            for (auto& call : parsed.calls) {
                for (auto& arg : call.args) {
                    if (arg.raw.find("attr(") != std::string::npos) {
                        arg.raw = expandDynamicAttr(arg.raw, nodeAttributes);
                    }
                }
            }
        }

        bool allContext = true;
        for (const auto& call : parsed.calls) {
            if (lookupContextKind(call.name) == ModifierContextKind::Generic) {
                allContext = false;
                break;
            }
        }

        ParsedStatement ps{std::move(parsed.calls), allContext};
        if (allContext) {
            contextBucket.push_back(std::move(ps));
        } else {
            genericBucket.push_back(std::move(ps));
        }
    }

    auto executeStatement = [&](const ParsedStatement& ps) {
        bool sawGenericInStatement = false;

        for (const auto& call : ps.calls) {
            const bool hasCustom = (customModifiers != nullptr && customModifiers->contains(call.name));
            const bool hasBuiltIn = isBuiltInModifier(call.name);
            if (!hasCustom && !hasBuiltIn) {
                if (diag != nullptr) {
                    diag->emit(
                        DiagnosticSeverity::Warning,
                        DiagnosticCategory::Modifier,
                        diag_code::kModUnknown,
                        "Unknown modifier '" + call.name + "' skipped",
                        nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
                }
                continue;
            }

            const ModifierContextKind modCtx = lookupContextKind(call.name);

            if (modCtx != ModifierContextKind::Generic && modCtx != elemCtx) {
                if (diag != nullptr) {
                    diag->emit(
                        DiagnosticSeverity::Warning,
                        DiagnosticCategory::Modifier,
                        diag_code::kModContextViolation,
                        "Context-specific modifier '" + call.name + "' is not valid on <"
                            + std::string(elementTag) + ">",
                        nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
                }
                continue;
            }

            if (modCtx != ModifierContextKind::Generic && sawGenericInStatement) {
                if (diag != nullptr) {
                    diag->emit(
                        DiagnosticSeverity::Warning,
                        DiagnosticCategory::Modifier,
                        diag_code::kModContextViolation,
                        "Context-specific modifier '" + call.name
                            + "' cannot follow a generic modifier in the same statement",
                        nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
                }
                continue;
            }
            if (modCtx == ModifierContextKind::Generic) {
                sawGenericInStatement = true;
            }

            bool applied = false;
            if (hasCustom) {
                const auto& stack = customModifiers->at(call.name);
                for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                    if (it->handler && it->handler(call, nodeAttributes, resolved)) {
                        applied = true;
                        break;
                    }
                }
            }
            if (!applied && hasBuiltIn) {
                applied = applyBuiltInModifier(call, resolved, /*validateOnly=*/false);
            }
            if (!applied && diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Modifier,
                    diag_code::kModInvalidArgs,
                    "Invalid arguments for modifier '" + call.name + "'",
                    nodeSummary.empty() ? std::nullopt : std::optional<std::string>(nodeSummary));
            }
        }
    };

    for (const auto& ps : contextBucket) {
        executeStatement(ps);
    }
    for (const auto& ps : genericBucket) {
        executeStatement(ps);
    }

    return resolved;
}

bool ImGuiModifierParser::probeSupports(
    std::string_view statement,
    const std::unordered_set<std::string>* customModifierNames) {
    if (statement.empty() || statement.size() > kMaxStyleBytes) {
        return false;
    }
    const ParseChainResult parsed = parseUncached(statement, nullptr, {});
    if (parsed.hadBudgetOrSyntaxError || parsed.calls.empty()) {
        return false;
    }

    ResolvedImGuiStyle dummy;
    for (const auto& call : parsed.calls) {
        if (customModifierNames != nullptr && customModifierNames->contains(call.name)) {
            continue;
        }
        if (!isBuiltInModifier(call.name)) {
            return false;
        }
        if (!applyBuiltInModifier(call, dummy, /*validateOnly=*/true)) {
            return false;
        }
    }
    return true;
}

void ImGuiModifierParser::clearCache() {
    std::lock_guard lock(m_cacheMutex);
    m_lruList.clear();
    m_lruMap.clear();
}

size_t ImGuiModifierParser::cacheSize() const {
    std::lock_guard lock(m_cacheMutex);
    return m_lruList.size();
}

} // namespace fyre::imgui
