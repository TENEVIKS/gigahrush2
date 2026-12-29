#pragma once

#include <cstdint>
#include <vector>

#include "core/math.h"
#include "ecs/registry.h"
#include "game/light_bake.h"
#include "game/prop_light.h"
#include "render/gpu_light_grid.h"
#include "world/level_stack.h"

namespace giga::app {

class LightBridgeState {
public:
    explicit LightBridgeState(game::FloorLights& floorLights) : lights(floorLights) {}

    game::FloorLights& lights;

    void collect_scene_lights(gpu::GpuLightGrid& grid, const vec3& camPos,
                              float timeSec, const Registry& reg,
                              LayerId activeLayer);

private:
    std::vector<gpu::GpuPointLight> staticLightBase_;
    std::uint32_t lightTableUploadedGen_ = 0;
    std::vector<game::BakedLight> mobileLightsScratch_;
};

}
