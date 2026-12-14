#include "renderer_widgets.hpp"

#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "imgui_internal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace fyre::imgui::detail {

namespace {

int stdStringResizeCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

std::vector<std::string> splitCsvTokens(std::string_view raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t sep = raw.find_first_of(",|", pos);
        const std::string_view tok = SafeAttributes::trimAscii(
            sep == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, sep - pos));
        if (!tok.empty()) {
            out.emplace_back(tok);
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 1;
    }
    return out;
}

std::string joinDates(const std::vector<std::string>& dates) {
    std::string out;
    for (size_t i = 0; i < dates.size(); ++i) {
        if (i > 0) out.append(", ");
        out.append(dates[i]);
    }
    return out;
}

bool isLeapYear(int year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

// Sakamoto's algorithm: returns 0 = Sunday .. 6 = Saturday
int dayOfWeek(int y, int m, int d) noexcept {
    static constexpr int kOffsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) {
        --y;
    }
    return (y + y / 4 - y / 100 + y / 400 + kOffsets[m - 1] + d) % 7;
}

const char* monthName(int month) noexcept {
    static constexpr const char* kNames[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    return kNames[std::clamp(month, 1, 12) - 1];
}

int compareIsoDate(const IsoDate& a, const IsoDate& b) noexcept {
    if (a.year != b.year) return a.year < b.year ? -1 : 1;
    if (a.month != b.month) return a.month < b.month ? -1 : 1;
    if (a.day != b.day) return a.day < b.day ? -1 : 1;
    return 0;
}

std::vector<std::string_view> splitArgsTopLevel(std::string_view sv) {
    std::vector<std::string_view> out;
    int depth = 0;
    char quote = 0;
    size_t start = 0;
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(' || c == '[') {
            ++depth;
        } else if (c == ')' || c == ']') {
            --depth;
        } else if (c == ',' && depth == 0) {
            out.push_back(SafeAttributes::trimAscii(sv.substr(start, i - start)));
            start = i + 1;
        }
    }
    const std::string_view tail = SafeAttributes::trimAscii(sv.substr(start));
    if (!tail.empty()) {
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

ImU32 parseCanvasColor(std::string_view raw, ImU32 fallback) {
    if (const auto c = ImGuiModifierParser::parseColor(stripQuotes(raw)); c.has_value()) {
        return toImU32(*c);
    }
    return fallback;
}

float parseCanvasFloat(std::string_view raw, float fallback) {
    const double d = SafeAttributes::parseFiniteDouble(SafeAttributes::trimAscii(raw), static_cast<double>(fallback), nullptr);
    return static_cast<float>(d);
}

void compileCanvasJsonCommands(const JsonValue& arr, std::vector<ParsedCanvasCommand>& out) {
    const auto* items = arr.asArray();
    if (items == nullptr) {
        return;
    }
    auto numField = [](const JsonValue& obj, const char* key, float defVal) -> float {
        if (const auto* f = obj.field(key); f != nullptr && f->asNumber().has_value() && std::isfinite(*f->asNumber())) {
            return static_cast<float>(*f->asNumber());
        }
        return defVal;
    };
    auto colField = [](const JsonValue& obj, const char* key, ImU32 defCol) -> ImU32 {
        if (const auto* f = obj.field(key); f != nullptr && f->asString() != nullptr) {
            return parseCanvasColor(*f->asString(), defCol);
        }
        return defCol;
    };

    for (const auto& cmd : *items) {
        if (!cmd.isObject()) continue;
        const auto* opVal = cmd.field("op") ? cmd.field("op") : cmd.field("type");
        if (opVal == nullptr || opVal->asString() == nullptr) continue;
        const std::string op = SafeAttributes::toLowerAscii(*opVal->asString());

        if (op == "rect" || op == "fillrect" || op == "strokerect") {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Rect;
            pc.x = numField(cmd, "x", 0.0f);
            pc.y = numField(cmd, "y", 0.0f);
            pc.w = std::max(0.0f, numField(cmd, "w", numField(cmd, "width", 40.0f)));
            pc.h = std::max(0.0f, numField(cmd, "h", numField(cmd, "height", 24.0f)));
            pc.radius = std::max(0.0f, numField(cmd, "radius", numField(cmd, "r", 0.0f)));
            if (op != "strokerect" && (cmd.field("fill") != nullptr || cmd.field("color") != nullptr || op == "fillrect")) {
                pc.hasFill = true;
                pc.fillCol = colField(cmd, cmd.field("fill") ? "fill" : "color", IM_COL32(249, 115, 22, 220));
            }
            if (op == "strokerect" || cmd.field("stroke") != nullptr) {
                pc.hasStroke = true;
                pc.strokeCol = colField(cmd, cmd.field("stroke") ? "stroke" : "color", IM_COL32(148, 163, 184, 240));
                pc.strokeWidth = std::max(0.5f, numField(cmd, "strokeWidth", numField(cmd, "lineWidth", 1.5f)));
            }
            out.push_back(std::move(pc));
        } else if (op == "circle" || op == "strokecircle") {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Circle;
            const bool hasX = (cmd.field("cx") != nullptr || cmd.field("x") != nullptr);
            const bool hasY = (cmd.field("cy") != nullptr || cmd.field("y") != nullptr);
            pc.defaultCenterToHalf = (!hasX || !hasY);
            pc.x = numField(cmd, "cx", numField(cmd, "x", 0.0f));
            pc.y = numField(cmd, "cy", numField(cmd, "y", 0.0f));
            pc.radius = std::max(1.0f, numField(cmd, "r", numField(cmd, "radius", 16.0f)));
            if (op != "strokecircle") {
                pc.hasFill = true;
                pc.fillCol = colField(cmd, cmd.field("fill") ? "fill" : "color", IM_COL32(56, 189, 248, 220));
            }
            if (op == "strokecircle" || cmd.field("stroke") != nullptr) {
                pc.hasStroke = true;
                pc.strokeCol = colField(cmd, cmd.field("stroke") ? "stroke" : "color", IM_COL32(255, 255, 255, 220));
                pc.strokeWidth = std::max(0.5f, numField(cmd, "strokeWidth", numField(cmd, "lineWidth", 1.5f)));
            }
            out.push_back(std::move(pc));
        } else if (op == "line") {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Line;
            pc.x = numField(cmd, "x1", 0.0f);
            pc.y = numField(cmd, "y1", 0.0f);
            pc.defaultX2ToWidth = (cmd.field("x2") == nullptr);
            pc.defaultY2ToHeight = (cmd.field("y2") == nullptr);
            pc.x2 = numField(cmd, "x2", 0.0f);
            pc.y2 = numField(cmd, "y2", 0.0f);
            pc.strokeCol = colField(cmd, cmd.field("stroke") ? "stroke" : "color", IM_COL32(56, 189, 248, 240));
            pc.strokeWidth = std::max(0.5f, numField(cmd, "width", numField(cmd, "lineWidth", 2.0f)));
            out.push_back(std::move(pc));
        } else if (op == "path" || op == "polyline") {
            const auto* ptsVal = cmd.field("points");
            if (ptsVal != nullptr && ptsVal->asArray() != nullptr) {
                ParsedCanvasCommand pc;
                pc.kind = ParsedCanvasCommand::Kind::Polyline;
                for (const auto& pt : *ptsVal->asArray()) {
                    if (const auto* pair = pt.asArray(); pair != nullptr && pair->size() >= 2) {
                        if ((*pair)[0].asNumber().has_value() && (*pair)[1].asNumber().has_value()) {
                            pc.points.emplace_back(
                                static_cast<float>(*(*pair)[0].asNumber()),
                                static_cast<float>(*(*pair)[1].asNumber()));
                        }
                    }
                }
                if (pc.points.size() >= 2) {
                    pc.closed = cmd.field("closed") && cmd.field("closed")->asBool().value_or(false);
                    if (pc.closed && cmd.field("fill") != nullptr && pc.points.size() >= 3) {
                        pc.hasFill = true;
                        pc.fillCol = colField(cmd, "fill", IM_COL32(249, 115, 22, 120));
                    }
                    pc.hasStroke = true;
                    pc.strokeCol = colField(cmd, cmd.field("stroke") ? "stroke" : "color", IM_COL32(56, 189, 248, 255));
                    pc.strokeWidth = std::max(0.5f, numField(cmd, "width", numField(cmd, "lineWidth", 2.0f)));
                    out.push_back(std::move(pc));
                }
            }
        } else if (op == "bars") {
            const auto* valsVal = cmd.field("values");
            if (valsVal != nullptr && valsVal->asArray() != nullptr && !valsVal->asArray()->empty()) {
                ParsedCanvasCommand pc;
                pc.kind = ParsedCanvasCommand::Kind::Bars;
                for (const auto& v : *valsVal->asArray()) {
                    if (v.asNumber().has_value() && std::isfinite(*v.asNumber())) {
                        pc.barValues.push_back(std::max(0.0f, static_cast<float>(*v.asNumber())));
                    }
                }
                if (!pc.barValues.empty()) {
                    pc.fillCol = colField(cmd, cmd.field("fill") ? "fill" : "color", IM_COL32(249, 115, 22, 220));
                    out.push_back(std::move(pc));
                }
            }
        } else if (op == "text") {
            if (const auto* txt = cmd.field("text"); txt != nullptr && txt->asString() != nullptr) {
                ParsedCanvasCommand pc;
                pc.kind = ParsedCanvasCommand::Kind::Text;
                pc.x = numField(cmd, "x", 8.0f);
                pc.y = numField(cmd, "y", 8.0f);
                pc.fillCol = colField(cmd, "color", IM_COL32(226, 232, 240, 240));
                pc.text = *txt->asString();
                out.push_back(std::move(pc));
            }
        }
    }
}

void compileCanvasDslCommands(std::string_view raw, std::vector<ParsedCanvasCommand>& out) {
    size_t cursor = 0;
    while (cursor < raw.size()) {
        size_t semi = raw.find(';', cursor);
        const std::string_view stmt = SafeAttributes::trimAscii(
            semi == std::string_view::npos ? raw.substr(cursor) : raw.substr(cursor, semi - cursor));
        cursor = (semi == std::string_view::npos) ? raw.size() : (semi + 1);
        if (stmt.empty()) continue;

        const size_t lp = stmt.find('(');
        const size_t rp = stmt.rfind(')');
        if (lp == std::string_view::npos || rp == std::string_view::npos || rp <= lp) continue;

        const std::string op = SafeAttributes::toLowerAscii(SafeAttributes::trimAscii(stmt.substr(0, lp)));
        const auto args = splitArgsTopLevel(stmt.substr(lp + 1, rp - lp - 1));

        if ((op == "rect" || op == "fillrect" || op == "bar") && args.size() >= 4) {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Rect;
            pc.x = parseCanvasFloat(args[0], 0.0f);
            pc.y = parseCanvasFloat(args[1], 0.0f);
            pc.w = std::max(0.0f, parseCanvasFloat(args[2], 20.0f));
            pc.h = std::max(0.0f, parseCanvasFloat(args[3], 20.0f));
            pc.hasFill = true;
            pc.fillCol = args.size() >= 5 ? parseCanvasColor(args[4], IM_COL32(249, 115, 22, 220)) : IM_COL32(249, 115, 22, 220);
            pc.radius = args.size() >= 6 ? std::max(0.0f, parseCanvasFloat(args[5], 0.0f)) : 0.0f;
            out.push_back(std::move(pc));
        } else if (op == "strokerect" && args.size() >= 4) {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Rect;
            pc.x = parseCanvasFloat(args[0], 0.0f);
            pc.y = parseCanvasFloat(args[1], 0.0f);
            pc.w = std::max(0.0f, parseCanvasFloat(args[2], 20.0f));
            pc.h = std::max(0.0f, parseCanvasFloat(args[3], 20.0f));
            pc.hasStroke = true;
            pc.strokeCol = args.size() >= 5 ? parseCanvasColor(args[4], IM_COL32(148, 163, 184, 240)) : IM_COL32(148, 163, 184, 240);
            pc.strokeWidth = args.size() >= 6 ? std::max(0.5f, parseCanvasFloat(args[5], 1.5f)) : 1.5f;
            pc.radius = args.size() >= 7 ? std::max(0.0f, parseCanvasFloat(args[6], 0.0f)) : 0.0f;
            out.push_back(std::move(pc));
        } else if ((op == "circle" || op == "strokecircle") && args.size() >= 3) {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Circle;
            pc.x = parseCanvasFloat(args[0], 0.0f);
            pc.y = parseCanvasFloat(args[1], 0.0f);
            pc.radius = std::max(1.0f, parseCanvasFloat(args[2], 12.0f));
            const ImU32 col = args.size() >= 4 ? parseCanvasColor(args[3], IM_COL32(56, 189, 248, 230)) : IM_COL32(56, 189, 248, 230);
            if (op == "strokecircle") {
                pc.hasStroke = true;
                pc.strokeCol = col;
                pc.strokeWidth = args.size() >= 5 ? std::max(0.5f, parseCanvasFloat(args[4], 2.0f)) : 2.0f;
            } else {
                pc.hasFill = true;
                pc.fillCol = col;
            }
            out.push_back(std::move(pc));
        } else if (op == "line" && args.size() >= 4) {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Line;
            pc.x = parseCanvasFloat(args[0], 0.0f);
            pc.y = parseCanvasFloat(args[1], 0.0f);
            pc.x2 = parseCanvasFloat(args[2], 0.0f);
            pc.y2 = parseCanvasFloat(args[3], 0.0f);
            pc.strokeCol = args.size() >= 5 ? parseCanvasColor(args[4], IM_COL32(56, 189, 248, 240)) : IM_COL32(56, 189, 248, 240);
            pc.strokeWidth = args.size() >= 6 ? std::max(0.5f, parseCanvasFloat(args[5], 2.0f)) : 2.0f;
            out.push_back(std::move(pc));
        } else if ((op == "path" || op == "polyline") && args.size() >= 4) {
            size_t numEnd = args.size();
            ImU32 col = IM_COL32(56, 189, 248, 255);
            float sw = 2.0f;
            if (numEnd >= 2 && ImGuiModifierParser::parseColor(stripQuotes(args[numEnd - 2])).has_value()) {
                col = parseCanvasColor(args[numEnd - 2], col);
                sw = std::max(0.5f, parseCanvasFloat(args[numEnd - 1], 2.0f));
                numEnd -= 2;
            } else if (numEnd >= 1 && ImGuiModifierParser::parseColor(stripQuotes(args[numEnd - 1])).has_value()) {
                col = parseCanvasColor(args[numEnd - 1], col);
                numEnd -= 1;
            }
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Polyline;
            pc.hasStroke = true;
            pc.strokeCol = col;
            pc.strokeWidth = sw;
            for (size_t i = 0; i + 1 < numEnd; i += 2) {
                pc.points.emplace_back(parseCanvasFloat(args[i], 0.0f), parseCanvasFloat(args[i + 1], 0.0f));
            }
            if (pc.points.size() >= 2) {
                out.push_back(std::move(pc));
            }
        } else if (op == "text" && args.size() >= 3) {
            ParsedCanvasCommand pc;
            pc.kind = ParsedCanvasCommand::Kind::Text;
            pc.x = parseCanvasFloat(args[0], 8.0f);
            pc.y = parseCanvasFloat(args[1], 8.0f);
            pc.text = stripQuotes(args[2]);
            pc.fillCol = args.size() >= 4 ? parseCanvasColor(args[3], IM_COL32(226, 232, 240, 240)) : IM_COL32(226, 232, 240, 240);
            out.push_back(std::move(pc));
        }
    }
}

std::vector<ParsedMarkdownSpan> parseMarkdownInlineSpans(std::string_view line) {
    std::vector<ParsedMarkdownSpan> spans;
    size_t pos = 0;
    while (pos < line.size()) {
        if (line[pos] == '`') {
            const size_t end = line.find('`', pos + 1);
            if (end != std::string_view::npos && end > pos + 1) {
                spans.push_back({ParsedMarkdownSpan::Kind::Code, std::string(line.substr(pos + 1, end - pos - 1))});
                pos = end + 1;
                continue;
            }
        }
        if (pos + 1 < line.size() && line[pos] == '*' && line[pos + 1] == '*') {
            const size_t end = line.find("**", pos + 2);
            if (end != std::string_view::npos && end > pos + 2) {
                spans.push_back({ParsedMarkdownSpan::Kind::Bold, std::string(line.substr(pos + 2, end - pos - 2))});
                pos = end + 2;
                continue;
            }
        }
        if (line[pos] == '*') {
            const size_t end = line.find('*', pos + 1);
            if (end != std::string_view::npos && end > pos + 1) {
                spans.push_back({ParsedMarkdownSpan::Kind::Italic, std::string(line.substr(pos + 1, end - pos - 1))});
                pos = end + 1;
                continue;
            }
        }

        size_t next = pos + 1;
        while (next < line.size() && line[next] != '`' && line[next] != '*') {
            ++next;
        }
        spans.push_back({ParsedMarkdownSpan::Kind::Plain, std::string(line.substr(pos, next - pos))});
        pos = next;
    }
    return spans;
}

void renderCompiledMarkdownSpans(const std::vector<ParsedMarkdownSpan>& spans, const RenderContext& ctx) {
    if (spans.empty()) {
        return;
    }
    if (spans.size() == 1 && spans[0].kind == ParsedMarkdownSpan::Kind::Plain) {
        ImGui::TextWrapped("%s", spans[0].text.c_str());
        return;
    }

    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float maxRightX = (win != nullptr)
        ? win->WorkRect.Max.x
        : (ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x);

    bool firstSegmentOnLine = true;
    auto emitChunk = [&](ParsedMarkdownSpan::Kind kind, std::string_view chunk) {
        if (chunk.empty()) return;

        ImFont* font = nullptr;
        float fontSz = 0.0f;
        bool pushedFont = false;
        if (kind == ParsedMarkdownSpan::Kind::Bold && ctx.uiFonts.bold != nullptr) {
            font = ctx.uiFonts.bold;
        } else if (kind == ParsedMarkdownSpan::Kind::Italic && ctx.uiFonts.italic != nullptr) {
            font = ctx.uiFonts.italic;
        } else if (kind == ParsedMarkdownSpan::Kind::Code && ctx.uiFonts.monospace != nullptr) {
            font = ctx.uiFonts.monospace;
            fontSz = std::max(12.0f, ImGui::GetStyle().FontSizeBase - 1.5f);
        }
        if (font != nullptr) {
            ImGui::PushFont(font, fontSz);
            pushedFont = true;
        }

        const ImVec2 tsz = ImGui::CalcTextSize(chunk.data(), chunk.data() + chunk.size());
        const float extraW = (kind == ParsedMarkdownSpan::Kind::Code) ? 8.0f : 0.0f;
        if (!firstSegmentOnLine) {
            const float nextLeft = ImGui::GetItemRectMax().x;
            if (nextLeft + tsz.x + extraW <= maxRightX) {
                ImGui::SameLine(0.0f, 0.0f);
            } else {
                while (!chunk.empty() && chunk.front() == ' ') {
                    chunk.remove_prefix(1);
                }
                if (chunk.empty()) {
                    if (pushedFont) ImGui::PopFont();
                    return;
                }
            }
        }

        if (kind == ParsedMarkdownSpan::Kind::Code) {
            const ImVec2 csz = ImGui::CalcTextSize(chunk.data(), chunk.data() + chunk.size());
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 pad(4.0f, 1.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImU32 pillBg = ctx.darkMode ? IM_COL32(30, 41, 59, 235) : IM_COL32(226, 232, 240, 235);
            const ImU32 pillFg = ctx.darkMode ? IM_COL32(125, 211, 252, 255) : IM_COL32(3, 105, 161, 255);
            dl->AddRectFilled(
                ImVec2(p.x, p.y),
                ImVec2(p.x + csz.x + pad.x * 2.0f, p.y + csz.y + pad.y * 2.0f),
                pillBg,
                4.0f);
            dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), pillFg, chunk.data(), chunk.data() + chunk.size());
            ImGui::Dummy(ImVec2(csz.x + pad.x * 2.0f, csz.y + pad.y * 2.0f));
        } else {
            ImGui::TextUnformatted(chunk.data(), chunk.data() + chunk.size());
        }

        if (pushedFont) {
            ImGui::PopFont();
        }
        firstSegmentOnLine = false;
    };

    for (const auto& sp : spans) {
        if (sp.kind == ParsedMarkdownSpan::Kind::Code) {
            emitChunk(sp.kind, sp.text);
            continue;
        }
        size_t p = 0;
        while (p < sp.text.size()) {
            size_t end = p;
            if (sp.text[p] == ' ') {
                while (end < sp.text.size() && sp.text[end] == ' ') ++end;
            } else {
                while (end < sp.text.size() && sp.text[end] != ' ') ++end;
                while (end < sp.text.size() && sp.text[end] == ' ') ++end;
            }
            emitChunk(sp.kind, std::string_view(sp.text).substr(p, end - p));
            p = end;
        }
    }
}

} // namespace

ImVec4 toImVec4(const RgbaColor& c) noexcept {
    return ImVec4(c.r, c.g, c.b, c.a);
}

ImU32 toImU32(const RgbaColor& c) noexcept {
    return ImGui::ColorConvertFloat4ToU32(toImVec4(c));
}

std::string sanitizeImGuiLabel(std::string_view raw) {
    // Fast scan: if no "##" exists anywhere, copy directly without extra work.
    if (raw.find("##") == std::string_view::npos) {
        return std::string(raw);
    }
    std::string out;
    out.reserve(raw.size() + 8u);
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '#' && !out.empty() && out.back() == '#') {
            out.push_back(' ');
        }
        out.push_back(raw[i]);
    }
    return out;
}

