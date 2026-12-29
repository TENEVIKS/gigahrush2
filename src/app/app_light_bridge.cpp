#include "app/app_light_bridge.h"

#include <algorithm>

#include "app/flicker.h"
#include "app/settings_ui.h"
#include "core/wrap.h"
#include "ecs/components.h"
#include "game/geom_writer.h"
#include "game/prop_light.h"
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
                                            LayerId activeLayer) {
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
            base.dirCone = vec4{l.dir.x, l.dir.y, l.dir.z, l.cosHalf};
        }
        grid.set_static_table(
            staticLightBase_.data(),
            static_cast<std::uint32_t>(staticLightBase_.size()));
        lightTableUploadedGen_ = lights.tableGen;
    }
    grid.clear_lights();

    const float kFogRadius = kWorldExtent * kFogEndFrac;
    auto light_reaches_view = [&](const vec3& pos, float radius) {
        const float dx = wrap_delta_f(camPos.x, pos.x, kWorldExtent);
        const float dy = wrap_delta_f(camPos.y, pos.y, kWorldExtent);
        const float dz = wrap_delta_f(camPos.z, pos.z, kWorldExtent);
        const float reach = kFogRadius + radius;
        return dx * dx + dy * dy + dz * dz <= reach * reach;
    };

    for (const game::HandLamp& h : lampTable.hands) {
        if (!light_reaches_view(h.pos, h.radiusM)) continue;
        const float flick = safeNoFlicker
                                ? 1.0f
                                : flicker_factor(static_cast<FlickerProfile>(h.flicker), h.seed,
                                                 timeSec);
        grid.add_light(h.pos, h.radiusM, h.color, h.level * flick, h.dir, h.cosHalf);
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
                if (light_reaches_view(pos, pl.radiusM))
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
            if (!light_reaches_view(ml.pos, ml.radiusM)) continue;
            grid.add_light(ml.pos, ml.radiusM, ml.color, ml.intensity, vec3{1.0f, 0.0f, 0.0f}, -1.0f);
        }
    }
}

}
