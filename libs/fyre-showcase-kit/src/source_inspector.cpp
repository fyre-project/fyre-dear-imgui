#include "fyre/showcase/source_inspector.hpp"

#include "imgui.h"

#include <algorithm>
#include <sstream>

namespace fyre::showcase {

void SourceInspector::setSources(std::string vml, std::string dialectVss, std::string tokensVss) {
    m_vml = std::move(vml);
    m_dialectVss = std::move(dialectVss);
    m_tokensVss = std::move(tokensVss);
}

const std::string& SourceInspector::currentTabSource() const noexcept {
    switch (m_activeTab) {
    case Tab::Vml: return m_vml;
    case Tab::DialectVss: return m_dialectVss;
    case Tab::TokensVss: return m_tokensVss;
    }
    return m_vml;
}

void SourceInspector::renderHighlightedVml(std::string_view text) const {
    const ImVec4 colTag(0.98f, 0.56f, 0.24f, 1.0f);
    const ImVec4 colAttr(0.45f, 0.80f, 0.98f, 1.0f);
    const ImVec4 colStr(0.54f, 0.88f, 0.56f, 1.0f);
    const ImVec4 colPunct(0.58f, 0.64f, 0.74f, 1.0f);
    const ImVec4 colText(0.92f, 0.94f, 0.98f, 1.0f);

    size_t lineStart = 0;
    int lineNum = 1;
    while (lineStart <= text.size()) {
        const size_t nl = text.find('\n', lineStart);
        const std::string_view line = (nl == std::string_view::npos)
            ? text.substr(lineStart)
            : text.substr(lineStart, nl - lineStart);

        ImGui::TextColored(ImVec4(0.42f, 0.48f, 0.58f, 1.0f), "%3d ", lineNum++);
        size_t pos = 0;
        bool inTag = false;
        while (pos < line.size()) {
            ImGui::SameLine(0.0f, 0.0f);
            if (!inTag) {
                const size_t lt = line.find('<', pos);
                if (lt == std::string_view::npos) {
                    const std::string_view seg = line.substr(pos);
                    ImGui::PushStyleColor(ImGuiCol_Text, colText);
                    ImGui::TextUnformatted(seg.data(), seg.data() + seg.size());
                    ImGui::PopStyleColor();
                    break;
                }
                if (lt > pos) {
                    const std::string_view seg = line.substr(pos, lt - pos);
                    ImGui::PushStyleColor(ImGuiCol_Text, colText);
                    ImGui::TextUnformatted(seg.data(), seg.data() + seg.size());
                    ImGui::PopStyleColor();
                    ImGui::SameLine(0.0f, 0.0f);
                }
                inTag = true;
                pos = lt;
                // Emit '<' or '</' or '<!'
                size_t pLen = 1;
                if (pos + 1 < line.size() && (line[pos + 1] == '/' || line[pos + 1] == '!')) {
                    pLen = 2;
                }
                ImGui::PushStyleColor(ImGuiCol_Text, colPunct);
                ImGui::TextUnformatted(line.data() + pos, line.data() + pos + pLen);
                ImGui::PopStyleColor();
                pos += pLen;
                // Emit tag name
                const size_t nameStart = pos;
                while (pos < line.size() && line[pos] != ' ' && line[pos] != '>' && line[pos] != '/') {
                    ++pos;
                }
                if (pos > nameStart) {
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::PushStyleColor(ImGuiCol_Text, colTag);
                    ImGui::TextUnformatted(line.data() + nameStart, line.data() + pos);
                    ImGui::PopStyleColor();
                }
            } else {
                if (line[pos] == '>') {
                    ImGui::PushStyleColor(ImGuiCol_Text, colPunct);
                    ImGui::TextUnformatted(">");
                    ImGui::PopStyleColor();
                    ++pos;
                    inTag = false;
                } else if (line[pos] == '"') {
                    const size_t closeQ = line.find('"', pos + 1);
                    const size_t end = (closeQ == std::string_view::npos) ? line.size() : (closeQ + 1);
                    ImGui::PushStyleColor(ImGuiCol_Text, colStr);
                    ImGui::TextUnformatted(line.data() + pos, line.data() + end);
                    ImGui::PopStyleColor();
                    pos = end;
                } else if (line[pos] == '=' || line[pos] == '/') {
                    ImGui::PushStyleColor(ImGuiCol_Text, colPunct);
                    ImGui::TextUnformatted(line.data() + pos, line.data() + pos + 1);
                    ImGui::PopStyleColor();
                    ++pos;
                } else if (line[pos] == ' ' || line[pos] == '\t') {
                    const size_t wsStart = pos;
                    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
                    ImGui::TextUnformatted(line.data() + wsStart, line.data() + pos);
                } else {
                    const size_t aStart = pos;
                    while (pos < line.size() && line[pos] != '=' && line[pos] != ' ' && line[pos] != '>' && line[pos] != '/') {
                        ++pos;
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text, colAttr);
                    ImGui::TextUnformatted(line.data() + aStart, line.data() + pos);
                    ImGui::PopStyleColor();
                }
            }
        }

        if (nl == std::string_view::npos) {
            break;
        }
        lineStart = nl + 1;
    }
}

void SourceInspector::renderHighlightedVss(std::string_view text) const {
    const ImVec4 colComment(0.45f, 0.54f, 0.64f, 1.0f);
    const ImVec4 colAtRule(0.76f, 0.56f, 0.98f, 1.0f);
    const ImVec4 colProp(0.45f, 0.82f, 0.98f, 1.0f);
    const ImVec4 colAccent(0.98f, 0.56f, 0.24f, 1.0f);
    const ImVec4 colDefault(0.90f, 0.93f, 0.97f, 1.0f);

    size_t lineStart = 0;
    int lineNum = 1;
    while (lineStart <= text.size()) {
        const size_t nl = text.find('\n', lineStart);
        const std::string_view line = (nl == std::string_view::npos)
            ? text.substr(lineStart)
            : text.substr(lineStart, nl - lineStart);

        ImGui::TextColored(ImVec4(0.42f, 0.48f, 0.58f, 1.0f), "%3d ", lineNum++);
        ImGui::SameLine(0.0f, 0.0f);

        std::string_view trimmed = line;
        while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.remove_prefix(1);

        ImVec4 col = colDefault;
        if (trimmed.rfind("/*", 0) == 0 || trimmed.rfind("*", 0) == 0) col = colComment;
        else if (trimmed.rfind("@", 0) == 0) col = colAtRule;
        else if (trimmed.rfind("--", 0) == 0) col = colProp;
        else if (trimmed.find('{') != std::string_view::npos) col = colAccent;

        ImGui::PushStyleColor(ImGuiCol_Text, col);
        ImGui::TextUnformatted(line.data(), line.data() + line.size());
        ImGui::PopStyleColor();

        if (nl == std::string_view::npos) {
            break;
        }
        lineStart = nl + 1;
    }
}

void SourceInspector::render(const std::shared_ptr<imgui::ImGuiClipboardCapability>& clipboard) {
    if (!m_visible) {
        return;
    }

    if (m_copiedToastTimer > 0.0f) {
        m_copiedToastTimer = std::max(0.0f, m_copiedToastTimer - ImGui::GetIO().DeltaTime);
    }

    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.98f, 0.52f, 0.18f, 1.0f), "Source Inspector");
    ImGui::SameLine();
    if (ImGui::SmallButton(m_copiedToastTimer > 0.0f ? "Copied!" : "Copy")) {
        if (clipboard) {
            clipboard->writeString(currentTabSource());
        } else {
            ImGui::SetClipboardText(currentTabSource().c_str());
        }
        m_copiedToastTimer = 1.6f;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Close")) {
        m_visible = false;
    }

    if (ImGui::BeginTabBar("##FyreSourceInspectorTabs")) {
        if (ImGui::BeginTabItem("VML")) {
            m_activeTab = Tab::Vml;
            if (ImGui::BeginChild("##VmlSrcScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
                renderHighlightedVml(m_vml);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("dear-imgui.vss")) {
            m_activeTab = Tab::DialectVss;
            if (ImGui::BeginChild("##DialectVssScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
                renderHighlightedVss(m_dialectVss);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("tokens.vss")) {
            m_activeTab = Tab::TokensVss;
            if (ImGui::BeginChild("##TokensVssScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
                renderHighlightedVss(m_tokensVss);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndGroup();
}

} // namespace fyre::showcase
