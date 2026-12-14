#include "fyre/imgui/capabilities.hpp"

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/imgui/json_utils.hpp"
#include "imgui.h"

#include <filesystem>

namespace fyre::imgui {

namespace {

[[nodiscard]] std::string extractBasename(std::string_view pathOrUri) {
    const size_t q = pathOrUri.find_first_of("?#");
    const std::string_view clean = (q == std::string_view::npos) ? pathOrUri : pathOrUri.substr(0, q);
    const size_t slash = clean.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return std::string(clean);
    }
    const std::string_view base = clean.substr(slash + 1u);
    return base.empty() ? std::string("file") : std::string(base);
}

[[nodiscard]] bool isAllowedHapticStyle(std::string_view style) noexcept {
    return style == "light"
        || style == "medium"
        || style == "heavy"
        || style == "selection"
        || style == "success"
        || style == "warning"
        || style == "error";
}

} // namespace

// ============================================================================
// ImGuiClipboardCapability (`fyre.clipboard`)
// ============================================================================

ImGuiClipboardCapability::ImGuiClipboardCapability(ReadBackendFn reader, WriteBackendFn writer)
    : m_reader(std::move(reader))
    , m_writer(std::move(writer)) {}

std::string ImGuiClipboardCapability::readString() const {
    ReadBackendFn readerCopy;
    {
        std::lock_guard lock(m_mutex);
        readerCopy = m_reader;
    }
    if (readerCopy) {
        if (auto res = readerCopy(); res.has_value()) {
            return *res;
        }
    }
    if (ImGui::GetCurrentContext() != nullptr) {
        if (const char* txt = ImGui::GetClipboardText(); txt != nullptr && *txt != '\0') {
            return std::string(txt);
        }
    }
    std::lock_guard lock(m_mutex);
    return m_fallbackText;
}

void ImGuiClipboardCapability::writeString(std::string_view text) {
    WriteBackendFn writerCopy;
    {
        std::lock_guard lock(m_mutex);
        m_fallbackText = std::string(text);
        writerCopy = m_writer;
    }
    if (writerCopy) {
        (void)writerCopy(text);
    }
    if (ImGui::GetCurrentContext() != nullptr) {
        const std::string nullTerminated(text);
        ImGui::SetClipboardText(nullTerminated.c_str());
    }
}

std::string ImGuiClipboardCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "read" || method == "readString") {
        JsonValue::Object obj;
        obj["text"] = readString();
        return serializeJson(JsonValue{std::move(obj)}).value_or("{\"text\":\"\"}");
    }
    if (method == "write" || method == "writeString") {
        const auto parsed = parseJson(payloadJson);
        if (!parsed.has_value()) {
            return "{\"error\":\"Invalid JSON payload for fyre.clipboard.write\"}";
        }
        std::optional<std::string> text;
        if (const auto* f = parsed->field("text"); f != nullptr && f->asString() != nullptr) {
            text = *f->asString();
        } else if (method == "writeString" && parsed->asString() != nullptr) {
            text = *parsed->asString();
        }
        if (!text.has_value()) {
            return "{\"error\":\"Missing required string field 'text' for fyre.clipboard.write\"}";
        }
        writeString(*text);
        return "{\"ok\":true}";
    }
    return std::string("{\"error\":\"Unknown fyre.clipboard method\",\"method\":")
        + escapeJsonString(method) + "}";
}

// ============================================================================
// ImGuiFilePickerCapability (`fyre.filePicker`)
// ============================================================================

ImGuiFilePickerCapability::ImGuiFilePickerCapability(PickHandlerFn handler)
    : m_handler(std::move(handler)) {}

void ImGuiFilePickerCapability::setPickHandler(PickHandlerFn handler) {
    std::lock_guard lock(m_mutex);
    m_handler = std::move(handler);
}

std::vector<std::string> ImGuiFilePickerCapability::pickFiles(const FilePickerRequest& req) {
    PickHandlerFn handlerCopy;
    {
        std::lock_guard lock(m_mutex);
        handlerCopy = m_handler;
    }
    if (handlerCopy) {
        auto picked = handlerCopy(req);
        std::lock_guard lock(m_mutex);
        m_lastSelection = picked;
        return picked;
    }
    std::lock_guard lock(m_mutex);
    m_activeRequest = req;
    m_modalOpen = true;
    return m_lastSelection;
}

bool ImGuiFilePickerCapability::isModalOpen() const {
    std::lock_guard lock(m_mutex);
    return m_modalOpen;
}

void ImGuiFilePickerCapability::openModal(const FilePickerRequest& req) {
    std::lock_guard lock(m_mutex);
    m_activeRequest = req;
    m_modalOpen = true;
}

void ImGuiFilePickerCapability::completeModalSelection(std::vector<std::string> selectedPaths) {
    std::lock_guard lock(m_mutex);
    m_lastSelection = std::move(selectedPaths);
    m_modalOpen = false;
}

void ImGuiFilePickerCapability::cancelModal() {
    std::lock_guard lock(m_mutex);
    m_modalOpen = false;
}

std::vector<std::string> ImGuiFilePickerCapability::lastSelectedPaths() const {
    std::lock_guard lock(m_mutex);
    return m_lastSelection;
}

