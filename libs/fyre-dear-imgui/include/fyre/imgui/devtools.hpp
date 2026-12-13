#pragma once

#ifndef NDEBUG

#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/imgui/diagnostics.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fyre::imgui {

class FyreEngine;
class FyreTabSession;

// Debug-Only DevTools & MCP Server (SPEC.md §11.3 — strictly stripped in Release builds!)
class DevToolsServer {
public:
    explicit DevToolsServer(FyreEngine& engine);
    ~DevToolsServer();

    bool start(const bridge::DevToolsOptions& options, bridge::DevToolsInfo& outInfo);
    void stop();
    [[nodiscard]] bool isActive() const noexcept { return m_active; }
    [[nodiscard]] const bridge::DevToolsInfo& info() const noexcept { return m_info; }

    // Handles all 7 MCP JSON-RPC tools:
    // fyre.getManifest, fyre.getTree, fyre.getGeometry, fyre.getDiagnostics,
    // fyre.highlightNode, fyre.invokeCapability, fyre.invokeFunction
    [[nodiscard]] std::string dispatchMcpTool(
        std::string_view toolName,
        std::string_view argumentsJson,
        bridge::TabId activeTabId = 0);

    void setHighlightedNode(std::optional<bridge::NodeId> nodeId) noexcept { m_highlightedNodeId = nodeId; }
    [[nodiscard]] std::optional<bridge::NodeId> highlightedNodeId() const noexcept { return m_highlightedNodeId; }

private:
    FyreEngine& m_engine;
    bool m_active = false;
    bridge::DevToolsInfo m_info;
    std::optional<bridge::NodeId> m_highlightedNodeId;
};

// Debug-Only Diagnostics HUD Pill + Expandable Drawer (SPEC.md §11.3 — strictly stripped in Release!)
class FyreDiagnosticsOverlay {
public:
    void setVisible(bool visible) noexcept { m_visible = visible; }
    [[nodiscard]] bool isVisible() const noexcept { return m_visible; }
    void toggle() noexcept { m_visible = !m_visible; }

    void render(FyreDiagnostics& diagnostics);

private:
    bool m_visible = false;
    bool m_expanded = false;
};

// Debug-Only Bounding Box Highlight Overlay via ImDrawList::AddRect (SPEC.md §11.3 — stripped in Release!)
class FyreNodeHighlightOverlay {
public:
    void setHighlightedNode(std::optional<bridge::NodeId> nodeId) noexcept { m_highlightedNodeId = nodeId; }
    void clearHighlightedNode() noexcept { m_highlightedNodeId.reset(); }
    [[nodiscard]] std::optional<bridge::NodeId> highlightedNodeId() const noexcept { return m_highlightedNodeId; }

    void render(const FyreTabSession& session);

private:
    std::optional<bridge::NodeId> m_highlightedNodeId;
};

} // namespace fyre::imgui

#endif // !NDEBUG
