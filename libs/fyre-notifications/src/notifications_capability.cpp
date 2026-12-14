#include "fyre/notifications/notifications_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

namespace fyre::notifications {

FyreNotificationsCapability::FyreNotificationsCapability(
    PostHandlerFn postHandler,
    PermissionHandlerFn permissionHandler)
    : m_postHandler(std::move(postHandler))
    , m_permissionHandler(std::move(permissionHandler)) {}

std::string_view FyreNotificationsCapability::permissionStatusString(PermissionStatus st) noexcept {
    switch (st) {
    case PermissionStatus::Granted: return "granted";
    case PermissionStatus::Denied: return "denied";
    case PermissionStatus::Undetermined: return "undetermined";
    }
    return "undetermined";
}

void FyreNotificationsCapability::setPermissionHandler(PermissionHandlerFn handler) {
    std::lock_guard lock(m_mutex);
    m_permissionHandler = std::move(handler);
}

PermissionStatus FyreNotificationsCapability::requestPermission() {
    PermissionHandlerFn handlerCopy;
    PermissionStatus currentStatus = PermissionStatus::Undetermined;
    {
        std::lock_guard lock(m_mutex);
        handlerCopy = m_permissionHandler;
        currentStatus = m_status;
    }
    // NEVER silently auto-grant without a host/OS permission handler!
    if (handlerCopy) {
        const PermissionStatus result = handlerCopy();
        std::lock_guard lock(m_mutex);
        m_status = result;
        return result;
    }
    return currentStatus;
}

void FyreNotificationsCapability::setPermissionStatus(PermissionStatus status) {
    std::lock_guard lock(m_mutex);
    m_status = status;
}

void FyreNotificationsCapability::setPermissionGranted(bool granted) {
    setPermissionStatus(granted ? PermissionStatus::Granted : PermissionStatus::Denied);
}

PermissionStatus FyreNotificationsCapability::permissionStatus() const {
    std::lock_guard lock(m_mutex);
    return m_status;
}

bool FyreNotificationsCapability::isPermissionGranted() const {
    std::lock_guard lock(m_mutex);
    return m_status == PermissionStatus::Granted;
}

bool FyreNotificationsCapability::post(const NotificationMessage& msg) {
    PostHandlerFn handlerCopy;
    NotificationMessage recorded = msg;
    {
        std::lock_guard lock(m_mutex);
        if (m_status != PermissionStatus::Granted) {
            return false;
        }
        if (recorded.id.empty()) {
            recorded.id = "notif-" + std::to_string(m_nextId++);
        }
        m_history.push_back(recorded);
        handlerCopy = m_postHandler;
    }
    return handlerCopy ? handlerCopy(recorded) : true;
}

std::vector<NotificationMessage> FyreNotificationsCapability::postedHistory() const {
    std::lock_guard lock(m_mutex);
    return m_history;
}

std::string FyreNotificationsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "requestPermission") {
        const PermissionStatus st = requestPermission();
        imgui::JsonValue::Object obj;
        obj["status"] = std::string(permissionStatusString(st));
        return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{\"status\":\"undetermined\"}");
    }
    if (method == "post") {
        const auto parsed = imgui::parseJson(payloadJson);
        if (!parsed.has_value() || !parsed->isObject()) {
            return "{\"delivered\":false,\"error\":\"Invalid JSON payload for fyre.notifications.post\"}";
        }
        const auto* t = parsed->field("title");
        if (t == nullptr || t->asString() == nullptr) {
            return "{\"delivered\":false,\"error\":\"Missing required string field 'title' for fyre.notifications.post\"}";
        }
        NotificationMessage msg;
        msg.title = *t->asString();
        if (const auto* b = parsed->field("body"); b != nullptr && b->asString() != nullptr) {
            msg.body = *b->asString();
        }
        if (const auto* idVal = parsed->field("id"); idVal != nullptr && idVal->asString() != nullptr) {
            msg.id = *idVal->asString();
        } else {
            std::lock_guard lock(m_mutex);
            msg.id = "notif-" + std::to_string(m_nextId++);
        }
        if (!isPermissionGranted()) {
            return "{\"delivered\":false,\"error\":\"permission_denied\"}";
        }
        const bool ok = post(msg);
        imgui::JsonValue::Object obj;
        obj["delivered"] = ok;
        obj["id"] = msg.id;
        return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{\"delivered\":false}");
    }
    return std::string("{\"error\":\"Unknown fyre.notifications method\",\"method\":")
        + imgui::escapeJsonString(method) + "}";
}

} // namespace fyre::notifications
