#pragma once

// Distances and directions for speech. Unreal units: 1 unit ~ 1 cm; yaw 65536 = a full turn,
// increasing clockwise seen from above (X forward, Y right).

#include "../game/world.h"

#include <cmath>

namespace Geo {

inline constexpr float kUnitsPerMeter = 100.f;
inline constexpr float kPi = 3.14159265358979f;

inline float Dist2D(const World::Vec& a, const World::Vec& b)
{
    float dx = b.x - a.x, dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

inline float Dist3D(const World::Vec& a, const World::Vec& b)
{
    float dz = b.z - a.z, d = Dist2D(a, b);
    return std::sqrt(d * d + dz * dz);
}

inline int Meters(float units) { return static_cast<int>(units / kUnitsPerMeter + 0.5f); }

/// World yaw (Unreal units) from a to b.
inline int YawTo(const World::Vec& a, const World::Vec& b)
{
    return static_cast<int>(std::atan2(b.y - a.y, b.x - a.x) * 32768.f / kPi);
}

/// Signed yaw difference in [-32768, 32767]: positive = to the right.
inline int YawDelta(int from, int to)
{
    int d = (to - from) & 0xFFFF;
    return d >= 32768 ? d - 65536 : d;
}

/// 0..7, clockwise from ahead.
inline int Sector(int relativeYaw)
{
    int r = (relativeYaw + 65536 + 4096) & 0xFFFF; // shift by half a sector (22.5 degrees)
    return r / 8192;
}

inline float YawToRadians(int yaw) { return yaw * kPi / 32768.f; }

} // namespace Geo
