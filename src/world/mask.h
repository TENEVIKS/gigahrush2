#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/math.h"
#include "world/macro_grid.h"
#include "world/types.h"

namespace giga {

// «Эти субвоксели мои» — форма маски в клетке. Полная клетка = full-маска.
struct MaskCell {
    // macro_index клетки
    std::uint32_t ci = 0;
    // какие атомы клетки принадлежат группе
    SubMask allow;
};

inline constexpr std::uint32_t kNoPortal = 0xFFFFFFFFu;

struct MaskGroup {
    // ЧЕМ (двери); 0 у чистого щита
    CellType mat = 0;
    // Представитель объёма для прицела и дистанций — ВЫВЕДЕН при
    // объявлении (wrap-осознанное среднее центров клеток), не назначен.
    vec3 centre{0.0f, 0.0f, 0.0f};
    std::vector<MaskCell> cells;
    std::uint32_t atoms = 0;
    // Убранные кубики, маска на клетку в порядке cells; память у хозяина списка: копия группы смотрит в подлинник
    std::span<SubMask> pocket;
    // Запись-хозяин группы и следующая запись той же группы в списке этажа
    std::uint32_t head = kNoPortal;
    std::uint32_t next = kNoPortal;
    // стоит в мире, пока группа выключена; включённая — наоборот
    bool shown = false;
};

// Маска этажа — бит на клетку: в помеченной клетке твёрдое не меняет никто. Что метить, решает модуль
struct FloorMasks {
    void clear_all() { cells_.assign(kMacroCells / 64, 0ull); }

    void put(std::size_t ci) { cells_[ci >> 6] |= 1ull << (ci & 63u); }

    bool shielded_cell(std::size_t ci) const {
        return ((cells_[ci >> 6] >> (ci & 63u)) & 1u) != 0u;
    }

    bool shielded_at(const vec3& p) const {
        return shielded_cell(macro_index(cell_of_metres(p.x), cell_of_metres(p.y), cell_of_metres(p.z)));
    }

    const std::vector<std::uint64_t>& cells() const { return cells_; }

private:
    std::vector<std::uint64_t> cells_ = std::vector<std::uint64_t>(kMacroCells / 64, 0ull);
};

}
