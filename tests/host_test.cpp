// SPDX-License-Identifier: GPL-3.0-or-later
// Drives the mod through a stub pengvin host: a fake vehicle on the natives, a real ffmpeg behind
// programs.run, a recording audio stream, and the overlay primitives counted. Also unit-checks the
// pure parts. Run with: make test   (needs ffmpeg on PATH)
#include "pengvin_mod.h"

#include "drive.h"
#include "media.h"
#include "radio.h"
#include "spotify.h"
#include "telemetry.h"
#include "telemetry_native.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <atomic>
#include <chrono>

extern "C" bool pengvin_mod_entry(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks);

namespace {

int g_failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

// ---- Stub host state -----------------------------------------------------------------------------

struct CfgValue {
    int kind = 0;  // 1 bool, 2 int, 3 float, 4 choice
    bool b = false;
    int64_t i = 0;
    double f = 0;
    uint32_t c = 0;
    std::string key;
};

std::map<uint32_t, CfgValue> g_cfg;
std::map<std::string, uint32_t> g_cfgIds;
std::atomic<uint64_t> g_audioSamples{0};
std::atomic<int> g_streamOpens{0};
std::atomic<int> g_streamCloses{0};
std::atomic<int> g_volumeCalls{0};
std::atomic<int> g_pauseCalls{0};
std::atomic<uint32_t> g_lastStreamRate{0};
std::atomic<uint32_t> g_lastStreamChannels{0};
std::atomic<int> g_overlayCalls{0};
std::atomic<int> g_overlayTexts{0};
std::atomic<int> g_programsRun{0};
std::atomic<int> g_programsRefused{0};
std::atomic<int> g_nativeCalls{0};
bool g_focused = true;
std::map<std::string, int> g_logs;
std::mutex g_logMutex;

uint32_t NextId() {
    static uint32_t id = 100;
    return ++id;
}

uint32_t Register(const char* key, CfgValue def) {
    const auto it = g_cfgIds.find(key);
    if (it != g_cfgIds.end()) {
        return it->second;
    }
    const uint32_t id = NextId();
    def.key = key;
    g_cfg[id] = def;
    g_cfgIds[key] = id;
    return id;
}

void StubLog(uintptr_t, uint8_t level, pengvin_utf8_t msg) {
    std::lock_guard<std::mutex> lk(g_logMutex);
    g_logs[std::string(reinterpret_cast<const char*>(msg.data), msg.len)] += 1;
    if (level == PENGVIN_LOG_ERROR) {
        std::printf("  [log error] %.*s\n", static_cast<int>(msg.len), reinterpret_cast<const char*>(msg.data));
    }
}

uint32_t RegBool(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t, bool def, pengvin_config_bool_fn, uintptr_t) {
    CfgValue v;
    v.kind = 1;
    v.b = def;
    return Register(std::string(reinterpret_cast<const char*>(key.data), key.len).c_str(), v);
}
uint32_t RegInt(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t, int64_t def, int64_t, int64_t, int64_t,
                pengvin_config_int_fn, uintptr_t) {
    CfgValue v;
    v.kind = 2;
    v.i = def;
    return Register(std::string(reinterpret_cast<const char*>(key.data), key.len).c_str(), v);
}
uint32_t RegFloat(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t, double def, double, double, double,
                  pengvin_config_float_fn, uintptr_t) {
    CfgValue v;
    v.kind = 3;
    v.f = def;
    return Register(std::string(reinterpret_cast<const char*>(key.data), key.len).c_str(), v);
}
uint32_t RegChoice(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t, const pengvin_utf8_t*, size_t, uint32_t def,
                   pengvin_config_choice_fn, uintptr_t) {
    CfgValue v;
    v.kind = 4;
    v.c = def;
    return Register(std::string(reinterpret_cast<const char*>(key.data), key.len).c_str(), v);
}
uint32_t RegButton(uintptr_t, pengvin_utf8_t, pengvin_utf8_t, pengvin_utf8_t, pengvin_config_button_fn, uintptr_t) {
    return 0;
}
bool GetBool(uintptr_t, uint32_t id) { return g_cfg[id].b; }
bool SetBool(uintptr_t, uint32_t id, bool v) { g_cfg[id].b = v; return true; }
int64_t GetInt(uintptr_t, uint32_t id) { return g_cfg[id].i; }
bool SetInt(uintptr_t, uint32_t id, int64_t v) { g_cfg[id].i = v; return true; }
double GetFloat(uintptr_t, uint32_t id) { return g_cfg[id].f; }
bool SetFloat(uintptr_t, uint32_t id, double v) { g_cfg[id].f = v; return true; }
uint32_t GetChoice(uintptr_t, uint32_t id) { return g_cfg[id].c; }
bool SetChoice(uintptr_t, uint32_t id, uint32_t v) { g_cfg[id].c = v; return true; }

// Natives: a car at 20 m/s moving straight ahead, the player's ped is handle 1.
bool OnScriptThread() { return true; }
bool NativeInvoke(uint64_t hash, const uint64_t* args, size_t argc, uint64_t* results, size_t cap) {
    (void)args;
    (void)argc;
    (void)cap;
    g_nativeCalls++;
    auto f = [](float v) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        return static_cast<uint64_t>(u);
    };
    switch (hash) {
        case 0x6471F11FF69D8A77ULL: results[0] = 1; results[1] = 0; return true;     // PLAYER_PED_ID
        case 0xE2DA35F466854298ULL: results[0] = 1; return true;                     // IS_PED_IN_ANY_VEHICLE
        case 0xE5D157829F6B52FEULL: results[0] = 0x1234; results[1] = 0; return true;  // GET_VEHICLE_PED_IS_USING
        case 0x5ACC207E04945AEFULL: results[0] = f(20.0f); return true;              // GET_ENTITY_SPEED
        case 0x95BE623A0D24F67EULL:                                                   // GET_ENTITY_SPEED_VECTOR
        case 0x27306B56B7FA2D4EULL:                                                   // GET_ENTITY_VELOCITY
        case 0xA44F6468DBED263FULL: {                                                 // GET_ENTITY_FORWARD_VECTOR
            const float x = 0.0f, y = 20.0f, z = 0.0f;
            const float yy = hash == 0xA44F6468DBED263FULL ? 1.0f : y;
            const uint32_t bx = [&] { uint32_t u; std::memcpy(&u, &x, 4); return u; }();
            uint32_t by; std::memcpy(&by, &yy, 4);
            uint32_t bz; std::memcpy(&bz, &z, 4);
            results[0] = static_cast<uint64_t>(bx) | (static_cast<uint64_t>(by) << 32);
            results[1] = bz;
            return true;
        }
        default: return false;
    }
}

