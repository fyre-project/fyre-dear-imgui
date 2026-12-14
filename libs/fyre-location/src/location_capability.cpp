#include "fyre/location/location_capability.hpp"

#include "fyre/imgui/json_utils.hpp"

#include <chrono>
#include <cmath>

namespace fyre::location {

namespace {

[[nodiscard]] double nowEpochMs() noexcept {
    const auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    return static_cast<double>(now.time_since_epoch().count());
}

[[nodiscard]] bool isValidGeoPosition(const GeoPosition& pos) noexcept {
    if (!std::isfinite(pos.latitude) || pos.latitude < -90.0 || pos.latitude > 90.0) {
        return false;
    }
    if (!std::isfinite(pos.longitude) || pos.longitude < -180.0 || pos.longitude > 180.0) {
        return false;
    }
    if (!std::isfinite(pos.accuracy) || pos.accuracy < 0.0) {
        return false;
    }
    if (!std::isfinite(pos.timestamp)) {
        return false;
    }
    if (pos.altitude.has_value() && !std::isfinite(*pos.altitude)) return false;
    if (pos.altitudeAccuracy.has_value() && (!std::isfinite(*pos.altitudeAccuracy) || *pos.altitudeAccuracy < 0.0)) return false;
    if (pos.heading.has_value() && !std::isfinite(*pos.heading)) return false;
    if (pos.speed.has_value() && !std::isfinite(*pos.speed)) return false;
    return true;
}

} // namespace

FyreLocationCapability::FyreLocationCapability(PositionProviderFn provider)
    : m_provider(std::move(provider)) {}

void FyreLocationCapability::setProvider(PositionProviderFn provider) {
    std::lock_guard lock(m_mutex);
    m_provider = std::move(provider);
}

void FyreLocationCapability::setPermissionDenied(bool denied) {
    std::lock_guard lock(m_mutex);
    m_permissionDenied = denied;
}

std::optional<GeoPosition> FyreLocationCapability::requestCurrentPosition() const {
    PositionProviderFn fn;
    bool denied = false;
    {
        std::lock_guard lock(m_mutex);
        fn = m_provider;
        denied = m_permissionDenied;
    }
    if (denied || !fn) {
        return std::nullopt;
    }
    return fn();
}

std::string FyreLocationCapability::invoke(std::string_view method, std::string_view /*payloadJson*/) {
    if (method != "getCurrentPosition") {
        return std::string("{\"error\":\"Unknown fyre.geolocation method\",\"method\":")
            + imgui::escapeJsonString(method) + "}";
    }
    {
        std::lock_guard lock(m_mutex);
        if (m_permissionDenied) {
            return "{\"error\":\"permission_denied\"}";
        }
    }
    const auto pos = requestCurrentPosition();
    if (!pos.has_value() || !isValidGeoPosition(*pos)) {
        return "{\"error\":\"unavailable\"}";
    }
    imgui::JsonValue::Object obj;
    obj["latitude"] = pos->latitude;
    obj["longitude"] = pos->longitude;
    obj["accuracy"] = pos->accuracy;
    obj["timestamp"] = (pos->timestamp > 0.0) ? pos->timestamp : nowEpochMs();
    if (pos->altitude.has_value()) obj["altitude"] = *pos->altitude;
    if (pos->altitudeAccuracy.has_value()) obj["altitudeAccuracy"] = *pos->altitudeAccuracy;
    if (pos->heading.has_value()) obj["heading"] = *pos->heading;
    if (pos->speed.has_value()) obj["speed"] = *pos->speed;
    return imgui::serializeJson(imgui::JsonValue{std::move(obj)}).value_or("{\"error\":\"unavailable\"}");
}

} // namespace fyre::location
