#include "render/inventory_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>

#include <imgui.h>

#include "game/item_charge.h"
#include "game/item_table.h"
#include "game/serve.h"
#include "render/crt_style.h"
#include "render/page_ui.h"

namespace giga {

namespace {

bool filled(const game::ItemSlot& s) { return game::item_valid(s.item) && s.count > 0u; }

bool own(const BagSide& side) { return side.ref.kind == game::ObjectKind::None; }

GridCell bag_cell(const void* array, int i) {
    const BagSide& side = *static_cast<const BagSide*>(array);
    const game::ItemSlot& s = side.inv->slots[i];
    if (!filled(s)) return {};
    const bool worn =
        side.worn != nullptr && game::equip_holds(*side.worn, static_cast<std::size_t>(i));
    return {game::item_name(s.item), s.count, worn ? GridTone::Mark : GridTone::Plain};
}

constexpr const char* kOrders[] = {"по весу", "по цене", "по роду"};

std::int64_t bag_weight(const void* array, int order, int i) {
    const game::ItemSlot& s = static_cast<const BagSide*>(array)->inv->slots[i];
    if (!filled(s)) return std::numeric_limits<std::int64_t>::min();
    const game::ItemDef& d = game::item_def(s.item);
    if (order == 0) return static_cast<std::int64_t>(d.massG) * s.count;
    if (order == 1) return static_cast<std::int64_t>(d.value) * s.count;
    return -static_cast<std::int64_t>(d.category);
}

// Ячейка источника едет в slot со сдвигом на единицу, amount 0 — вся стопка
game::Deed carry(const BagSide& from, int cell, const game::ObjectRef& to, std::uint32_t amount) {
    game::Deed d;
    d.object = own(from) ? to : from.ref;
    d.verb = own(from) ? game::kVerbGive : game::kVerbTake;
    d.amount = amount;
    d.slot = static_cast<std::uint8_t>(cell + 1);
    return d;
}

// Гнездо — строка сегмента формы; cell — ячейка сумки, что в него ложится, без неё гнездо освобождается
game::Deed wear(int row, int cell) {
    game::Deed d;
    if (cell >= 0) d.object = game::bag_ref(static_cast<std::uint32_t>(cell));
    d.verb = game::kVerbWear;
    d.slot = static_cast<std::uint8_t>(game::slot_of_row(static_cast<std::size_t>(row)));
    return d;
}

int worn_cell(const BagSide& side, int row) {
    return game::equipped_index(*side.inv, *side.worn,
                                game::slot_of_row(static_cast<std::size_t>(row)));
}

GridCell slot_cell(const void* array, int row) {
    const BagSide& side = *static_cast<const BagSide*>(array);
    GridCell c;
    c.head = game::slot_seg(game::slot_of_row(static_cast<std::size_t>(row))).name;
    if (const int cell = worn_cell(side, row); cell >= 0) {
        c.text = game::item_name(side.inv->slots[cell].item);
        c.count = side.inv->slots[cell].count;
        c.tone = GridTone::Mark;
    }
    return c;
}

// Столбец гнёзд вдвое шире клетки сумки: в ячейке две строки — имя сегмента и имя вещи
constexpr int kWornWide = 2;

struct Pane {
    int side = 0;
    bool worn = false;
};

GridState& pane_state(InvUiState& st, const Pane& p) {
    return p.worn ? st.worn[p.side] : st.grid[p.side];
}

void dropped(const GridHit& hit, const Pane& from, const Pane& onto, const BagSide* sides,
             std::vector<game::Deed>& out) {
    const BagSide& src = sides[from.side];
    const int cell = from.worn ? worn_cell(src, hit.cell) : hit.cell;
    if (cell < 0) return;
    // Из чужой сумки вещь сперва ложится в свою: ячейку выбирает ядро, надеть её тем же деянием нельзя
    if (from.side != onto.side) {
        out.push_back(carry(src, cell, sides[onto.side].ref, 0u));
        return;
    }
    if (!own(src)) return;
    if (onto.worn) {
        if (!from.worn || hit.cell != hit.to) out.push_back(wear(hit.to, cell));
    } else if (from.worn) {
        out.push_back(wear(hit.cell, -1));
    } else if (hit.cell != hit.to) {
        out.push_back(carry(src, cell, game::bag_ref(static_cast<std::uint32_t>(hit.to)), 0u));
    }
}

// Вещь надевается в гнёзда своей роли; первым двум — клавиши E и Q
void own_acts(const BagSide& bag, int cell, char (*label)[64], std::vector<PageAct>& acts) {
    const game::ItemId item = bag.inv->slots[cell].item;
    const game::FormRole role = game::item_def(item).equipRole;
    int n = 0;
    for (std::size_t r = 0; bag.worn != nullptr && r < game::kPersonSlots && n < 2; ++r) {
        const game::EquipSlot slot = game::slot_of_row(r);
        if (game::slot_role(slot) != role) continue;
        const bool on = game::equip_cell(*bag.worn, slot) == cell;
        std::snprintf(label[n], sizeof label[n], "%s: %s", on ? "Снять" : "Надеть",
                      game::slot_seg(slot).name);
        acts.push_back({label[n], n == 0 ? ImGuiKey_E : ImGuiKey_Q,
                        wear(static_cast<int>(r), on ? -1 : cell)});
        ++n;
    }
    if (const game::VerbId verb = game::serve_item_verb(item); verb < game::kVerbCount) {
        game::Deed d;
        d.object = game::bag_ref(static_cast<std::uint32_t>(cell));
        d.verb = verb;
        acts.push_back({"Применить", ImGuiKey_U, d});
    }
}

void draw_item(const game::ItemSlot& s) {
    const game::ItemDef& d = game::item_def(s.item);
    ImGui::TextColored(crt::kPhosphor, "%s", game::item_name(s.item));
    ImGui::TextColored(crt::kPhosphorDim, "%.2f кг · %d ₽ · %u шт.",
                       static_cast<double>(d.massG) / 1000.0, d.value,
                       static_cast<unsigned>(s.count));
    if (const std::uint16_t cap = game::item_charge_max(s.item); cap > 0u)
        ImGui::TextColored(crt::kPhosphorDim, "Заряд: %u/%u",
                           static_cast<unsigned>(game::charge_of(s)), static_cast<unsigned>(cap));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(game::item_desc(s.item));
    ImGui::PopTextWrapPos();
}

GridHit draw_pane(const BagSide& side, bool worn, float cellPx, bool focused, GridState& st) {
    GridHit hit;
    ImGui::BeginGroup();
    if (worn) {
        ImGui::TextColored(crt::kPhosphor, "НАДЕТО");
        hit = grid_draw({static_cast<int>(game::kPersonSlots), 1, &side, slot_cell, nullptr, 0, nullptr,
                         kWornWide},
                        cellPx, focused, st);
    } else {
        const double mass = static_cast<double>(game::inventory_mass_g(*side.inv)) / 1000.0;
        if (side.capacityG > 0u)
            ImGui::TextColored(crt::kPhosphor, "%s  %.1f / %.1f кг", side.title, mass,
                               static_cast<double>(side.capacityG) / 1000.0);
        else
            ImGui::TextColored(crt::kPhosphor, "%s  %.1f кг", side.title, mass);
        ImGui::SameLine();
        hit = grid_draw({game::kInvSlots, game::kInvCols, &side, bag_cell, kOrders,
                         static_cast<int>(std::size(kOrders)), bag_weight},
                        cellPx, focused, st);
    }
    ImGui::EndGroup();
    return hit;
}

}

void inventory_ui_draw(InvUiState& st, const BagSide* sides, int count,
                       std::vector<game::Deed>& out) {
    Pane panes[2 * kBagSides];
    int paneCount = 0;
    int cols = 0;
    for (int i = 0; i < count; ++i) {
        if (sides[i].worn != nullptr) {
            panes[paneCount++] = {i, true};
            cols += kWornWide;
        }
        panes[paneCount++] = {i, false};
        cols += game::kInvCols;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) ++st.focus;
    st.focus %= paneCount;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float line = ImGui::GetTextLineHeightWithSpacing();
    // Карточка — имя, числа, заряд и пять строк описания; место держит и пустая ячейка, иначе окно меняет высоту
    const float cardH = 3.0f * line + 5.0f * ImGui::GetTextLineHeight();
    // Всё, что в окне выше и ниже сетки: поля окна и экрана, заголовок, черта, карточка, кнопки, подсказка
    const float around = 2.0f * (style.WindowPadding.y + style.DisplaySafeAreaPadding.y) + line +
                         3.0f * style.ItemSpacing.y + 1.0f + cardH +
                         ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeight();
    const float cellPx = std::floor(std::clamp(
        std::min((vp->WorkSize.x - 64.0f) / static_cast<float>(cols),
                 (vp->WorkSize.y - around) / static_cast<float>(game::kInvRows)),
        32.0f, 72.0f));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                   vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::Begin("##bag", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNavInputs);
    int clicked = st.focus;
    for (int p = 0; p < paneCount; ++p) {
        if (p > 0) ImGui::SameLine();
        const GridHit hit = draw_pane(sides[panes[p].side], panes[p].worn, cellPx, p == st.focus,
                                      pane_state(st, panes[p]));
        for (int k = 0; k < paneCount; ++k)
            if (hit.from == &pane_state(st, panes[k])) dropped(hit, panes[k], panes[p], sides, out);
        if (hit.clicked) clicked = p;
    }
    st.focus = clicked;

    ImGui::Separator();
    const Pane& at = panes[st.focus];
    const BagSide& side = sides[at.side];
    const int row = pane_state(st, at).sel;
    const int cell = at.worn ? worn_cell(side, row) : row;
    const std::uint32_t lot = io.KeyShift ? 0u : 1u;
    std::vector<PageAct> acts;
    char label[2][64];
    ImGui::BeginChild("##card", ImVec2(static_cast<float>(cols) * cellPx, cardH), 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNavInputs);
    const bool has = cell >= 0 && filled(side.inv->slots[cell]);
    if (has) draw_item(side.inv->slots[cell]);
    ImGui::EndChild();
    if (has) {
        if (own(side)) {
            if (at.worn)
                acts.push_back({"Снять", ImGuiKey_E, wear(row, -1)});
            else
                own_acts(side, cell, label, acts);
            acts.push_back({"Выбросить", ImGuiKey_G, carry(side, cell, {}, lot)});
        }
        for (int i = 0; i < count; ++i)
            if (i != at.side)
                acts.push_back({own(side) ? "Отдать" : "Взять", ImGuiKey_Enter,
                                carry(side, cell, sides[i].ref, lot)});
    }
    for (int i = 0; i < count; ++i)
        if (!own(sides[i])) {
            game::Deed all;
            all.object = sides[i].ref;
            all.verb = game::kVerbTake;
            acts.push_back({"Взять всё", ImGuiKey_T, all});
        }
    page_acts(acts.data(), acts.size(), out);
    if (acts.empty()) ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
    ImGui::TextColored(crt::kPhosphorDim, "Стрелки или мышь · Tab — сетка · Shift — вся стопка");
    ImGui::End();
}

}
