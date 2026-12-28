#pragma once

#include <cstddef>
#include <cstdint>

namespace giga {

enum class CellField : std::uint8_t { ZoneType, Land, Count };

inline constexpr std::size_t kCellFieldCount = static_cast<std::size_t>(CellField::Count);

inline constexpr const char* kCellFieldNames[kCellFieldCount] = {"zone_type", "land"};

}
