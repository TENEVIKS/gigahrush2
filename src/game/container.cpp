#include "game/container.h"

#include "ecs/components.h"
#include "game/prop_system.h"

namespace giga::game {

CondId container_lock(const Registry& reg, Entity e) {
    if (!reg.valid(e)) return kNoCond;
    const Interactable* ia = reg.try_get<const Interactable>(e);
    return ia != nullptr && interact_valid(ia->row) ? interact_def(ia->row).need
                                                    : kNoCond;
}

}
