#include "game/floors/poligon/poligon.h"

#include "world/anchor.h"
#include "world/gravity.h"
#include "world/matter_stamp.h"
#include "world/types.h"
#include "world/world.h"

namespace giga::game {

namespace {

constexpr int kFloorZ = 2;
constexpr int kCeilZ = 5;
constexpr int kHallX0 = 51;
constexpr int kHallX1 = 75;
constexpr int kHallY0 = 53;
constexpr int kHallY1 = 70;
constexpr int kLaneY0 = 60;
constexpr int kLaneY1 = 63;
constexpr int kBayStep = 6;
constexpr int kWayX0 = kHallX1 + 1;
constexpr int kWayX1 = 82;
constexpr int kWayY1 = 76;
constexpr int kLiftX = 80;
constexpr int kTankSide = 16;
constexpr int kTankTall = 14;

constexpr bool on_way(int x, int y) {
    const bool link = x < kWayX1 && y > kLaneY0 && y < kLaneY1;
    const bool run = x > kLiftX - 2 && x < kWayX1 && y > kLaneY0;
    return link || run;
}

constexpr int bay_x(int i) { return kHallX0 + 1 + i * kBayStep; }

constexpr int kLightX0 = kHallX0 - 4 * kBayStep;
constexpr int kSouthY = kHallY0 + 1;
constexpr int kNorthY = kLaneY1 + 2;
constexpr int kMidY = 2;
constexpr int kAirZ = (kFloorZ + 1) * kSubDim;
constexpr int kAirTall = (kCeilZ - kFloorZ - 1) * kSubDim;

constexpr int light_bay_x(int i) { return kLightX0 + 1 + i * kBayStep; }

void fill_box(World& w, const int (&lo)[3], const int (&size)[3], CellType mat) {
    for (int z = 0; z < size[2]; ++z)
        for (int y = 0; y < size[1]; ++y)
            for (int x = 0; x < size[0]; ++x) {
                const int a[3] = {lo[0] + x, lo[1] + y, lo[2] + z};
                put_atom(w, a[0] / kSubDim, a[1] / kSubDim, a[2] / kSubDim, a[0] % kSubDim,
                         a[1] % kSubDim, a[2] % kSubDim, mat);
            }
}

void bay_sheet(World& w, int bay, int cy, CellType mat) {
    fill_box(w, {light_bay_x(bay) * kSubDim, cy * kSubDim, kAirZ},
             {(kBayStep - 1) * kSubDim, 1, kAirTall}, mat);
}

void glass_tank(World& w, int cx, int cy, CellType fill) {
    const int lo[3] = {cx * kSubDim, cy * kSubDim, (kFloorZ + 1) * kSubDim};
    fill_box(w, lo, {kTankSide, kTankSide, kTankTall}, material_row("glass"));
    fill_box(w, {lo[0] + 1, lo[1] + 1, lo[2] + 1}, {kTankSide - 2, kTankSide - 2, kTankTall - 2},
             kCellAir);
    fill_box(w, {lo[0] + 1, lo[1] + 1, lo[2] + 1}, {kTankSide - 2, kTankSide - 2, kTankTall - 2},
             fill);
}

}

void poligon_declare_rules(World& world, int, std::uint32_t) {
    world.subfields().get_or_create<CellType>(kSubMaterialName);
    world.gravity().global = vec3{0.0f, 0.0f, -9.81f};
    world.gravity().regime = kPoligonGravity;
}

void poligon_apply_rules(World& world, int, std::uint32_t) {
    glass_tank(world, bay_x(0) + 1, 66, material_row("acid"));
    glass_tank(world, bay_x(1) + 1, 66, material_row("toxic_gas"));
    glass_tank(world, bay_x(2) + 1, 66, material_row("samosbor_fog"));
    glass_tank(world, bay_x(3) + 1, 66, material_row("methane"));

    const CellType neon = material_row("neon_tube");
    const int ground = (kFloorZ + 1) * kSubDim;
    fill_box(world, {(bay_x(0) + 2) * kSubDim, 56 * kSubDim, ground}, {8, 8, 8}, neon);
    fill_box(world, {(bay_x(1) + 1) * kSubDim, 56 * kSubDim, ground}, {12, 12, 2},
             material_row("rubble_neon_tube"));
    fill_box(world, {(bay_x(2) + 1) * kSubDim, 56 * kSubDim, ground}, {2, 2, 2}, neon);
    fill_box(world, {(bay_x(2) + 2) * kSubDim, 56 * kSubDim, ground}, {4, 4, 2}, neon);
    fill_box(world, {(bay_x(2) + 3) * kSubDim, 56 * kSubDim, ground}, {4, 4, 4}, neon);
    fill_box(world, {bay_x(3) * kSubDim, (kHallY0 + 1) * kSubDim, ground + 8},
             {(kBayStep - 1) * kSubDim, 1, 1}, neon);

    const CellType solid = material_row("concrete");
    const int grateZ = kAirZ + kAirTall - 4;
    for (int ay = kSouthY * kSubDim; ay < (kLaneY0 - 1) * kSubDim; ay += 2)
        fill_box(world, {light_bay_x(1) * kSubDim, ay, grateZ}, {(kBayStep - 1) * kSubDim, 1, 1},
                 solid);
    fill_box(world, {(light_bay_x(2) + 2) * kSubDim + 4, (kSouthY + kMidY) * kSubDim, kAirZ},
             {1, kSubDim, kAirTall}, kCellAir);
    bay_sheet(world, 0, kNorthY + kMidY, solid);
    const int hood[3] = {(light_bay_x(1) + 2) * kSubDim + 2, (kNorthY + kMidY) * kSubDim - 2,
                         kAirZ + kAirTall - 5};
    fill_box(world, hood, {5, 5, 5}, solid);
    fill_box(world, {hood[0] + 1, hood[1] + 1, hood[2] + 1}, {3, 3, 4}, kCellAir);
    bay_sheet(world, 3, kNorthY + kMidY, material_row("glass"));
}

void generate_poligon_floor(World& world, int, std::uint32_t) {
    MacroGrid& g = world.grid();
    SubField<CellType>& sm = world.subfields().get_or_create<CellType>(kSubMaterialName);
    sm.clear();
    const CellType wall = material_row("plaster");
    for (int z = 0; z < kMacroDim; ++z)
        for (int y = 0; y < kMacroDim; ++y)
            for (int x = 0; x < kMacroDim; ++x)
                put_cell(g, sm, x, y, z,
                         z == kFloorZ || z == kCeilZ ? material_row("concrete") : kCellAir);
    for (int z = kFloorZ + 1; z < kCeilZ; ++z)
        for (int y = kHallY0; y <= kHallY1; ++y)
            for (int x = kHallX0; x <= kHallX1; ++x) {
                const bool lane = y >= kLaneY0 && y <= kLaneY1;
                const bool gate = lane && z == kFloorZ + 1 && y > kLaneY0 && y < kLaneY1;
                const bool edge = x == kHallX0 || x == kHallX1;
                const bool back = y == kHallY0 || y == kHallY1;
                const bool rib = !lane && (x - kHallX0) % kBayStep == 0;
                if ((edge && !gate) || back || rib) put_cell(g, sm, x, y, z, wall);
            }
    for (int z = kFloorZ + 1; z < kCeilZ; ++z)
        for (int y = kLaneY0; y <= kWayY1; ++y)
            for (int x = kWayX0; x <= kWayX1; ++x)
                if (!on_way(x, y)) put_cell(g, sm, x, y, z, wall);
    for (int z = kFloorZ + 1; z < kCeilZ; ++z)
        for (int y = kHallY0; y <= kHallY1; ++y)
            for (int x = kLightX0; x < kHallX0; ++x) {
                const bool lane = y >= kLaneY0 && y <= kLaneY1;
                const int col = (x - kLightX0) % kBayStep;
                const int bay = (x - kLightX0) / kBayStep;
                const bool south = y < kLaneY0;
                const bool front = y == kLaneY0 - 1 || y == kLaneY1 + 1;
                const bool door = z == kFloorZ + 1 && col == (south ? 1 : kBayStep - 1);
                const bool mid = y == (south ? kSouthY : kNorthY) + kMidY;
                const bool gap = z == kFloorZ + 1 && col == 3;
                const bool part = south && mid && (bay == 2 || (bay == 3 && !gap));
                const bool post = mid && col == 4 && (south ? bay == 0 : bay == 2);
                const bool shell = x == kLightX0 || y == kHallY0 || y == kHallY1 ||
                                   (!lane && col == 0) || (front && !door);
                if (shell || part || post) put_cell(g, sm, x, y, z, wall);
            }
}

std::uint32_t poligon_doorways(int, std::uint32_t, std::vector<Doorway>&) { return 0; }

std::uint32_t poligon_rooms(int, std::uint32_t, FloorRooms&) { return 0; }

std::uint32_t poligon_place(const FloorPlaceCtx& ctx) {
    std::uint32_t n = 0;
    const auto hang = [&](int cx, int cy, LightId light) {
        SubVoxelAnchor a;
        a.cx = cx;
        a.cy = cy;
        a.cz = kCeilZ;
        a.subX = 4;
        a.face = anchor_face_pack(2, -1);
        a.seat.dz = -20;
        const Entity e = put_prop(ctx.reg, ctx.layer, PropId::BareBulb, a);
        if (e == entt::null) return;
        attach_prop_light(ctx.reg, e, light);
        ++n;
    };
    const int mid = kLaneY0 + 2;
    hang(kHallX0 + 1, mid, light_row("duty_lantern"));
    hang(kHallX1 - 1, mid, light_row("duty_lantern"));
    hang(kWayX0 + 1, mid, light_row("bare_bulb"));
    for (int y = kLaneY1 + 1; y <= kWayY1 + 1; y += 4) hang(kLiftX, y, light_row("bare_bulb"));
    const LightId bulb = light_row("bare_bulb");
    hang(light_bay_x(0) + 1, kSouthY + 1, bulb);
    hang(light_bay_x(1) + 2, kSouthY + kMidY, bulb);
    hang(light_bay_x(2) + 2, kSouthY, bulb);
    hang(light_bay_x(3) + 2, kSouthY, bulb);
    hang(light_bay_x(0) + 2, kNorthY + kMidY + 1, bulb);
    hang(light_bay_x(1) + 2, kNorthY + kMidY, bulb);
    hang(light_bay_x(2), kNorthY, light_row("lift_beacon_cyan"));
    hang(light_bay_x(2) + 4, kNorthY + 4, bulb);
    hang(light_bay_x(3) + 2, kNorthY + kMidY + 1, bulb);
    return n;
}

std::uint32_t poligon_points(const World&, int, std::uint32_t, SpawnPoints& out) {
    return spawn_point(out, place_of(kHallX0 + 2, kLaneY0 + 2, kFloorZ + 1, 4, 4, 0),
                       SpawnWho::Resident)
               ? 1u
               : 0u;
}

}
