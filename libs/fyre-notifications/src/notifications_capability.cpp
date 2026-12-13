#include "fyre/notifications/notifications_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

namespace fyre::notifications {

FyreNotificationsCapability::FyreNotificationsCapability(PostHandlerFn postHandler)
    : m_postHandler(std::move(postHandler)) {}

bool FyreNotificationsCapability::requestPermission() {
    std::lock_guard lock(m_mutex);
    m_permissionGranted = true;
    return m_permissionGranted;
}

void FyreNotificationsCapability::setPermissionGranted(bool granted) {
    std::lock_guard lock(m_mutex);
    m_permissionGranted = granted;
}

bool FyreNotificationsCapability::isPermissionGranted() const {
    std::lock_guard lock(m_mutex);
    return m_permissionGranted;
}

bool FyreNotificationsCapability::post(const NotificationMessage& msg) {
    PostHandlerFn handlerCopy;
    {
        std::lock_guard lock(m_mutex);
        if (!m_permissionGranted) {
            return false;
        }
        m_history.push_back(msg);
        handlerCopy = m_postHandler;
    }
    return handlerCopy ? handlerCopy(msg) : true;
}

std::vector<NotificationMessage> FyreNotificationsCapability::postedHistory() const {
    std::lock_guard lock(m_mutex);
    return m_history;
}

std::string FyreNotificationsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "requestPermission") {
        const bool granted = requestPermission();
        return granted ? "{\"granted\":true}" : "{\"granted\":false}";
    }
    if (method == "post") {
        NotificationMessage msg;
        if (!payloadJson.empty()) {
            const auto parsed = imgui::parseJson(payloadJson);
            if (!parsed.has_value()) {
                return "{\"error\":\"Invalid JSON payload for fyre.notifications.post\"}";
            }
            if (const auto* t = parsed->field("title"); t != nullptr && t->asString() != nullptr) {
                msg.title = *t->asString();
            }
            if (const auto* b = parsed->field("body"); b != nullptr && b->asString() != nullptr) {
                msg.body = *b->asString();
            }
        }
        const bool ok = post(msg);
        return ok ? "{\"posted\":true}" : "{\"error\":\"Notification permission not granted\"}";
    }
    return std::string("{\"error\":\"Unknown fyre.notifications method\",\"method\":")
        + imgui::escapeJsonString(method) + "}";
}

} // namespace fyre::notifications
