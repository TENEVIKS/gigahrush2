#include "game/event_bus.h"

namespace giga::game {

void EventBus::init() {
    deeds_.assign(kDeedWindowCap, Fact{});
    deedActors_.assign(kDeedWindowCap, Entity{entt::null});
    deedOver_.assign(kDeedWindowCap, Entity{entt::null});
    deeds_forget();
}

const Fact* EventBus::deed_of(Entity who, std::uint32_t& at) const {
    while (at != deedNext_) {
        const std::uint32_t seq = at++;
        if (deed_actor(seq) == who) return &deed(seq);
    }
    return nullptr;
}

}
