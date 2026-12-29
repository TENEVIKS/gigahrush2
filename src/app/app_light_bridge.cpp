#include "app/app_light_bridge.h"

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

void LightBridgeState::collect_scene_lights(gpu::GpuLightGrid& grid) {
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

    for (const game::LightVisLamp& l : lampTable.moving)
        grid.add_light(l.pos, l.radiusM, l.color, l.level, l.dir, l.cosHalf);
    for (std::uint32_t slot = 0; slot < lampTable.lamps.size(); ++slot)
        grid.set_static_intensity(slot, lampTable.lamps[slot].level);
}

}
