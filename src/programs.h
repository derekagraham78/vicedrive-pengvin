// SPDX-License-Identifier: GPL-3.0-or-later
// Starts helper programs through the host (ABI 1.4). ffmpeg decodes the radio, playerctl steers Spotify.
#pragma once

#include "pengvin_mod.h"

#include <cstdint>
#include <string>
#include <vector>

namespace vd {

struct Spawned {
    uint32_t pid = 0;
    int out = -1;  // read end of the program's stdout, ours to close
    int err = -1;  // read end of its stderr, ours to close
};

// argv[0] is looked up on PATH. Returns 0 or an errno (ENOENT: not installed, ENOSYS: no helper).
// network = true only works when mod.toml sets network = true.
int Spawn(const pengvin_host_api_t* host, const std::vector<std::string>& argv, bool network, Spawned& out);

// Reads until end of file. Does not close fd.
std::string ReadAll(int fd);

void CloseFd(int& fd);

} // namespace vd
