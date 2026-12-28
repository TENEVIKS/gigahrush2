#pragma once

#include <cstdint>

#include "ecs/registry.h"
#include "game/floor_kind.h"
#include "world/level_stack.h"

namespace giga {
class World;
}

namespace giga::game {

// жребий хозяина места по смеси фракций этажа: 0 — ничья, k — строка factions.csv + 1
std::uint8_t floor_owner_lot(unsigned seed, int number, std::uint32_t key);

struct FloorRooms;
struct FloorPlaceCtx {
    Registry& reg;
    const World& world;
    // комнаты УЖЕ объявлены этим прибытием
    const FloorRooms& rooms;
    FloorKind kind;
    LayerId layer;
    // внутриигровой номер этажа
    int number;
    // сид ЭТОГО этажа (тот же, что у его геометрии)
    unsigned seed;
};

}
