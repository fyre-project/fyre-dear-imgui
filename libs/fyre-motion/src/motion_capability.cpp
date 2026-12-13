#include "fyre/motion/motion_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

namespace fyre::motion {

FyreMotionCapability::FyreMotionCapability(MotionProviderFn provider)
    : m_provider(std::move(provider)) {}

void FyreMotionCapability::setProvider(MotionProviderFn provider) {
    std::lock_guard lock(m_mutex);
    m_provider = std::move(provider);
}

std::optional<MotionSample> FyreMotionCapability::requestCurrentMotion() const {
    MotionProviderFn fn;
    {
        std::lock_guard lock(m_mutex);
        fn = m_provider;
    }
    return fn ? fn() : std::nullopt;
}

std::string FyreMotionCapability::invoke(std::string_view method, std::string_view /*payloadJson*/) {
    if (method != "requestCurrentMotion" && method != "read") {
        return std::string("{\"error\":\"Unknown fyre.motion method\",\"method\":")
            + imgui::escapeJsonString(method) + "}";
    }
    const auto sample = requestCurrentMotion();
    if (!sample.has_value()) {
        return "{\"error\":\"Motion sensors unavailable or permission denied\"}";
    }
    imgui::JsonValue::Object obj;
    obj["accelerationX"] = sample->accelerationX;
    obj["accelerationY"] = sample->accelerationY;
    obj["accelerationZ"] = sample->accelerationZ;
    obj["rotationRateAlpha"] = sample->rotationRateAlpha;
    obj["rotationRateBeta"] = sample->rotationRateBeta;
    obj["rotationRateGamma"] = sample->rotationRateGamma;
    obj["attitudeRoll"] = sample->attitudeRoll;
    obj["attitudePitch"] = sample->attitudePitch;
    obj["attitudeYaw"] = sample->attitudeYaw;
    obj["timestamp"] = sample->timestamp;
    return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{}");
}

} // namespace fyre::motion
