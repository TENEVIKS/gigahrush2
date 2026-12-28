#pragma once

#include <cmath>
#include <cstdint>

#include "core/wrap.h"
#include "ecs/components.h"
#include "ecs/registry.h"
#include "game/body_const.h"
#include "game/body_kind.h"
#include "game/body_pose.h"
#include "game/look.h"
#include "world/gravity.h"
#include "world/level_stack.h"
#include "world/types.h"

namespace giga::game {

// Точку ближе этого к глазу взгляд не берёт: направление на неё — шум округления, тело крутилось бы вокруг неё
inline constexpr float kLookNearM = 0.05f;

inline void look_step(Registry& reg, LayerId layer, const GravityFrame& gf,
                      std::uint64_t tick) {
    const std::uint32_t stamp = static_cast<std::uint32_t>(tick);
    // Хранилище существует до обхода: первое тело рождает Look внутри цикла.
    (void)reg.storage<Look>();
    auto visit = [&](Entity e, const Transform& tr) {
        if (tr.layer != layer) return;
        vec3& dir = look_born(reg, e, gf).dir;
        if (const Aim* aim = reg.try_get<const Aim>(e);
            aim != nullptr && stamp - aim->tick < kAimFreshTicks) {
            // От самого глаза: луч из него по этому взгляду проходит через точку, где бы глаз ни сидел на теле
            const vec3 to = wrap_delta3(body_sight(reg, e).pos, aim->point, kWorldExtent);
            if (dot(to, to) > kLookNearM * kLookNearM) dir = normalize(to);
            return;
        }
        if (const Velocity* vel = reg.try_get<const Velocity>(e)) {
            const vec3 tan = steer_tangent(gf, vel->v.x, vel->v.y, vel->v.z);
            const float len = length(tan);
            if (len >= kWalkSpeedMps * kLookMovingFrac) dir = tan * (1.0f / len);
        }
    };
    auto bodies = reg.view<const BodyKind, const Transform>();
    for (auto e : bodies) visit(e, bodies.get<const Transform>(e));
}

}
