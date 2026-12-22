// SPDX-License-Identifier: GPL-3.0-or-later
#include "programs.h"

#include <cerrno>
#include <unistd.h>

namespace vd {

int Spawn(const pengvin_host_api_t* host, const std::vector<std::string>& argv, bool network, Spawned& out) {
    if (!host || !host->programs.run || argv.empty()) {
        return EINVAL;
    }
    std::vector<const char*> ptrs;
    ptrs.reserve(argv.size());
    for (const std::string& a : argv) {
        ptrs.push_back(a.c_str());
    }
    pengvin_program_run_t run{};
    run.size = sizeof(run);
    run.argc = static_cast<uint32_t>(ptrs.size());
    run.argv = ptrs.data();
    run.input = -1;
    run.extra = 0;
    run.flags = network ? PENGVIN_PROGRAM_NETWORK : 0u;

    pengvin_program_started_t started{};
    started.size = sizeof(started);
    const int32_t rc = host->programs.run(host->programs.ctx, &run, &started);
    if (rc != 0) {
        return rc;
    }
    out.pid = started.pid;
    out.out = started.output;
    out.err = started.errors;
    return 0;
}

std::string ReadAll(int fd) {
    std::string data;
    if (fd < 0) {
        return data;
    }
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            data.append(buf, static_cast<size_t>(n));
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    return data;
}

void CloseFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace vd
