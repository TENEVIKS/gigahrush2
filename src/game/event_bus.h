#pragma once

#include <cstdint>
#include <vector>

#include "ecs/registry.h"
#include "game/fact.h"

namespace giga::game {

class EventBus {
public:
    // 2^20 × 48 Б = 48 МиБ; 43 000 фактов войны в секунду — 24 с памяти при шаге башни в 2,05 с
    static constexpr std::uint32_t kDeedWindowCap = 1u << 20;

    void init();

    void clear() { deedRead_ = deedNext_; }

    // over — тело, над которым совершено: у твари адреса-записи нет, а долг и свидетель судят тела
    void deed_put(const Fact& f, Entity actor, Entity over = entt::null) {
        if (deeds_.empty()) return;
        const std::uint32_t seq = deedNext_++;
        Fact& slot = deeds_[seq & (kDeedWindowCap - 1u)];
        slot = f;
        slot.seq = seq;
        deedActors_[seq & (kDeedWindowCap - 1u)] = actor;
        deedOver_[seq & (kDeedWindowCap - 1u)] = over;
    }
    std::uint32_t deeds_begin() const {
        return deedNext_ - deedRead_ > kDeedWindowCap ? deedNext_ - kDeedWindowCap : deedRead_;
    }
    std::uint32_t deeds_end() const { return deedNext_; }
    const Fact& deed(std::uint32_t seq) const { return deeds_[seq & (kDeedWindowCap - 1u)]; }
    Entity deed_actor(std::uint32_t seq) const {
        return deedActors_[seq & (kDeedWindowCap - 1u)];
    }
    Entity deed_over(std::uint32_t seq) const { return deedOver_[seq & (kDeedWindowCap - 1u)]; }
    void deed_known(std::uint32_t seq) { deeds_[seq & (kDeedWindowCap - 1u)].flags |= kFactKnown; }
    const Fact* deed_of(Entity who, std::uint32_t& at) const;
    void deeds_forget() {
        deedNext_ = 0;
        deedRead_ = 0;
    }
    void deeds_load(const Fact* f, std::uint32_t n, std::uint32_t unread) {
        deeds_forget();
        if (deeds_.empty() || n == 0) return;
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t at = f[i].seq & (kDeedWindowCap - 1u);
            deeds_[at] = f[i];
            deedActors_[at] = Entity{entt::null};
            deedOver_[at] = Entity{entt::null};
        }
        deedNext_ = f[n - 1].seq + 1u;
        deedRead_ = deedNext_ - unread;
    }

private:
    std::vector<Fact> deeds_;
    std::vector<Entity> deedActors_;
    std::vector<Entity> deedOver_;
    std::uint32_t deedNext_ = 0;
    std::uint32_t deedRead_ = 0;
};

}

#include "core/po2.h"

GIGA_PO2(giga::game::EventBus::kDeedWindowCap);
