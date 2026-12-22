// SPDX-License-Identifier: GPL-3.0-or-later
// User settings. On pengvin they live in the host's config store (registered in mod.cpp), not in an INI.
#pragma once

#include <cstdint>

namespace vd {

enum class Units : uint8_t { Kmh = 0, Mph = 1 };
enum class DemoMode : uint8_t { Auto = 0, On = 1, Off = 2 };

struct Config {
    Units units = Units::Kmh;
    bool showDash = true;
    float opacity = 0.88f;
    float volume = 0.6f;
    bool muted = false;
    int station = 0;
    bool autoplay = false;
    bool pauseOnFocusLoss = true;
    bool spotifyCarSync = false;
    DemoMode demoMode = DemoMode::Auto;
};

} // namespace vd
