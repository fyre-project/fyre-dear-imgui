#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace fyre::location {

struct GeoPosition {
    double latitude = 0.0;
    double longitude = 0.0;
    double accuracy = 10.0;
    double timestamp = 0.0; // Unix epoch ms (auto-filled if <= 0)
    std::optional<double> altitude;
    std::optional<double> altitudeAccuracy;
    std::optional<double> heading;
    std::optional<double> speed;
};

// Layer 3 Opt-In Privacy Capability: `fyre.geolocation` (NEVER linked by Layer 2 / Showcase / Starter!)
class FyreLocationCapability final : public imgui::FyreCapabilityProvider {
public:
    using PositionProviderFn = std::function<std::optional<GeoPosition>()>;

    explicit FyreLocationCapability(PositionProviderFn provider = {});

    [[nodiscard]] std::string id() const override { return std::string(imgui::capability_id::kGeolocation); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setProvider(PositionProviderFn provider);
    void setPermissionDenied(bool denied);
    [[nodiscard]] std::optional<GeoPosition> requestCurrentPosition() const;

private:
    mutable std::mutex m_mutex;
    PositionProviderFn m_provider;
    bool m_permissionDenied = false;
};

} // namespace fyre::location
