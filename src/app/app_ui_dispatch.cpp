#include "app/app_camera.h"
#include "app/app_ui_dispatch.h"

#include "app/app_save_bridge.h"
#include "app/app_state.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <system_error>

#include "app/app_floor_io.h"
#include "app/app_paths.h"
#include "app/console_ui.h"
#include "app/hud_ui.h"
#include "app/save_slot.h"
#include "app/settings_ui.h"
#include "app/ui_shell.h"
#include "core/text.h"
#include "core/tick.h"
#include "ecs/components.h"
#include "game/container.h"
#include "game/container_kind.h"
#include "game/core.h"
#include "game/damage.h"
#include "game/effect.h"
#include "game/equip.h"
#include "game/faction.h"
#include "game/fast_travel.h"
#include "game/floor_registry.h"
#include "game/focus.h"
#include "game/item_need.h"
#include "input/input.h"
#include "input/keybind.h"
#include "render/crt_style.h"
#include "render/gpu_timer.h"
#include "render/imgui_layer.h"
#include "render/intro_ui.h"
#include "render/inventory_ui.h"
#include "render/vk_renderer.h"

namespace giga::app {

static game::ObjectRef interactor_ref(Entity at) {
    return {game::ObjectKind::Interactor, {}, 0, static_cast<std::uint32_t>(entt::to_integral(at))};
}

void deed_on(std::vector<game::Deed>& queue, Entity at, game::VerbId verb,
             std::uint32_t amount, std::uint8_t slot) {
    game::Deed d;
    if (at != entt::null) d.object = interactor_ref(at);
    d.amount = amount;
    d.verb = verb;
    d.slot = slot;
    queue.push_back(d);
}

namespace {

void format_slot_meta(int slot, char* out, std::size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    SlotMetaInfo meta{};
    if (!slot_read_meta(slot, meta) || !meta.valid) return;
    const std::uint64_t totalMin =
        (meta.simTick * static_cast<std::uint64_t>(kSimStepMs)) / 60000ull;
    std::snprintf(out, cap, " · этаж %d · %llu ч %02llu м%s", meta.floor,
                  static_cast<unsigned long long>(totalMin / 60ull),
                  static_cast<unsigned long long>(totalMin % 60ull),
                  meta.runDead ? " · погиб" : "");
}

const char* floor_title_ru(game::FloorKind kind) {
    const auto i = static_cast<std::size_t>(kind);
    return i < game::kFloorKindCount ? game::kFloorTitleRu[i] : "";
}

const char* floor_title_for_no(int floorNo) {
    const game::FloorClaimRow* claim = game::floor_claim(floorNo);
    return claim ? floor_title_ru(claim->kind) : "";
}

const char* bind_key_name(const game::KeybindTable& binds, const char* action) {
    const game::KeyBind* kb = binds.find(action);
    const char* name =
        kb ? SDL_GetScancodeName(static_cast<SDL_Scancode>(kb->scancode)) : "";
    return (name && *name) ? name : "?";
}

void draw_playing_hud(const AppState& ctx) {
    char interactBuf[256] = {};
    HudContext hctx;
    hctx.reg = &ctx.core.floor.reg;
    hctx.pool = &ctx.core.tower.pool;
    hctx.player = ctx.core.floor.player;
    hctx.hideCrosshair = ctx.showConsole ||
                         ctx.shell.window != UiWindow::None ||
                         !ctx.shell.playing() ||
                         !camera_on_sight(ctx.camera, ctx.core.floor.reg, ctx.core.floor.player);
    hctx.tick = ctx.core.tower.passport.tick;
    if (ctx.shell.playing() && ctx.core.floor.reg.valid(ctx.core.floor.player) &&
        ctx.core.floor.layer != kInvalidLayer) {
        if (const char* what = game::focus_prompt(ctx.focus, &ctx.core.floor.reg)) {
            const game::ItemId need =
                ctx.focus.valid()
                    ? game::need_item_of(ctx.core.floor.reg, ctx.focus.entity)
                    : game::kInvalidItem;
            if (need != game::kInvalidItem && game::item_valid(need))
                std::snprintf(interactBuf, sizeof interactBuf, "[%s]  %s (нужен: %s)",
                              bind_key_name(ctx.binds, "interact"), what,
                              game::item_name(need));
            else
                std::snprintf(interactBuf, sizeof interactBuf, "[%s]  %s",
                              bind_key_name(ctx.binds, "interact"), what);
            interactBuf[utf8_fit(interactBuf)] = '\0';
            hctx.interactPrompt = interactBuf;
        }
    }
    if (ctx.deedNote[0] != '\0' &&
        ctx.core.tower.passport.tick - ctx.deedNoteAt < static_cast<std::uint64_t>(2 * kSimHz))
        hctx.deedNote = ctx.deedNote;
    hud_ui_draw(hctx);
}

void draw_inventory_modal(AppState& ctx) {
    const bool open = ctx.shell.window == UiWindow::Inventory && ctx.core.floor.reg.valid(ctx.core.floor.player);
    if (!open || !ctx.core.floor.reg.valid(ctx.lootEntity)) ctx.lootEntity = entt::null;
    const auto* who = open ? ctx.core.floor.reg.try_get<const game::NpcRef>(ctx.core.floor.player) : nullptr;
    if (who == nullptr || !ctx.core.tower.pool.valid(who->id)) return;

    BagSide sides[kBagSides];
    int count = 0;
    sides[count++] = {"СУМКА", &ctx.core.tower.pool.inventory(who->id), {},
                      ctx.core.floor.reg.try_get<const game::Equipped>(ctx.core.floor.player),
                      game::body_carry_g(ctx.core.floor.reg, ctx.core.floor.player, ctx.core.tower.passport.tick)};
    if (const auto* box = ctx.lootEntity != entt::null
                              ? ctx.core.floor.reg.try_get<const game::Container>(ctx.lootEntity)
                              : nullptr)
        sides[count++] = {
            ctx.core.floor.reg.all_of<game::Corpse>(ctx.lootEntity)
                ? "ТРУП"
                : game::container_def(static_cast<game::ContainerKind>(box->kind)).title,
            &box->inv, interactor_ref(ctx.lootEntity)};
    inventory_ui_draw(ctx.invUi, sides, count, ctx.consoleCtx.deeds);
}

void draw_elevator_modal(AppState& ctx) {
    if (ctx.shell.window != UiWindow::Elevator || !ctx.core.floor.reg.valid(ctx.core.floor.player))
        return;
    const Transform& et = ctx.core.floor.reg.get<const Transform>(ctx.core.floor.player);
    const int ecx = wrap_macro(static_cast<int>(et.pos.x / kCellSize));
    const int ecy = wrap_macro(static_cast<int>(et.pos.y / kCellSize));
    const int shaft = game::fast_hub_near(ecx, ecy);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiStyle& elevSt = ImGui::GetStyle();
    const float maxElevW = std::max(300.0f, vp->WorkSize.x - 16.0f);
    const float maxElevH = std::max(260.0f, vp->WorkSize.y - 16.0f);
    const float minRouteColW =
        ImGui::CalcTextSize("[ВЫЗОВ] Эт. 16 · Закрытый корпус").x +
        elevSt.FramePadding.x * 2.0f + elevSt.WindowPadding.x * 2.0f +
        elevSt.ScrollbarSize + 18.0f;
    const float winW = std::min(std::max(820.0f, minRouteColW * 2.15f), maxElevW);
    const float winH = std::min(580.0f, maxElevH);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
               vp->WorkPos.y + vp->WorkSize.y * 0.5f),
        ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(winW, winH), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(std::min(320.0f, maxElevW), std::min(260.0f, maxElevH)),
        ImVec2(maxElevW, maxElevH));

