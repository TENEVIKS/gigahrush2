#pragma once

#include <cstdint>

#include "ecs/registry.h"
#include "game/body_const.h"
#include "game/event_bus.h"
#include "game/npc_pool.h"
#include "game/particles.h"

namespace giga {
struct GravityField;
}

namespace giga::game {

struct NoiseField;

void impact_damage_step(Registry& reg, NpcPool& pool, EventBus& bus, std::uint64_t tick,
                        const GravityField* gravity, ParticleBurstQueue* particles = nullptr,
                        NoiseField* noise = nullptr);

}
