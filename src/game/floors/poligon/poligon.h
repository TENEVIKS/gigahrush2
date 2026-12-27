#pragma once

#if !defined(GIGA_FLOOR_SELF_poligon) && !defined(GIGA_FLOOR_SEAM)
#error "poligon.h: floor module header included outside its folder and registration seam"
#endif

#include <cstdint>
#include <vector>
#include "game/floor_window.h"
#include "ecs/registry.h"
#include "world/gravity.h"
#include "world/level_stack.h"

namespace giga {
class World;
}

namespace giga::game {

inline constexpr GravityRegime kPoligonGravity = GravityRegime::NegZ;

void poligon_declare_rules(World& world, int number, std::uint32_t seed);

void poligon_apply_rules(World& world, int number, std::uint32_t seed);

void generate_poligon_floor(World& world, int number, std::uint32_t seed);

struct Doorway;
std::uint32_t poligon_doorways(int number, std::uint32_t seed, std::vector<Doorway>& out);

struct FloorRooms;
std::uint32_t poligon_rooms(int number, std::uint32_t seed, FloorRooms& out);

std::uint32_t poligon_place(const FloorPlaceCtx& ctx);

struct SpawnPoints;
std::uint32_t poligon_points(const World& world, int number, std::uint32_t seed,
                             SpawnPoints& out);

}
