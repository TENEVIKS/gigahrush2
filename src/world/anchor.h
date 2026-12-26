#pragma once
#include <cstdint>

#include "world/destruct.h"
#include "world/macro_grid.h"
#include "world/material_props.h"
#include "world/types.h"

namespace giga {

inline constexpr std::uint8_t anchor_face_pack(int axis, int dir) {
    return static_cast<std::uint8_t>(axis * 2 + (dir < 0 ? 1 : 0));
}
inline constexpr int anchor_face_axis(std::uint8_t face) { return face / 2; }
inline constexpr int anchor_face_dir(std::uint8_t face) {
    return (face & 1u) ? -1 : 1;
}

// 1/16 кубика: центр кубика кратен 1/8 м, поэтому центр + k/64 м во float точен до края тора
inline constexpr float kSeatStepM = kVoxelSize / 16.0f;
// 6 граней, куда смотрит верх вещи, × 4 оставшиеся, куда смотрит её спина
inline constexpr std::uint8_t kTurnCount = 24;

struct AnchorSeat {
    std::int8_t dx = 0, dy = 0, dz = 0;
    std::uint8_t turn = 0;
};

struct SubVoxelAnchor {
    // опорная макро-клетка (128³)
    int cx = 0, cy = 0, cz = 0;
    std::uint8_t subX = 0, subY = 0, subZ = 0;
    // anchor_face_pack(axis, dir) = axis*2 + (dir<0): 0=X+ 1=X- 2=Y+ 3=Y- 4=Z+ 5=Z-
    std::uint8_t face = 0;
    AnchorSeat seat{};
};

inline vec3 anchor_cube_centre(const SubVoxelAnchor& a) {
    return vec3{(static_cast<float>(a.cx * kSubDim + a.subX) + 0.5f) * kVoxelSize,
                (static_cast<float>(a.cy * kSubDim + a.subY) + 0.5f) * kVoxelSize,
                (static_cast<float>(a.cz * kSubDim + a.subZ) + 0.5f) * kVoxelSize};
}

inline vec3 anchor_seat_pos(const SubVoxelAnchor& a) {
    return anchor_cube_centre(a) + vec3{static_cast<float>(a.seat.dx) * kSeatStepM,
                                        static_cast<float>(a.seat.dy) * kSeatStepM,
                                        static_cast<float>(a.seat.dz) * kSeatStepM};
}

inline constexpr std::uint8_t turn_of(std::uint8_t upFace, std::uint8_t backFace) {
    std::uint8_t k = 0;
    for (std::uint8_t f = 0; f < 6; ++f) {
        if (anchor_face_axis(f) == anchor_face_axis(upFace)) continue;
        if (f == backFace) return static_cast<std::uint8_t>(upFace * 4 + k);
        ++k;
    }
    return kTurnCount;
}

inline quat turn_quat(std::uint8_t turn) {
    const std::uint8_t upFace = turn / 4;
    std::uint8_t backFace = 0;
    for (std::uint8_t f = 0, k = 0; f < 6; ++f) {
        if (anchor_face_axis(f) == anchor_face_axis(upFace)) continue;
        if (k++ == turn % 4) backFace = f;
    }
    vec3 up{};
    vec_axis(up, anchor_face_axis(upFace)) = static_cast<float>(anchor_face_dir(upFace));
    vec3 back{};
    vec_axis(back, anchor_face_axis(backFace)) = static_cast<float>(anchor_face_dir(backFace));
    return quat_from_basis(cross(back, up), back, up);
}

struct AnchorUV {
    int u, v;
};
inline constexpr AnchorUV anchor_face_uv(std::uint8_t face, int sx, int sy,
                                         int sz) {
    const int axis = anchor_face_axis(face);
    return axis == 0 ? AnchorUV{sy, sz}
                     : (axis == 1 ? AnchorUV{sx, sz} : AnchorUV{sx, sy});
}

inline bool anchor_alive(const World& w, int x, int y, int z,
                         std::uint8_t face, int u = kSubDim / 2 - 1,
                         int v = kSubDim / 2 - 1) {
    const std::size_t ci =
        macro_index(wrap_macro(x), wrap_macro(y), wrap_macro(z));
    const SubField<CellType>* f =
        w.subfields().find<CellType>(kSubMaterialName);
    const CellType* pg = (f && f->paged(ci)) ? f->page(ci) : nullptr;
    const int axis = anchor_face_axis(face);
    const int dir = anchor_face_dir(face);
    if (!pg) {
        if (!material_bears_load(w.grid().types()[ci])) return false;
        return w.grid().masks()[ci].face_layer_window(axis, dir, u, v) >= 0;
    }
    const SubMask& m = w.grid().masks()[ci];
    const int u0 = u < 0 ? 0 : (u > kSubDim - 2 ? kSubDim - 2 : u);
    const int v0 = v < 0 ? 0 : (v > kSubDim - 2 ? kSubDim - 2 : v);
    for (int i = 0; i < kSubDim; ++i) {
        const int s = dir > 0 ? kSubDim - 1 - i : i;
        for (int a = u0; a <= u0 + 1; ++a)
            for (int b = v0; b <= v0 + 1; ++b) {
                const int bit = axis == 0   ? sub_bit(s, a, b)
                                : axis == 1 ? sub_bit(a, s, b)
                                            : sub_bit(a, b, s);
                if (m.test(bit) && material_bears_load(pg[bit])) return true;
            }
    }
    return false;
}

inline bool anchor_alive(const World& w, const SubVoxelAnchor& a) {
    const AnchorUV uv = anchor_face_uv(a.face, a.subX, a.subY, a.subZ);
    return anchor_alive(w, a.cx, a.cy, a.cz, a.face, uv.u, uv.v);
}

inline SubVoxelAnchor anchor_centre(int cx, int cy, int cz,
                                    std::uint8_t face) {
    SubVoxelAnchor a;
    a.cx = cx;
    a.cy = cy;
    a.cz = cz;
    a.subX = a.subY = a.subZ = kSubDim / 2 - 1;
    a.face = face;
    return a;
}

}

#include "core/row_law.h"

GIGA_ROW(giga::AnchorSeat);
GIGA_ROW(giga::SubVoxelAnchor);
GIGA_ROW(giga::AnchorUV);
