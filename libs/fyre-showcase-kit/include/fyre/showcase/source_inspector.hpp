#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <memory>
#include <string>
#include <string_view>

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

    void setSources(std::string vml, std::string dialectVss, std::string tokensVss);
    [[nodiscard]] const std::string& currentTabSource() const noexcept;

    void render(const std::shared_ptr<imgui::ImGuiClipboardCapability>& clipboard);

private:
    void renderHighlightedVml(std::string_view text) const;
    void renderHighlightedVss(std::string_view text) const;

    bool m_visible = false;
    Tab m_activeTab = Tab::Vml;
    std::string m_vml;
    std::string m_dialectVss;
    std::string m_tokensVss;
    float m_copiedToastTimer = 0.0f;
};

} // namespace fyre::showcase
