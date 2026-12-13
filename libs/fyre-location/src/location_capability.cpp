#include "fyre/location/location_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

namespace fyre::location {

FyreLocationCapability::FyreLocationCapability(PositionProviderFn provider)
    : m_provider(std::move(provider)) {}

void FyreLocationCapability::setProvider(PositionProviderFn provider) {
    std::lock_guard lock(m_mutex);
    m_provider = std::move(provider);
}

std::optional<GeoPosition> FyreLocationCapability::requestCurrentPosition() const {
    PositionProviderFn fn;
    {
        std::lock_guard lock(m_mutex);
        fn = m_provider;
    }
    if (fn) {
        return fn();
    }
    return std::nullopt;
}

std::string FyreLocationCapability::invoke(std::string_view method, std::string_view /*payloadJson*/) {
    if (method != "requestCurrentPosition" && method != "getCurrentPosition") {
        return std::string("{\"error\":\"Unknown fyre.geolocation method\",\"method\":")
            + imgui::escapeJsonString(method) + "}";
    }
    const auto pos = requestCurrentPosition();
    if (!pos.has_value()) {
        return "{\"error\":\"Location permission not granted or provider unavailable\"}";
    }
    imgui::JsonValue::Object obj;
    obj["latitude"] = pos->latitude;
    obj["longitude"] = pos->longitude;
    obj["accuracy"] = pos->accuracy;
    if (pos->altitude.has_value()) obj["altitude"] = *pos->altitude;
    if (pos->altitudeAccuracy.has_value()) obj["altitudeAccuracy"] = *pos->altitudeAccuracy;
    if (pos->heading.has_value()) obj["heading"] = *pos->heading;
    if (pos->speed.has_value()) obj["speed"] = *pos->speed;
    return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{}");
}

} // namespace fyre::location
