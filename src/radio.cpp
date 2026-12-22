// SPDX-License-Identifier: GPL-3.0-or-later
#include "radio.h"

#include "host.h"
#include "programs.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace vd::radio {
namespace {

using namespace std::chrono_literals;

constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr size_t kChunkBytes = 8192;
constexpr auto kReconnectDelay = 2s;
constexpr auto kRetryDelay = 3s;

uint64_t NowMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Source {
    bool isStream = true;
    bool isSpotify = false;
    std::string name;
    std::string genre;
    std::string url;
    std::vector<std::filesystem::path> tracks;
};

struct Impl {
    const pengvin_host_api_t* host = nullptr;
    std::mutex m;
    std::condition_variable cv;
    std::thread worker;
    std::vector<Source> sources;     // fixed after Start
    bool stop = false;
    bool power = false;
    bool focusPaused = false;
    bool muted = false;
    float volume = 0.6f;
    int index = 0;
    int track = 0;
    uint64_t gen = 0;                // bumped whenever the played source or track changes
    int childPid = -1;               // the decoder, guarded by m
    int childFd = -1;
    uint32_t stream = 0;             // host audio stream, guarded by m; 0 = none
    Status st;                       // guarded by m
    std::vector<float> ring;         // worker-only: recent mono samples for the spectrum
    size_t ringPos = 0;
};

Impl& I() {
    static Impl impl;
    return impl;
}

bool IsSpotifyLocked(const Impl& s) {
    return s.index >= 0 && s.index < static_cast<int>(s.sources.size()) && s.sources[static_cast<size_t>(s.index)].isSpotify;
}

float GainLocked(const Impl& s) {
    return s.muted ? 0.0f : s.volume;
}

void KillChildLocked(Impl& s) {
    if (s.childPid > 0) {
        ::kill(static_cast<pid_t>(s.childPid), SIGKILL);  // its pipe then reads end of file
    }
}

void CloseStreamLocked(Impl& s) {
    if (s.stream && s.host) {
        s.host->audio.stream_close(s.host->audio.ctx, s.stream);
    }
    s.stream = 0;
}

bool EnsureStreamLocked(Impl& s) {
    if (s.stream || !s.host) {
        return s.stream != 0;
    }
    s.stream = s.host->audio.stream_open(s.host->audio.ctx, kRate, kChannels, GainLocked(s));
    if (s.stream && s.focusPaused) {
        s.host->audio.stream_set_paused(s.host->audio.ctx, s.stream, true);
    }
    return s.stream != 0;
}

std::vector<std::string> DecoderArgv(const Source& src, const std::filesystem::path& track) {
    std::vector<std::string> argv = { "ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin" };
    if (src.isStream) {
        argv.insert(argv.end(), { "-reconnect", "1", "-reconnect_streamed", "1", "-reconnect_delay_max", "4", "-i", src.url });
    } else {
        argv.insert(argv.end(), { "-i", track.string() });
    }
    argv.insert(argv.end(), { "-vn", "-ac", "2", "-ar", "48000", "-f", "f32le", "pipe:1" });
    return argv;
}

// Writes all of pcm to the stream, backing off when the host's buffer is full. False when the play
// was changed or stopped meanwhile.
bool WriteAll(Impl& s, uint64_t myGen, const std::vector<float>& pcm) {
    size_t done = 0;
    while (done < pcm.size()) {
        uint32_t handle = 0;
        {
            std::lock_guard<std::mutex> lk(s.m);
            if (s.stop || s.gen != myGen) {
                return false;
            }
            handle = s.stream;
        }
        if (!handle) {
            return false;
        }
        const size_t wrote = s.host->audio.stream_write(s.host->audio.ctx, handle, pcm.data() + done, pcm.size() - done);
        done += wrote;
        if (wrote == 0) {
            std::this_thread::sleep_for(4ms);
        }
    }
    return true;
}

// Updates the spectrum from the newest samples.
void UpdateBands(Impl& s, const std::vector<float>& pcm) {
    if (s.ring.empty()) {
        s.ring.assign(kFftSize, 0.0f);
    }
    for (size_t i = 0; i + 1 < pcm.size(); i += kChannels) {
        s.ring[s.ringPos] = 0.5f * (pcm[i] + pcm[i + 1]);
        s.ringPos = (s.ringPos + 1) % kFftSize;
    }
    std::vector<float> linear(kFftSize);
    for (size_t i = 0; i < kFftSize; ++i) {
        linear[i] = s.ring[(s.ringPos + i) % kFftSize];
    }
    const auto bands = ComputeBands(linear.data(), static_cast<float>(kRate));
    std::lock_guard<std::mutex> lk(s.m);
    s.st.bands = bands;
}

// Plays one decoder until it ends or the play is changed. Returns false when it was changed.
void Pump(Impl& s, uint64_t myGen, int fd) {
    std::vector<uint8_t> raw(kChunkBytes);
    std::vector<uint8_t> carry;
    const size_t frameBytes = sizeof(float) * kChannels;
    for (;;) {
        const ssize_t n = ::read(fd, raw.data(), raw.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return;
        }
        carry.insert(carry.end(), raw.begin(), raw.begin() + n);
        const size_t usable = carry.size() / frameBytes * frameBytes;
        if (usable == 0) {
            continue;
        }
        std::vector<float> pcm(usable / sizeof(float));
        std::memcpy(pcm.data(), carry.data(), usable);
        carry.erase(carry.begin(), carry.begin() + static_cast<std::ptrdiff_t>(usable));
        {
            std::lock_guard<std::mutex> lk(s.m);
            if (s.st.state == State::Connecting) {
                s.st.state = s.focusPaused ? State::Paused : State::Playing;
            }
            s.st.error.clear();
        }
        if (!WriteAll(s, myGen, pcm)) {
            return;
        }
        UpdateBands(s, pcm);
    }
}

void SetErrorLocked(Impl& s, const std::string& why) {
    s.st.state = State::Error;
    s.st.error = why;
    s.st.changeTick = NowMs();
}

void WaitLocked(Impl& s, std::unique_lock<std::mutex>& lk, std::chrono::milliseconds how, uint64_t myGen) {
    s.cv.wait_for(lk, how, [&] { return s.stop || s.gen != myGen; });
}

void Run(Impl& s) {
    uint64_t advancedGen = ~uint64_t{0};  // the play whose next track we just moved to
    for (;;) {
        std::unique_lock<std::mutex> lk(s.m);
        s.cv.wait(lk, [&] {
            return s.stop || (s.power && !s.sources.empty() && !IsSpotifyLocked(s));
        });
        if (s.stop) {
            break;
        }

        const uint64_t myGen = s.gen;
        // The next track of the same playlist keeps the state (Playing or Paused) it had.
        const bool continuing = advancedGen == myGen;
        advancedGen = ~uint64_t{0};
        const Source src = s.sources[static_cast<size_t>(s.index)];
        std::filesystem::path track;
        if (!src.isStream) {
            if (src.tracks.empty()) {
                SetErrorLocked(s, "Playlist is empty");
                WaitLocked(s, lk, 1s, myGen);
                continue;
            }
            s.track %= static_cast<int>(src.tracks.size());
            track = src.tracks[static_cast<size_t>(s.track)];
        }
        if (!continuing) {
            s.st.state = State::Connecting;
        }
        s.st.source = src.name;
        s.st.isStream = src.isStream;
        s.st.isSpotify = false;
        s.st.title = src.isStream ? "LIVE STREAM" : track.stem().string();
        s.st.detail = src.isStream ? src.genre
                                   : "track " + std::to_string(s.track + 1) + "/" + std::to_string(src.tracks.size());
        s.st.error.clear();
        s.st.changeTick = NowMs();
        lk.unlock();

        Spawned dec{};
        const int rc = Spawn(s.host, DecoderArgv(src, track), src.isStream, dec);
        CloseFd(dec.err);  // ffmpeg is quiet at "error" level; its stderr isn't read
        lk.lock();
        if (rc != 0) {
            // EACCES from programs.run means the host refused network access for the decoder:
            // mod.toml must say network = true for the mod id the host actually loaded.
            const char* why = rc == ENOENT   ? "ffmpeg not found on PATH"
                              : rc == EACCES ? "Network blocked: set network = true in mod.toml"
                              : rc == ENETUNREACH ? "No network for streams"
                                                  : "Could not start ffmpeg";
            SetErrorLocked(s, why);
            Log(s.host, PENGVIN_LOG_WARN, "radio: cannot start ffmpeg (errno " + std::to_string(rc) + "): " + why);
            WaitLocked(s, lk, kRetryDelay, myGen);
            continue;
        }
        if (s.gen != myGen || s.stop) {
            // Changed while we were starting: discard this decoder.
            ::kill(static_cast<pid_t>(dec.pid), SIGKILL);
            CloseFd(dec.out);
            continue;
        }
        if (!EnsureStreamLocked(s)) {
            ::kill(static_cast<pid_t>(dec.pid), SIGKILL);
            CloseFd(dec.out);
            SetErrorLocked(s, "No audio output");
            WaitLocked(s, lk, kRetryDelay, myGen);
            continue;
        }
        s.childPid = static_cast<int>(dec.pid);
        s.childFd = dec.out;
        lk.unlock();

        Pump(s, myGen, dec.out);

        lk.lock();
        ::kill(static_cast<pid_t>(dec.pid), SIGKILL);  // no-op if it already exited
        int status = 0;
        ::waitpid(static_cast<pid_t>(dec.pid), &status, WNOHANG);
        s.childPid = -1;
        s.childFd = -1;
        lk.unlock();
        CloseFd(dec.out);
        lk.lock();

        if (s.stop || s.gen != myGen) {
            continue;  // the play changed; the next loop starts the new one
        }
        if (src.isStream) {
            s.st.state = State::Connecting;  // dropped: try again
            WaitLocked(s, lk, kReconnectDelay, myGen);
        } else {
            s.track = (s.track + 1) % static_cast<int>(src.tracks.size());
            advancedGen = myGen;  // the next loop plays it without resetting the state
            s.st.changeTick = NowMs();
        }
    }
    std::lock_guard<std::mutex> lk(s.m);
    KillChildLocked(s);
    CloseStreamLocked(s);
}

void ApplyStatusLocked(Impl& s) {
    s.st.index = s.index;
    s.st.count = static_cast<int>(s.sources.size());
    s.st.muted = s.muted;
    s.st.volume = s.volume;
    if (s.index >= 0 && s.index < static_cast<int>(s.sources.size())) {
        const Source& src = s.sources[static_cast<size_t>(s.index)];
        s.st.isSpotify = src.isSpotify;
        if (src.isSpotify) {
            s.st.source = "Spotify";
        }
    }
}

std::vector<Source> LoadSources(const std::filesystem::path& dataDir) {
    std::error_code ec;
    std::filesystem::create_directories(dataDir / "playlists", ec);

    const std::filesystem::path stationsPath = dataDir / "stations.json";
    if (!std::filesystem::exists(stationsPath, ec)) {
        std::ofstream out(stationsPath, std::ios::binary);
        out << DefaultStationsJson();
    }
    std::vector<Station> stations;
    std::ifstream in(stationsPath, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    if (!ParseStations(ss.str(), stations) || stations.empty()) {
        std::vector<Station> presets;
        ParseStations(DefaultStationsJson(), presets);
        stations = presets;
    }

    std::vector<Source> out;
    for (const Station& st : stations) {
        Source s;
        s.isStream = true;
        s.name = st.name;
        s.genre = st.genre;
        s.url = st.url;
        out.push_back(std::move(s));
    }
    for (Playlist& pl : ScanPlaylists(dataDir / "playlists")) {
        Source s;
        s.isStream = false;
        s.name = pl.name;
        s.tracks = std::move(pl.tracks);
        out.push_back(std::move(s));
    }
    Source spotify;
    spotify.isStream = true;
    spotify.isSpotify = true;
    spotify.name = "Spotify";
    out.push_back(std::move(spotify));
    return out;
}

} // namespace

void Start(const pengvin_host_api_t* host, const std::filesystem::path& dataDir, float volume, bool muted, int index,
           bool autoplay) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.worker.joinable()) {
        return;
    }
    s.host = host;
    s.sources = LoadSources(dataDir);
    s.volume = std::clamp(volume, 0.0f, 1.0f);
    s.muted = muted;
    s.index = std::clamp(index, 0, std::max(0, static_cast<int>(s.sources.size()) - 1));
    s.power = autoplay;
    ApplyStatusLocked(s);
    s.st.state = State::Off;
    s.worker = std::thread([&s] { Run(s); });
    s.cv.notify_all();
}

