// SPDX-License-Identifier: GPL-3.0-or-later
#include "spotify.h"

#include "host.h"
#include "media.h"
#include "programs.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace vd::spotify {
namespace {

using namespace std::chrono_literals;

constexpr auto kPollEvery = 1500ms;

uint64_t NowMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Impl {
    const pengvin_host_api_t* host = nullptr;
    std::mutex m;
    std::condition_variable cv;
    std::thread worker;
    std::deque<std::string> commands;  // playerctl verbs, run in order on the worker
    bool stop = false;
    Snapshot snap;                     // guarded by m
};

Impl& I() {
    static Impl impl;
    return impl;
}

// Runs playerctl for Spotify and returns its stdout; empty when it failed or isn't installed.
std::string Playerctl(const pengvin_host_api_t* host, const std::vector<std::string>& args) {
    std::vector<std::string> argv = { "playerctl", "-p", "spotify" };
    argv.insert(argv.end(), args.begin(), args.end());
    Spawned sp{};
    if (Spawn(host, argv, false, sp) != 0) {
        return {};
    }
    std::string out = ReadAll(sp.out);
    CloseFd(sp.out);
    CloseFd(sp.err);
    return out;
}

// Splits "Playing\tArtist\tTitle" from playerctl's metadata format.
void ParseMetadata(const std::string& line, Snapshot& s) {
    std::vector<std::string> fields;
    size_t start = 0;
    for (size_t i = 0; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == '\t') {
            fields.push_back(line.substr(start, i - start));
            start = i + 1;
        }
    }
    if (fields.size() < 3) {
        return;
    }
    std::string artist = fields[1];
    std::string title = fields[2];
    while (!title.empty() && (title.back() == '\n' || title.back() == '\r')) {
        title.pop_back();
    }
    s.running = true;
    s.playing = fields[0] == "Playing";
    if (s.artist != artist || s.title != title) {
        s.artist = artist;
        s.title = title;
        s.changeTick = NowMs();
    }
}

void Run(Impl& s) {
    for (;;) {
        std::string verb;
        {
            std::unique_lock<std::mutex> lk(s.m);
            s.cv.wait_for(lk, kPollEvery, [&] { return s.stop || !s.commands.empty(); });
            if (s.stop) {
                break;
            }
            if (!s.commands.empty()) {
                verb = s.commands.front();
                s.commands.pop_front();
            }
        }
        if (!verb.empty()) {
            Playerctl(s.host, { verb });
            continue;
        }
        const std::string out = Playerctl(s.host, { "metadata", "--format", "{{status}}\t{{artist}}\t{{title}}" });
        std::lock_guard<std::mutex> lk(s.m);
        if (out.empty()) {
            s.snap.running = false;
            s.snap.playing = false;
        } else {
            ParseMetadata(out, s.snap);
        }
    }
}

void Enqueue(const char* verb) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.commands.size() < 16) {
        s.commands.emplace_back(verb);
    }
    s.cv.notify_all();
}

} // namespace

void Start(const pengvin_host_api_t* host) {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    if (s.worker.joinable()) {
        return;
    }
    s.host = host;
    s.stop = false;
    s.worker = std::thread([&s] { Run(s); });
}

Snapshot Get() {
    Impl& s = I();
    std::lock_guard<std::mutex> lk(s.m);
    return s.snap;
}

void Next() {
    Enqueue("next");
}

void Previous() {
    Enqueue("previous");
}

void Resume() {
    Enqueue("play");
}

void Pause() {
    Enqueue("pause");
}

void Shutdown() {
    Impl& s = I();
    {
        std::lock_guard<std::mutex> lk(s.m);
        s.stop = true;
        s.commands.clear();
        s.cv.notify_all();
    }
    if (s.worker.joinable()) {
        s.worker.join();
    }
}

} // namespace vd::spotify
