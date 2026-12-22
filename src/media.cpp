// SPDX-License-Identifier: GPL-3.0-or-later
#include "media.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cwctype>
#include <numbers>

namespace vd {

namespace {

struct JsonReader {
    std::string_view s;
    size_t i = 0;

    void Ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
            ++i;
        }
    }
    bool Eat(char c) {
        Ws();
        if (i < s.size() && s[i] == c) {
            ++i;
            return true;
        }
        return false;
    }
    static void AppendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool String(std::string& out) {
        if (!Eat('"')) {
            return false;
        }
        out.clear();
        while (i < s.size()) {
            const char c = s[i++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (i >= s.size()) {
                return false;
            }
            const char e = s[i++];
            switch (e) {
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'u': {
                    if (i + 4 > s.size()) {
                        return false;
                    }
                    unsigned cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = s[i++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                        else return false;
                    }
                    AppendUtf8(out, cp);  // shortcut: surrogate pairs come out as two 3-byte units, fine for titles
                    break;
                }
                default: out.push_back(e); break;  // \" \\ \/
            }
        }
        return false;
    }
    // Skips a number / true / false / null, or a whole nested array / object.
    bool Scalar() {
        Ws();
        if (i < s.size() && (s[i] == '[' || s[i] == '{')) {
            int depth = 0;
            std::string ignored;
            while (i < s.size()) {
                if (s[i] == '"') {
                    if (!String(ignored)) {
                        return false;
                    }
                    continue;
                }
                const char c = s[i++];
                depth += (c == '[' || c == '{') ? 1 : (c == ']' || c == '}') ? -1 : 0;
                if (depth == 0) {
                    return true;
                }
            }
            return false;
        }
        const size_t start = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\r' &&
               s[i] != '\n' && s[i] != '\t') {
            ++i;
        }
        return i > start;
    }
};

} // namespace

bool ParseStations(std::string_view json, std::vector<Station>& out) {
    out.clear();
    JsonReader r{ json };
    if (json.size() >= 3 && static_cast<unsigned char>(json[0]) == 0xEF) {
        r.i = 3;  // UTF-8 BOM
    }
    if (!r.Eat('[')) {
        return false;
    }
    std::vector<Station> list;
    if (!r.Eat(']')) {
        do {
            if (!r.Eat('{')) {
                return false;
            }
            Station st;
            if (!r.Eat('}')) {
                do {
                    std::string key, value;
                    if (!r.String(key) || !r.Eat(':')) {
                        return false;
                    }
                    r.Ws();
                    if (r.i < json.size() && json[r.i] == '"') {
                        if (!r.String(value)) {
                            return false;
                        }
                        if (key == "name") st.name = value;
                        else if (key == "url") st.url = value;
                        else if (key == "genre") st.genre = value;
                    } else if (!r.Scalar()) {
                        return false;
                    }
                } while (r.Eat(','));
                if (!r.Eat('}')) {
                    return false;
                }
            }
            if (!st.url.empty()) {
                if (st.name.empty()) {
                    st.name = st.url;
                }
                list.push_back(std::move(st));
            }
        } while (r.Eat(','));
        if (!r.Eat(']')) {
            return false;
        }
    }
    out = std::move(list);
    return true;
}

const char* DefaultStationsJson() {
    return R"([
  { "name": "Nightride FM", "genre": "Synthwave", "url": "https://stream.nightride.fm/nightride.mp3" },
  { "name": "Chillsynth", "genre": "Chillsynth / Retrowave", "url": "https://stream.nightride.fm/chillsynth.mp3" },
  { "name": "Darksynth", "genre": "Darksynth", "url": "https://stream.nightride.fm/darksynth.mp3" },
  { "name": "Datawave", "genre": "Retro computing", "url": "https://stream.nightride.fm/datawave.mp3" },
  { "name": "Spacesynth", "genre": "Spacesynth", "url": "https://stream.nightride.fm/spacesynth.mp3" },
  { "name": "Horrorsynth", "genre": "Horrorsynth", "url": "https://stream.nightride.fm/horrorsynth.mp3" }
]
)";
}

bool IsAudioFile(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".mp3" || ext == L".wav" || ext == L".ogg" || ext == L".flac";
}

