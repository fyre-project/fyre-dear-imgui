#include "fyre/imgui/capabilities.hpp"

#include "fyre/imgui/json_utils.hpp"
#include "imgui.h"

#include <filesystem>

namespace fyre::imgui {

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
        std::string text;
        if (!payloadJson.empty()) {
            const auto parsed = parseJson(payloadJson);
            if (!parsed.has_value()) {
                return "{\"error\":\"Invalid JSON payload for fyre.clipboard.write\"}";
            }
            if (const auto* s = parsed->asString()) {
                text = *s;
            } else if (const auto* f = parsed->field("text"); f != nullptr && f->asString() != nullptr) {
                text = *f->asString();
            } else if (const auto* v = parsed->field("value"); v != nullptr && v->asString() != nullptr) {
                text = *v->asString();
            }
        }
        writeString(text);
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
    if (method == "pick" || method == "pickFiles") {
        FilePickerRequest req;
        if (!payloadJson.empty()) {
            const auto parsed = parseJson(payloadJson);
            if (!parsed.has_value()) {
                return "{\"error\":\"Invalid JSON payload for fyre.filePicker.pick\"}";
            }
            if (const auto* mult = parsed->field("multiple"); mult != nullptr && mult->asBool().has_value()) {
                req.multiple = *mult->asBool();
            }
            if (const auto* dir = parsed->field("directory"); dir != nullptr && dir->asString() != nullptr) {
                req.initialDirectory = *dir->asString();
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
        for (const auto& f : files) {
            arr.emplace_back(f);
        }
        JsonValue::Object obj;
        obj["files"] = std::move(arr);
        return serializeJson(JsonValue{std::move(obj)}).value_or("{\"files\":[]}");
    }
    if (method == "list") {
        std::string dir = ".";
        if (!payloadJson.empty()) {
            if (const auto parsed = parseJson(payloadJson); parsed.has_value()) {
                if (const auto* d = parsed->field("directory"); d != nullptr && d->asString() != nullptr && !d->asString()->empty()) {
                    dir = *d->asString();
                }
            }
        }
        JsonValue::Array entries;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entries.size() >= 128) {
                break;
            }
            entries.emplace_back(entry.path().filename().string());
        }
        JsonValue::Object obj;
        obj["entries"] = std::move(entries);
        return serializeJson(JsonValue{std::move(obj)}).value_or("{\"entries\":[]}");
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
    ShareAdapterFn adapterCopy;
    {
        std::lock_guard lock(m_mutex);
        m_lastShared = payload;
        adapterCopy = m_adapter;
    }
    return adapterCopy ? adapterCopy(payload) : true;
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
        if (!parsed.has_value()) {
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
    const bool ok = share(payload);
    JsonValue::Object obj;
    obj["shared"] = ok;
    return serializeJson(JsonValue{std::move(obj)}).value_or("{\"shared\":false}");
}

} // namespace fyre::imgui
