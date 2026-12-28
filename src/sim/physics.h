#pragma once

#include <algorithm>
#include <cmath>

#include "ecs/components.h"
#include "ecs/registry.h"
#include "core/tick.h"
#include "world/gravity.h"
#include "world/level_stack.h"

namespace giga {

std::uint32_t physics_step(Registry& reg, LevelStack& stack, float dt);

bool aabb_overlaps_solid(const class World& world, vec3 pos, vec3 half);

struct StandProbe {
    bool fits = false;
    bool supported = false;
};
StandProbe stand_probe(const class World& world, vec3 centre, vec3 half);

bool solid_exit(const class World& world, const vec3& pos, const vec3& half,
                const vec3& up, vec3& exitPos);

// Скин 1 см: свип после ступени проходит её верх, а тело на грани атома не тонет на волос
inline constexpr float kContactSkin = 0.01f;

// Край не выше атома над ступнёй тело берёт ходом; запас — шум float у ступни, стоящей на плоскости
inline constexpr float kStepGap = kVoxelSize + 2.0f * kContactSkin;

// На порядок выше прироста падения за тик (9.8·0.008 ≈ 0.08 м/с): гасит дребезг, не удары
inline constexpr float kBounceMinV = 0.8f;

// Мотор гасит энергию касания до той, что развивает сам, а вдоль тяжести — ещё и вес на высоте роста:
// v² = top² + 2·g·stroke; что сверх — удар
inline float motor_absorb2(const Motor* m, float gAlong) {
    if (m == nullptr) return 0.0f;
    return m->top * m->top + 2.0f * std::max(0.0f, gAlong) * m->stroke;
}
inline float motor_absorb(const Motor* m, float gAlong) { return std::sqrt(motor_absorb2(m, gAlong)); }

// Лёжа тело занимает один атом высоты
inline constexpr float kLieHalf = 0.5f * kVoxelSize;

// Ноги гасят погашаемое ровно на своём ходе, от стойки до лежания: a = v²/2X; ноша — доля хода
inline float motor_legs(const Motor* m, float g, const Mass& mass) {
    const float travel = 0.5f * m->stroke - kLieHalf;
    return motor_absorb2(m, g) / (2.0f * travel) * (mass.kg - mass.load) / mass.kg;
}

// Удар — энергия касания сверх погашенной: v² = u² − absorbed²; у ног на остатке хода room погашено 2·a·room.
// Счёт в квадратах: корень туда и обратно давал бы удар телу, идущему ровно со своей скоростью
inline float touch_excess(float speed2, float absorbed2) {
    const float v2 = speed2 - absorbed2;
    return v2 > 0.0f ? std::sqrt(v2) : 0.0f;
}
inline float legs_excess(float sinking, float accel, float room) {
    return touch_excess(sinking * sinking, 2.0f * accel * std::max(0.0f, room));
}

// kg — масса, которая ударила: приведённая масса пары в точке касания, у мира — самого тела
inline void impact_note(Registry& reg, Entity e, float speed, float kg, Entity by = entt::null) {
    Impact& im = reg.get_or_emplace<Impact>(e);
    if (kg * speed * speed > im.kg * im.speed * im.speed) {
        im.speed = speed;
        im.kg = kg;
        im.by = by;
    }
}

inline void impact_note_matter(Registry& reg, Entity e, float speed, float kg, CellType mat,
                               const vec3& at) {
    impact_note(reg, e, speed, kg);
    Impact& im = reg.get<Impact>(e);
    if (kg * speed * speed > im.matKg * im.matSpeed * im.matSpeed) {
        im.matSpeed = speed;
        im.matKg = kg;
        im.mat = mat;
        im.at = at;
    }
}

vec3 stand_centre(const class World& world, vec3 foot, vec3 half);

// Центр тела в полный рост на той же ступне; стоящему — его место бит в бит
vec3 stand_place(const class World& world, const Registry& reg, Entity e);

inline constexpr int kNoSupportSub = -1;
int support_gap_sub(const class World& world, vec3 centre, vec3 half);
int support_gap_sub(const class MacroGrid& grid, CellStep down, vec3 centre,
                    vec3 half, int maxLayers);

}
