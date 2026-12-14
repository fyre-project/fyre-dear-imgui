#include "fyre/imgui/devtools.hpp"

#ifndef NDEBUG

#include "fyre/bridge/bridge.hpp"
#include "fyre/imgui/engine.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "fyre/imgui/safe_attributes.hpp"
#include "imgui.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <random>

namespace fyre::imgui {

namespace {

[[nodiscard]] std::string generateCsprngToken256Hex() {
    std::array<uint8_t, 32> bytes{};
    bool filled = false;
#if !defined(_WIN32)
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (urandom) {
        urandom.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        filled = static_cast<size_t>(urandom.gcount()) == bytes.size();
    }
#endif
    if (!filled) {
        std::random_device rd;
        for (size_t i = 0; i < bytes.size(); i += 4u) {
            const uint32_t v = rd();
            bytes[i + 0u] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
            bytes[i + 1u] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
            bytes[i + 2u] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
            bytes[i + 3u] = static_cast<uint8_t>(v & 0xFFu);
        }
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64u);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

[[nodiscard]] bool constantTimeEqual(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    }
    return diff == 0;
}

[[nodiscard]] bool isLoopbackOriginHeader(std::string_view origin) noexcept {
    if (origin.empty()) {
        return true; // Non-browser native clients / curl omit Origin.
    }
    const std::string_view trimmed = SafeAttributes::trimAscii(origin);
    if (trimmed.empty()) {
        return true;
    }
    size_t pos = 0;
    if (SafeAttributes::equalsIgnoreCaseAscii(trimmed.substr(0, std::min<size_t>(7u, trimmed.size())), "http://")) {
        pos = 7u;
    } else if (SafeAttributes::equalsIgnoreCaseAscii(trimmed.substr(0, std::min<size_t>(8u, trimmed.size())), "https://")) {
        pos = 8u;
    } else {
        return false;
    }
    const std::string_view rest = trimmed.substr(pos);
    if (rest.find('/') != std::string_view::npos || rest.find('@') != std::string_view::npos) {
        return false;
    }
    std::string_view host = rest;
    if (!rest.empty() && rest.front() == '[') {
        const size_t close = rest.find(']');
        if (close == std::string_view::npos) {
            return false;
        }
        host = rest.substr(1u, close - 1u);
    } else if (const size_t colon = rest.rfind(':'); colon != std::string_view::npos) {
        host = rest.substr(0, colon);
    }
    return DevToolsServer::isLoopbackHost(host);
}

} // namespace

DevToolsServer::DevToolsServer(FyreEngine& engine)
    : m_engine(engine) {}

DevToolsServer::~DevToolsServer() {
    stop();
}

bool DevToolsServer::isLoopbackHost(std::string_view host) noexcept {
    const std::string_view trimmed = SafeAttributes::trimAscii(host);
    return trimmed == "127.0.0.1"
        || SafeAttributes::equalsIgnoreCaseAscii(trimmed, "localhost")
        || trimmed == "::1"
        || trimmed == "[::1]";
}

bool DevToolsServer::start(const bridge::DevToolsOptions& options, bridge::DevToolsInfo& outInfo) {
    const std::string host = options.host.empty() ? "127.0.0.1" : options.host;
    if (!isLoopbackHost(host)) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Error,
            DiagnosticCategory::General,
            diag_code::kDevToolsFailed,
            "Rejected non-loopback DevTools bind host '" + host + "'; only 127.0.0.1 / localhost / ::1 permitted");
        return false;
    }

    bridge::DevToolsOptions safeOpts = options;
    safeOpts.host = host;

    const bridge::Status st = m_engine.host().startDevTools(safeOpts, m_info);
    if (st != bridge::Status::Ok) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::General,
            diag_code::kDevToolsFailed,
            "Embedded DevTools server failed to start; try ephemeral port=0");
        return false;
    }
    m_authToken = generateCsprngToken256Hex();
    m_active = m_info.active;
    outInfo = m_info;
    return m_active;
}

void DevToolsServer::stop() {
    if (m_active) {
        m_engine.host().stopDevTools();
        m_active = false;
        m_info.active = false;
        m_authToken.clear();
    }
}

int DevToolsServer::authorizeRequest(
    std::string_view authorizationHeader,
    std::string_view originHeader) const noexcept {
    if (!isLoopbackOriginHeader(originHeader)) {
        return 403;
    }
    if (!m_active || m_authToken.empty()) {
        return 401;
    }
    const std::string_view trimmed = SafeAttributes::trimAscii(authorizationHeader);
    static constexpr std::string_view kBearer = "Bearer ";
    if (trimmed.size() <= kBearer.size()
        || !SafeAttributes::equalsIgnoreCaseAscii(trimmed.substr(0, kBearer.size()), kBearer)) {
        return 401;
    }
    const std::string_view suppliedToken = SafeAttributes::trimAscii(trimmed.substr(kBearer.size()));
    if (!constantTimeEqual(suppliedToken, m_authToken)) {
        return 401;
    }
    return 200;
}

