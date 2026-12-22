// SPDX-License-Identifier: GPL-3.0-or-later
// ViceDrive for PengVIn: digital dash and car radio, as a native Linux mod (pengvin ABI 1.4).
//
// Threads: tick runs on the title's script thread (the only place natives may be called), overlay
// on the HUD thread, key and mouse callbacks on the input thread. Settings are read from and written
// to the host's config store. Shared state is copied under one mutex.
#include "pengvin_mod.h"

#include "config.h"
#include "drive.h"
#include "host.h"
#include "media.h"
#include "overlay.h"
#include "radio.h"
#include "spotify.h"
#include "telemetry.h"
#include "telemetry_native.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>

namespace vd {
namespace {

constexpr char kBannerLine[] = "ViceDrive 1.2.2 by PEVsufferer - https://github.com/PEVsufferer/ViceDrive";

// Kept in the binary so the author and licence survive the port, as the Windows build does.
__attribute__((used)) const char kIdentity[] =
    "Project: ViceDrive\n"
    "Version: 1.2.2\n"
    "Author: PEVsufferer\n"
    "Repository: https://github.com/PEVsufferer/ViceDrive\n"
    "License: GPL-3.0\n";

// Settings, in the host's config store. The keys match the Windows ViceDrive.ini names.
enum class Key : uintptr_t {
    Units,
    ShowDash,
    Opacity,
    Volume,
    Muted,
    Station,
    Autoplay,
    PauseOnFocusLoss,
    SpotifyCarSync,
    DemoMode,
    kCount,
};

constexpr uint32_t kVkF8 = PENGVIN_VK_F8;
constexpr uint8_t kVkOem4 = PENGVIN_VK_OEM_4;     // [
constexpr uint8_t kVkOem6 = PENGVIN_VK_OEM_6;     // ]
constexpr uint8_t kVkOemComma = PENGVIN_VK_OEM_COMMA;
constexpr uint8_t kVkOemPeriod = PENGVIN_VK_OEM_PERIOD;
constexpr uint8_t kVkOem5 = PENGVIN_VK_OEM_5;     // backslash
constexpr uint8_t kVkOem7 = PENGVIN_VK_OEM_7;     // apostrophe

struct App {
    const pengvin_host_api_t* host = nullptr;
    bool ready = false;
    std::mutex mx;                    // guards everything below
    Config cfg;
    pengvin_config_id_t ids[static_cast<size_t>(Key::kCount)]{};
    bool panelOpen = false;
    DashView dash;                    // what the overlay draws, set by tick
    bool focused = true;
    VehicleFeed feed;                 // script thread only
    CarSync carSync;                  // script thread only
    LaunchTimer timer;                // script thread only; copied into dash
    double now = 0.0;                 // script thread only
};

App g;

std::filesystem::path DataDir(const pengvin_host_api_t* host) {
    return std::filesystem::path(Str(host->data_dir));
}

void PersistStation(int index) {
    if (g.host && g.ready) {
        g.host->config.set_int(g.host->config.ctx, g.ids[static_cast<size_t>(Key::Station)], index);
    }
}

void PersistBool(Key k, bool v) {
    if (g.host && g.ready) {
        g.host->config.set_bool(g.host->config.ctx, g.ids[static_cast<size_t>(k)], v);
    }
}

void PersistFloat(Key k, float v) {
    if (g.host && g.ready) {
        g.host->config.set_float(g.host->config.ctx, g.ids[static_cast<size_t>(k)], v);
    }
}

// Config change callbacks (from the host's UI or our own set_* calls).
void OnBool(uintptr_t user, pengvin_config_id_t, bool value) {
    std::lock_guard<std::mutex> lk(g.mx);
    switch (static_cast<Key>(user)) {
        case Key::ShowDash: g.cfg.showDash = value; break;
        case Key::Muted:
            g.cfg.muted = value;
            if (radio::Snapshot().muted != value) {
                radio::ToggleMute();
            }
            break;
        case Key::Autoplay: g.cfg.autoplay = value; break;
        case Key::PauseOnFocusLoss: g.cfg.pauseOnFocusLoss = value; break;
        case Key::SpotifyCarSync: g.cfg.spotifyCarSync = value; break;
        default: break;
    }
}

void OnFloat(uintptr_t user, pengvin_config_id_t, double value) {
    std::lock_guard<std::mutex> lk(g.mx);
    switch (static_cast<Key>(user)) {
        case Key::Opacity: g.cfg.opacity = static_cast<float>(value); break;
        case Key::Volume:
            g.cfg.volume = static_cast<float>(value);
            radio::SetVolume(g.cfg.volume);
            break;
        default: break;
    }
}

void OnInt(uintptr_t user, pengvin_config_id_t, int64_t value) {
    if (static_cast<Key>(user) == Key::Station) {
        {
            std::lock_guard<std::mutex> lk(g.mx);
            g.cfg.station = static_cast<int>(value);
        }
        // Our own PersistStation() can come back here: only retune when the source really differs.
        if (radio::Index() != static_cast<int>(value)) {
            radio::Select(static_cast<int>(value));
        }
    }
}

void OnChoice(uintptr_t user, pengvin_config_id_t, uint32_t index) {
    std::lock_guard<std::mutex> lk(g.mx);
    switch (static_cast<Key>(user)) {
        case Key::Units: g.cfg.units = index == 1 ? Units::Mph : Units::Kmh; break;
        case Key::DemoMode:
            g.cfg.demoMode = index == 1 ? DemoMode::On : index == 2 ? DemoMode::Off : DemoMode::Auto;
            break;
        default: break;
    }
}

void RegisterSettings(const pengvin_host_api_t* h) {
    const auto& c = h->config;
    const pengvin_utf8_t units[] = { Utf8("km/h"), Utf8("mph") };
    const pengvin_utf8_t demo[] = { Utf8("auto"), Utf8("on (demo)"), Utf8("off") };
    const auto idx = [](Key k) { return static_cast<size_t>(k); };

    g.ids[idx(Key::Units)] = c.register_choice(c.ctx, Utf8("units"), Utf8("Dash units"),
        Utf8("Speed unit on the dash"), units, 2, 0, OnChoice, static_cast<uintptr_t>(Key::Units));
    g.ids[idx(Key::ShowDash)] = c.register_bool(c.ctx, Utf8("show_dash"), Utf8("Show dash"),
        Utf8("Show the digital dash (Shift+F8 toggles it)"), true, OnBool, static_cast<uintptr_t>(Key::ShowDash));
    g.ids[idx(Key::Opacity)] = c.register_float(c.ctx, Utf8("opacity"), Utf8("Panel opacity"),
        Utf8("Background opacity of the dash and radio panel"), 0.88, 0.2, 1.0, 0.01, OnFloat,
        static_cast<uintptr_t>(Key::Opacity));
    g.ids[idx(Key::Volume)] = c.register_float(c.ctx, Utf8("volume"), Utf8("Radio volume"),
        Utf8("Car radio volume"), 0.6, 0.0, 1.0, 0.05, OnFloat, static_cast<uintptr_t>(Key::Volume));
    g.ids[idx(Key::Muted)] = c.register_bool(c.ctx, Utf8("muted"), Utf8("Radio muted"),
        Utf8("Car radio muted"), false, OnBool, static_cast<uintptr_t>(Key::Muted));
    g.ids[idx(Key::Station)] = c.register_int(c.ctx, Utf8("station"), Utf8("Station"),
        Utf8("Last tuned source: stations first, then playlists, Spotify last"), 0, 0, 9999, 1, OnInt,
        static_cast<uintptr_t>(Key::Station));
    g.ids[idx(Key::Autoplay)] = c.register_bool(c.ctx, Utf8("autoplay"), Utf8("Radio autoplay"),
        Utf8("Start the radio playing when the game starts"), false, OnBool, static_cast<uintptr_t>(Key::Autoplay));
    g.ids[idx(Key::PauseOnFocusLoss)] = c.register_bool(c.ctx, Utf8("pause_on_focus_loss"),
        Utf8("Pause when tabbed out"), Utf8("Pause the radio while the game window is not focused"), true, OnBool,
        static_cast<uintptr_t>(Key::PauseOnFocusLoss));
    g.ids[idx(Key::SpotifyCarSync)] = c.register_bool(c.ctx, Utf8("spotify_car_sync"), Utf8("Spotify car sync"),
        Utf8("With the Spotify source tuned: play in a vehicle, pause on foot"), false, OnBool,
        static_cast<uintptr_t>(Key::SpotifyCarSync));
    g.ids[idx(Key::DemoMode)] = c.register_choice(c.ctx, Utf8("demo_mode"), Utf8("Dash data"),
        Utf8("auto: live from the game. on: built-in demo drive. off: never demo"), demo, 3, 0, OnChoice,
        static_cast<uintptr_t>(Key::DemoMode));
}

void LoadSettings(const pengvin_host_api_t* h) {
    const auto& c = h->config;
    const auto id = [&](Key k) { return g.ids[static_cast<size_t>(k)]; };
    g.cfg.units = c.get_choice(c.ctx, id(Key::Units)) == 1 ? Units::Mph : Units::Kmh;
    g.cfg.showDash = c.get_bool(c.ctx, id(Key::ShowDash));
    g.cfg.opacity = static_cast<float>(c.get_float(c.ctx, id(Key::Opacity)));
    g.cfg.volume = static_cast<float>(c.get_float(c.ctx, id(Key::Volume)));
    g.cfg.muted = c.get_bool(c.ctx, id(Key::Muted));
    g.cfg.station = static_cast<int>(c.get_int(c.ctx, id(Key::Station)));
    g.cfg.autoplay = c.get_bool(c.ctx, id(Key::Autoplay));
    g.cfg.pauseOnFocusLoss = c.get_bool(c.ctx, id(Key::PauseOnFocusLoss));
    g.cfg.spotifyCarSync = c.get_bool(c.ctx, id(Key::SpotifyCarSync));
    const uint32_t demo = c.get_choice(c.ctx, id(Key::DemoMode));
    g.cfg.demoMode = demo == 1 ? DemoMode::On : demo == 2 ? DemoMode::Off : DemoMode::Auto;
    g.feed.SetDemoMode(g.cfg.demoMode);
}

void ToggleDash() {
    bool show;
    {
        std::lock_guard<std::mutex> lk(g.mx);
        g.cfg.showDash = !g.cfg.showDash;
        show = g.cfg.showDash;
    }
    PersistBool(Key::ShowDash, show);
}

void ChangeStation(int dir) {
    radio::Step(dir);
    PersistStation(radio::Index());
    {
        std::lock_guard<std::mutex> lk(g.mx);
        g.cfg.station = radio::Index();
    }
}

void ChangeVolume(float delta) {
    float v;
    {
        std::lock_guard<std::mutex> lk(g.mx);
        g.cfg.volume = std::clamp(g.cfg.volume + delta, 0.0f, 1.0f);
        v = g.cfg.volume;
    }
    radio::SetVolume(v);
    PersistFloat(Key::Volume, v);
}

void ToggleMute() {
    const bool muted = radio::ToggleMute();
    {
        std::lock_guard<std::mutex> lk(g.mx);
        g.cfg.muted = muted;
    }
    PersistBool(Key::Muted, muted);
}

void TogglePower() {
    radio::SetPower(!radio::Power());
}

// Spotify source with the panel's keys: [ ] change the track, unless Shift is held or the wheel is used.
void SpotifyTrack(int dir) {
    if (dir > 0) {
        spotify::Next();
    } else {
        spotify::Previous();
    }
}

// Shared by the tick and the overlay: what the Spotify source shows.
void SpotifyDisplay(radio::Status& r) {
    if (!r.isSpotify || !radio::Power()) {
        return;
    }
    const spotify::Snapshot s = spotify::Get();
    if (!s.running) {
        r.state = radio::State::Error;
        r.error = "SPOTIFY NOT RUNNING";
        r.title.clear();
        return;
    }
    r.state = s.playing ? radio::State::Playing : radio::State::Paused;
    r.title = FormatTrack(s.artist, s.title);
    if (r.title.empty()) {
        r.title = "Spotify";
    }
    r.changeTick = std::max(r.changeTick, s.changeTick);
}

// ---- Callbacks -----------------------------------------------------------------------------------

void OnTick(uintptr_t, uint32_t, double dt, bool) {
    try {
        const float fdt = static_cast<float>(dt);
        NativeReading nr;
        native::Read(g.host->natives, fdt, nr);
        g.now += dt;

        const bool focused = g.host->input.window_focused ? g.host->input.window_focused() : true;
        bool pauseOnFocusLoss;
        bool carSyncOn;
        {
            std::lock_guard<std::mutex> lk(g.mx);
            pauseOnFocusLoss = g.cfg.pauseOnFocusLoss;
            carSyncOn = g.cfg.spotifyCarSync;
            g.focused = focused;
        }
        radio::SetFocusPaused(pauseOnFocusLoss && !focused);

        const DriveSample s = g.feed.Step(fdt, nr);
        {
            std::lock_guard<std::mutex> lk(g.mx);
            g.timer.Update(s.speedKmh, g.now, LaunchTargetKmh(g.cfg.units == Units::Mph));
        }

        const bool spotifySelected = radio::SpotifySelected();
        switch (g.carSync.Update(carSyncOn, spotifySelected, nr.inVehicle, focused)) {
            case CarSync::Action::Resume: spotify::Resume(); break;
            case CarSync::Action::Pause: spotify::Pause(); break;
            case CarSync::Action::None: break;
        }

        std::lock_guard<std::mutex> lk(g.mx);
        g.dash.sample = s;
        g.dash.timer = g.timer;
        g.dash.now = g.now;
        g.dash.feed = g.feed.State();
    } catch (...) {
        // Never unwind into the title's script thread.
    }
}

void OnOverlay(uintptr_t, const pengvin_overlay_t* surface) {
    if (!surface) {
        return;
    }
    try {
        OverlayState st;
        radio::Status r = radio::Snapshot();
        SpotifyDisplay(r);
        {
            std::lock_guard<std::mutex> lk(g.mx);
            st.dash = g.dash;
            st.panelOpen = g.panelOpen;
            st.showDash = g.cfg.showDash;
            st.units = g.cfg.units;
            st.opacity = g.cfg.opacity;
        }
        st.radio = r;
        st.spotifyTrack = r.title;
        st.nowMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        DrawOverlay(*surface, st);
    } catch (...) {
        // Drop this frame.
    }
}

bool OnKey(uintptr_t, uint8_t vk, bool down, uint16_t, uint8_t modifiers) {
    if (!down) {
        return false;
    }
    try {
        const bool shift = (modifiers & PENGVIN_MOD_SHIFT) != 0;
        const bool other = (modifiers & (PENGVIN_MOD_CTRL | PENGVIN_MOD_ALT)) != 0;
        if (other) {
            return false;  // exact modifiers only: Ctrl+F8 is the game's, not ours
        }
        if (vk == kVkF8) {
            if (shift) {
                ToggleDash();
            } else {
                std::lock_guard<std::mutex> lk(g.mx);
                g.panelOpen = !g.panelOpen;
            }
            return true;
        }
        bool open;
        {
            std::lock_guard<std::mutex> lk(g.mx);
            open = g.panelOpen;
        }
        if (!open) {
            return false;
        }
        const bool spotifyTune = radio::SpotifySelected() && !shift;
        switch (vk) {
            case kVkOem4:
                if (spotifyTune) SpotifyTrack(-1); else ChangeStation(-1);
                return true;
            case kVkOem6:
                if (spotifyTune) SpotifyTrack(+1); else ChangeStation(+1);
                return true;
            case kVkOemComma: ChangeVolume(-0.05f); return true;
            case kVkOemPeriod: ChangeVolume(+0.05f); return true;
            case kVkOem5: ToggleMute(); return true;
            case kVkOem7: TogglePower(); return true;
            default: return false;
        }
    } catch (...) {
        return false;
    }
}

bool OnMouse(uintptr_t, uint8_t, int32_t, int32_t, int32_t wheel) {
    if (wheel == 0) {
        return false;
    }
    try {
        bool open;
        {
            std::lock_guard<std::mutex> lk(g.mx);
            open = g.panelOpen;
        }
        if (!open) {
            return false;
        }
        ChangeStation(wheel > 0 ? +1 : -1);
        return true;
    } catch (...) {
        return false;
    }
}

void OnShutdown(uintptr_t) {
    try {
        spotify::Shutdown();
        radio::Shutdown();
        native::Reset();
        g.ready = false;
    } catch (...) {
    }
}

bool Init(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* cb) {
    g.host = host;
    RegisterSettings(host);
    LoadSettings(host);

    radio::Start(host, DataDir(host), g.cfg.volume, g.cfg.muted, g.cfg.station, g.cfg.autoplay);
    spotify::Start(host);
    g.ready = true;

    Log(host, PENGVIN_LOG_INFO, std::string(kBannerLine));
    cb->user = 0;
    cb->tick = OnTick;
    cb->overlay = OnOverlay;
    cb->on_key = OnKey;
    cb->on_mouse = OnMouse;
    cb->shutdown = OnShutdown;
    return true;
}

} // namespace
} // namespace vd

// The host calls this once. Returns false to refuse loading.
extern "C" bool pengvin_mod_entry(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks) {
    if (!host || !callbacks) {
        return false;
    }
    if (host->abi_version != PENGVIN_MOD_ABI_VERSION || host->size < sizeof(pengvin_host_api_t)) {
        return false;
    }
    if (callbacks->size < sizeof(pengvin_mod_callbacks_t)) {
        return false;
    }
    try {
        return vd::Init(host, callbacks);
    } catch (...) {
        return false;
    }
}