void SetPower(bool on) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.power == on) {
        return;
    }
    s.power = on;
    s.gen++;
    KillChildLocked(s);
    if (!on) {
        s.st.state = State::Off;
        CloseStreamLocked(s);
    }
    s.st.changeTick = NowMs();
    s.cv.notify_all();
}

bool Power() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    return s.power;
}

void Select(int index) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    const int n = static_cast<int>(s.sources.size());
    if (n == 0) {
        return;
    }
    s.index = std::clamp(index, 0, n - 1);
    s.track = 0;
    s.power = true;
    s.gen++;
    KillChildLocked(s);
    ApplyStatusLocked(s);
    s.st.changeTick = NowMs();
    if (IsSpotifyLocked(s)) {
        s.st.state = State::Off;  // the Spotify app plays; the panel only steers it
        CloseStreamLocked(s);
    }
    s.cv.notify_all();
}

void Step(int dir) {
    int n = 0;
    int cur = 0;
    {
        Impl& s = I();
        std::lock_guard<std::mutex> lk(s.m);
        n = static_cast<int>(s.sources.size());
        cur = s.index;
    }
    if (n == 0) {
        return;
    }
    Select(((cur + dir) % n + n) % n);
}

void SetVolume(float volume) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    s.volume = std::clamp(volume, 0.0f, 1.0f);
    ApplyStatusLocked(s);
    if (s.stream) {
        s.host->audio.stream_set_volume(s.host->audio.ctx, s.stream, GainLocked(s));
    }
}

