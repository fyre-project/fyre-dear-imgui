#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace fyre::notifications {

struct NotificationMessage {
    std::string title;
    std::string body;
};

// Layer 3 Opt-In Privacy Capability: `fyre.notifications` (NEVER linked by Layer 2 / Showcase / Starter!)
class FyreNotificationsCapability final : public imgui::FyreCapabilityProvider {
public:
    using PostHandlerFn = std::function<bool(const NotificationMessage&)>;

    explicit FyreNotificationsCapability(PostHandlerFn postHandler = {});

    [[nodiscard]] std::string id() const override { return std::string(imgui::capability_id::kNotifications); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    bool requestPermission();
    void setPermissionGranted(bool granted);
    [[nodiscard]] bool isPermissionGranted() const;

    bool post(const NotificationMessage& msg);
    [[nodiscard]] std::vector<NotificationMessage> postedHistory() const;

private:
    mutable std::mutex m_mutex;
    bool m_permissionGranted = false;
    PostHandlerFn m_postHandler;
    std::vector<NotificationMessage> m_history;
};

} // namespace fyre::notifications