std::string ImGuiFilePickerCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "list" || method == "listDirectory" || method == "readdir" || method == "scan") {
        return std::string("{\"error\":\"Forbidden fyre.filePicker method: arbitrary directory listing is disabled\",\"method\":")
            + escapeJsonString(method) + "}";
    }
    if (method == "pick" || method == "pickFiles") {
        FilePickerRequest req;
        if (!payloadJson.empty()) {
            const auto parsed = parseJson(payloadJson);
            if (!parsed.has_value() || !parsed->isObject()) {
                return "{\"error\":\"Invalid JSON payload for fyre.filePicker.pick\"}";
            }
            if (const auto* mult = parsed->field("multiple"); mult != nullptr && mult->asBool().has_value()) {
                req.multiple = *mult->asBool();
            }
            if (const auto* acc = parsed->field("accept"); acc != nullptr && acc->asArray() != nullptr) {
                for (const auto& item : *acc->asArray()) {
                    if (item.asString() != nullptr) {
                        req.accept.push_back(*item.asString());
                    }
                }
            }
        }
        const auto files = pickFiles(req);
        JsonValue::Array arr;
        arr.reserve(files.size());
        for (const auto& f : files) {
            JsonValue::Object entry;
            entry["name"] = extractBasename(f);
            entry["uri"] = f;
            arr.emplace_back(std::move(entry));
        }
        JsonValue::Object obj;
        obj["files"] = std::move(arr);
        obj["cancelled"] = files.empty();
        return serializeJson(JsonValue{std::move(obj)}).value_or("{\"files\":[],\"cancelled\":true}");
    }
    return std::string("{\"error\":\"Unknown fyre.filePicker method\",\"method\":")
        + escapeJsonString(method) + "}";
}

// ============================================================================
// ImGuiShareCapability (`fyre.share`)
// ============================================================================

ImGuiShareCapability::ImGuiShareCapability(ShareAdapterFn adapter)
    : m_adapter(std::move(adapter)) {}

void ImGuiShareCapability::setAdapter(ShareAdapterFn adapter) {
    std::lock_guard lock(m_mutex);
    m_adapter = std::move(adapter);
}

bool ImGuiShareCapability::share(const SharePayload& payload) {
    SharePayload sanitizedPayload = payload;
    if (!sanitizedPayload.url.empty()) {
        const auto safeUrl = bridge::sanitizeUrl(sanitizedPayload.url, bridge::UrlContext::Share);
        if (!safeUrl.has_value()) {
            return false;
        }
        sanitizedPayload.url = *safeUrl;
    }

    ShareAdapterFn adapterCopy;
    {
        std::lock_guard lock(m_mutex);
        m_lastShared = sanitizedPayload;
        adapterCopy = m_adapter;
    }
    return adapterCopy ? adapterCopy(sanitizedPayload) : true;
}

std::optional<SharePayload> ImGuiShareCapability::lastSharedPayload() const {
    std::lock_guard lock(m_mutex);
    return m_lastShared;
}

std::string ImGuiShareCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method != "share") {
        return std::string("{\"error\":\"Unknown fyre.share method\",\"method\":")
            + escapeJsonString(method) + "}";
    }
    SharePayload payload;
    if (!payloadJson.empty()) {
        const auto parsed = parseJson(payloadJson);
        if (!parsed.has_value() || !parsed->isObject()) {
            return "{\"error\":\"Invalid JSON payload for fyre.share\"}";
        }
        if (const auto* t = parsed->field("title"); t != nullptr && t->asString() != nullptr) {
            payload.title = *t->asString();
        }
        if (const auto* txt = parsed->field("text"); txt != nullptr && txt->asString() != nullptr) {
            payload.text = *txt->asString();
        }
        if (const auto* u = parsed->field("url"); u != nullptr && u->asString() != nullptr) {
            payload.url = *u->asString();
        }
    }

    if (!payload.url.empty()) {
        const auto safeUrl = bridge::sanitizeUrl(payload.url, bridge::UrlContext::Share);
        if (!safeUrl.has_value()) {
            return "{\"error\":\"Rejected disallowed URL scheme for fyre.share (only http/https permitted)\"}";
        }
        payload.url = *safeUrl;
    }

    const bool ok = share(payload);
    JsonValue::Object obj;
    obj["shared"] = ok;
    obj["cancelled"] = !ok;
    return serializeJson(JsonValue{std::move(obj)}).value_or("{\"shared\":false,\"cancelled\":true}");
}

// ============================================================================
// ImGuiHapticsCapability (`fyre.haptics`)
// ============================================================================

ImGuiHapticsCapability::ImGuiHapticsCapability(TriggerAdapterFn adapter)
    : m_adapter(std::move(adapter)) {}

void ImGuiHapticsCapability::setAdapter(TriggerAdapterFn adapter) {
    std::lock_guard lock(m_mutex);
    m_adapter = std::move(adapter);
}

std::string ImGuiHapticsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method != "trigger") {
        return std::string("{\"error\":\"Unknown fyre.haptics method\",\"method\":")
            + escapeJsonString(method) + "}";
    }
    const auto parsed = parseJson(payloadJson);
    if (!parsed.has_value() || !parsed->isObject()) {
        return "{\"error\":\"Invalid JSON payload for fyre.haptics.trigger\"}";
    }
    const auto* styleVal = parsed->field("style");
    if (styleVal == nullptr || styleVal->asString() == nullptr || !isAllowedHapticStyle(*styleVal->asString())) {
        return "{\"error\":\"Invalid or missing 'style' for fyre.haptics.trigger\"}";
    }

    TriggerAdapterFn adapterCopy;
    {
        std::lock_guard lock(m_mutex);
        adapterCopy = m_adapter;
    }
    const bool ok = adapterCopy ? adapterCopy(*styleVal->asString()) : false;
    JsonValue::Object obj;
    obj["ok"] = ok;
    return serializeJson(JsonValue{std::move(obj)}).value_or("{\"ok\":false}");
}

} // namespace fyre::imgui