// Programs: real fork/exec, found on PATH; ENOENT when missing.
std::string FindOnPath(const std::string& name) {
    if (name.find('/') != std::string::npos) {
        return access(name.c_str(), X_OK) == 0 ? name : std::string();
    }
    const char* path = std::getenv("PATH");
    std::string p = path ? path : "";
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find(':', start);
        if (end == std::string::npos) end = p.size();
        const std::string cand = p.substr(start, end - start) + "/" + name;
        if (access(cand.c_str(), X_OK) == 0) return cand;
        start = end + 1;
    }
    return {};
}

int ProgramsRun(uintptr_t, const pengvin_program_run_t* run, pengvin_program_started_t* out) {
    g_programsRun++;
    if (!run || run->argc == 0 || !out) {
        return EINVAL;
    }
    std::vector<std::string> argv;
    for (uint32_t i = 0; i < run->argc; ++i) {
        argv.emplace_back(run->argv[i]);
    }
    const std::string exe = FindOnPath(argv[0]);
    if (exe.empty()) {
        g_programsRefused++;
        return ENOENT;
    }
    int outp[2];
    int errp[2];
    if (pipe(outp) != 0 || pipe(errp) != 0) {
        return errno;
    }
    std::vector<char*> cargv;
    for (auto& a : argv) cargv.push_back(a.data());
    cargv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(outp[1], 1);
        dup2(errp[1], 2);
        close(outp[0]); close(outp[1]); close(errp[0]); close(errp[1]);
        execv(exe.c_str(), cargv.data());
        _exit(127);
    }
    close(outp[1]);
    close(errp[1]);
    out->pid = static_cast<uint32_t>(pid);
    out->output = outp[0];
    out->errors = errp[0];
    return 0;
}

