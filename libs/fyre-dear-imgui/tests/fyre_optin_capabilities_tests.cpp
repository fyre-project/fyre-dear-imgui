#include "fyre/imgui/fyre_dear_imgui.hpp"
#include "fyre/location/location_capability.hpp"
#include "fyre/motion/motion_capability.hpp"
#include "fyre/notifications/notifications_capability.hpp"

#include <algorithm>
#include <iostream>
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
    auto locCap = std::make_shared<FyreLocationCapability>([]() {
        return GeoPosition{42.3601, -71.0589, 5.0, 12.0, 2.0, 90.0, 1.2};
    });
    auto motCap = std::make_shared<FyreMotionCapability>([]() {
        return MotionSample{0.1, 0.2, -9.8, 0.01, 0.02, 0.03, 0.0, 0.0, 1.57, 1000.0};
    });
    auto notifCap = std::make_shared<FyreNotificationsCapability>();

    FYRE_CHECK(engine.registerCapability(locCap));
    FYRE_CHECK(engine.registerCapability(motCap));
    FYRE_CHECK(engine.registerCapability(notifCap));
    FYRE_CHECK(engine.start() == Status::Ok);

    // Verify boot-time DialectManifest now includes all 3 opt-in IDs
    auto manifest = host->queryDialectManifest();
    FYRE_CHECK(manifest.has_value());
    const auto& caps = manifest->capabilityIds;
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.geolocation") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.motion") != caps.end());
    FYRE_CHECK(std::find(caps.begin(), caps.end(), "fyre.notifications") != caps.end());

    // Invoke all 3 via crane_mock_host_invoke_capability
    std::string out;
    FYRE_CHECK(host->invokeCapability("fyre.geolocation", "requestCurrentPosition", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("42.3601") != std::string::npos);

    FYRE_CHECK(host->invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("-9.8") != std::string::npos);

    // Notifications require explicit permission first
    FYRE_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Hi\",\"body\":\"Test\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"error\"") != std::string::npos);

    FYRE_CHECK(host->invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"granted\":true") != std::string::npos);

    FYRE_CHECK(host->invokeCapability("fyre.notifications", "post", "{\"title\":\"Build Done\",\"body\":\"0 warnings\"}", out) == Status::Ok);
    FYRE_CHECK(out.find("\"posted\":true") != std::string::npos);
    FYRE_CHECK(notifCap->postedHistory().size() == 1);

    if (g_failures > 0) {
        std::cerr << "fyre_optin_capabilities_tests FAILED with " << g_failures << " error(s).\n";
        return 1;
    }
    std::cout << "fyre_optin_capabilities_tests PASSED (all Layer-3 opt-in privacy capabilities verified).\n";
    return 0;
}
