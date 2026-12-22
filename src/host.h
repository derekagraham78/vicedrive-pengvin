// SPDX-License-Identifier: GPL-3.0-or-later
// Small helpers shared by the ViceDrive modules: UTF-8 views, logging, and the pengvin host handle.
#pragma once

#include "pengvin_mod.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace vd {

namespace pev {
// Same attribution as the Windows build's pev_identity.hpp.
inline constexpr char kBanner[] = "ViceDrive by PEVsufferer - https://github.com/PEVsufferer/ViceDrive";
} // namespace pev

// A borrowed view of s. The caller keeps s alive for the call.
inline pengvin_utf8_t Utf8(std::string_view s) {
    return pengvin_utf8_t{ reinterpret_cast<const uint8_t*>(s.data()), s.size() };
}

inline std::string Str(pengvin_utf8_t u) {
    return u.data && u.len ? std::string(reinterpret_cast<const char*>(u.data), u.len) : std::string();
}

// Writes one line to the mod's log. Safe to call from any thread once the host is set.
inline void Log(const pengvin_host_api_t* host, pengvin_log_level_t level, const std::string& msg) {
    if (host && host->log) {
        host->log(host->ctx, level, Utf8(msg));
    }
}

} // namespace vd