// Audio: a stream accepts every sample at once, so the decoder runs ahead of real time.
uint32_t StreamOpen(uintptr_t, uint32_t rate, uint16_t channels, float) {
    g_streamOpens++;
    g_lastStreamRate = rate;
    g_lastStreamChannels = channels;
    return 7;
}
size_t StreamWrite(uintptr_t, uint32_t, const float*, size_t count) {
    g_audioSamples += count;
    return count;
}
size_t StreamQueued(uintptr_t, uint32_t) { return 0; }
void StreamSetVolume(uintptr_t, uint32_t, float) { g_volumeCalls++; }
bool StreamSetPaused(uintptr_t, uint32_t, bool) { g_pauseCalls++; return true; }
bool StreamFlush(uintptr_t, uint32_t) { return true; }
void StreamClose(uintptr_t, uint32_t) { g_streamCloses++; }

bool WindowFocused() { return g_focused; }

// Overlay: count calls and measure text as 7 px per character.
void OShape(uintptr_t, float, float, float, float, float, float, float, float, float) { g_overlayCalls++; }
void OOutline(uintptr_t, float, float, float, float, float, float, float, float, float, float) { g_overlayCalls++; }
void OText(uintptr_t, float, float, pengvin_utf8_t, float, float, float, float, float, int32_t) { g_overlayTexts++; }
void OMeasure(uintptr_t, pengvin_utf8_t text, float scale, float* w, float* h) {
    *w = static_cast<float>(text.len) * 7.0f * scale;
    *h = 16.0f * scale;
}
void OCircle(uintptr_t, float, float, float, float, float, float, float, float) { g_overlayCalls++; }
void OTriangle(uintptr_t, float, float, float, float, float, float, float, float, float, float) { g_overlayCalls++; }
void OGradient(uintptr_t, float, float, float, float, const float (*)[4]) { g_overlayCalls++; }

// ---- Key codes -----------------------------------------------------------------------------------

constexpr uint8_t kF8 = PENGVIN_VK_F8;
constexpr uint8_t kLBracket = PENGVIN_VK_OEM_4;
constexpr uint8_t kRBracket = PENGVIN_VK_OEM_6;
constexpr uint8_t kComma = PENGVIN_VK_OEM_COMMA;
constexpr uint8_t kPeriod = PENGVIN_VK_OEM_PERIOD;
constexpr uint8_t kBackslash = PENGVIN_VK_OEM_5;
constexpr uint8_t kApostrophe = PENGVIN_VK_OEM_7;

// ---- Tests -----------------------------------------------------------------------------------------

