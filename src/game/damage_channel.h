#pragma once

#include <cstddef>
#include <cstdint>

namespace giga::game {

enum class DamageChannel : std::uint8_t {
    Kinetic = 0, Energy, Fire, Psi, Chemistry, Radiation, Bio, Cold, Count
};
inline constexpr std::size_t kDamageChannels =
    static_cast<std::size_t>(DamageChannel::Count);
static_assert(static_cast<int>(DamageChannel::Kinetic) == 0 &&
                  static_cast<int>(DamageChannel::Energy) == 1 &&
                  static_cast<int>(DamageChannel::Fire) == 2 &&
                  static_cast<int>(DamageChannel::Psi) == 3 &&
                  static_cast<int>(DamageChannel::Chemistry) == 4 &&
                  static_cast<int>(DamageChannel::Radiation) == 5 &&
                  static_cast<int>(DamageChannel::Bio) == 6 &&
                  static_cast<int>(DamageChannel::Cold) == 7 && kDamageChannels == 8,
              "tools/gen_material_table.py CHANNEL writes these raw ordinals into "
              "kMatDamageChannel: change both together");

}
