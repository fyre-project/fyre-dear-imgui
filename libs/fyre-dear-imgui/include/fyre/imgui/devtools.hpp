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
// Enforces loopback-only binding, 256-bit CSPRNG Bearer authentication, and cross-origin rejection.
class DevToolsServer {
public:
    explicit DevToolsServer(FyreEngine& engine);
    ~DevToolsServer();

    bool start(const bridge::DevToolsOptions& options, bridge::DevToolsInfo& outInfo);
    void stop();
    [[nodiscard]] bool isActive() const noexcept { return m_active; }
    [[nodiscard]] const bridge::DevToolsInfo& info() const noexcept { return m_info; }
    [[nodiscard]] std::string_view authToken() const noexcept { return m_authToken; }

    // Checks loopback host allowlist ("127.0.0.1", "localhost", "::1" only).
    [[nodiscard]] static bool isLoopbackHost(std::string_view host) noexcept;

    // Authorizes an HTTP/MCP request: returns 200 (OK), 401 (bad/missing Bearer token), or 403 (forbidden Origin).
    [[nodiscard]] int authorizeRequest(
        std::string_view authorizationHeader,
        std::string_view originHeader = {}) const noexcept;

    // Handles all 7 MCP JSON-RPC tools:
    // fyre.getManifest, fyre.getTree, fyre.getGeometry, fyre.getDiagnostics,
    // fyre.highlightNode, fyre.invokeCapability, fyre.invokeFunction
    [[nodiscard]] std::string dispatchMcpTool(
        std::string_view toolName,
        std::string_view argumentsJson,
        bridge::TabId activeTabId = 0);

    // Auth-checked HTTP/MCP dispatcher verifying Bearer token (401) & Origin header (403).
    [[nodiscard]] std::string dispatchAuthorizedMcpTool(
        std::string_view toolName,
        std::string_view argumentsJson,
        std::string_view authorizationHeader,
        std::string_view originHeader,
        bridge::TabId activeTabId,
        int& outHttpStatus);

    void setHighlightedNode(std::optional<bridge::NodeId> nodeId) noexcept { m_highlightedNodeId = nodeId; }
    [[nodiscard]] std::optional<bridge::NodeId> highlightedNodeId() const noexcept { return m_highlightedNodeId; }

private:
    FyreEngine& m_engine;
    bool m_active = false;
    bridge::DevToolsInfo m_info;
    std::string m_authToken;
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
