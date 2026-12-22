// SPDX-License-Identifier: GPL-3.0-or-later
#include "telemetry_native.h"

#include <algorithm>
#include <cstring>

namespace vd::native {
namespace {

// Native hashes (the same ones the Windows build calls through VISE).
constexpr uint64_t kPlayerPedId = 0x6471F11FF69D8A77ULL;             // PLAYER::PLAYER_PED_ID -> handle
constexpr uint64_t kIsPedInAnyVehicle = 0xE2DA35F466854298ULL;       // PED::IS_PED_IN_ANY_VEHICLE(ped, atGetIn)
constexpr uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FEULL;    // PED::GET_VEHICLE_PED_IS_USING(ped, includeLast)
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFULL;          // ENTITY::GET_ENTITY_SPEED(entity) -> float
constexpr uint64_t kGetEntitySpeedVector = 0x95BE623A0D24F67EULL;    // ENTITY::GET_ENTITY_SPEED_VECTOR(entity, relative)
constexpr uint64_t kGetEntityVelocity = 0x27306B56B7FA2D4EULL;       // ENTITY::GET_ENTITY_VELOCITY(entity, bone)
constexpr uint64_t kGetEntityForwardVector = 0xA44F6468DBED263FULL;  // ENTITY::GET_ENTITY_FORWARD_VECTOR(entity)

// Script thread only.
float g_prevVel[3]{};
bool g_havePrev = false;
float g_latG = 0.0f;

bool Call(const pengvin_natives_api_t& n, uint64_t hash, const uint64_t* args, size_t argc, uint64_t* results, size_t cap) {
    return n.invoke(hash, args, argc, results, cap);
}

// A handle is two cells: lo then hi.
bool Valid(const uint64_t* h) {
    return (h[0] | h[1]) != 0;
}

// A Vec3 is two cells: lo = x | y << 32, hi = z (float bits in the low 32 bits).
void DecodeVec3(const uint64_t* cells, float out[3]) {
    const auto f = [](uint64_t bits) {
        const uint32_t u = static_cast<uint32_t>(bits);
        float v;
        std::memcpy(&v, &u, sizeof(v));
        return v;
    };
    out[0] = f(cells[0] & 0xFFFFFFFFu);
    out[1] = f(cells[0] >> 32u);
    out[2] = f(cells[1] & 0xFFFFFFFFu);
}

float DecodeFloat(uint64_t cell) {
    const uint32_t u = static_cast<uint32_t>(cell);
    float v;
    std::memcpy(&v, &u, sizeof(v));
    return v;
}

void OnFoot(NativeReading& out) {
    g_havePrev = false;
    g_latG = 0.0f;
    out.inVehicle = false;
}

} // namespace

void Reset() {
    g_havePrev = false;
    g_latG = 0.0f;
}

void Read(const pengvin_natives_api_t& n, float dt, NativeReading& out) {
    out = NativeReading{};
    if (!n.on_script_thread()) {
        return;  // natives are only valid on the script thread
    }
    out.attached = true;

    uint64_t r[16]{};
    if (!Call(n, kPlayerPedId, nullptr, 0, r, 2)) {
        OnFoot(out);
        return;
    }
    const uint64_t ped[2] = { r[0], r[1] };
    if (!Valid(ped)) {
        OnFoot(out);
        return;
    }

    const uint64_t inVehArgs[3] = { ped[0], ped[1], 0 };
    if (!Call(n, kIsPedInAnyVehicle, inVehArgs, 3, r, 1) || static_cast<uint32_t>(r[0]) == 0) {
        OnFoot(out);
        return;
    }

    const uint64_t usingArgs[3] = { ped[0], ped[1], 0 };
    if (!Call(n, kGetVehiclePedIsUsing, usingArgs, 3, r, 2)) {
        OnFoot(out);
        return;
    }
    const uint64_t veh[2] = { r[0], r[1] };
    if (!Valid(veh)) {
        OnFoot(out);
        return;
    }

    out.inVehicle = true;
    uint64_t speedCell[1]{};
    if (Call(n, kGetEntitySpeed, veh, 2, speedCell, 1)) {
        out.speedMps = DecodeFloat(speedCell[0]);
    }

    const uint64_t relArgs[3] = { veh[0], veh[1], 1 };
    if (Call(n, kGetEntitySpeedVector, relArgs, 3, r, 2)) {
        float v[3]{};
        DecodeVec3(r, v);
        out.forwardMps = v[1];
    }

    const uint64_t boneArgs[3] = { veh[0], veh[1], 0xFFFFFFFFu };  // bone -1: the root entity
    float vel[3]{};
    if (Call(n, kGetEntityVelocity, boneArgs, 3, r, 2)) {
        DecodeVec3(r, vel);
    }

    float fwd[3]{};
    if (Call(n, kGetEntityForwardVector, veh, 2, r, 2)) {
        DecodeVec3(r, fwd);
    }

    if (g_havePrev) {
        g_latG += 0.15f * (LateralG(g_prevVel, vel, fwd, dt) - g_latG);  // ~120 Hz ticks: smooth the derivative
    }
    std::copy(vel, vel + 3, g_prevVel);
    g_havePrev = true;
    out.latG = g_latG;
}

} // namespace vd::native
