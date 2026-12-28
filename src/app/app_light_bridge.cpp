#include "app/app_light_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/flicker.h"
#include "app/settings_ui.h"
#include "core/wrap.h"
#include "ecs/components.h"
#include "game/body_pose.h"
#include "game/body_const.h"
#include "game/combat.h"
#include "game/geom_writer.h"
#include "game/light_table.h"
#include "game/prop_light.h"
#include "game/prop_system.h"
#include "world/types.h"

namespace giga::app {

namespace {

static_assert(gpu::kGridDimX == game::kLightVisDim &&
                  gpu::kGridDimY == game::kLightVisDim &&
                  gpu::kGridDimZ == game::kLightVisDim,
              "бейк видимости и светосетка рендера обязаны жить в одной сетке");
static_assert(gpu::kGridCellMeters == game::kLightVisCellM,
              "клетка светосетки: рендер и бейк разошлись");
static_assert(game::kNoLightSlot == gpu::kNoLightSlot,
              "сентинель «нет слота» обязан быть одним значением");
static_assert(gpu::kGridCellSlots == game::kLightVisCellSlots,
              "ёмкость клетки светосетки: рендер и бейк разошлись");

}

void LightBridgeState::collect_scene_lights(gpu::GpuLightGrid& grid,
                                            const vec3& camPos, float timeSec,
                                            const Registry& reg,
                                            LayerId activeLayer,
                                            std::uint64_t simTick) {
    // Safe Mode (GH2-0836): мерцание света глушится — все профили дают нейтральную 1.0.
    const bool safeNoFlicker = ui_runtime_config().safeNoFlicker;
    const game::LampTable& lampTable = lights.table;
    if (lightTableUploadedGen_ != lights.tableGen) {
        staticLightBase_.resize(lampTable.lamps.size());
        for (std::size_t i = 0; i < lampTable.lamps.size(); ++i) {
            const game::LightVisLamp& l = lampTable.lamps[i];
            gpu::GpuPointLight& base = staticLightBase_[i];
            base.posRadius = vec4{l.pos.x, l.pos.y, l.pos.z, l.radiusM};
            base.colorIntensity = vec4{l.color.x, l.color.y, l.color.z, 0.0f};
            // w = -2: сентинель «омни» (0 означал бы конус 90 градусов)
            base.dirCone = vec4{0.0f, 0.0f, 1.0f, -2.0f};
        }
        grid.set_static_table(
            staticLightBase_.data(),
            static_cast<std::uint32_t>(staticLightBase_.size()));
        lightTableUploadedGen_ = lights.tableGen;
    }
    grid.clear_lights();

    const float kFogRadius = kWorldExtent * kFogEndFrac;
    auto light_reaches_view = [&](const vec3& pos, float radius,
                                  float& outDistSq) {
        const float dx = wrap_delta_f(camPos.x, pos.x, kWorldExtent);
        const float dy = wrap_delta_f(camPos.y, pos.y, kWorldExtent);
        const float dz = wrap_delta_f(camPos.z, pos.z, kWorldExtent);
        const float d2 = dx * dx + dy * dy + dz * dz;
        const float reach = kFogRadius + radius;
        const bool in = d2 <= reach * reach;
        if (in) outDistSq = d2;
        return in;
    };

    auto was_prev_top = [&](std::uint64_t key) noexcept {
        for (std::uint32_t i = 0; i < prevTopDynCount_; ++i)
            if (prevTopDynKeys_[i] == key) return true;
        return false;
    };

    dynCandidatesScratch_.clear();
    auto push_dyn = [&](std::uint8_t tier, std::uint64_t key, const vec3& pos,
                        float radiusM, const vec3& color, float intensity,
                        float distSq, const vec3& dir = vec3{0.0f, 0.0f, 1.0f},
                        float cosOuter = -2.0f) {
        if (!(radiusM > 0.0f) || !(intensity > gpu::kTombstoneIntensity)) return;
        const float invR2 = 1.0f / std::max(radiusM * radiusM, 1.0f);
        float sc = (distSq * invR2 + 0.04f) / std::max(intensity, 0.05f);
        if (was_prev_top(key)) sc *= 0.88f;
        dynCandidatesScratch_.push_back(DynLightCandidate{
            pos, radiusM, color, intensity, dir, cosOuter, sc, key, tier});
    };

    for (const game::HandLamp& h : lampTable.hands) {
        float d2 = 0.0f;
        if (!light_reaches_view(h.pos, h.radiusM, d2)) continue;
        const float intensity =
            h.level *
            (safeNoFlicker
                 ? 1.0f
                 : flicker_factor(
                       static_cast<FlickerProfile>(h.flicker), h.seed,
                       timeSec));
        const bool isSpot = h.cosOuter > -1.5f;
        const std::uint8_t tier = isSpot ? 0u : 1u;
        const std::uint64_t key =
            (static_cast<std::uint64_t>(tier) << 56u) | static_cast<std::uint64_t>(h.seed);
        push_dyn(tier, key, h.pos, h.radiusM, h.color, intensity, d2,
                 isSpot ? h.dir : vec3{0.0f, 0.0f, 1.0f},
                 isSpot ? h.cosOuter : -2.0f);
    }

    if (simTick > 0u) {
        auto shootView = reg.view<const game::Acting, const Transform>(
            entt::exclude<game::Dead, game::Corpse>);
        for (auto e : shootView) {
            const Transform& tr = shootView.get<const Transform>(e);
            if (tr.layer != activeLayer) continue;
            const game::Acting& act = shootView.get<const game::Acting>(e);
            for (int h = 0; h < 2; ++h) {
                const game::ActWindow& w =
                    game::act_slot(act, h == 0 ? game::ActSlot::HandL : game::ActSlot::HandR);
                if (!game::act_busy(w, simTick) || w.action >= game::kActionCount ||
                    game::kActionDelivery[w.action] != game::ActDelivery::Projectile)
                    continue;
                const std::uint64_t el = game::act_elapsed(w, simTick);
                if (el > 6u) continue;
                const float f = 1.0f - static_cast<float>(el) / 7.0f;
                const float fade = safeNoFlicker ? (0.55f * f) : (f * f);
                float energyScale = 1.0f;
                if (const game::RangedDef* rd = game::ranged_for_item(game::act_item(w))) {
                    const float rv = game::proj_speed_mps(rd->projSpeedDmps);
                    const float eTot =
                        0.5f * static_cast<float>(
                                   game::prop_def(static_cast<game::PropId>(rd->projProp)).massG) *
                        0.001f * rv * rv / static_cast<float>(game::kJoulesPerHp) *
                        static_cast<float>(rd->pellets > 0u ? rd->pellets : 1u);
                    energyScale = std::clamp(std::sqrt(std::max(eTot, 1.0f)) * 0.16f, 0.70f, 1.65f);
                }
                const vec3 fwd = frame_fwd(game::body_sight(reg, e));
                vec3 muzzlePos = wrap_pos(tr.pos + fwd * 0.70f, kWorldExtent);
                if (const BodyParts* bp = reg.try_get<const BodyParts>(e);
                    bp != nullptr && bp->count > 0u) {
                    for (std::uint8_t i = bp->count; i > 0u; --i) {
                        const BodyPart& part = bp->part[i - 1u];
                        if (part.held != static_cast<std::uint8_t>(game::hand_slot(h == 1))) continue;
                        muzzlePos = wrap_pos(
                            part.pos + quat_rotate(part.q, vec3{part.half.x + 0.08f, 0.0f, 0.0f}),
                            kWorldExtent);
                        break;
                    }
                }
                const float radiusM = 6.5f + 2.5f * energyScale;
                float d2 = 0.0f;
                if (!light_reaches_view(muzzlePos, radiusM, d2)) continue;
                const std::uint64_t key =
                    (1ull << 56u) | (2ull << 48u) |
                    (static_cast<std::uint64_t>(h) << 40u) |
                    static_cast<std::uint64_t>(entt::to_integral(e));
                push_dyn(1u, key, muzzlePos, radiusM, vec3{1.0f, 0.74f, 0.34f},
                         2.6f * energyScale * fade, d2);
            }
        }
    }

    {
        auto lampView = reg.view<const Transform, const game::PropLight>();
        for (auto e : lampView) {
            const Transform& tr = lampView.get<const Transform>(e);
            if (tr.layer != activeLayer) continue;
            const game::PropLight& pl = lampView.get<const game::PropLight>(e);
            if (!reg.all_of<game::StaticPropTag>(e) || pl.slot >= lampTable.level.size()) continue;
            const float baseLevel = lampTable.level[pl.slot];
            float intensity = baseLevel;
            const auto prof = static_cast<FlickerProfile>(pl.flicker);
            if (!safeNoFlicker && baseLevel > gpu::kTombstoneIntensity &&
                prof != FlickerProfile::None) {
                const vec3 pos = game::lamp_point(reg, e, tr.pos, pl);
                float d2 = 0.0f;
                if (light_reaches_view(pos, pl.radiusM, d2))
                    intensity = baseLevel * flicker_factor(prof, pl.slot, timeSec);
            }
            grid.set_static_intensity(pl.slot, intensity);
        }
    }

    for (const std::uint32_t s : lights.bakedSlots)
        if (s < lampTable.level.size())
            grid.set_static_intensity(s, lampTable.level[s]);

    if (game::kMatMobileEmitterAny) {
        mobileLightsScratch_.clear();
        game::collect_mobile_emitter_lights(lights.mobile, camPos,
                                            kFogRadius, mobileLightsScratch_);
        for (const game::BakedLight& ml : mobileLightsScratch_) {
            float d2 = 0.0f;
            if (!light_reaches_view(ml.pos, ml.radiusM, d2)) continue;
            const std::uint64_t key =
                (3ull << 56u) | static_cast<std::uint64_t>(ml.id);
            push_dyn(3u, key, ml.pos, ml.radiusM, ml.color, ml.intensity, d2);
        }
    }

    std::sort(dynCandidatesScratch_.begin(), dynCandidatesScratch_.end(),
              [](const DynLightCandidate& a, const DynLightCandidate& b) {
                  if (a.tier != b.tier) return a.tier < b.tier;
                  if (a.score != b.score) return a.score < b.score;
                  return a.key < b.key;
              });

    prevTopDynCount_ = static_cast<std::uint32_t>(
        std::min<std::size_t>(dynCandidatesScratch_.size(), prevTopDynKeys_.size()));
    for (std::uint32_t i = 0; i < prevTopDynCount_; ++i)
        prevTopDynKeys_[i] = dynCandidatesScratch_[i].key;

    for (const DynLightCandidate& c : dynCandidatesScratch_) {
        if (c.cosOuter > -1.5f)
            grid.add_light(c.pos, c.radiusM, c.color, c.intensity, c.dir,
                           c.cosOuter);
        else
            grid.add_light(c.pos, c.radiusM, c.color, c.intensity);
    }
}

void LightBridgeState::floor_entered() { prevTopDynCount_ = 0u; }

}
