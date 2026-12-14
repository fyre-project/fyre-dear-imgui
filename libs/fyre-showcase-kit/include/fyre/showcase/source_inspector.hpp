#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <memory>
#include <string>
#include <string_view>

struct ImFont;

namespace fyre::showcase {

// Live 3-Tab Syntax-Highlighted Source Inspector (VML | dear-imgui.vss | tokens.vss) + Copy Button
class SourceInspector {
public:
    enum class Tab : int {
        Vml = 0,
        DialectVss = 1,
        TokensVss = 2,
    };

    void setVisible(bool visible) noexcept { m_visible = visible; }
    [[nodiscard]] bool isVisible() const noexcept { return m_visible; }
    void toggle() noexcept { m_visible = !m_visible; }

    void setActiveTab(Tab tab) noexcept { m_activeTab = tab; }
    [[nodiscard]] Tab activeTab() const noexcept { return m_activeTab; }

    void setWrapLines(bool wrap) noexcept { m_wrapLines = wrap; }
    [[nodiscard]] bool wrapLines() const noexcept { return m_wrapLines; }

    void setSources(std::string vml, std::string dialectVss, std::string tokensVss);
    [[nodiscard]] const std::string& currentTabSource() const noexcept;

    void render(
        const std::shared_ptr<imgui::ImGuiClipboardCapability>& clipboard,
        ImFont* monoFont = nullptr,
        bool darkMode = true);

private:
    void renderHighlightedVml(std::string_view text, bool darkMode) const;
    void renderHighlightedVss(std::string_view text, bool darkMode) const;

    bool m_visible = false;
    bool m_wrapLines = false;
    Tab m_activeTab = Tab::Vml;
    std::string m_vml;
    std::string m_dialectVss;
    std::string m_tokensVss;
    float m_copiedToastTimer = 0.0f;
};

} // namespace fyre::showcase
