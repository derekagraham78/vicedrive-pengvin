// SPDX-License-Identifier: GPL-3.0-or-later
// Pure radio data: stations.json, the playlists/ folder, and spectrum bands.
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace vd {

struct Station {
    std::string name;
    std::string url;
    std::string genre;
};

// A JSON array of flat objects with string fields name / url / genre. Entries without a url are
// skipped; other keys and non-string values are ignored. Returns false (and leaves out empty) on
// malformed JSON.
bool ParseStations(std::string_view json, std::vector<Station>& out);

// The presets written to stations.json on first run.
const char* DefaultStationsJson();

struct Playlist {
    std::string name;                              // UTF-8
    std::vector<std::filesystem::path> tracks;     // sorted
};

bool IsAudioFile(const std::filesystem::path& p);

// Each sub-folder of dir is one playlist (its files, recursively); loose files in dir form "Local Files".
std::vector<Playlist> ScanPlaylists(const std::filesystem::path& dir);

std::string PathToUtf8(const std::filesystem::path& p);

constexpr size_t kFftSize = 1024;
constexpr size_t kBands = 16;

// Log-spaced magnitude bands (40 Hz .. 16 kHz) of kFftSize mono samples, each mapped from
// -60..0 dBFS to 0..1.
std::array<float, kBands> ComputeBands(const float* mono, float sampleRate);

// "Artist <em dash> Track Title" (UTF-8 em dash), trimmed; either part alone when the other is empty.
std::string FormatTrack(std::string_view artist, std::string_view title);

// Spotify car sync: edge-triggered, so it only ever pauses what it resumed and never fights the user
// between edges. Active = sync on, the Spotify station selected, in a vehicle and the game focused.
class CarSync {
public:
    enum class Action { None, Resume, Pause };
    Action Update(bool enabled, bool spotifySelected, bool inVehicle, bool focused);

private:
    bool active_ = false;
};

// RBJ biquad low-pass (Q = 0.707), one per channel. Cabin EQ adds gain * LowPass(x) on top of the
// direct signal, which is a low shelf: Spotify's own output can't be muted without silencing the capture.
struct LowPass {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;
    void Set(float cutoffHz, float sampleRate);
    float Process(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

} // namespace vd