std::string PathToUtf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::vector<Playlist> ScanPlaylists(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    std::vector<Playlist> out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return out;
    }
    Playlist loose{ "Local Files", {} };
    std::vector<fs::path> folders;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (e.is_directory(ec)) {
            folders.push_back(e.path());
        } else if (e.is_regular_file(ec) && IsAudioFile(e.path())) {
            loose.tracks.push_back(e.path());
        }
    }
    std::sort(folders.begin(), folders.end());
    for (const fs::path& f : folders) {
        Playlist pl{ PathToUtf8(f.filename()), {} };
        for (const fs::directory_entry& e :
             fs::recursive_directory_iterator(f, fs::directory_options::skip_permission_denied, ec)) {
            if (e.is_regular_file(ec) && IsAudioFile(e.path())) {
                pl.tracks.push_back(e.path());
            }
        }
        if (!pl.tracks.empty()) {
            std::sort(pl.tracks.begin(), pl.tracks.end());
            out.push_back(std::move(pl));
        }
    }
    if (!loose.tracks.empty()) {
        std::sort(loose.tracks.begin(), loose.tracks.end());
        out.push_back(std::move(loose));
    }
    return out;
}

std::array<float, kBands> ComputeBands(const float* mono, float sampleRate) {
    using cf = std::complex<float>;
    constexpr size_t n = kFftSize;
    std::array<cf, n> a{};
    for (size_t k = 0; k < n; ++k) {
        const float w = 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / (n - 1));  // Hann
        a[k] = cf(mono[k] * w, 0.0f);
    }
    // Iterative radix-2 FFT.
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(a[i], a[j]);
        }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * std::numbers::pi_v<float> / static_cast<float>(len);
        const cf wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cf w(1.0f, 0.0f);
            for (size_t k = 0; k < len / 2; ++k) {
                const cf u = a[i + k];
                const cf v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    std::array<float, kBands> bands{};
    const float binHz = sampleRate / static_cast<float>(n);
    const float lo = 40.0f;
    const float hi = std::min(16000.0f, sampleRate * 0.5f);
    for (size_t b = 0; b < kBands; ++b) {
        const float f0 = lo * std::pow(hi / lo, static_cast<float>(b) / kBands);
        const float f1 = lo * std::pow(hi / lo, static_cast<float>(b + 1) / kBands);
        const size_t k0 = std::max<size_t>(1, static_cast<size_t>(f0 / binHz));
        const size_t k1 = std::clamp<size_t>(static_cast<size_t>(f1 / binHz), k0 + 1, n / 2);
        float peak = 0.0f;
        for (size_t k = k0; k < k1; ++k) {
            peak = std::max(peak, std::abs(a[k]));
        }
        // A full-scale Hann-windowed sine peaks at n/4.
        const float db = 20.0f * std::log10(std::max(peak / (n / 4.0f), 1e-6f));
        bands[b] = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    }
    return bands;
}

std::string FormatTrack(std::string_view artist, std::string_view title) {
    const auto trim = [](std::string_view v) {
        while (!v.empty() && static_cast<unsigned char>(v.front()) <= ' ') {
            v.remove_prefix(1);
        }
        while (!v.empty() && static_cast<unsigned char>(v.back()) <= ' ') {
            v.remove_suffix(1);
        }
        return v;
    };
    artist = trim(artist);
    title = trim(title);
    if (artist.empty() || title.empty()) {
        return std::string(artist.empty() ? title : artist);
    }
    return std::string(artist) + " \xE2\x80\x94 " + std::string(title);
}

CarSync::Action CarSync::Update(bool enabled, bool spotifySelected, bool inVehicle, bool focused) {
    if (!enabled) {
        active_ = false;  // turning sync off leaves Spotify as it is
        return Action::None;
    }
    const bool now = spotifySelected && inVehicle && focused;
    if (now == active_) {
        return Action::None;
    }
    active_ = now;
    return now ? Action::Resume : Action::Pause;
}

void LowPass::Set(float cutoffHz, float sampleRate) {
    const float w = 2.0f * 3.14159265f * std::clamp(cutoffHz, 10.0f, sampleRate * 0.45f) / sampleRate;
    const float alpha = std::sin(w) / (2.0f * 0.70710678f);
    const float c = std::cos(w);
    const float a0 = 1.0f + alpha;
    b0 = (1.0f - c) * 0.5f / a0;
    b1 = (1.0f - c) / a0;
    b2 = b0;
    a1 = -2.0f * c / a0;
    a2 = (1.0f - alpha) / a0;
    z1 = z2 = 0.0f;
}

} // namespace vd
