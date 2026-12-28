#pragma once

#include <cstdint>
#include <vector>

#include "game/equip.h"
#include "game/inventory.h"
#include "game/object_ref.h"
#include "render/grid_ui.h"

namespace giga {

// Сторона окна — чья-то сумка; пустой адрес — своя. Сторона с надетым показывает слева столбец гнёзд тела
struct BagSide {
    const char* title = "";
    const game::Inventory* inv = nullptr;
    game::ObjectRef ref{};
    const game::Equipped* worn = nullptr;
    std::uint32_t capacityG = 0;
};

inline constexpr int kBagSides = 2;

struct InvUiState {
    GridState grid[kBagSides];
    GridState worn[kBagSides];
    // Номер сетки под курсором: у стороны их две, гнёзда и сумка
    int focus = 0;
};

// Первая сторона — своя. Окно мир не меняет: всё, что нажато, ложится деянием в out
void inventory_ui_draw(InvUiState& st, const BagSide* sides, int count,
                       std::vector<game::Deed>& out);

}
