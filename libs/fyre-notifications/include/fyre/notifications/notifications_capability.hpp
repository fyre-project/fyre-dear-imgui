#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace fyre::notifications {

enum class PermissionStatus : uint8_t {
    Undetermined = 0,
    Denied = 1,
    Granted = 2,
};

struct NotificationMessage {
    std::string id;
    std::string title;
    std::string body;
};

// Layer 3 Opt-In Privacy Capability: `fyre.notifications` (NEVER linked by Layer 2 / Showcase / Starter!)
class FyreNotificationsCapability final : public imgui::FyreCapabilityProvider {
public:
    using PostHandlerFn = std::function<bool(const NotificationMessage&)>;
    using PermissionHandlerFn = std::function<PermissionStatus()>;

    explicit FyreNotificationsCapability(
        PostHandlerFn postHandler = {},
        PermissionHandlerFn permissionHandler = {});

    [[nodiscard]] std::string id() const override { return std::string(imgui::capability_id::kNotifications); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPermissionHandler(PermissionHandlerFn handler);
    PermissionStatus requestPermission();
    void setPermissionStatus(PermissionStatus status);
    void setPermissionGranted(bool granted);
    [[nodiscard]] PermissionStatus permissionStatus() const;
    [[nodiscard]] bool isPermissionGranted() const;

    bool post(const NotificationMessage& msg);
    [[nodiscard]] std::vector<NotificationMessage> postedHistory() const;

    [[nodiscard]] static std::string_view permissionStatusString(PermissionStatus st) noexcept;

private:
    mutable std::mutex m_mutex;
    PermissionStatus m_status = PermissionStatus::Undetermined;
    PostHandlerFn m_postHandler;
    PermissionHandlerFn m_permissionHandler;
    uint64_t m_nextId = 1;
    std::vector<NotificationMessage> m_history;
};

} // namespace fyre::notifications
