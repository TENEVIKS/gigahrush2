#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "game/object_ref.h"
#include "render/grid_ui.h"

namespace giga {

// key — ImGuiKey: заголовок страницы не тянет ImGui к тем, кто её наполняет
struct PageAct {
    const char* label = "";
    int key = 0;
    game::Deed deed{};
};

void page_acts(const PageAct* acts, std::size_t n, std::vector<game::Deed>& out);

struct PageRow {
    const char* label = "";
    const char* value = "";
    const char* command = nullptr;
    game::Deed deed{};
    GridTone tone = GridTone::Plain;
    // Выбор: at из of, of == 0 — строка не выбор; ring — список по кругу, иначе упор в край
    int at = 0;
    int of = 0;
    bool ring = false;
    bool off = false;
    // ImGuiKey: строку нажимает и эта клавиша, не только Enter под курсором
    int key = 0;
};

struct PageState {
    int row = 0;
    // Кадр без клавиш страницы: клавишу только что забрал другой — она стала новой привязкой
    bool hold = false;
};

// row < 0 — ничего не нажато; у выбора at — новый номер
struct PageHit {
    int row = -1;
    int at = 0;
};

PageHit page_draw(const PageRow* rows, int n, float width, PageState& st);

// backdrop — фон страницы числом: 0 — мир виден целиком, 255 — глухой
struct PageFrame {
    const char* id = "";
    const char* title = "";
    std::uint8_t backdrop = 0;
};

void page_begin(const PageFrame& f);
void page_end();

}
