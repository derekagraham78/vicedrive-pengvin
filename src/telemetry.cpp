// SPDX-License-Identifier: GPL-3.0-or-later
#include "telemetry.h"

#include <algorithm>
#include <cmath>

namespace vd {

float LateralG(const float prevVel[3], const float vel[3], const float fwd[3], float dt) {
    if (!(dt > 0.0f)) {
        return 0.0f;
    }
    const float rx = fwd[1];
    const float ry = -fwd[0];
    const float len = std::sqrt(rx * rx + ry * ry);
    if (!(len > 1e-4f)) {
        return 0.0f;  // pointing straight up or down: no meaningful "right"
    }
    const float ax = (vel[0] - prevVel[0]) / dt;
    const float ay = (vel[1] - prevVel[1]) / dt;
    const float g = (ax * rx + ay * ry) / len / 9.81f;
    return std::isfinite(g) ? std::clamp(g, -3.0f, 3.0f) : 0.0f;
}

DriveSample VehicleFeed::Step(float dt, const NativeReading& native) {
    if (demoMode_ == DemoMode::On) {
        state_ = FeedState::Demo;
        return demo_.Step(dt);
    }
    if (native.attached) {
        return StepNative(dt, native);
    }
    state_ = FeedState::NoSignal;  // the first script tick hasn't run yet
    lastKmh_ = 0.0f;
    gearbox_.Reset();
    return {};
}

DriveSample VehicleFeed::StepNative(float dt, const NativeReading& native) {
    if (!native.inVehicle) {
        state_ = FeedState::OnFoot;
        lastKmh_ = 0.0f;
        gearbox_.Reset();
        return {};
    }
    DriveSample s;
    const float kmh = native.speedMps * 3.6f;
    s.speedKmh = std::isfinite(kmh) ? std::clamp(kmh, 0.0f, 999.0f) : 0.0f;
    gearbox_.Update(s.speedKmh, native.forwardMps, s);
    s.latG = std::isfinite(native.latG) ? std::clamp(native.latG, -3.0f, 3.0f) : 0.0f;
    state_ = FeedState::Live;
    return Finish(s, dt);
}

DriveSample VehicleFeed::Finish(DriveSample s, float dt) {
    if (dt > 0.0f) {
        s.lonG = std::clamp((s.speedKmh - lastKmh_) / 3.6f / dt / 9.81f, -3.0f, 3.0f);
    }
    lastKmh_ = s.speedKmh;
    return s;
}

} // namespace vd
