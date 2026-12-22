// SPDX-License-Identifier: GPL-3.0-or-later
// The car radio: one worker thread runs ffmpeg (a helper program) and plays its PCM through the
// host's audio stream. Sources: stations.json, then playlists/, then Spotify last.
#pragma once

#include "media.h"
#include "pengvin_mod.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace vd::radio {

enum class State : uint8_t { Off, Connecting, Playing, Paused, Error };

struct Status {
    State state = State::Off;
    std::string source;      // station or playlist name
    std::string detail;     // genre, or "track 3/12"
    std::string title;      // track title, or "LIVE STREAM"
    std::string error;
    bool isStream = true;
    bool isSpotify = false;  // Spotify plays itself; the panel shows and steers it
    bool muted = false;
    float volume = 0.6f;
    int index = 0;
    int count = 0;
    uint64_t changeTick = 0; // steady-clock milliseconds of the last station or track change
    std::array<float, kBands> bands{};
};

// Loads stations.json (writing the presets when missing) and playlists/ from dataDir, adds Spotify
// last, and starts the worker. host must stay valid until Shutdown().
void Start(const pengvin_host_api_t* host, const std::filesystem::path& dataDir, float volume, bool muted, int index,
           bool autoplay);

void SetPower(bool on);
bool Power();
void Step(int dir);            // previous (-1) or next (+1) source; powers on
void Select(int index);        // tunes to a source by index (clamped); powers on
void SetVolume(float volume);  // 0..1
bool ToggleMute();             // returns the new muted state
void SetFocusPaused(bool paused);
bool SpotifySelected();
int Index();
Status Snapshot();

void Shutdown();

} // namespace vd::radio
