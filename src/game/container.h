#pragma once

#include <cstdint>

#include "core/math.h"
#include "ecs/registry.h"
#include "game/item_table.h"
#include "game/inventory.h"
#include "game/container_kind.h"
#include "world/level_stack.h"

namespace giga::game {

struct Container {
    Inventory inv{};
    // ContainerKind
    std::uint8_t kind = 0;
};

CondId container_lock(const Registry& reg, Entity e);

}
