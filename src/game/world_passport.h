#pragma once

#include <cstdint>

namespace giga::game {

inline constexpr std::uint32_t kDefaultWorldSeed = 1337u;
inline constexpr std::uint32_t kFloorSeedStride = 0x9e3779b9u;
// 1337 ^ 0x9e3779b9: сид по умолчанию даёт прежний сид макропопа 0x9e3779b9
inline constexpr std::uint32_t kMacroSeedStream = kDefaultWorldSeed ^ 0x9e3779b9u;

struct RunLedger {
    std::uint8_t runFlags = 0;
};
static_assert(sizeof(RunLedger) == 1, "сейв пинит размер; рост — вместе с kSaveVersion в той же правке");

struct WorldPassport {
    std::uint32_t seed = kDefaultWorldSeed;
    std::uint64_t tick = 0;
    std::int32_t floor = 0;
    // ручка записи с вводом; все единицы — места ввода нет: сентинель — последнее значение типа
    std::uint32_t seat = 0xFFFFFFFFu;
    RunLedger ledger{};
};

constexpr std::uint32_t world_floor_seed(std::uint32_t worldSeed, int floor) {
    return worldSeed ^ (static_cast<std::uint32_t>(floor) * kFloorSeedStride);
}

constexpr std::uint32_t world_macro_seed(std::uint32_t worldSeed) {
    return worldSeed ^ kMacroSeedStream;
}

}