std::string formatSafeWidgetLabel(
    std::string_view visibleText,
    std::string_view suffixTag,
    bridge::NodeId id) {
    std::string out = sanitizeImGuiLabel(visibleText);
    out.append("##");
    out.append(suffixTag);
    out.push_back('_');
    char numBuf[32];
    std::snprintf(numBuf, sizeof(numBuf), "%llu", static_cast<unsigned long long>(id));
    out.append(numBuf);
    return out;
}

std::string rgbaToHexPreservingAlpha(const float rgba[4]) {
    const auto toByte = [](float f) -> unsigned {
        return static_cast<unsigned>(std::clamp(std::lround(f * 255.0f), 0l, 255l));
    };
    const unsigned r = toByte(rgba[0]);
    const unsigned g = toByte(rgba[1]);
    const unsigned b = toByte(rgba[2]);
    const unsigned a = toByte(rgba[3]);
    char buf[16];
    if (a < 255u) {
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", r, g, b, a);
    } else {
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    }
    return std::string(buf);
}

bool inputTextStdString(const char* label, std::string& value, ImGuiInputTextFlags flags) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputText(label, value.data(), value.capacity() + 1, flags, stdStringResizeCallback, &value);
}

bool inputTextWithHintStdString(
    const char* label,
    const char* hint,
    std::string& value,
    ImGuiInputTextFlags flags) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputTextWithHint(
        label,
        hint,
        value.data(),
        value.capacity() + 1,
        flags,
        stdStringResizeCallback,
        &value);
}

