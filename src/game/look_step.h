#pragma once

#include <algorithm>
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

// Взгляд вверх и вниз — до края суставов по цепи от части-глаза к корню; наклон середин вперёд сдвигает оба края
inline void look_span(FormId form, float& up, float& down) {
    const FormDef& fd = form_def(form);
    float bend = 0.0f;
    float lean = 0.0f;
    for (std::uint16_t i = 0; i < fd.count; ++i) {
        if (kFormSegs[fd.first + i].partRole != FormRole::Sense) continue;
        for (std::uint8_t k = static_cast<std::uint8_t>(i); kFormSegs[fd.first + k].parent != kFormNoParent;
             k = kFormSegs[fd.first + k].parent) {
            const FormSegDef& sd = kFormSegs[fd.first + k];
            bend += sd.bend;
            lean += 2.0f * std::atan2(sd.rest.y, sd.rest.w);
        }
        break;
    }
    up = bend - lean;
    down = bend + lean;
}

inline void look_step(Registry& reg, LayerId layer, const GravityFrame& gf,
                      std::uint64_t tick) {
    const std::uint32_t stamp = static_cast<std::uint32_t>(tick);
    // Хранилище существует до обхода: первое тело рождает Look внутри цикла.
    (void)reg.storage<Look>();
    auto visit = [&](Entity e, const Transform& tr) {
        if (tr.layer != layer) return;
        Look& look = look_born(reg, e, gf);
        const Aim* aim = reg.try_get<const Aim>(e);
        if (aim != nullptr && stamp - aim->tick < kAimFreshTicks) {
            if (aim->kind == AimKind::Turn) {
                // Приращение исполняет тик заявки; пока заявка свежа, взгляд держится
                if (aim->tick == stamp) {
                    look.roll += aim->point.x;
                    look.pitch += aim->point.y;
                    look.yaw = std::remainder(look.yaw + aim->point.z, 6.2831853f);
                }
            } else {
                // От самого глаза: луч из него по этому взгляду проходит через точку, где бы глаз ни сидел на теле
                const vec3 to = wrap_delta3(body_sight(reg, e).pos, aim->point, kWorldExtent);
                if (dot(to, to) > kLookNearM * kLookNearM) {
                    const LookAngles a = camera_angles(to, gf);
                    look.yaw = a.yaw;
                    look.pitch = a.pitch;
                }
            }
        } else if (const Velocity* vel = reg.try_get<const Velocity>(e)) {
            const vec3 tan = steer_tangent(gf, vel->v.x, vel->v.y, vel->v.z);
            if (length(tan) >= kWalkSpeedMps * kLookMovingFrac) {
                look.yaw = camera_angles(tan, gf).yaw;
                look.pitch = 0.0f;
            }
        }
        // Замысел режется краем суставов: накопленное за краем мышь отматывала бы назад впустую
        if (const BodyPlan* plan = reg.try_get<const BodyPlan>(e)) {
            float up = 0.0f;
            float down = 0.0f;
            look_span(plan->form, up, down);
            look.pitch = std::clamp(look.pitch, -down, up);
        }
    };
    auto bodies = reg.view<const BodyKind, const Transform>();
    for (auto e : bodies) visit(e, bodies.get<const Transform>(e));
}

}
