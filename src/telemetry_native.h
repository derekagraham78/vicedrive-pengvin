// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pengvin_mod.h"
#include "telemetry.h"

// Live vehicle values from the title's own natives, through the pengvin natives table.
// Script thread only (the tick callback), where natives.invoke is valid.
namespace vd::native {

void Read(const pengvin_natives_api_t& natives, float dt, NativeReading& out);

// Forgets the last velocity (used when a new session starts).
void Reset();

} // namespace vd::native
