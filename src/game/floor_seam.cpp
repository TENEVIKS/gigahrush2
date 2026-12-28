#include "game/floor_seam.h"

#include <cstddef>

#include "core/lot.h"
#include "core/rng.h"
#include "game/faction.h"
#include "game/room.h"

namespace giga::game {

std::uint8_t floor_owner_lot(unsigned seed, int number, std::uint32_t key) {
    const FloorClaimRow* row = floor_claim(number);
    if (row == nullptr) return 0;
    const std::uint32_t h = hash_u32(
        static_cast<std::uint32_t>(seed) ^
        (key * 0x9E3779B9u) ^
        (static_cast<std::uint32_t>(number) * 0x85EBCA6Bu) ^
        0x4F574E52u);
    const std::size_t owner = row_lot(kSocietyCount, h, [&](std::size_t f) { return row->mix[f]; });
    return owner < kSocietyCount ? static_cast<std::uint8_t>(owner + 1u) : std::uint8_t{0};
}

}