    static int s_previewFloor = game::kStartFloorNumber;
    static int s_lastOpenedFloor = -9999;
    if (s_lastOpenedFloor != ctx.core.floor.number) {
        s_lastOpenedFloor = ctx.core.floor.number;
        s_previewFloor = ctx.core.floor.number;
    }

    bool elevOpen = true;
    if (ImGui::Begin("ЭВМ-86 · ЛИФТ И ВЫБОР ЭТАЖА###elev_win", &elevOpen,
                     ImGuiWindowFlags_NoCollapse)) {
        if (shaft < 0) {
            ImGui::TextColored(crt::kDanger, "[ВНЕ КАБИНЫ ЛИФТА]");
            ImGui::TextWrapped(
                "Встаньте внутрь кабины лифта — на каждом этаже работают "
                "четыре шахты вертикальной связи.");
        } else {
            if (ImFont* hf = gpu::imgui_font_heading()) ImGui::PushFont(hf);
            ImGui::TextColored(crt::kPhosphor, "ЛИФТ %d  |  ЭТАЖ %d: %s",
                               shaft, ctx.core.floor.number,
                               floor_title_for_no(ctx.core.floor.number));
            if (gpu::imgui_font_heading()) ImGui::PopFont();

            const int cabin = game::fast_hub_at(ecx, ecy);
            if (cabin < 0)
                ImGui::TextColored(
                    crt::kAmber,
                    "[ПРОЁМ ЗАНЯТ] войдите в кабину — двери не закроются");
            ImGui::Separator();

            std::array<int, game::kFloorClaimCount> sortedFloors{};
            std::size_t listedCount = 0u;
            for (std::size_t i = 0; i < game::kFloorClaimCount; ++i) {
                const int fno = game::kFloorClaims[i].number;
                if (ctx.core.tower.registry.module_at(fno) != game::kInvalidModule)
                    sortedFloors[listedCount++] = fno;
            }
            std::sort(sortedFloors.begin(),
                      sortedFloors.begin() + static_cast<std::ptrdiff_t>(listedCount),
                      std::greater<int>());

            const int dstDown =
                game::next_labelled_floor(ctx.core.tower.registry, ctx.core.floor.number, -1);
            const int dstUp =
                game::next_labelled_floor(ctx.core.tower.registry, ctx.core.floor.number, +1);

            const auto ride = [&](int floor) {
                if (cabin < 0 || floor == ctx.core.floor.number) return;
                if (floor != dstDown && floor != dstUp &&
                    game::fast_travel_gate(ctx.core.tower.fastTravel, ctx.core.tower.registry, ctx.core.floor.number,
                                           floor, ecx, ecy, nullptr) !=
                        game::FastTravelGate::Ok)
                    return;
                if (!start_lift_ride(ctx, floor, cabin)) return;
                ctx.shell.close_window();
            };

            bool keyNavMoved = false;
            if (!ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
                listedCount > 0u) {
                std::size_t curIdx = 0u;
                bool foundIdx = false;
                for (std::size_t i = 0; i < listedCount; ++i) {
                    if (sortedFloors[i] == s_previewFloor) {
                        curIdx = i;
                        foundIdx = true;
                        break;
                    }
                }
                if (!foundIdx) s_previewFloor = sortedFloors[0];
                if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) ||
                    ImGui::IsKeyPressed(ImGuiKey_W, true) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, true)) {
                    curIdx = static_cast<std::size_t>(grid_step(
                        static_cast<int>(curIdx), 0, -1, 1, static_cast<int>(listedCount)));
                    s_previewFloor = sortedFloors[curIdx];
                    keyNavMoved = true;
                } else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) ||
                           ImGui::IsKeyPressed(ImGuiKey_S, true) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, true)) {
                    curIdx = static_cast<std::size_t>(grid_step(
                        static_cast<int>(curIdx), 0, 1, 1, static_cast<int>(listedCount)));
                    s_previewFloor = sortedFloors[curIdx];
                    keyNavMoved = true;
                } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)) {
                    ride(s_previewFloor);
                }
            }

            if (ImGui::BeginChild("##elev_routes", ImVec2(0.0f, 0.0f), true)) {
                char downLabel[192];
                if (dstDown != ctx.core.floor.number)
                    std::snprintf(downLabel, sizeof downLabel,
                                  "▼ ВНИЗ · этаж %d (%s)##dn", dstDown,
                                  floor_title_for_no(dstDown));
                else
                    std::snprintf(downLabel, sizeof downLabel,
                                  "▼ ВНИЗ (конечная)##dn");
                downLabel[utf8_fit(downLabel)] = '\0';
                char upLabel[192];
                if (dstUp != ctx.core.floor.number)
                    std::snprintf(upLabel, sizeof upLabel,
                                  "▲ ВВЕРХ · этаж %d (%s)##up", dstUp,
                                  floor_title_for_no(dstUp));
                else
                    std::snprintf(upLabel, sizeof upLabel,
                                  "▲ ВВЕРХ (конечная)##up");
                upLabel[utf8_fit(upLabel)] = '\0';

                ImGui::BeginDisabled(cabin < 0 || dstDown == ctx.core.floor.number);
                if (ImGui::Button(downLabel, ImVec2(-FLT_MIN, 0))) ride(dstDown);
                if (dstDown != ctx.core.floor.number && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    s_previewFloor = dstDown;
                ImGui::EndDisabled();

                ImGui::BeginDisabled(cabin < 0 || dstUp == ctx.core.floor.number);
                if (ImGui::Button(upLabel, ImVec2(-FLT_MIN, 0))) ride(dstUp);
                if (dstUp != ctx.core.floor.number && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    s_previewFloor = dstUp;
                ImGui::EndDisabled();

                ImGui::Separator();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(crt::kAmber, "ЭТАЖИ СТОЯКА (W/S — выбор, Enter — ехать)");
                ImGui::PopTextWrapPos();

                for (std::size_t i = 0; i < listedCount; ++i) {
                    const int f = sortedFloors[i];
                    const bool isHere = (f == ctx.core.floor.number);
                    const bool isAdj = (f == dstDown || f == dstUp);
                    const bool unlocked = isHere || ctx.core.tower.fastTravel.unlocked(f);
                    const bool isSelected = (f == s_previewFloor);
                    const char* badge = isHere     ? "[ЗДЕСЬ]"
                                      : unlocked   ? "[ВЫЗОВ]"
                                      : isAdj      ? "[СОСЕД]"
                                                   : "[ЗАКРЫТ]";
                    char row[224];
                    std::snprintf(row, sizeof row, "%s%s%s Эт. %d · %s##ft%d",
                                  isSelected ? "> " : "  ",
                                  f == game::kStartFloorNumber ? "[СТАРТ] " : "",
                                  badge,
                                  f, floor_title_for_no(f), f);
                    row[utf8_fit(row)] = '\0';
                    const bool canJump = !isHere && (unlocked || isAdj) && cabin >= 0;
                    ImGui::PushStyleColor(
                        ImGuiCol_Text,
                        isHere     ? crt::kAmber
                        : unlocked ? crt::kPhosphor
                        : isAdj    ? crt::kAmber
                                   : crt::kMuted);
                    if (isSelected)
                        ImGui::PushStyleColor(ImGuiCol_Button, crt::kFrameActive);
                    ImGui::BeginDisabled(!canJump);
                    if (ImGui::Button(row, ImVec2(-FLT_MIN, 0))) ride(f);
                    if (isSelected && keyNavMoved)
                        ImGui::SetScrollHereY(0.5f);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        s_previewFloor = f;
                    ImGui::EndDisabled();
                    if (isSelected) ImGui::PopStyleColor();
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
    if (!elevOpen) ctx.shell.close_window();
}

bool slot_playable(int slot) {
    if (!slot_occupied(slot)) return false;
    SlotMetaInfo sm{};
    return !(slot_read_meta(slot, sm) && sm.valid && sm.runDead);
}

// backdrop — число фона страницы: 0 — мир виден целиком, 255 — глухой
struct ShellPage {
    const char* id;
    const char* title;
    std::uint8_t backdrop;
    float width;
};

constexpr ShellPage kMenuPage{"##mainmenu", "ГИГАХРУЩ 2", 255, 320.0f};
constexpr ShellPage kPausePage{"##pausemenu", "", 96, 320.0f};
constexpr ShellPage kDeathPage{"##death", "", 160, 560.0f};

// deque: строки страницы держат указатели на тексты кадра, вектор при росте их бы сдвинул
struct PageBook {
    std::vector<PageRow> rows;
    std::deque<std::string> text;

    const char* keep(const char* s) {
        text.emplace_back(s);
        return text.back().c_str();
    }
    const char* cmd(const char* word, int n) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%s %d", word, n);
        return keep(buf);
    }
    PageRow& act(const char* label, const char* command, bool off = false) {
        PageRow r;
        r.label = label;
        r.command = command;
        r.off = off;
        rows.push_back(r);
        return rows.back();
    }
    void show(const char* label, const char* value, GridTone tone = GridTone::Plain) {
        PageRow r;
        r.label = label;
        r.value = value;
        r.tone = tone;
        rows.push_back(r);
    }
};

const char* slot_label(PageBook& b, const char* word, int slot, bool withMeta = true) {
    char meta[96] = {};
    if (withMeta) format_slot_meta(slot, meta, sizeof meta);
    char label[160];
    std::snprintf(label, sizeof label, "%s %d%s", word, slot, meta);
    return b.keep(label);
}

void menu_root_rows(const AppState& ctx, PageBook& b) {
    int continueSlot = slot_playable(ctx.floorIo.saveSlot) ? ctx.floorIo.saveSlot : 0;
    bool anySave = false;
    for (int s = 1; s <= kMaxSaveSlots; ++s) {
        if (!slot_occupied(s)) continue;
        anySave = true;
        if (continueSlot == 0 && slot_playable(s)) continueSlot = s;
    }
    if (continueSlot > 0) b.act("Продолжить", b.cmd("load", continueSlot));
    b.act("Новая игра", "page new");
    b.act("Загрузить", "page load", !anySave);
    b.act("Настройки", "page settings");
    b.act("Выход", "quit");
}

void menu_load_rows(const AppState& ctx, PageBook& b) {
    const int confirm = ctx.shell.menuConfirm;
    if (confirm > 0) {
        b.act("Отмена", "confirm 0");
        b.act(slot_label(b, "Удалить слот", confirm), b.cmd("delslot", confirm)).tone =
            GridTone::Mark;
        return;
    }
    for (int s = 1; s <= kMaxSaveSlots; ++s) {
        if (!slot_occupied(s)) continue;
        b.act(slot_label(b, "Слот", s), b.cmd("load", s), !slot_playable(s));
        b.act(slot_label(b, "Удалить слот", s, false), b.cmd("confirm", s)).tone = GridTone::Dim;
    }
    if (ctx.saveLine[0]) b.show(ctx.saveLine, "", GridTone::Mark);
    b.act("Назад", "page root");
}

void menu_new_rows(const AppState& ctx, PageBook& b) {
    const int confirm = ctx.shell.menuConfirm;
    if (confirm > 0) {
        b.act("Отмена", "confirm 0");
        b.act(slot_label(b, "Перезаписать слот", confirm), b.cmd("newgame", confirm)).tone =
            GridTone::Mark;
        return;
    }
    const int mode = std::clamp(ui_runtime_config().deathMode, 0,
                                static_cast<int>(game::kDeathModeCount) - 1);
    PageRow& after = b.act("После смерти", "turn death_mode");
    after.value = death_mode_label_ru(static_cast<game::DeathMode>(mode));
    after.at = mode;
    after.of = static_cast<int>(game::kDeathModeCount);
    after.ring = true;
    for (int s = 1; s <= kMaxSaveSlots; ++s)
        b.act(slot_label(b, "Слот", s), b.cmd(slot_occupied(s) ? "confirm" : "newgame", s));
    b.act("Назад", "page root");
}

void pause_rows(const AppState& ctx, PageBook& b) {
    if (ctx.shell.menuConfirm != 0) {
        b.act("Отмена", "confirm 0");
        b.act("Загрузить без сохранения", "load").tone = GridTone::Mark;
        return;
    }
    b.act("Продолжить", "menu");
    b.act("Сохранить", "save");
    b.act("Загрузить", "confirm 1",
          game::death_mode(ctx.core.tower.passport.ledger) == game::DeathMode::IronMan ||
              !slot_occupied(ctx.floorIo.saveSlot));
    b.act("Настройки", "page settings");
    b.act("В главное меню", "mainmenu");
    b.act("Выход", "quit");
    if (ctx.saveLine[0]) b.show(ctx.saveLine, "", GridTone::Mark);
}

void death_rows(AppState& ctx, PageBook& b) {
    DeathSummary& d = ctx.shell.death;
    d.hasSavedRun = d.mode == game::DeathMode::Reload && !d.runDead &&
                    slot_playable(ctx.floorIo.saveSlot);
    const bool reincarnateReady =
        d.mode == game::DeathMode::Reincarnate && d.canReincarnate && !d.runDead;
    const bool lockedDead = d.mode == game::DeathMode::IronMan || d.houseExtinct || d.runDead;
    char val[96];
    if (d.prevName[0] != '\0') b.show("Погибший носитель", d.prevName, GridTone::Mark);
    b.show("Режим забега", death_mode_label_ru(d.mode));
    b.show("Причина гибели", death_cause_label_ru(d.cause), GridTone::Mark);
    if (d.killer[0] != '\0') b.show("Кем убит", d.killer, GridTone::Mark);
    std::snprintf(val, sizeof val, "этаж %d", d.floor);
    b.show("Этаж гибели", b.keep(val));
    if (reincarnateReady) {
        std::snprintf(val, sizeof val, "%s, %s, этаж %d", d.nextHostName,
                      game::faction_name(d.nextHostFaction), d.nextHostFloor);
        b.show("Новый носитель", b.keep(val));
    }
    if (ctx.saveLine[0]) b.show(ctx.saveLine, "", GridTone::Mark);
    if (reincarnateReady) b.act("Вселиться в соседа", "reincarnate");
    else if (!lockedDead) b.act("Продолжить", "load", !d.hasSavedRun);
    b.act("Новая игра", "newgame").key = ImGuiKey_N;
    b.act("В главное меню", "mainmenu").key = ImGuiKey_Escape;
}

void settings_rows(const AppState& ctx, PageBook& b) {
    PageRow& tab = b.act("Раздел", "settab");
    tab.value = settings_tab_name(ctx.settingsTab);
    tab.at = ctx.settingsTab;
    tab.of = kSettingsTabs;
    tab.ring = true;
    SettingView view[32];
    const int n = settings_view(ctx.settingsTab, view, 32);
    for (int i = 0; i < n; ++i) {
        char line[64];
        std::snprintf(line, sizeof line, "turn %s", view[i].key);
        PageRow& r = b.act(view[i].label, b.keep(line));
        r.value = b.keep(view[i].value);
        r.at = view[i].at;
        r.of = view[i].of;
        r.ring = view[i].ring;
    }
    if (ctx.settingsTab == 2) {
        for (std::size_t i = 0; i < ctx.binds.count(); ++i) {
            const game::KeyBind& kb = ctx.binds.at(i);
            const bool waits = ctx.rebindCapture == static_cast<int>(i);
            const char* key = SDL_GetScancodeName(static_cast<SDL_Scancode>(kb.scancode));
            PageRow& r = b.act(bind_action_label(kb.action), b.cmd("rebind", static_cast<int>(i)));
            r.value = waits ? "нажмите клавишу" : ((key && *key) ? key : "—");
            if (waits || ctx.binds.conflicts(kb.action) > 0) r.tone = GridTone::Mark;
        }
    }
    if (ctx.settingsTab == kSettingsTabs - 1) b.act("Открыть папку журналов", "logs");
    b.act("Назад", "page root");
}

void run_row(AppState& ctx, const PageRow& r, int at) {
    if (r.deed.verb != game::kVerbNone) {
        ctx.consoleCtx.deeds.push_back(r.deed);
        return;
    }
    if (r.command == nullptr) return;
    char line[96];
    if (r.of > 0) std::snprintf(line, sizeof line, "%s %d", r.command, at);
    else std::snprintf(line, sizeof line, "%s", r.command);
    exec_shell_command(ctx, line);
}

void draw_page(AppState& ctx, const ShellPage& page, PageBook& b) {
    page_begin({page.id, page.title, page.backdrop});
    const PageHit hit =
        page_draw(b.rows.data(), static_cast<int>(b.rows.size()), page.width, ctx.page);
    page_end();
    if (hit.row >= 0) run_row(ctx, b.rows[static_cast<std::size_t>(hit.row)], hit.at);
}

void draw_screens(AppState& ctx) {
    if (ctx.shell.screen == AppScreen::Intro) {
        const ImGuiIO& io = ImGui::GetIO();
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        bg->AddRectFilled(ImVec2(0, 0), io.DisplaySize, crt::kBackdropU32);
        if (ctx.introFx.step_draw(bg, io.DisplaySize.x, io.DisplaySize.y, io.DeltaTime))
            ctx.shell.enter_main_menu();
    }

    const int open = (static_cast<int>(ctx.shell.screen) << 8) | (ctx.shell.menuPage << 1) |
                     (ctx.shell.menuConfirm != 0 ? 1 : 0);
    if (open != ctx.pageOpen) {
        ctx.pageOpen = open;
        ctx.page.row = 0;
    }
    if (ctx.rebindCapture >= 0) ctx.page.hold = true;
    PageBook book;
    const bool settings = ctx.shell.menuPage == kMenuSettings;
    if (ctx.shell.screen == AppScreen::Menu) {
        if (ctx.shell.menuPage == kMenuRoot) menu_root_rows(ctx, book);
        else if (ctx.shell.menuPage == kMenuLoad) menu_load_rows(ctx, book);
        else if (ctx.shell.menuPage == kMenuNewRun) menu_new_rows(ctx, book);
        else settings_rows(ctx, book);
        const bool back = ctx.rebindCapture < 0 && !ImGui::GetIO().WantTextInput &&
                          (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false));
        if (back && ctx.shell.menuConfirm != 0) exec_shell_command(ctx, "confirm 0");
        else if (back && ctx.shell.menuPage != kMenuRoot) exec_shell_command(ctx, "page root");
        draw_page(ctx, kMenuPage, book);
    } else if (ctx.shell.screen == AppScreen::Pause) {
        if (settings) settings_rows(ctx, book);
        else pause_rows(ctx, book);
        draw_page(ctx, kPausePage, book);
    } else if (ctx.shell.screen == AppScreen::RunOver) {
        death_rows(ctx, book);
        draw_page(ctx, kDeathPage, book);
    } else {
        ctx.shell.menuConfirm = 0;
    }
}

void draw_fps_line(const AppState& ctx) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 workPos = vp ? vp->WorkPos : ImVec2(0.0f, 0.0f);
    ImGui::SetNextWindowPos(ImVec2(workPos.x + 10.0f, workPos.y + 10.0f),
                            ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool open = ImGui::Begin(
        "##fps", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    ImGui::Text("%.1f FPS (%.2f ms) @ %dx%d (%.1f Mpx)",
                ctx.frameDt > 0.0f ? 1.0f / ctx.frameDt : 0.0f,
                ctx.frameDt * 1000.0f, ctx.fbw, ctx.fbh,
                static_cast<float>(ctx.fbw) * static_cast<float>(ctx.fbh) * 1e-6f);
#ifndef NDEBUG
    ImGui::TextColored(crt::kAmber, "%s", ctx.buildKind);
#endif
    ImGui::End();
}

}

void draw_game_ui_dispatch(AppState& ctx) {
    if (ctx.shell.screen == AppScreen::Playing) draw_playing_hud(ctx);
    if (ctx.showHud && (ctx.shell.screen == AppScreen::Playing ||
                        ctx.shell.screen == AppScreen::Pause)) {
        draw_fps_line(ctx);
    }

    if (ctx.showConsole) {
        draw_console_ui(&ctx.showConsole, &ctx.consoleFocus, ctx.consoleInput,
                        sizeof ctx.consoleInput, ctx.console, ctx.consoleCtx,
                        ctx.consoleLog, ctx.consoleHistory, ctx.consoleHistPos);
    }

    draw_inventory_modal(ctx);

    draw_elevator_modal(ctx);
    draw_screens(ctx);
}

}