bool ToggleMute() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    s.muted = !s.muted;
    ApplyStatusLocked(s);
    if (s.stream) {
        s.host->audio.stream_set_volume(s.host->audio.ctx, s.stream, GainLocked(s));
    }
    return s.muted;
}

void SetFocusPaused(bool paused) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.focusPaused == paused) {
        return;
    }
    s.focusPaused = paused;
    if (s.stream) {
        s.host->audio.stream_set_paused(s.host->audio.ctx, s.stream, paused);
    }
    if (s.st.state == State::Playing && paused) {
        s.st.state = State::Paused;
    } else if (s.st.state == State::Paused && !paused) {
        s.st.state = State::Playing;
    }
}

bool SpotifySelected() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    return s.power && IsSpotifyLocked(s);
}

int Index() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    return s.index;
}

Status Snapshot() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    ApplyStatusLocked(s);
    Status out = s.st;
    if (!s.power && out.state != State::Error) {
        out.state = State::Off;
    }
    return out;
}

void Shutdown() {
    Impl& s = I();
    {
        std::lock_guard<std::mutex> lk(s.m);
        s.stop = true;
        s.gen++;
        KillChildLocked(s);
        s.cv.notify_all();
    }
    if (s.worker.joinable()) {
        s.worker.join();
    }
}

} // namespace vd::radio
