#pragma once

#include <cmath>
#include <cstdint>

#include "core/math.h"
#include "core/rng.h"
#include "core/row_law.h"
#include "ecs/components.h"
#include "ecs/registry.h"
#include "game/brain_face.h"
#include "sim/camera.h"
#include "world/gravity.h"

namespace giga::game {

inline constexpr float kLookMovingFrac = 0.01f;

struct Aim {
    vec3 point{0.0f, 0.0f, 0.0f};
    std::uint32_t tick = 0;
    AimKind kind = AimKind::Ready;
};
inline constexpr std::uint32_t kAimFreshTicks = static_cast<std::uint32_t>(kPerceivePeriod);

inline void aim_claim(Registry& reg, Entity e, const vec3& point, std::uint32_t tick, AimKind kind) {
    reg.emplace_or_replace<Aim>(e, Aim{point, tick, kind});
}

inline float look_birth_yaw(std::uint32_t seed) {
    return static_cast<float>(hash_u32(seed) & 0xFFFFu) * (6.2831853f / 65536.0f);
}

inline vec3 look_birth_dir(const GravityFrame& gf, std::uint32_t seed) {
    return camera_forward(look_birth_yaw(seed), 0.0f, gf);
}

inline Look& look_born(Registry& reg, Entity e, const GravityFrame&) {
    if (Look* look = reg.try_get<Look>(e)) return *look;
    return reg.emplace<Look>(
        e, Look{look_birth_yaw(static_cast<std::uint32_t>(entt::to_integral(e)))});
}

inline vec3 look_fwd(const Look& look, const GravityFrame& gf) {
    return camera_forward(look.yaw, look.pitch, gf);
}

inline vec3 look_heading(const Look& look, const GravityFrame& gf) {
    return camera_forward(look.yaw, 0.0f, gf);
}

inline bool looking_at(const vec3& fwd, float dx, float dy, float dz,
                       float cosHalf) {
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < 1e-6f) return true;
    const float f2 = fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z;
    if (f2 < 1e-6f) return false;
    return (dx * fwd.x + dy * fwd.y + dz * fwd.z) /
               (std::sqrt(d2) * std::sqrt(f2)) >=
           cosHalf;
}

}

GIGA_ROW(giga::game::Aim);
GIGA_ROW_BYTES(giga::game::Aim, 20);