std::string DevToolsServer::dispatchAuthorizedMcpTool(
    std::string_view toolName,
    std::string_view argumentsJson,
    std::string_view authorizationHeader,
    std::string_view originHeader,
    bridge::TabId activeTabId,
    int& outHttpStatus) {
    outHttpStatus = authorizeRequest(authorizationHeader, originHeader);
    if (outHttpStatus == 403) {
        return "{\"error\":\"Forbidden cross-origin request\"}";
    }
    if (outHttpStatus != 200) {
        return "{\"error\":\"Unauthorized: missing or invalid Bearer token\"}";
    }
    return dispatchMcpTool(toolName, argumentsJson, activeTabId);
}

std::string DevToolsServer::dispatchMcpTool(
    std::string_view toolName,
    std::string_view argumentsJson,
    bridge::TabId activeTabId) {
    if (toolName == "fyre.getManifest") {
        const auto manifest = m_engine.registry().buildDialectManifest();
        bridge::WireEncoder enc;
        enc.writeDialectManifest(manifest);
        return bridge::wireToJson(bridge::WireJsonKind::DialectManifest, enc.span())
            .value_or("{\"error\":\"Failed to serialize manifest\"}");
    }

    if (toolName == "fyre.getTree") {
        auto* tab = m_engine.tabSession(activeTabId);
        if (tab == nullptr) {
            return "{\"error\":\"No active tab\"}";
        }
        JsonValue::Object root;
        root["tabId"] = tab->tabId();
        root["nodeCount"] = static_cast<uint64_t>(tab->store().nodeCount());
        if (const auto rid = tab->store().rootId(); rid.has_value()) {
            root["rootId"] = *rid;
        }
        return serializeJson(JsonValue{std::move(root)}).value_or("{}");
    }

    if (toolName == "fyre.getGeometry") {
        auto* tab = m_engine.tabSession(activeTabId);
        if (tab == nullptr || !tab->geometry()) {
            return "{\"error\":\"No geometry snapshot\"}";
        }
        const auto vp = tab->geometry()->viewport();
        JsonValue::Object obj;
        obj["trackedCount"] = static_cast<uint64_t>(tab->geometry()->trackedCount());
        obj["width"] = vp.width;
        obj["height"] = vp.height;
        obj["scaleFactor"] = vp.scaleFactor;
        return serializeJson(JsonValue{std::move(obj)}).value_or("{}");
    }

    if (toolName == "fyre.getDiagnostics") {
        JsonValue::Array arr;
        for (const auto& ev : m_engine.diagnostics().recentEvents()) {
            JsonValue::Object o;
            o["id"] = ev.id;
            o["code"] = ev.code;
            o["severity"] = severityToString(ev.severity);
            o["category"] = categoryToString(ev.category);
            o["message"] = ev.message;
            arr.emplace_back(std::move(o));
        }
        JsonValue::Object root;
        root["diagnostics"] = std::move(arr);
        return serializeJson(JsonValue{std::move(root)}).value_or("{\"diagnostics\":[]}");
    }

    if (toolName == "fyre.highlightNode") {
        const auto parsed = parseJson(argumentsJson);
        if (parsed.has_value()) {
            if (const auto* nid = parsed->field("nodeId"); nid != nullptr && nid->asNumber().has_value()) {
                const uint64_t idVal = static_cast<uint64_t>(*nid->asNumber());
                m_highlightedNodeId = (idVal == 0) ? std::nullopt : std::optional<bridge::NodeId>(idVal);
                return "{\"ok\":true}";
            }
        }
        m_highlightedNodeId.reset();
        return "{\"ok\":true,\"cleared\":true}";
    }

    if (toolName == "fyre.invokeCapability") {
        const auto parsed = parseJson(argumentsJson);
        if (!parsed.has_value()) {
            return "{\"error\":\"Invalid JSON arguments\"}";
        }
        const auto* cap = parsed->field("capabilityId");
        const auto* meth = parsed->field("method");
        if (cap == nullptr || cap->asString() == nullptr || meth == nullptr || meth->asString() == nullptr) {
            return "{\"error\":\"Missing capabilityId or method\"}";
        }
        std::string payload = "{}";
        if (const auto* p = parsed->field("payload"); p != nullptr) {
            payload = serializeJson(*p).value_or("{}");
        }
        std::string out;
        (void)m_engine.host().invokeCapability(*cap->asString(), *meth->asString(), payload, out);
        return out.empty() ? "{\"ok\":false}" : out;
    }

    if (toolName == "fyre.invokeFunction") {
        const auto parsed = parseJson(argumentsJson);
        if (!parsed.has_value()) {
            return "{\"error\":\"Invalid JSON arguments\"}";
        }
        const auto* fn = parsed->field("functionName");
        if (fn == nullptr || fn->asString() == nullptr) {
            return "{\"error\":\"Missing functionName\"}";
        }
        bridge::NodeId nid = 0;
        if (const auto* n = parsed->field("nodeId"); n != nullptr && n->asNumber().has_value()) {
            nid = static_cast<bridge::NodeId>(*n->asNumber());
        }
        std::string arg = "{}";
        if (const auto* a = parsed->field("argument"); a != nullptr) {
            arg = serializeJson(*a).value_or("{}");
        }
        std::string out;
        (void)m_engine.host().invokeNativeFunction(activeTabId, nid, *fn->asString(), arg, out);
        return out.empty() ? "{\"ok\":false}" : out;
    }

    return std::string("{\"error\":\"Unknown MCP tool\",\"tool\":") + escapeJsonString(toolName) + "}";
}

