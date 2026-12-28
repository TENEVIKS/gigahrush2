#pragma once

#include <cstdint>

#include "core/math.h"
#include "core/row_law.h"
#include "ecs/registry.h"
#include "game/brain_table.h"
#include "game/brain_words.h"
#include "game/object_ref.h"
#include "game/player_command.h"

namespace giga::game {

inline constexpr std::uint64_t kPerceivePeriod = 8;

inline constexpr std::uint32_t kBrainNever = 0xFFFFFFFFu;

struct Claim {
    Deed act{};
    // мозг на этом теле ещё не думал; снимает ядро после первого вызова модуля
    bool fresh = true;
};

inline void claim_act(Claim& c, const Deed& deed) { c.act = deed; }

// Заявка взгляда: Look — в точку; Ready — и ствол в изготовку; Turn — приращение углов за тик: крен, тангаж, рысканье
enum class AimKind : std::uint8_t { Look, Ready, Turn };

struct BrainBody {
    vec3 pos{0.0f, 0.0f, 0.0f};
    vec3 eye{0.0f, 0.0f, 0.0f};
    vec3 half{0.0f, 0.0f, 0.0f};
    // тяжесть в месте тела, м/с²
    vec3 gravity{0.0f, 0.0f, 0.0f};
    float speed = 0.0f;
    float run = 0.0f;
    float reach = 0.0f;
    float health = 1.0f;
    std::uint32_t zones = 0;
    RoomId zone = kNoRoom;
    std::uint8_t tier = 0;
    bool map = false;
    bool rooted = false;
};

struct BrainSensed {
    vec3 foeBearing{0.0f, 0.0f, 0.0f};
    vec3 hitFrom{0.0f, 0.0f, 0.0f};
    vec3 debtorBearing{0.0f, 0.0f, 0.0f};
    float foeDist = -1.0f;
    // страх перед стороной врага, 0..1: число строки фракции
    float foeDread = 0.0f;
    float debtorDist = -1.0f;
    std::int32_t debt = 0;
    std::uint32_t age = kBrainNever;
    std::uint32_t hitAge = kBrainNever;
    std::uint8_t foeTier = 0;
    std::uint8_t foes = 0;
    bool foe = false;
    bool blind = false;
};

struct BrainSelf {
    Entity e;
    NpcId id;
    BrainId brain;
    Claim& claim;
    BrainWords& words;
    const PlayerCommand* command = nullptr;
    BrainBody body{};
    BrainSensed sensed{};
    double now = 0.0;
    std::uint32_t tick = 0;
    std::uint32_t lot = 0;
};

}

GIGA_ROW_BYTES(giga::game::Claim, 20);