bool inputTextMultilineStdString(
    const char* label,
    std::string& value,
    const ImVec2& size,
    ImGuiInputTextFlags flags) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputTextMultiline(
        label,
        value.data(),
        value.capacity() + 1,
        size,
        flags,
        stdStringResizeCallback,
        &value);
}

float computeLabeledItemWidth(
    std::string_view label,
    std::optional<float> styleWidth,
    float extraTrailingWidth) {
    const float avail = std::max(60.0f, ImGui::GetContentRegionAvail().x - extraTrailingWidth);
    if (styleWidth.has_value()) {
        return std::max(40.0f, std::min(*styleWidth, avail));
    }
    if (label.empty() || label.starts_with("##")) {
        return avail;
    }
    const size_t hashPos = label.find("##");
    const std::string_view visible = (hashPos == std::string_view::npos) ? label : label.substr(0, hashPos);
    if (visible.empty()) {
        return avail;
    }
    const float labelW = ImGui::CalcTextSize(visible.data(), visible.data() + visible.size()).x
        + ImGui::GetStyle().ItemInnerSpacing.x + 2.0f;
    const float maxForLabel = std::max(60.0f, avail - labelW);
    return std::min(maxForLabel, std::max(80.0f, avail * 0.68f));
}

bool renderToggleSwitch(
    const char* idStr,
    const std::string& label,
    bool& checked,
    float& animState,
    const ResolvedImGuiStyle& style,
    const RenderContext& ctx) {
    const float frameH = ImGui::GetFrameHeight();
    const float trackH = std::max(18.0f, frameH * 0.82f);
    const float trackW = trackH * 1.88f;
    const float radius = trackH * 0.5f;

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float yOffset = std::max(0.0f, (frameH - trackH) * 0.5f);
    const ImVec2 trackMin(pos.x, pos.y + yOffset);
    const ImVec2 trackMax(pos.x + trackW, pos.y + yOffset + trackH);

    bool toggled = false;
    ImGui::BeginGroup();
    if (ImGui::InvisibleButton(idStr, ImVec2(trackW, frameH))) {
        checked = !checked;
        toggled = true;
    }
    const bool hovered = ImGui::IsItemHovered();

    const float target = checked ? 1.0f : 0.0f;
    if (ctx.reducedMotion) {
        animState = target;
    } else {
        const float speed = std::clamp(ctx.deltaSeconds * 14.0f, 0.0f, 1.0f);
        animState += (target - animState) * speed;
        if (std::abs(target - animState) < 0.01f) {
            animState = target;
        }
    }

    const RgbaColor accent = style.accentColor.value_or(RgbaColor{0.976f, 0.451f, 0.086f, 1.0f});
    const RgbaColor offBg = ctx.darkMode
        ? RgbaColor{0.20f, 0.26f, 0.36f, 1.0f}
        : RgbaColor{0.76f, 0.80f, 0.86f, 1.0f};
    const RgbaColor trackCol{
        offBg.r + (accent.r - offBg.r) * animState + (hovered ? 0.05f : 0.0f),
        offBg.g + (accent.g - offBg.g) * animState + (hovered ? 0.05f : 0.0f),
        offBg.b + (accent.b - offBg.b) * animState + (hovered ? 0.05f : 0.0f),
        1.0f,
    };

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(
        trackMin,
        trackMax,
        toImU32({
            std::clamp(trackCol.r, 0.0f, 1.0f),
            std::clamp(trackCol.g, 0.0f, 1.0f),
            std::clamp(trackCol.b, 0.0f, 1.0f),
            1.0f,
        }),
        radius);
    dl->AddRect(
        trackMin,
        trackMax,
        ctx.darkMode ? IM_COL32(255, 255, 255, 36) : IM_COL32(15, 23, 42, 42),
        radius,
        0,
        1.0f);

    const float thumbPad = 2.5f;
    const float thumbR = radius - thumbPad;
    const float thumbCenterX = trackMin.x + radius + animState * (trackW - radius * 2.0f);
    const float thumbCenterY = trackMin.y + radius;
    dl->AddCircleFilled(ImVec2(thumbCenterX, thumbCenterY + 0.5f), thumbR, IM_COL32(0, 0, 0, 55), 24);
    dl->AddCircleFilled(ImVec2(thumbCenterX, thumbCenterY), thumbR, IM_COL32(255, 255, 255, 255), 24);

    if (!label.empty()) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x + 4.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label.c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            checked = !checked;
            toggled = true;
        }
    }
    ImGui::EndGroup();
    return toggled;
}