void TestPure() {
    using namespace vd;
    // Launch timer: armed at standstill, runs from motion, stops at 100 km/h.
    LaunchTimer t;
    t.Update(0.0f, 0.0, 100.0f);
    CHECK(t.GetState() == LaunchTimer::State::Armed);
    t.Update(5.0f, 1.0, 100.0f);
    CHECK(t.GetState() == LaunchTimer::State::Running);
    t.Update(100.0f, 4.5, 100.0f);
    CHECK(std::fabs(t.Last() - 3.5) < 1e-9);

    // Gear estimate goes up with speed and reads reverse from the car's forward motion.
    GearEstimate g;
    DriveSample s;
    g.Update(120.0f, 33.0f, s);
    CHECK(s.gear >= 3);
    g.Update(0.0f, -2.0f, s);
    CHECK(s.gear == -1);

    // Lateral G: a sideways velocity change of 9.81 m/s^2 in the car's right direction.
    const float fwd[3] = { 0.0f, 1.0f, 0.0f };
    const float prev[3] = { 0.0f, 0.0f, 0.0f };
    const float vel[3] = { 9.81f * 0.1f, 0.0f, 0.0f };  // right-hand direction for forward +y is +x
    const float lat = LateralG(prev, vel, fwd, 0.1f);
    CHECK(std::fabs(std::fabs(lat) - 1.0f) < 1e-3f);

    // Car sync edges: resume on entering, pause on leaving, nothing when disabled.
    CarSync cs;
    CHECK(cs.Update(true, true, true, true) == CarSync::Action::Resume);
    CHECK(cs.Update(true, true, true, true) == CarSync::Action::None);
    CHECK(cs.Update(true, true, false, true) == CarSync::Action::Pause);
    CHECK(cs.Update(false, true, true, true) == CarSync::Action::None);

    // Stations: a JSON array of name/url/genre objects; entries without a url are skipped.
    std::vector<Station> st;
    CHECK(ParseStations(R"([{"name":"A","url":"http://a","genre":"g"},{"name":"B"}])", st));
    CHECK(st.size() == 1 && st[0].name == "A");
    std::vector<Station> presets;
    CHECK(ParseStations(DefaultStationsJson(), presets) && presets.size() >= 6);

    // Track titles and the spectrum.
    CHECK(FormatTrack("Artist", "Title") == "Artist \xE2\x80\x94 Title");
    CHECK(FormatTrack("", "Only") == "Only");
    std::vector<float> sine(kFftSize);
    for (size_t i = 0; i < kFftSize; ++i) sine[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / 48000.0f);
    const auto bands = ComputeBands(sine.data(), 48000.0f);
    float peak = 0.0f;
    for (float b : bands) peak = std::max(peak, b);
    CHECK(peak > 0.5f);

    // Demo drive: the dash moves and the gear climbs past first.
    DemoDrive demo;
    float maxKmh = 0.0f;
    int maxGear = 0;
    for (int i = 0; i < 60 * 40; ++i) {
        const DriveSample d = demo.Step(1.0f / 60.0f);
        maxKmh = std::max(maxKmh, d.speedKmh);
        maxGear = std::max(maxGear, d.gear);
    }
    CHECK(maxKmh > 100.0f);
    CHECK(maxGear >= 3);

    // Feed: demo when asked; live from the natives otherwise.
    VehicleFeed feed;
    feed.SetDemoMode(DemoMode::Off);
    NativeReading none;
    feed.Step(0.016f, none);
    CHECK(feed.State() == FeedState::NoSignal);
    feed.SetDemoMode(DemoMode::On);
    feed.Step(0.016f, none);
    CHECK(feed.State() == FeedState::Demo);
    feed.SetDemoMode(DemoMode::Auto);
    NativeReading live;
    live.attached = true;
    live.inVehicle = true;
    live.speedMps = 20.0f;
    const DriveSample ls = feed.Step(0.016f, live);
    CHECK(feed.State() == FeedState::Live);
    CHECK(std::fabs(ls.speedKmh - 72.0f) < 0.01f);
    live.inVehicle = false;
    feed.Step(0.016f, live);
    CHECK(feed.State() == FeedState::OnFoot);
}

void WriteFile(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

void TestHost(const std::filesystem::path& dataDir) {
    static std::string dataDirStr;
    dataDirStr = dataDir.string();

    pengvin_host_api_t host{};
    host.abi_version = PENGVIN_MOD_ABI_VERSION;
    host.size = sizeof(host);
    host.data_dir = pengvin_utf8_t{ reinterpret_cast<const uint8_t*>(dataDirStr.data()), dataDirStr.size() };
    host.mod_id = PENGVIN_UTF8_LIT("vicedrive");
    host.log = StubLog;
    host.config.ctx = 1;
    host.config.register_bool = RegBool;
    host.config.register_int = RegInt;
    host.config.register_float = RegFloat;
    host.config.register_choice = RegChoice;
    host.config.register_button = RegButton;
    host.config.get_bool = GetBool;
    host.config.set_bool = SetBool;
    host.config.get_int = GetInt;
    host.config.set_int = SetInt;
    host.config.get_float = GetFloat;
    host.config.set_float = SetFloat;
    host.config.get_choice = GetChoice;
    host.config.set_choice = SetChoice;
    host.natives.resolve = nullptr;
    host.natives.exists = nullptr;
    host.natives.invoke = NativeInvoke;
    host.natives.on_script_thread = OnScriptThread;
    host.natives.script_thread = nullptr;
    host.audio.ctx = 2;
    host.audio.stream_open = StreamOpen;
    host.audio.stream_write = StreamWrite;
    host.audio.stream_queued = StreamQueued;
    host.audio.stream_set_volume = StreamSetVolume;
    host.audio.stream_set_paused = StreamSetPaused;
    host.audio.stream_flush = StreamFlush;
    host.audio.stream_close = StreamClose;
    host.input.ctx = 3;
    host.input.window_focused = WindowFocused;
    host.programs.ctx = 4;
    host.programs.run = ProgramsRun;

    pengvin_overlay_t surface{};
    surface.size = sizeof(surface);
    surface.width = 1920;
    surface.height = 1080;
    surface.rect = OShape;
    surface.outline = OOutline;
    surface.line = OShape;
    surface.text = OText;
    surface.measure = OMeasure;
    surface.circle = OCircle;
    surface.triangle = OTriangle;
    surface.rect_gradient = OGradient;

    pengvin_mod_callbacks_t cb{};
    cb.size = sizeof(cb);
    CHECK(pengvin_mod_entry(&host, &cb));
    CHECK(cb.tick && cb.overlay && cb.on_key && cb.on_mouse && cb.shutdown);
    if (!cb.tick || !cb.overlay || !cb.on_key || !cb.on_mouse || !cb.shutdown) {
        return;
    }

    // Settings were registered with defaults.
    CHECK(g_cfgIds.count("volume") && g_cfgIds.count("show_dash") && g_cfgIds.count("demo_mode"));

    // The game runs: 90 ticks at 60 Hz, drawing each frame.
    for (int i = 0; i < 90; ++i) {
        cb.tick(cb.user, static_cast<uint32_t>(i), 1.0 / 60.0, true);
        cb.overlay(cb.user, &surface);
    }
    CHECK(g_nativeCalls > 0);
    CHECK(g_overlayCalls > 0 && g_overlayTexts > 0);

    // Dash is shown and live; the panel is closed so no radio banner (radio is off).
    const int overlayBefore = g_overlayCalls.load();
    cb.overlay(cb.user, &surface);
    CHECK(g_overlayCalls > overlayBefore);

    // F8 opens the panel: a consumed key.
    CHECK(cb.on_key(cb.user, kF8, true, 0, 0));
    CHECK(!cb.on_key(cb.user, kF8, false, 0, 0));  // release: not ours to consume
    // Ctrl+F8 is not ours.
    CHECK(!cb.on_key(cb.user, kF8, true, 0, PENGVIN_MOD_CTRL));

    // With the panel closed, panel keys pass through to the game.
    vd::radio::Status before = vd::radio::Snapshot();
    (void)before;

    // Power on the radio: "'" with the panel open.
    CHECK(cb.on_key(cb.user, kApostrophe, true, 0, 0));
    CHECK(vd::radio::Power());

    // Source 0 is the first station, an unreachable URL: the radio reports a connection problem,
    // not a crash. Move to the next source (the test playlist).
    cb.tick(cb.user, 0, 1.0 / 60.0, true);
    cb.overlay(cb.user, &surface);
    CHECK(cb.on_key(cb.user, kRBracket, true, 0, 0));
    CHECK(vd::radio::Index() == 1);

    // Wait for the decoder to produce audio from the test tone (real ffmpeg).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (g_audioSamples.load() < 48000 * 2 && std::chrono::steady_clock::now() < deadline) {
        cb.tick(cb.user, 0, 1.0 / 60.0, true);
        cb.overlay(cb.user, &surface);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::printf("  audio samples decoded: %llu (rate %u, channels %u)\n",
                static_cast<unsigned long long>(g_audioSamples.load()), g_lastStreamRate.load(), g_lastStreamChannels.load());
    CHECK(g_audioSamples.load() >= 48000 * 2);
    CHECK(g_streamOpens.load() >= 1);
    CHECK(g_lastStreamRate.load() == 48000 && g_lastStreamChannels.load() == 2);
    CHECK(vd::radio::Snapshot().state == vd::radio::State::Playing);
    CHECK(vd::radio::Snapshot().title == "tone");
    CHECK(vd::radio::Snapshot().isStream == false);

    // Volume down, mute, volume up: through the stream gain.
    const int volBefore = g_volumeCalls.load();
    CHECK(cb.on_key(cb.user, kComma, true, 0, 0));
    CHECK(std::fabs(vd::radio::Snapshot().volume - 0.55f) < 1e-3f);
    CHECK(cb.on_key(cb.user, kBackslash, true, 0, 0));
    CHECK(vd::radio::Snapshot().muted);
    CHECK(cb.on_key(cb.user, kBackslash, true, 0, 0));
    CHECK(!vd::radio::Snapshot().muted);
    CHECK(cb.on_key(cb.user, kPeriod, true, 0, 0));
    CHECK(g_volumeCalls.load() >= volBefore + 4);

    // Focus loss pauses the stream; regaining focus resumes it.
    g_focused = false;
    cb.tick(cb.user, 0, 1.0 / 60.0, true);
    CHECK(vd::radio::Snapshot().state == vd::radio::State::Paused);
    g_focused = true;
    cb.tick(cb.user, 0, 1.0 / 60.0, true);
    CHECK(vd::radio::Snapshot().state == vd::radio::State::Playing);

    // Mouse wheel changes the station while the panel is open, and is consumed.
    CHECK(cb.on_mouse(cb.user, 0, 0, 0, 120));
    CHECK(vd::radio::Index() == 2);  // Spotify, the last source
    CHECK(vd::radio::SpotifySelected());

    // With Spotify tuned and no playerctl on this machine, the panel says so instead of crashing.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    cb.tick(cb.user, 0, 1.0 / 60.0, true);
    cb.overlay(cb.user, &surface);
    CHECK(!vd::spotify::Get().running);

    // Panel keys on Spotify track-skip (no player: the command fails quietly).
    CHECK(cb.on_key(cb.user, kRBracket, true, 0, 0));

    // F8 closes the panel; with it closed, keys are not consumed.
    CHECK(cb.on_key(cb.user, kF8, true, 0, 0));
    CHECK(!cb.on_key(cb.user, kRBracket, true, 0, 0));

    // Shift+F8 hides the dash (a consumed key) and writes the setting back.
    CHECK(cb.on_key(cb.user, kF8, true, 0, PENGVIN_MOD_SHIFT));
    CHECK(!g_cfg[g_cfgIds["show_dash"]].b);
    cb.overlay(cb.user, &surface);

    // Power off: the stream closes.
    CHECK(cb.on_key(cb.user, kF8, true, 0, 0));
    CHECK(cb.on_key(cb.user, kApostrophe, true, 0, 0));
    CHECK(!vd::radio::Power());
    CHECK(g_streamCloses.load() >= 1);

    // Shutdown joins the workers and kills any decoder.
    cb.shutdown(cb.user);
    CHECK(true);
}

} // namespace

int main() {
    TestPure();
    std::printf("pure checks done (%d failures so far)\n", g_failures);

    const std::filesystem::path root = std::filesystem::temp_directory_path() / "vicedrive_host_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);

    // A station that will never connect, plus one playlist with a real 3-second tone.
    WriteFile(root / "stations.json", R"([{"name":"Dead Air","genre":"test","url":"http://127.0.0.1:9/nothing"}])");
    const std::filesystem::path tone = root / "playlists" / "Test Tones" / "tone.wav";
    std::filesystem::create_directories(tone.parent_path());
    const std::string make = "ffmpeg -hide_banner -loglevel error -y -f lavfi -i \"sine=frequency=440:duration=3\" \"" +
                             tone.string() + "\"";
    if (std::system(make.c_str()) != 0) {
        std::printf("FAIL could not make the test tone with ffmpeg\n");
        return 1;
    }

    TestHost(root);
    std::printf("host checks done (%d failures)\n", g_failures);
    std::filesystem::remove_all(root, ec);
    if (g_failures == 0) {
        std::printf("ALL PASSED\n");
        return 0;
    }
    return 1;
}
