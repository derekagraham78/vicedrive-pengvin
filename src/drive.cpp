// SPDX-License-Identifier: GPL-3.0-or-later
#include "drive.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace vd {

namespace {

// Speed (km/h) at which each gear reaches redline.
constexpr float kGearTopKmh[kTopGear + 1] = { 1.0f, 48.0f, 82.0f, 118.0f, 152.0f, 186.0f, 230.0f };
constexpr float kCruiseKmh = 175.0f;

} // namespace

DriveSample DemoDrive::Step(float dt) {
    dt = std::clamp(dt, 0.0f, 0.1f);
    t_ += dt;
    clock_ += dt;
    float accel = 0.0f;
    float kmh = std::fabs(speed_) * 3.6f;

    switch (phase_) {
        case Phase::Idle:
            speed_ = 0.0f;
            gear_ = 0;
            if (t_ > 2.5f) {
                phase_ = Phase::Launch;
                gear_ = 1;
                t_ = 0.0f;
            }
            break;
        case Phase::Launch:
            accel = (8.6f - 0.9f * static_cast<float>(gear_ - 1)) * (1.0f - kmh / 260.0f);
            if (gear_ < kTopGear && kmh >= kGearTopKmh[gear_] * 0.98f) {
                ++gear_;
            }
            if (kmh >= kCruiseKmh) {
                phase_ = Phase::Brake;
                t_ = 0.0f;
            }
            break;
        case Phase::Brake:
            accel = -8.5f;
            if (gear_ > 1 && kmh < kGearTopKmh[gear_ - 1] * 0.6f) {
                --gear_;
            }
            if (speed_ + accel * dt <= 0.0f) {
                speed_ = 0.0f;
                accel = 0.0f;
                phase_ = Phase::Reverse;
                gear_ = -1;
                t_ = 0.0f;
            }
            break;
        case Phase::Reverse:
            accel = t_ < 1.6f ? -2.0f : 2.5f;
            if (t_ >= 1.6f && speed_ + accel * dt >= 0.0f) {
                speed_ = 0.0f;
                accel = 0.0f;
                phase_ = Phase::Idle;
                t_ = 0.0f;
            }
            break;
    }
    speed_ += accel * dt;
    kmh = std::fabs(speed_) * 3.6f;

    DriveSample s;
    s.speedKmh = kmh;
    s.gear = gear_;
    if (gear_ > 0) {
        s.rpm = std::clamp(0.18f + 0.82f * kmh / kGearTopKmh[gear_], 0.0f, 1.0f);
    } else {
        s.rpm = 0.12f + (gear_ < 0 ? kmh / 40.0f : 0.01f * std::sin(clock_ * 9.0f));
    }
    s.lonG = accel / 9.81f;
    s.latG = 0.55f * std::sin(clock_ * 0.8f) * std::min(1.0f, kmh / 60.0f);
    return s;
}

void GearEstimate::Update(float kmh, float forwardMps, DriveSample& s) {
    if (forwardMps < -0.5f) {
        gear_ = -1;
    } else if (kmh < 1.0f) {
        gear_ = 0;
    } else {
        gear_ = std::max(gear_, 1);
        while (gear_ < kTopGear && kmh >= kGearTopKmh[gear_] * 0.95f) {
            ++gear_;
        }
        while (gear_ > 1 && kmh < kGearTopKmh[gear_ - 1] * 0.6f) {
            --gear_;
        }
    }
    s.gear = gear_;
    if (gear_ > 0) {
        s.rpm = std::clamp(0.18f + 0.82f * kmh / kGearTopKmh[gear_], 0.0f, 1.0f);
    } else {
        s.rpm = std::clamp(0.12f + (gear_ < 0 ? kmh / 40.0f : 0.0f), 0.0f, 1.0f);
    }
}

void LaunchTimer::Update(float speedKmh, double nowSec, float targetKmh) {
    switch (state_) {
        case State::Idle:
            if (speedKmh < kStandstillKmh) {
                state_ = State::Armed;
            }
            break;
        case State::Armed:
            if (speedKmh >= kStandstillKmh) {
                state_ = State::Running;
                start_ = nowSec;
            }
            break;
        case State::Running:
            if (speedKmh >= targetKmh) {
                last_ = nowSec - start_;
                best_ = best_ > 0.0 ? std::min(best_, last_) : last_;
                state_ = State::Idle;
            } else if (speedKmh < kStandstillKmh) {
                state_ = State::Armed;  // stopped before the target: aborted, ready again
            }
            break;
    }
}

std::vector<int> ParsePattern(const std::string& text) {
    std::vector<int> out;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == ' ' || text[i] == '\t') {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\t') {
            ++j;
        }
        const std::string tok = text.substr(i, j - i);
        if (tok == "?" || tok == "??") {
            out.push_back(-1);
        } else if (tok.size() == 2 && std::isxdigit(static_cast<unsigned char>(tok[0])) &&
                   std::isxdigit(static_cast<unsigned char>(tok[1]))) {
            out.push_back(static_cast<int>(std::strtol(tok.c_str(), nullptr, 16)));
        } else {
            return {};
        }
        i = j;
    }
    return out;
}

const uint8_t* FindPattern(const uint8_t* data, size_t size, const std::vector<int>& pattern) {
    const size_t n = pattern.size();
    if (n == 0 || !data || size < n) {
        return nullptr;
    }
    for (size_t i = 0; i + n <= size; ++i) {
        size_t k = 0;
        while (k < n && (pattern[k] < 0 || data[i + k] == static_cast<uint8_t>(pattern[k]))) {
            ++k;
        }
        if (k == n) {
            return data + i;
        }
    }
    return nullptr;
}

} // namespace vd
