// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.h"
#include "drive.h"
#include "pengvin_mod.h"
#include "radio.h"
#include "telemetry.h"

#include <string>

namespace vd {

struct DashView {
    DriveSample sample;
    LaunchTimer timer;
    double now = 0.0;     // seconds, steady clock
    FeedState feed = FeedState::NoSignal;
};

// Everything the overlay needs for one frame, copied under the app's lock before drawing.
struct OverlayState {
    DashView dash;
    radio::Status radio;
    bool panelOpen = false;
    bool showDash = true;
    Units units = Units::Kmh;
    float opacity = 0.88f;
    std::string spotifyTrack;   // "Artist — Title", or the reason it can't be shown
    bool spotifyRunning = false;
    uint64_t nowMs = 0;         // steady clock, for the now-playing banner
};

// Draws the dash bottom-left, the radio panel (or the now-playing banner) beside it.
void DrawOverlay(const pengvin_overlay_t& surface, const OverlayState& state);

} // namespace vd
