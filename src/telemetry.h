// SPDX-License-Identifier: GPL-3.0-or-later
// Feeds the dash: live vehicle values from the title's natives, or the demo drive.
#pragma once

#include "config.h"
#include "drive.h"

#include <cstdint>

namespace vd {

enum class FeedState : uint8_t {
    Demo,      // demo_mode=on, or the built-in drive
    Live,      // in a vehicle, live values from the natives
    OnFoot,    // natives attached, not in a vehicle
    NoSignal,  // natives not attached yet (the first script tick hasn't run)
};

// What the natives bridge last saw, filled on the script thread (see telemetry_native.h).
struct NativeReading {
    bool attached = false;     // natives were called this tick
    bool inVehicle = false;
    float speedMps = 0.0f;
    float forwardMps = 0.0f;   // signed, < 0 when rolling backwards
    float latG = 0.0f;
};

// Sideways acceleration in G: the change of world velocity, projected on the vehicle's right
// (forward rotated -90 degrees about the up axis z). Positive = pushed to the right.
float LateralG(const float prevVel[3], const float vel[3], const float fwd[3], float dt);

class VehicleFeed {
public:
    void SetDemoMode(DemoMode mode) { demoMode_ = mode; }
    DriveSample Step(float dt, const NativeReading& native);
    FeedState State() const { return state_; }

private:
    DriveSample StepNative(float dt, const NativeReading& native);
    DriveSample Finish(DriveSample s, float dt);

    DemoMode demoMode_ = DemoMode::Auto;
    FeedState state_ = FeedState::NoSignal;
    float lastKmh_ = 0.0f;
    DemoDrive demo_;
    GearEstimate gearbox_;
};

} // namespace vd
