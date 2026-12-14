#pragma once

#include "fyre/imgui/capabilities.hpp"

#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace fyre::motion {

struct MotionSample {
    double accelerationX = 0.0;
    double accelerationY = 0.0;
    double accelerationZ = -9.81;
    double rotationRateAlpha = 0.0;
    double rotationRateBeta = 0.0;
    double rotationRateGamma = 0.0;
    double attitudeRoll = 0.0;
    double attitudePitch = 0.0;
    double attitudeYaw = 0.0;
    double timestamp = 0.0;
};

// Layer 3 Opt-In Privacy Capability: `fyre.motion` (NEVER linked by Layer 2 / Showcase / Starter!)
class FyreMotionCapability final : public imgui::FyreCapabilityProvider {
public:
    using MotionProviderFn = std::function<std::optional<MotionSample>()>;

    explicit FyreMotionCapability(MotionProviderFn provider = {});

    [[nodiscard]] std::string id() const override { return std::string(imgui::capability_id::kMotion); }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setProvider(MotionProviderFn provider);
    void setPermissionDenied(bool denied);
    [[nodiscard]] std::optional<MotionSample> requestCurrentMotion() const;

private:
    mutable std::mutex m_mutex;
    MotionProviderFn m_provider;
    bool m_permissionDenied = false;
};

} // namespace fyre::motion
