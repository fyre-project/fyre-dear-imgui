#include "fyre/imgui/fyre_dear_imgui.hpp"
#include "fyre/location/location_capability.hpp"
#include "fyre/motion/motion_capability.hpp"
#include "fyre/notifications/notifications_capability.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <memory>
#include <string>

using namespace fyre::bridge;
using namespace fyre::imgui;
using namespace fyre::location;
using namespace fyre::motion;
using namespace fyre::notifications;

namespace {

int g_failures = 0;

#define FYRE_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";           \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

} // namespace

int main() {
    auto host = std::make_shared<LocalVmlMockHost>(kDialectName);
    FyreEngine engine(host);
    engine.diagnostics().setMirrorToStderr(false);

    // Explicitly opt in to all three Layer-3 privacy modules BEFORE engine.start()
    auto locCap = std::make_shared<FyreLocationCapability>();
    auto motCap = std::make_shared<FyreMotionCapability>();
    auto notifCap = std::make_shared<FyreNotificationsCapability>();

    FYRE_CHECK(engine.registerCapability(locCap));
    FYRE_CHECK(engine.registerCapability(motCap));
    FYRE_CHECK(engine.registerCapability(notifCap));
    FYRE_CHECK(engine.start() == Status::Ok);

    // Verify boot-time DialectManifest now includes all 3 opt-in canonical IDs
    auto manifest = host->queryDialectManifest();
    FYRE_CHECK(manifest.has_value());
    const auto& caps = manifest->capabilityIds;
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.geolocation") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.motion") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.notifications") != caps.end());

    // Without hardware/OS providers, geolocation & motion MUST return {"error":"unavailable"} (NEVER fake stubs!)
    std::string out;
    FYRE_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"unavailable\"") != std::string::npos);

    FYRE_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"unavailable\"") != std::string::npos);

    // Non-finite or out-of-bounds readings MUST be rejected as unavailable
    locCap->setProvider([]() {
        GeoPosition p;
        p.latitude = 95.0;
        p.longitude = 0.0;
        p.accuracy = 5.0;
        p.timestamp = 1734190000.0;
        return p;
    });
    FYRE_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"unavailable\"") != std::string::npos);

    motCap->setProvider([]() {
        return MotionSample{std::numeric_limits<double>::quiet_NaN(), 0.0, -9.8, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 100.0};
    });
    FYRE_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"unavailable\"") != std::string::npos);

    // Valid providers return canonical schema fields
    locCap->setProvider([]() {
        GeoPosition p;
        p.latitude = 42.3601;
        p.longitude = -71.0589;
        p.accuracy = 5.0;
        p.timestamp = 1734190000.0;
        return p;
    });
    FYRE_CHECK(host->invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("42.3601") != std::string::npos);
    FYRE_CHECK(out.find("\"timestamp\"") != std::string::npos);

    motCap->setProvider([]() {
        return MotionSample{0.1, 0.2, -9.8, 0.01, 0.02, 0.03, 0.0, 0.0, 0.0, 1734190000.0};
    });
    FYRE_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"acceleration\"") != std::string::npos);
    FYRE_CHECK(out.find("\"rotationRate\"") != std::string::npos);
    FYRE_CHECK(out.find("-9.8") != std::string::npos);

    // Notifications require explicit permission grant (never silently auto-granted!)
    FYRE_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Hi\",\"body\":\"Test\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"delivered\":false") != std::string::npos);
    FYRE_CHECK(out.find("\"permission_denied\"") != std::string::npos);

    // Default requestPermission without handler returns "undetermined" (never auto-granted!)
    FYRE_CHECK(host->invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"status\":\"undetermined\"") != std::string::npos);

    // Explicit host permission handler denying permission
    notifCap->setPermissionHandler([]() { return PermissionStatus::Denied; });
    FYRE_CHECK(host->invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"status\":\"denied\"") != std::string::npos);

    // Explicit host permission handler granting permission
    notifCap->setPermissionHandler([]() { return PermissionStatus::Granted; });
    FYRE_CHECK(host->invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"status\":\"granted\"") != std::string::npos);

    FYRE_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Build Done\",\"body\":\"0 warnings\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"delivered\":true") != std::string::npos);
    FYRE_CHECK(notifCap->postedHistory().size() == 1);

    if (g_failures > 0) {
        std::cerr << "fyre_optin_capabilities_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_optin_capabilities_tests PASSED (all Layer-3 opt-in privacy capabilities verified).\n";
    return 0;
}
