// SPDX-License-Identifier: GPL-3.0-or-later
// Pure dash logic (no Windows or D3D state): demo physics, the 0-100 timer, AOB patterns.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vd {

constexpr float kKmhPerMph = 1.609344f;
constexpr int kTopGear = 6;

struct DriveSample {
    float speedKmh = 0.0f;
    float rpm = 0.0f;      // 0..1 of redline
    int gear = 0;          // -1 R, 0 N, 1..6
    float latG = 0.0f;
    float lonG = 0.0f;
};

// A looping launch / cruise / brake cycle so the dash shows life when nothing is bound.
class DemoDrive {
public:
    DriveSample Step(float dt);

private:
    enum class Phase { Idle, Launch, Brake, Reverse } phase_ = Phase::Idle;
    float t_ = 0.0f;       // time in phase
    float clock_ = 0.0f;
    float speed_ = 0.0f;   // m/s, signed
    int gear_ = 0;
};

// Gear and RPM from speed alone, with the demo's ratios and shift hysteresis, for feeds that have
// no gear or RPM of their own. shortcut: a fixed 6-speed model, replace with real values when a verified native or offset exists.
class GearEstimate {
public:
    void Update(float kmh, float forwardMps, DriveSample& s);
    void Reset() { gear_ = 0; }

private:
    int gear_ = 0;
};

// 0-100 km/h (or 0-60 mph): armed at a standstill, runs from the first movement, stops at the target.
class LaunchTimer {
public:
    enum class State { Idle, Armed, Running };

    void Update(float speedKmh, double nowSec, float targetKmh);
    State GetState() const { return state_; }
    double Elapsed(double nowSec) const { return state_ == State::Running ? nowSec - start_ : 0.0; }
    double Last() const { return last_; }
    double Best() const { return best_; }

    static constexpr float kStandstillKmh = 0.5f;

private:
    State state_ = State::Idle;
    double start_ = 0.0;
    double last_ = 0.0;
    double best_ = 0.0;
};

inline float LaunchTargetKmh(bool mph) { return mph ? 60.0f * kKmhPerMph : 100.0f; }

// "48 8B 05 ?? ?? ?? ??" -> bytes, -1 for a wildcard. Empty on any malformed token.
std::vector<int> ParsePattern(const std::string& text);

// First match of pattern in [data, data + size), or nullptr.
const uint8_t* FindPattern(const uint8_t* data, size_t size, const std::vector<int>& pattern);

} // namespace vd