IsoDate todayIsoDate() noexcept {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#if defined(_WIN32)
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    return IsoDate{
        std::clamp(tmBuf.tm_year + 1900, 1900, 2100),
        std::clamp(tmBuf.tm_mon + 1, 1, 12),
        std::clamp(tmBuf.tm_mday, 1, 31),
    };
}

int daysInMonth(int year, int month) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 30;
    if (month == 2 && isLeapYear(year)) return 29;
    return kDays[month - 1];
}

bool parseIsoDate(std::string_view sv, IsoDate& out) noexcept {
    sv = SafeAttributes::trimAscii(sv);
    if (sv.size() != 10 || sv[4] != '-' || sv[7] != '-') {
        return false;
    }
    auto parseDigits = [](std::string_view seg, int& dst) -> bool {
        int val = 0;
        for (char c : seg) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        dst = val;
        return true;
    };
    int y = 0, m = 0, d = 0;
    if (!parseDigits(sv.substr(0, 4), y) || !parseDigits(sv.substr(5, 2), m) || !parseDigits(sv.substr(8, 2), d)) {
        return false;
    }
    if (y < 1900 || y > 2100 || m < 1 || m > 12) {
        return false;
    }
    if (d < 1 || d > daysInMonth(y, m)) {
        return false;
    }
    out = IsoDate{y, m, d};
    return true;
}

