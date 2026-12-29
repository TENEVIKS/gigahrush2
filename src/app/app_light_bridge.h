#pragma once

#include <cstdint>
#include <vector>

#include "core/math.h"
#include "game/prop_light.h"
#include "render/gpu_light_grid.h"

namespace giga::app {

class LightBridgeState {
public:
    explicit LightBridgeState(game::FloorLights& floorLights) : lights(floorLights) {}

    game::FloorLights& lights;

    void collect_scene_lights(gpu::GpuLightGrid& grid);

private:
    std::vector<gpu::GpuPointLight> staticLightBase_;
    std::uint32_t lightTableUploadedGen_ = 0;
};

}
