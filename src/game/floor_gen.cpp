#include "game/floor_gen.h"

#include "core/table_guard.h"

#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "game/floor_modules.h"
#include "game/door.h"
#include "game/fast_travel.h"
#include "game/room.h"
#include "world/destruct.h"
#include "world/macro_grid.h"
#include "world/matter_stamp.h"
#include "world/surface.h"
#include "world/world.h"

namespace giga::game {

constexpr bool lift_axis_ok(GravityRegime r) {
    return r == GravityRegime::NegZ || r == GravityRegime::PosZ ||
           r == GravityRegime::Zero;
}
constexpr bool all_frames_lift_compatible() {
    for (const FloorModuleRow& r : kFloorModules)
        if (!lift_axis_ok(r.gravity)) return false;
    return true;
}
static_assert(all_frames_lift_compatible(),
              "модуль объявил не-Z гравитационный фрейм; X/Y-этаж сегодня "
              "ломает kFloorArrivalCoord/fast_hub_* по Z, AABB тел по Z, "
              "покраску стен, туман pos.xy и yaw антуража в main.cpp. "
              "Закрой весь перечень до смены фрейма.");

static std::size_t kind_row(FloorKind kind) {
    const std::size_t k = static_cast<std::size_t>(kind);
    return k >= static_cast<std::size_t>(FloorKind::Count) ? 0 : k;
}

void floor_declare_rules(World& world, int number, FloorKind kind,
                         unsigned seed) {
    kFloorModules[kind_row(kind)].declareRules(world, number, seed);
}

static std::uint32_t floor_doorways(int number, FloorKind kind, unsigned seed,
                                    std::vector<Doorway>& out);

void floor_declare_doors(Doors& doors, int number, FloorKind kind,
                         unsigned seed) {
    std::vector<Doorway> ways;
    floor_doorways(number, kind, seed, ways);
    door_declare(doors, ways, kFloorModules[kind_row(kind)].doorMaterial);
}

static std::uint32_t floor_doorways(int number, FloorKind kind, unsigned seed,
                             std::vector<Doorway>& out) {
    return kFloorModules[kind_row(kind)].doorways(number, seed, out);
}

static void stamp_lift_pillars(World& world, FloorKind kind);

void generate_floor(World& world, int number, FloorKind kind,
                    unsigned seed) {
    kFloorModules[kind_row(kind)].generate(world, number, seed);
    stamp_lift_pillars(world, kind);
}

void rooms_build(FloorRooms& rooms, SpawnPoints& points, const World& world,
                 int number, FloorKind kind, unsigned seed) {
    rooms_reset(rooms);
    const FloorModuleRow& m = kFloorModules[kind_row(kind)];
    const std::uint32_t n = m.rooms(number, seed, rooms);
    points.count = 0;
    points.refused = 0;
    if (m.points != nullptr) m.points(world, number, seed, points);
    std::printf("[rooms] %s floor %d: %u rooms\n", kFloorKindNames[kind_row(kind)], number, n);
    if (rooms.overlapCells != 0 || rooms.refused != 0)
        std::printf("[rooms] WARN floor %d: overlap=%u cells, refused=%u "
                    "declarations — модуль объявил пересекающиеся или пустые "
                    "зоны\n",
                    number, rooms.overlapCells, rooms.refused);
}

inline void frame_cell(const GravityFrame& f, int a, int b, int h, int out[3]) {
    out[f.tanA] = wrap_macro(a);
    out[f.tanB] = wrap_macro(b);
    out[f.axis] = wrap_macro(h);
}

namespace {

void shield_lift_shafts(World& world) {
    const GravityFrame frame = steer_frame_of(&world.gravity());
    FloorMasks& fm = world.masks();
    for (int node = 0; node < kFastHubsPerFloor; ++node) {
        std::uint8_t ca8 = 0, cb8 = 0;
        fast_hub_cell(node, ca8, cb8);
        for (int h = 0; h < kMacroDim; ++h)
            for (int db = -1; db <= 1; ++db)
                for (int da = -1; da <= 1; ++da) {
                    int c[3];
                    c[frame.tanA] = wrap_macro(static_cast<int>(ca8) + da);
                    c[frame.tanB] = wrap_macro(static_cast<int>(cb8) + db);
                    c[frame.axis] = h;
                    fm.put(macro_index(c[0], c[1], c[2]));
                }
    }
}

}

void stamp_protection(World& world, const FloorRooms& rooms) {
    FloorMasks& fm = world.masks();
    fm.clear_all();
    shield_lift_shafts(world);
    for (const std::uint32_t ci : rooms.masked) fm.put(ci);
    std::fprintf(stderr, "[маска] клеток модуля %zu, шахт лифта %d\n", rooms.masked.size(),
                 kFastHubsPerFloor);
}

void stamp_paints(World& world, const FloorRooms& rooms) {
    for (std::size_t f = 0; f < kCellFieldCount; ++f)
        world.cell_field_mut(static_cast<CellField>(f)).fill(0);
    for (const FieldPaint& p : rooms.paints) {
        Field<std::uint8_t>& field = world.cell_field_mut(p.field);
        for (int dz = 0; dz < p.box.sz; ++dz)
            for (int dy = 0; dy < p.box.sy; ++dy)
                for (int dx = 0; dx < p.box.sx; ++dx)
                    field.at(p.box.x + dx, p.box.y + dy, p.box.z + dz) = p.value;
    }
}

static void stamp_lift_pillars(World& world, FloorKind kind) {
    const GravityFrame frame = steer_frame_of(&world.gravity());
    MacroGrid& g = world.grid();
    SubField<CellType>& sm = world.get_or_create_sub_material();
    const CellType shaft = kFloorModules[kind_row(kind)].shaftMaterial;
    for (int node = 0; node < kFastHubsPerFloor; ++node) {
        std::uint8_t ca8 = 0, cb8 = 0;
        fast_hub_cell(node, ca8, cb8);
        const int ca = ca8, cb = cb8;
        int wa[3], wb[3];
        for (int d = -1; d <= 1; ++d) {
            wa[d + 1] = wrap_macro(ca + d);
            wb[d + 1] = wrap_macro(cb + d);
        }
        for (int h = 0; h < kMacroDim; ++h)
            for (int ib = 0; ib < 3; ++ib)
                for (int ia = 0; ia < 3; ++ia) {
                    int c[3];
                    c[frame.tanA] = wa[ia];
                    c[frame.tanB] = wb[ib];
                    c[frame.axis] = h;
                    put_cell(g, sm, c[0], c[1], c[2],
                             ia == 1 && ib == 1 ? kCellAir : shaft);
                }
        int ent[3];
        frame_cell(frame, ca + kLiftSideStep[node][0], cb + kLiftSideStep[node][1],
                   kFloorArrivalCoord, ent);
        put_cell(g, sm, ent[0], ent[1], ent[2], kCellAir);

        const CabinCell cab = lift_cabin_cell(frame, node, kFloorArrivalCoord);
        for (const int side : {-frame.upSign, frame.upSign}) {
            int c[3] = {cab.cx, cab.cy, cab.cz};
            c[frame.axis] = wrap_macro(c[frame.axis] + side);
            put_cell(g, sm, c[0], c[1], c[2], shaft);
        }
    }
}

void floor_apply_rules(World& world, int number, FloorKind kind,
                       unsigned seed) {
    kFloorModules[kind_row(kind)].applyRules(world, number, seed);
}

std::uint32_t floor_place_content(const FloorPlaceCtx& ctx) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::uint32_t n = kFloorModules[kind_row(ctx.kind)].place(ctx);
    const float ms = std::chrono::duration<float, std::milli>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
    std::printf("[content] %s floor %d: %u вещей поставил модуль, %.0f ms\n",
                kFloorKindNames[kind_row(ctx.kind)], ctx.number, n, ms);
    return n;
}

void floor_antourage_extra(const World& world, int number,
                           FloorKind kind, unsigned seed,
                           AntourageBake& out) {
    if (AntourageExtraFunc fn = kFloorModules[kind_row(kind)].antourage)
        fn(world, number, seed, out);
}

}