std::string formatIsoDate(const IsoDate& d) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", d.year, d.month, d.day);
    return std::string(buf);
}

std::string renderDatePickerControl(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx,
    bool isMulti,
    std::string& editBuf,
    DatePickerPopupState& popupState) {
    const std::string label(node.attribute("label").value_or(isMulti ? "Dates" : "Date"));
    const IsoDate today = todayIsoDate();
    const std::string todayStr = formatIsoDate(today);
    const auto& effState = node.displayedControlState();

    std::vector<std::string> authoritativeList;
    std::string authoritativeText;
    if (isMulti) {
        if (effState.tag == bridge::ControlStateSchema::MultiDate) {
            authoritativeList = effState.listValues;
        } else {
            const auto rawAttr = node.attribute("values").has_value()
                ? *node.attribute("values")
                : node.attribute("value").value_or(todayStr);
            authoritativeList = splitCsvTokens(rawAttr);
        }
        authoritativeText = joinDates(authoritativeList);
    } else {
        authoritativeText = (effState.tag == bridge::ControlStateSchema::Date)
            ? effState.textValue
            : std::string(node.attribute("value").value_or(todayStr));
        if (!authoritativeText.empty()) {
            authoritativeList.push_back(authoritativeText);
        }
    }

    std::optional<IsoDate> minBound;
    std::optional<IsoDate> maxBound;
    if (const auto minAttr = node.attribute("min"); minAttr.has_value()) {
        IsoDate parsed;
        if (parseIsoDate(*minAttr, parsed)) minBound = parsed;
    }
    if (const auto maxAttr = node.attribute("max"); maxAttr.has_value()) {
        IsoDate parsed;
        if (parseIsoDate(*maxAttr, parsed)) maxBound = parsed;
    }

    auto inBounds = [&](const IsoDate& d) -> bool {
        if (minBound.has_value() && compareIsoDate(d, *minBound) < 0) return false;
        if (maxBound.has_value() && compareIsoDate(d, *maxBound) > 0) return false;
        return true;
    };

    if (!popupState.initialized) {
        IsoDate seed = today;
        if (!authoritativeList.empty()) {
            (void)parseIsoDate(authoritativeList.front(), seed);
        }
        popupState.viewYear = seed.year;
        popupState.viewMonth = seed.month;
        popupState.initialized = true;
    }

    char inputIdBuf[48];
    std::snprintf(inputIdBuf, sizeof(inputIdBuf), "##date_in_%llu", static_cast<unsigned long long>(node.id));
    const ImGuiID widgetId = ImGui::GetID(inputIdBuf);
    const bool isActive = (ImGui::GetActiveID() == widgetId);
    if (!isActive && editBuf != authoritativeText) {
        editBuf = authoritativeText;
        popupState.validationError.clear();
    }

    const float calBtnW = ImGui::CalcTextSize("Cal").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemInnerSpacing.x;
    const float fieldW = computeLabeledItemWidth(label, style.width, calBtnW);

    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(fieldW);
    const bool edited = inputTextWithHintStdString(
        inputIdBuf,
        isMulti ? "YYYY-MM-DD, YYYY-MM-DD" : "YYYY-MM-DD",
        editBuf);

    if (edited) {
        if (isMulti) {
            const auto tokens = splitCsvTokens(editBuf);
            std::vector<std::string> validDates;
            bool allValid = true;
            for (const auto& tok : tokens) {
                IsoDate d;
                if (parseIsoDate(tok, d) && inBounds(d)) {
                    const std::string norm = formatIsoDate(d);
                    if (std::find(validDates.begin(), validDates.end(), norm) == validDates.end()) {
                        validDates.push_back(norm);
                    }
                } else {
                    allValid = false;
                }
            }
            if (allValid) {
                popupState.validationError.clear();
                ctx.dispatchEditControl(node, bridge::ControlState::multiDate(validDates));
                if (!validDates.empty()) {
                    IsoDate firstD;
                    if (parseIsoDate(validDates.front(), firstD)) {
                        popupState.viewYear = firstD.year;
                        popupState.viewMonth = firstD.month;
                    }
                }
            } else {
                popupState.validationError = "Use YYYY-MM-DD (comma-separated)";
            }
        } else {
            IsoDate d;
            if (parseIsoDate(editBuf, d) && inBounds(d)) {
                popupState.validationError.clear();
                const std::string norm = formatIsoDate(d);
                popupState.viewYear = d.year;
                popupState.viewMonth = d.month;
                ctx.dispatchEditControl(node, bridge::ControlState::date(norm));
            } else {
                popupState.validationError = "Expected valid YYYY-MM-DD";
            }
        }
    }

    char popupIdBuf[48];
    std::snprintf(popupIdBuf, sizeof(popupIdBuf), "##date_cal_%llu", static_cast<unsigned long long>(node.id));
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (ImGui::Button("Cal")) {
        ImGui::OpenPopup(popupIdBuf);
    }
    if (!label.empty()) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label.c_str());
    }

    if (!popupState.validationError.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.36f, 0.36f, 1.0f), "%s", popupState.validationError.c_str());
    }

    if (ImGui::BeginPopup(popupIdBuf)) {
        if (ImGui::SmallButton("<<")) {
            popupState.viewYear = std::max(1900, popupState.viewYear - 1);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("<")) {
            if (--popupState.viewMonth < 1) {
                popupState.viewMonth = 12;
                popupState.viewYear = std::max(1900, popupState.viewYear - 1);
            }
        }
        ImGui::SameLine();
        char hdr[48];
        std::snprintf(hdr, sizeof(hdr), "%s %04d", monthName(popupState.viewMonth), popupState.viewYear);
        ImGui::TextUnformatted(hdr);
        ImGui::SameLine();
        if (ImGui::SmallButton(">")) {
            if (++popupState.viewMonth > 12) {
                popupState.viewMonth = 1;
                popupState.viewYear = std::min(2100, popupState.viewYear + 1);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(">>")) {
            popupState.viewYear = std::min(2100, popupState.viewYear + 1);
        }
        ImGui::Separator();

        if (ImGui::BeginTable("##CalGrid", 7, ImGuiTableFlags_SizingFixedFit)) {
            static constexpr const char* kDow[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
            for (const char* dname : kDow) {
                ImGui::TableSetupColumn(dname, ImGuiTableColumnFlags_WidthFixed, 28.0f);
            }
            ImGui::TableHeadersRow();

            const int firstDow = dayOfWeek(popupState.viewYear, popupState.viewMonth, 1);
            const int totalDays = daysInMonth(popupState.viewYear, popupState.viewMonth);
            int cell = 0;
            ImGui::TableNextRow();
            for (int blank = 0; blank < firstDow; ++blank, ++cell) {
                ImGui::TableSetColumnIndex(cell);
                ImGui::Dummy(ImVec2(24.0f, 20.0f));
            }
            for (int day = 1; day <= totalDays; ++day) {
                if (cell > 0 && cell % 7 == 0) {
                    ImGui::TableNextRow();
                }
                ImGui::TableSetColumnIndex(cell % 7);
                const IsoDate cur{popupState.viewYear, popupState.viewMonth, day};
                const std::string curStr = formatIsoDate(cur);
                const bool selected = std::find(authoritativeList.begin(), authoritativeList.end(), curStr) != authoritativeList.end();
                const bool allowed = inBounds(cur);

                if (!allowed) ImGui::BeginDisabled(true);
                if (selected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.95f, 0.44f, 0.10f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                }
                char dLabel[16];
                std::snprintf(dLabel, sizeof(dLabel), "%d##d%d", day, day);
                if (ImGui::Button(dLabel, ImVec2(26.0f, 22.0f))) {
                    popupState.validationError.clear();
                    if (isMulti) {
                        auto updated = authoritativeList;
                        const auto it = std::find(updated.begin(), updated.end(), curStr);
                        if (it != updated.end()) {
                            updated.erase(it);
                        } else {
                            updated.push_back(curStr);
                            std::sort(updated.begin(), updated.end());
                        }
                        editBuf = joinDates(updated);
                        ctx.dispatchEditControl(node, bridge::ControlState::multiDate(updated));
                    } else {
                        editBuf = curStr;
                        ctx.dispatchEditControl(node, bridge::ControlState::date(curStr));
                        ImGui::CloseCurrentPopup();
                    }
                }
                if (selected) {
                    ImGui::PopStyleColor(2);
                }
                if (!allowed) ImGui::EndDisabled();
                ++cell;
            }
            ImGui::EndTable();
        }

        ImGui::Separator();
        char todayBtnLabel[48];
        std::snprintf(todayBtnLabel, sizeof(todayBtnLabel), "Today (%s)", todayStr.c_str());
        if (ImGui::SmallButton(todayBtnLabel)) {
            popupState.viewYear = today.year;
            popupState.viewMonth = today.month;
            popupState.validationError.clear();
            if (inBounds(today)) {
                if (isMulti) {
                    auto updated = authoritativeList;
                    if (std::find(updated.begin(), updated.end(), todayStr) == updated.end()) {
                        updated.push_back(todayStr);
                        std::sort(updated.begin(), updated.end());
                    }
                    editBuf = joinDates(updated);
                    ctx.dispatchEditControl(node, bridge::ControlState::multiDate(updated));
                } else {
                    editBuf = todayStr;
                    ctx.dispatchEditControl(node, bridge::ControlState::date(todayStr));
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        if (isMulti) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) {
                editBuf.clear();
                popupState.validationError.clear();
                ctx.dispatchEditControl(node, bridge::ControlState::multiDate({}));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Done")) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    ImGui::EndGroup();
    return editBuf;
}

void renderCanvasWidget(
    const FyreNode& node,
    const ResolvedImGuiStyle& style,
    RenderContext& ctx,
    CachedCanvasData& cache,
    float w,
    float h) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 endPos(pos.x + w, pos.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float rounding = style.cornerRadius.value_or(8.0f);
    const ImU32 bgCol = style.bgColor.has_value()
        ? toImU32(*style.bgColor)
        : (ctx.darkMode ? IM_COL32(18, 24, 38, 255) : IM_COL32(241, 245, 249, 255));
    const ImU32 borderCol = style.borderColor.has_value()
        ? toImU32(*style.borderColor)
        : (ctx.darkMode ? IM_COL32(72, 88, 118, 220) : IM_COL32(186, 198, 214, 255));

    dl->AddRectFilled(pos, endPos, bgCol, rounding);
    dl->PushClipRect(pos, endPos, true);

    if (!cache.valid || cache.styleRevision != node.styleRevision) {
        cache.commands.clear();
        if (const auto cmds = node.attribute("commands"); cmds.has_value() && !cmds->empty()) {
            const std::string_view trimmed = SafeAttributes::trimAscii(*cmds);
            if (!trimmed.empty() && trimmed.front() == '[') {
                if (const auto parsed = parseJson(trimmed); parsed.has_value() && parsed->isArray()) {
                    compileCanvasJsonCommands(*parsed, cache.commands);
                }
            } else {
                compileCanvasDslCommands(trimmed, cache.commands);
            }
        }
        cache.styleRevision = node.styleRevision;
        cache.valid = true;
    }

    bool drewContent = !cache.commands.empty();
    std::vector<ImVec2> scratchPts;
    for (const auto& cmd : cache.commands) {
        switch (cmd.kind) {
        case ParsedCanvasCommand::Kind::Rect: {
            const ImVec2 p0(pos.x + cmd.x, pos.y + cmd.y);
            const ImVec2 p1(p0.x + cmd.w, p0.y + cmd.h);
            if (cmd.hasFill) dl->AddRectFilled(p0, p1, cmd.fillCol, cmd.radius);
            if (cmd.hasStroke) dl->AddRect(p0, p1, cmd.strokeCol, cmd.radius, 0, cmd.strokeWidth);
            break;
        }
        case ParsedCanvasCommand::Kind::Circle: {
            const float cx = cmd.defaultCenterToHalf ? (w * 0.5f) : cmd.x;
            const float cy = cmd.defaultCenterToHalf ? (h * 0.5f) : cmd.y;
            const ImVec2 c(pos.x + cx, pos.y + cy);
            if (cmd.hasFill) dl->AddCircleFilled(c, cmd.radius, cmd.fillCol, 28);
            if (cmd.hasStroke) dl->AddCircle(c, cmd.radius, cmd.strokeCol, 28, cmd.strokeWidth);
            break;
        }
        case ParsedCanvasCommand::Kind::Line: {
            const float x2 = cmd.defaultX2ToWidth ? w : cmd.x2;
            const float y2 = cmd.defaultY2ToHeight ? h : cmd.y2;
            dl->AddLine(ImVec2(pos.x + cmd.x, pos.y + cmd.y), ImVec2(pos.x + x2, pos.y + y2), cmd.strokeCol, cmd.strokeWidth);
            break;
        }
        case ParsedCanvasCommand::Kind::Polyline: {
            scratchPts.clear();
            scratchPts.reserve(cmd.points.size());
            for (const ImVec2& pt : cmd.points) {
                scratchPts.emplace_back(pos.x + pt.x, pos.y + pt.y);
            }
            if (cmd.hasFill && scratchPts.size() >= 3) {
                dl->AddConvexPolyFilled(scratchPts.data(), static_cast<int>(scratchPts.size()), cmd.fillCol);
            }
            if (cmd.hasStroke && scratchPts.size() >= 2) {
                dl->AddPolyline(
                    scratchPts.data(),
                    static_cast<int>(scratchPts.size()),
                    cmd.strokeCol,
                    cmd.closed ? ImDrawFlags_Closed : 0,
                    cmd.strokeWidth);
            }
            break;
        }
        case ParsedCanvasCommand::Kind::Bars: {
            if (!cmd.barValues.empty()) {
                float maxV = 1.0f;
                for (float fv : cmd.barValues) maxV = std::max(maxV, fv);
                const float pad = 12.0f;
                const float innerW = std::max(8.0f, w - pad * 2.0f);
                const float innerH = std::max(8.0f, h - pad * 2.0f);
                const float gap = 6.0f;
                const float barW = std::max(
                    4.0f,
                    (innerW - gap * static_cast<float>(cmd.barValues.size() - 1))
                        / static_cast<float>(cmd.barValues.size()));
                for (size_t i = 0; i < cmd.barValues.size(); ++i) {
                    const float bh = (cmd.barValues[i] / maxV) * innerH;
                    const float bx = pos.x + pad + static_cast<float>(i) * (barW + gap);
                    const float by = pos.y + h - pad - bh;
                    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + barW, pos.y + h - pad), cmd.fillCol, 3.0f);
                }
            }
            break;
        }
        case ParsedCanvasCommand::Kind::Text:
            dl->AddText(ImVec2(pos.x + cmd.x, pos.y + cmd.y), cmd.fillCol, cmd.text.c_str());
            break;
        }
    }

    // Declarative shape children positioned inside the Canvas via x/y/cx/cy
    for (bridge::NodeId cid : node.childIds) {
        const FyreNode* ch = ctx.findNode(cid);
        if (ch == nullptr || ch->kind != bridge::NodeKind::Element) continue;
        const std::string_view ctag = ch->tagName;
        const float cx = parseCanvasFloat(ch->attribute("x").value_or(ch->attribute("cx").value_or("12")), 12.0f);
        const float cy = parseCanvasFloat(ch->attribute("y").value_or(ch->attribute("cy").value_or("12")), 12.0f);
        const float cw = parseCanvasFloat(ch->attribute("width").value_or("48"), 48.0f);
        const float chh = parseCanvasFloat(ch->attribute("height").value_or("32"), 32.0f);
        const ImU32 fill = parseCanvasColor(ch->attribute("fill").value_or("#f97316"), IM_COL32(249, 115, 22, 220));
        const bool hasStroke = ch->attribute("stroke").has_value();
        const ImU32 stroke = hasStroke ? parseCanvasColor(*ch->attribute("stroke"), IM_COL32(255, 255, 255, 220)) : 0u;
        const float sw = parseCanvasFloat(ch->attribute("strokeWidth").value_or("1.5"), 1.5f);

        if (ctag == "Circle") {
            const float rad = parseCanvasFloat(ch->attribute("radius").value_or(""), std::min(cw, chh) * 0.5f);
            const ImVec2 c(pos.x + cx, pos.y + cy);
            dl->AddCircleFilled(c, rad, fill, 28);
            if (hasStroke) dl->AddCircle(c, rad, stroke, 28, sw);
            drewContent = true;
        } else if (ctag == "Rectangle" || ctag == "RoundedRectangle" || ctag == "Capsule") {
            float rad = 0.0f;
            if (ctag == "RoundedRectangle") {
                rad = parseCanvasFloat(ch->attribute("cornerRadius").value_or("8"), 8.0f);
            } else if (ctag == "Capsule") {
                rad = chh * 0.5f;
            }
            const ImVec2 p0(pos.x + cx, pos.y + cy);
            const ImVec2 p1(p0.x + cw, p0.y + chh);
            dl->AddRectFilled(p0, p1, fill, rad);
            if (hasStroke) dl->AddRect(p0, p1, stroke, rad, 0, sw);
            drewContent = true;
        }
    }

    if (!drewContent) {
        const ImU32 gridCol = ctx.darkMode ? IM_COL32(51, 65, 85, 90) : IM_COL32(203, 213, 225, 140);
        for (float gx = 24.0f; gx < w; gx += 24.0f) {
            dl->AddLine(ImVec2(pos.x + gx, pos.y), ImVec2(pos.x + gx, endPos.y), gridCol, 1.0f);
        }
        for (float gy = 24.0f; gy < h; gy += 24.0f) {
            dl->AddLine(ImVec2(pos.x, pos.y + gy), ImVec2(endPos.x, pos.y + gy), gridCol, 1.0f);
        }
    }

    dl->PopClipRect();
    dl->AddRect(pos, endPos, borderCol, rounding, 0, style.borderSize.value_or(1.5f));
}

void renderMarkdownBlock(
    std::string_view markdown,
    const ResolvedImGuiStyle&,
    const RenderContext& ctx,
    CachedMarkdownData& cache) {
    const size_t hash = std::hash<std::string_view>{}(markdown);
    if (!cache.valid || cache.contentHash != hash) {
        cache.blocks.clear();
        size_t lineStart = 0;
        while (lineStart <= markdown.size()) {
            const size_t nl = markdown.find('\n', lineStart);
            const std::string_view rawLine = (nl == std::string_view::npos)
                ? markdown.substr(lineStart)
                : markdown.substr(lineStart, nl - lineStart);
            const std::string_view line = SafeAttributes::trimAscii(rawLine);

            ParsedMarkdownBlock blk;
            if (line.empty()) {
                blk.kind = ParsedMarkdownBlock::Kind::Blank;
            } else if (line == "---" || line == "***") {
                blk.kind = ParsedMarkdownBlock::Kind::Separator;
            } else if (line.starts_with("### ")) {
                blk.kind = ParsedMarkdownBlock::Kind::Heading;
                blk.level = 3;
                blk.headingText = std::string(line.substr(4));
            } else if (line.starts_with("## ")) {
                blk.kind = ParsedMarkdownBlock::Kind::Heading;
                blk.level = 2;
                blk.headingText = std::string(line.substr(3));
            } else if (line.starts_with("# ")) {
                blk.kind = ParsedMarkdownBlock::Kind::Heading;
                blk.level = 1;
                blk.headingText = std::string(line.substr(2));
            } else if (line.starts_with("- ") || line.starts_with("* ")) {
                blk.kind = ParsedMarkdownBlock::Kind::Bullet;
                blk.spans = parseMarkdownInlineSpans(line.substr(2));
            } else {
                blk.kind = ParsedMarkdownBlock::Kind::Paragraph;
                blk.spans = parseMarkdownInlineSpans(line);
            }
            cache.blocks.push_back(std::move(blk));

            if (nl == std::string_view::npos) {
                break;
            }
            lineStart = nl + 1;
        }
        cache.contentHash = hash;
        cache.valid = true;
    }

    ImGui::BeginGroup();
    const float baseSz = ImGui::GetStyle().FontSizeBase;
    for (const auto& blk : cache.blocks) {
        switch (blk.kind) {
        case ParsedMarkdownBlock::Kind::Blank:
            ImGui::Dummy(ImVec2(0.0f, 3.0f));
            break;
        case ParsedMarkdownBlock::Kind::Separator:
            ImGui::Separator();
            break;
        case ParsedMarkdownBlock::Kind::Heading: {
            const float mul = (blk.level == 1) ? 1.40f : (blk.level == 2 ? 1.24f : 1.12f);
            ImGui::PushFont(ctx.uiFonts.bold, baseSz * mul);
            ImGui::TextWrapped("%s", blk.headingText.c_str());
            ImGui::PopFont();
            if (blk.level == 1) {
                ImGui::Separator();
            }
            break;
        }
        case ParsedMarkdownBlock::Kind::Bullet:
            ImGui::Bullet();
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::BeginGroup();
            renderCompiledMarkdownSpans(blk.spans, ctx);
            ImGui::EndGroup();
            break;
        case ParsedMarkdownBlock::Kind::Paragraph:
            renderCompiledMarkdownSpans(blk.spans, ctx);
            break;
        }
    }
    ImGui::EndGroup();
}

} // namespace fyre::imgui::detail
