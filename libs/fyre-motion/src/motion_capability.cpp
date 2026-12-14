#include "fyre/motion/motion_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

#include <chrono>
#include <cmath>

namespace fyre::motion {

namespace {

[[nodiscard]] double nowEpochMs() noexcept {
    const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    return static_cast<double>(now.time_since_epoch().count());
}

[[nodiscard]] bool isFiniteSample(const MotionSample& s) noexcept {
    return std::isfinite(s.accelerationX)
        && std::isfinite(s.accelerationY)
        && std::isfinite(s.accelerationZ)
        && std::isfinite(s.rotationRateAlpha)
        && std::isfinite(s.rotationRateBeta)
        && std::isfinite(s.rotationRateGamma)
        && std::isfinite(s.attitudeRoll)
        && std::isfinite(s.attitudePitch)
        && std::isfinite(s.attitudeYaw)
        && std::isfinite(s.timestamp);
}

} // namespace

FyreMotionCapability::FyreMotionCapability(MotionProviderFn provider)
    : m_provider(std::move(provider)) {}

void FyreMotionCapability::setProvider(MotionProviderFn provider) {
    std::lock_guard lock(m_mutex);
    m_provider = std::move(provider);
}

void FyreMotionCapability::setPermissionDenied(bool denied) {
    std::lock_guard lock(m_mutex);
    m_permissionDenied = denied;
}

std::optional<MotionSample> FyreMotionCapability::requestCurrentMotion() const {
    MotionProviderFn fn;
    bool denied = false;
    {
        std::lock_guard lock(m_mutex);
        fn = m_provider;
        denied = m_permissionDenied;
    }
    return (!denied && fn) ? fn() : std::nullopt;
}

std::string FyreMotionCapability::invoke(std::string_view method, std::string_view /*payloadJson*/) {
    if (method != "requestCurrentMotion") {
        return std::string("{\"error\":\"Unknown fyre.motion method\",\"method\":")
            + imgui::escapeJsonString(method) + "}";
    }
    {
        std::lock_guard lock(m_mutex);
        if (m_permissionDenied) {
            return "{\"error\":\"permission_denied\"}";
        }
    }
    const auto sample = requestCurrentMotion();
    if (!sample.has_value() || !isFiniteSample(*sample)) {
        return "{\"error\":\"unavailable\"}";
    }

    imgui::JsonValue::Object accel;
    accel["x"] = sample->accelerationX;
    accel["y"] = sample->accelerationY;
    accel["z"] = sample->accelerationZ;

    imgui::JsonValue::Object rot;
    rot["alpha"] = sample->rotationRateAlpha;
    rot["beta"] = sample->rotationRateBeta;
    rot["gamma"] = sample->rotationRateGamma;

    imgui::JsonValue::Object obj;
    obj["acceleration"] = std::move(accel);
    obj["rotationRate"] = std::move(rot);
    obj["timestamp"] = (sample->timestamp > 0.0) ? sample->timestamp : nowEpochMs();
    return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{\"error\":\"unavailable\"}");
}

} // namespace fyre::motion