void FyreDiagnosticsOverlay::render(FyreDiagnostics& diagnostics) {
    if (!m_visible || ImGui::GetCurrentContext() == nullptr) {
        return;
    }

    const auto events = diagnostics.recentEvents();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16.0f, io.DisplaySize.y - 16.0f), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.88f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("##FyreDiagnosticsPill", nullptr, flags)) {
        char label[96];
        std::snprintf(label, sizeof(label), "Fyre DX: %zu diag(s) %s", events.size(), m_expanded ? "[-]" : "[+]");
        if (ImGui::SmallButton(label)) {
            m_expanded = !m_expanded;
        }
        if (m_expanded) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) {
                diagnostics.clearHistory();
                diagnostics.resetDeduplication();
            }
            ImGui::Separator();
            if (ImGui::BeginChild("##FyreDiagLog", ImVec2(480.0f, 180.0f), ImGuiChildFlags_Borders)) {
                for (const auto& ev : events) {
                    const ImVec4 col = (ev.severity == DiagnosticSeverity::Error)
                        ? ImVec4(0.96f, 0.32f, 0.32f, 1.0f)
                        : (ev.severity == DiagnosticSeverity::Warning
                               ? ImVec4(0.98f, 0.72f, 0.18f, 1.0f)
                               : ImVec4(0.55f, 0.78f, 0.98f, 1.0f));
                    ImGui::TextColored(col, "[%s] %s", ev.code.c_str(), ev.message.c_str());
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
}

void FyreNodeHighlightOverlay::render(const FyreTabSession& session) {
    if (!m_highlightedNodeId.has_value() || ImGui::GetCurrentContext() == nullptr || !session.geometry()) {
        return;
    }
    const auto box = session.geometry()->layoutBox(*m_highlightedNodeId);
    if (!box.has_value() || box->width <= 0.0 || box->height <= 0.0) {
        return;
    }
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    if (fg == nullptr) {
        return;
    }
    const ImVec2 pMin(static_cast<float>(box->x), static_cast<float>(box->y));
    const ImVec2 pMax(static_cast<float>(box->x + box->width), static_cast<float>(box->y + box->height));
    fg->AddRectFilled(pMin, pMax, IM_COL32(249, 115, 22, 48), 3.0f);
    fg->AddRect(pMin, pMax, IM_COL32(249, 115, 22, 240), 3.0f, 0, 2.0f);

    std::string badge = "#" + std::to_string(*m_highlightedNodeId);
    if (const auto* node = session.store().findNode(*m_highlightedNodeId)) {
        badge = "<" + node->tagName + "#" + std::to_string(node->id) + "> "
            + std::to_string(static_cast<int>(box->width)) + "x"
            + std::to_string(static_cast<int>(box->height));
    }
    const ImVec2 textSz = ImGui::CalcTextSize(badge.c_str());
    const ImVec2 tagMin(pMin.x, std::max(0.0f, pMin.y - textSz.y - 6.0f));
    const ImVec2 tagMax(tagMin.x + textSz.x + 8.0f, tagMin.y + textSz.y + 4.0f);
    fg->AddRectFilled(tagMin, tagMax, IM_COL32(249, 115, 22, 235), 3.0f);
    fg->AddText(ImVec2(tagMin.x + 4.0f, tagMin.y + 2.0f), IM_COL32(15, 18, 26, 255), badge.c_str());
}

} // namespace fyre::imgui

#endif // !NDEBUG
