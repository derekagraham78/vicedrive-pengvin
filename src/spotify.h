// SPDX-License-Identifier: GPL-3.0-or-later
// Spotify as a radio source. On Linux the Spotify desktop app publishes MPRIS over D-Bus, so the
// playerctl helper reads its track and steers it. No API key or login is needed.
#pragma once

#include "pengvin_mod.h"

#include <cstdint>
#include <string>

namespace vd::spotify {

struct Snapshot {
    bool running = false;    // an MPRIS player named spotify exists
    bool playing = false;
    std::string artist;     // UTF-8
    std::string title;
    uint64_t changeTick = 0; // steady-clock milliseconds of the last track change
};

// Starts the worker thread (once). host must stay valid until Shutdown().
void Start(const pengvin_host_api_t* host);
Snapshot Get();

void Next();
void Previous();
void Resume();
void Pause();

// Stops the worker. Commands still queued are dropped.
void Shutdown();

} // namespace vd::spotify
