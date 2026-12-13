#include "fyre/imgui/devtools.hpp"

#ifndef NDEBUG

#include "fyre/bridge/bridge.hpp"
#include "fyre/imgui/engine.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "imgui.h"

#include <cstdio>

namespace fyre::imgui {

DevToolsServer::DevToolsServer(FyreEngine& engine)
    : m_engine(engine) {}

DevToolsServer::~DevToolsServer() {
    stop();
}

bool DevToolsServer::start(const bridge::DevToolsOptions& options, bridge::DevToolsInfo& outInfo) {
    const bridge::Status st = m_engine.host().startDevTools(options, m_info);
    if (st != bridge::Status::Ok) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::General,
            diag_code::kDevToolsFailed,
            "Embedded DevTools server failed to start; try ephemeral port=0");
        return false;
    }
    m_active = m_info.active;
    outInfo = m_info;
    return m_active;
}

void DevToolsServer::stop() {
    if (m_active) {
        m_engine.host().stopDevTools();
        m_active = false;
        m_info.active = false;
    }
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
