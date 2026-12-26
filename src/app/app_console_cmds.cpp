#include "app/app_console_cmds.h"

#include "app/app_state.h"
#include "app/app_ui_dispatch.h"
#include "app/app_window.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <utility>

#include "app/app_floor_io.h"
#include "app/app_paths.h"
#include "app/settings_ui.h"
#include "app/ui_shell.h"
#include "game/body_pose.h"
#include "game/condition.h"
#include "game/container.h"
#include "game/core.h"
#include "game/door.h"
#include "game/embody.h"
#include "game/focus.h"
#include "game/item_need.h"
#include "game/noise.h"
#include "game/prop_light.h"
#include "game/prop_verb.h"
#include "input/input.h"
#include "input/keybind.h"
#include "input/text/console.h"
#include "render/imgui_layer.h"

namespace giga::app {

namespace {

struct RequestRow {
    const char* name;
    const char* help;
    ConsoleRequest req;
};

constexpr RequestRow kRequestRows[] = {
    {"menu", "toggle the pause menu", ConsoleRequest::Menu},
    {"quit", "quit to desktop", ConsoleRequest::Quit},
    {"hud", "toggle the frame rate line", ConsoleRequest::Hud},
    {"console", "toggle this console", ConsoleRequest::Console},
    {"mouselook", "toggle mouse look", ConsoleRequest::Mouselook},
    {"save", "save the run", ConsoleRequest::Save},
    {"load", "load the saved run", ConsoleRequest::Load},
    {"interact", "use what is in front", ConsoleRequest::Interact},
    {"inventory", "toggle the inventory grid", ConsoleRequest::Inventory},
};

constexpr std::uint32_t request_bit(ConsoleRequest r) {
    return 1u << static_cast<std::uint32_t>(r);
}

bool cmd_request(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                 std::size_t cap) {
    for (const RequestRow& row : kRequestRows) {
        if (!text_eq(argv[0], row.name)) continue;
        WindowConsole& wc = static_cast<WindowConsole&>(ctx);
        if (row.req == ConsoleRequest::Load && argc > 1 && wc.app != nullptr)
            wc.app->floorIo.saveSlot = std::atoi(argv[1]);
        wc.requestBits |= request_bit(row.req);
        std::snprintf(out, cap, "%s: requested", row.name);
        return true;
    }
    return false;
}

constexpr const char* kPageNames[] = {"root", "load", "new", "settings"};
static_assert(kMenuSettings + 1 == static_cast<int>(sizeof kPageNames / sizeof kPageNames[0]));

bool cmd_page(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
              std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    for (int i = 0; i <= kMenuSettings; ++i) {
        if (!text_eq(argv[1], kPageNames[i])) continue;
        app->shell.menuPage = i;
        app->shell.menuConfirm = 0;
        app->rebindCapture = -1;
        std::snprintf(out, cap, "page: %s", kPageNames[i]);
        return true;
    }
    return false;
}

bool cmd_confirm(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                 std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    app->shell.menuConfirm = std::atoi(argv[1]);
    std::snprintf(out, cap, "confirm: %d", app->shell.menuConfirm);
    return true;
}

bool cmd_newgame(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                 std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr) return false;
    if (argc > 1) app->floorIo.saveSlot = std::atoi(argv[1]);
    app->newRunWanted = true;
    app->newRunWipeSlot = true;
    app->newRunEnterPlaying = true;
    app->shell.menuConfirm = 0;
    std::snprintf(out, cap, "newgame: slot %d", app->floorIo.saveSlot);
    return true;
}

bool cmd_delslot(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                 std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    const int slot = std::atoi(argv[1]);
    std::error_code ec;
    std::filesystem::remove_all(fs_path_from_utf8(app_paths().slot_dir(slot)), ec);
    app->shell.menuConfirm = 0;
    std::snprintf(out, cap, "delslot: %d", slot);
    return !ec;
}

bool cmd_mainmenu(game::ConsoleContext& ctx, int, const char* const*, char* out, std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr) return false;
    if (app->shell.screen == AppScreen::Pause) {
        app->pauseMenuReturnWanted = true;
    } else if (app->shell.screen == AppScreen::RunOver) {
        app->shell.enter_main_menu();
        app->paused = true;
        app->newRunWanted = true;
        app->newRunWipeSlot = false;
        app->newRunEnterPlaying = false;
    } else {
        return false;
    }
    std::snprintf(out, cap, "mainmenu: requested");
    return true;
}

bool cmd_pause(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
               std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr) return false;
    app->paused = argc > 1 ? std::atoi(argv[1]) != 0 : !app->paused;
    std::snprintf(out, cap, "pause: %d", app->paused ? 1 : 0);
    return true;
}

bool cmd_ride(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
              std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    const int floor = std::atoi(argv[1]);
    if (!lift_ride(*app, floor)) return false;
    std::snprintf(out, cap, "ride: floor %d", floor);
    return true;
}

bool cmd_reincarnate(game::ConsoleContext& ctx, int, const char* const*, char* out,
                     std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || app->shell.screen != AppScreen::RunOver ||
        !app->shell.death.canReincarnate || app->shell.death.runDead)
        return false;
    app->reincarnateWanted = true;
    std::snprintf(out, cap, "reincarnate: requested");
    return true;
}

bool settings_changed(game::ConsoleContext& ctx, bool ok, const char* key, char* out,
                      std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (!ok || app == nullptr) return false;
    apply_settings(*app);
    (void)settings_save(app_paths().ui_config_file().c_str());
    std::snprintf(out, cap, "set: %s", key);
    return true;
}

bool cmd_set(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
             std::size_t cap) {
    if (argc < 3) return false;
    return settings_changed(ctx, settings_set(argv[1], argv[2]), argv[1], out, cap);
}

bool cmd_turn(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
              std::size_t cap) {
    if (argc < 3) return false;
    return settings_changed(ctx, settings_turn(argv[1], std::atoi(argv[2])), argv[1], out, cap);
}

bool cmd_settab(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    app->settingsTab = std::clamp(std::atoi(argv[1]), 0, kSettingsTabs - 1);
    app->rebindCapture = -1;
    std::snprintf(out, cap, "settab: %d", app->settingsTab);
    return true;
}

bool cmd_rebind(game::ConsoleContext& ctx, int argc, const char* const* argv, char* out,
                std::size_t cap) {
    AppState* app = static_cast<WindowConsole&>(ctx).app;
    if (app == nullptr || argc < 2) return false;
    const int row = std::atoi(argv[1]);
    app->rebindCapture = app->rebindCapture == row ? -1 : row;
    std::snprintf(out, cap, "rebind: %d", app->rebindCapture);
    return true;
}

bool cmd_logs(game::ConsoleContext&, int, const char* const*, char* out, std::size_t cap) {
    settings_open_logs();
    std::snprintf(out, cap, "logs: opened");
    return true;
}

constexpr game::ConsoleCommand kPageCommands[] = {
    {"page", "page <root|load|new|settings>", "open a menu page", cmd_page, nullptr},
    {"confirm", "confirm <n>", "ask before a menu action; 0 cancels", cmd_confirm, nullptr},
    {"newgame", "newgame [slot]", "start a new run in the slot", cmd_newgame, nullptr},
    {"delslot", "delslot <slot>", "delete a save slot", cmd_delslot, nullptr},
    {"mainmenu", "mainmenu", "leave the run for the main menu", cmd_mainmenu, nullptr},
    {"pause", "pause [0|1]", "stop or resume the world", cmd_pause, nullptr},
    {"ride", "ride <floor>", "ride the lift from the cabin to the floor", cmd_ride, nullptr},
    {"reincarnate", "reincarnate", "wake up as the next host", cmd_reincarnate, nullptr},
    {"set", "set <key> <value>", "change a setting, as a line of the settings file", cmd_set, nullptr},
    {"turn", "turn <key> <n>", "pick the n-th value of a setting", cmd_turn, nullptr},
    {"settab", "settab <n>", "open a tab of the settings page", cmd_settab, nullptr},
    {"rebind", "rebind <n>", "wait for a key for the n-th bind; again cancels", cmd_rebind, nullptr},
    {"logs", "logs", "open the logs folder", cmd_logs, nullptr},
};

}

void deed_say(AppState& ctx, game::DeedRefusal r, std::uint64_t tick) {
    if (r == game::DeedRefusal::None) {
        ctx.deedNote[0] = '\0';
        return;
    }
    std::snprintf(ctx.deedNote, sizeof ctx.deedNote, "%s",
                  game::deed_refusal_text(r));
    ctx.deedNoteAt = tick;
}

void save_binds(const game::KeybindTable& binds) {
    char text[4096];
    const std::size_t n = binds.serialize(text, sizeof text);
    std::FILE* f = fopen_utf8(app_paths().keybinds_file(), "wb");
    if (!f) return;
    std::fwrite(text, 1, n, f);
    std::fclose(f);
}

void register_shell_commands(game::Console& console) {
    bool ok = game::console_register_defaults(console);
    for (const RequestRow& row : kRequestRows)
        ok &= console.add({row.name, row.name, row.help, cmd_request, nullptr});
    for (const game::ConsoleCommand& cmd : kPageCommands) ok &= console.add(cmd);
    if (!ok) std::fprintf(stderr, "[console] duplicate default command REFUSED\n");
}

void step_focus_pick(AppState& ctx) {
    if (ctx.core.floor.reg.valid(ctx.core.floor.player) && ctx.core.floor.layer != kInvalidLayer) {
        const Frame sight = game::body_sight(ctx.core.floor.reg, ctx.core.floor.player);
        ctx.focus = game::focus_pick(ctx.core.floor.reg, ctx.core.floor.stack.layer(ctx.core.floor.layer),
                                     ctx.core.floor.layer, sight.pos, frame_fwd(sight),
                                     game::body_reach(ctx.core.floor.reg, ctx.core.floor.player), ctx.core.floor.player);
    } else {
        ctx.focus = game::Focus{};
    }
}

void poll_sdl_events(AppState& ctx) {
    const UiConfig& ucfg = ui_runtime_config();
    ctx.input.set_sensitivity(ucfg.mouseSensitivity);
    ctx.input.set_invert_y(ucfg.invertY);
    ctx.input.set_gamepad_deadzone(ucfg.gamepadDeadzone);
    ctx.input.set_gamepad_look_speed(game::kGamepadLookSpeed * ucfg.gamepadSensitivity);

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        ctx.hud.process_event(e);
        if (e.type == SDL_EVENT_QUIT) ctx.running = false;
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            e.type == SDL_EVENT_WINDOW_MINIMIZED ||
            e.type == SDL_EVENT_WINDOW_HIDDEN) {
            if (!ctx.shotPath && ctx.shell.playing() && ucfg.pauseOnFocusLost) {
                ctx.shell.screen = AppScreen::Pause;
                ctx.paused = true;
                ctx.shell.menuPage = 0;
                ctx.rebindCapture = -1;
            }
            ctx.cursorFree = true;
        }
        if (ctx.shell.screen == AppScreen::Intro &&
            (e.type == SDL_EVENT_KEY_DOWN ||
             e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
             e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)) {
            ctx.shell.enter_main_menu();
            continue;
        }
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && ctx.rebindCapture < 0) {
            const auto btn = static_cast<SDL_GamepadButton>(e.gbutton.button);
            if (btn == SDL_GAMEPAD_BUTTON_START &&
                (ctx.shell.playing() || ctx.shell.screen == AppScreen::Pause)) {
                exec_shell_command(ctx, "menu");
            } else if (ctx.shell.playing()) {
                if (btn == SDL_GAMEPAD_BUTTON_WEST &&
                    ctx.shell.window == UiWindow::None && !ctx.showConsole) {
                    exec_shell_command(ctx, "interact");
                } else if (btn == SDL_GAMEPAD_BUTTON_NORTH &&
                           (ctx.shell.window == UiWindow::None ||
                            ctx.shell.window == UiWindow::Inventory) &&
                           !ctx.showConsole) {
                    exec_shell_command(ctx, "inventory");
                } else if (btn == SDL_GAMEPAD_BUTTON_EAST &&
                           (ctx.shell.window != UiWindow::None || ctx.showConsole)) {
                    exec_shell_command(ctx, "menu");
                }
            }
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            if (ctx.rebindCapture >= 0) {
                ctx.page.hold = true;
                if (e.key.scancode != SDL_SCANCODE_ESCAPE) {
                    ctx.binds.rebind(
                        ctx.binds.at(static_cast<std::size_t>(ctx.rebindCapture))
                            .action,
                        static_cast<std::uint16_t>(e.key.scancode));
                }
                ctx.rebindCapture = -1;
                save_binds(ctx.binds);
                ctx.input.set_move_binds(game::keybind_move_binds(ctx.binds));
            } else {
                const bool wantText = ImGui::GetIO().WantTextInput;
                const bool typing = ctx.showConsole || wantText ||
                                    ctx.shell.window != UiWindow::None;
                const game::KeyBind* kb = ctx.binds.find_scancode(
                    static_cast<std::uint16_t>(e.key.scancode));
                if (kb &&
                    (ctx.shell.playing() ||
                     ((ctx.shell.screen == AppScreen::Pause ||
                       ctx.shell.screen == AppScreen::RunOver) &&
                      (kb->flags & game::kBindAlways)))) {
                    const bool isConsoleAct = std::strcmp(kb->action, "console") == 0;
                    const bool isMenuAct = std::strcmp(kb->action, "menu") == 0;
                    const bool allowWhileTyping =
                        (kb->flags & game::kBindTyping) != 0u &&
                        ((ctx.showConsole || wantText) ? (isConsoleAct || isMenuAct) : true);
                    if (!typing || allowWhileTyping) {
                        exec_shell_command(ctx, kb->command);
                    }
                }
            }
        }
        if (ctx.shell.playing()) {
            if (ctx.input.mouselook() || !ImGui::GetIO().WantCaptureMouse)
                ctx.input.handle_event(e);
        }
    }
}

void step_exec_and_console_requests(AppState& ctx) {
    char line[256];
    char msg[256];
    if (ctx.shell.playing() && ctx.core.floor.reg.valid(ctx.core.floor.player) &&
        game::script_step(ctx.console, ctx.consoleCtx, ctx.script, line, sizeof line, msg,
                          sizeof msg)) {
        ctx.consoleLog.push_back(std::string("> ") + line);
        if (msg[0]) ctx.consoleLog.push_back(msg);
    }

    const std::uint32_t reqs = std::exchange(ctx.consoleCtx.requestBits, 0u);
    const auto has = [&](ConsoleRequest r) { return (reqs & request_bit(r)) != 0; };
    if (has(ConsoleRequest::Quit)) ctx.running = false;
    if (ctx.shotPath && has(ConsoleRequest::Menu)) {
        std::fprintf(stderr,
                     "[shot] пауза ОТКЛОНЕНА — измеряем, а не играем "
                     "(кадр %d)\n",
                     ctx.shotState.framesSeen);
    } else if (has(ConsoleRequest::Menu) &&
               (ctx.shell.screen == AppScreen::Playing ||
                ctx.shell.screen == AppScreen::Pause)) {
        if (ctx.showConsole) {
            ctx.showConsole = false;
        } else if (ctx.shell.playing() && ctx.shell.window != UiWindow::None) {
            ctx.shell.close_window();
        } else {
            ctx.shell.screen = ctx.shell.screen == AppScreen::Pause
                                   ? AppScreen::Playing
                                   : AppScreen::Pause;
            ctx.paused = ctx.shell.screen == AppScreen::Pause;
            ctx.shell.menuPage = 0;
            if (ctx.shell.playing()) ctx.rebindCapture = -1;
        }
    }
    if (has(ConsoleRequest::Hud)) ctx.showHud = !ctx.showHud;
    if (has(ConsoleRequest::Console)) {
        ctx.showConsole = !ctx.showConsole;
        ctx.consoleFocus = ctx.showConsole;
    }
    if (has(ConsoleRequest::Mouselook) && ctx.hands_free()) ctx.cursorFree = !ctx.cursorFree;
    if (has(ConsoleRequest::Inventory)) ctx.shell.toggle(UiWindow::Inventory);
    if (has(ConsoleRequest::Save)) ctx.saveWanted = true;
    if (has(ConsoleRequest::Load)) ctx.loadWanted = true;
    if (has(ConsoleRequest::Interact)) ctx.interactWanted = true;
}

void step_player_interact_and_ui_requests(AppState& ctx) {
    if (ctx.interactWanted) {
        ctx.interactWanted = false;
        if (ctx.core.floor.reg.valid(ctx.core.floor.player)) {
            bool handled = false;
            const bool aimedEnt =
                ctx.focus.valid() && ctx.core.floor.reg.valid(ctx.focus.entity);
            const Entity aimed = aimedEnt ? ctx.focus.entity : entt::null;

            if (aimedEnt && ctx.focus.kind == game::InteractKind::Corpse &&
                ctx.core.floor.reg.all_of<game::Corpse>(aimed)) {
                handled = true;
                ctx.lootEntity = aimed;
                ctx.shell.window = UiWindow::Inventory;
            }

            if (!handled) {
                const Entity bestBox =
                    (aimedEnt && ctx.focus.kind == game::InteractKind::Crate &&
                     ctx.core.floor.reg.all_of<game::Container>(aimed))
                        ? aimed
                        : entt::null;
                const game::CondId lock =
                    bestBox != entt::null
                        ? game::container_lock(ctx.core.floor.reg, bestBox)
                        : game::kNoCond;
                if (bestBox != entt::null &&
                    !game::cond_eval(
                        {.view = &ctx.core.condView,
                         .self = {ctx.core.floor.player},
                         .item = game::need_item_of(ctx.core.floor.reg, bestBox)},
                        lock)) {
                    handled = true;
                    std::snprintf(ctx.deedNote, sizeof ctx.deedNote, "Заперто.");
                    ctx.deedNoteAt = ctx.core.tower.passport.tick;
                    std::fprintf(stderr, "[замок] отказ: условие %s ложно\n",
                                 game::kCondIds[lock]);
                } else if (bestBox != entt::null) {
                    handled = true;
                    if (lock != game::kNoCond)
                        std::fprintf(stderr, "[замок] открыт: условие %s\n",
                                     game::kCondIds[lock]);
                    ctx.lootEntity = bestBox;
                    ctx.shell.window = UiWindow::Inventory;
                }
            }

            if (!handled && ctx.core.floor.layer != kInvalidLayer) {
                if (aimedEnt && ctx.focus.kind == game::InteractKind::Switch) {
                    handled = true;
                    const auto* sw = ctx.core.floor.reg.try_get<const game::Interactable>(aimed);
                    const bool on =
                        sw != nullptr && game::group_on(ctx.core.floor.stack.layer(ctx.core.floor.layer),
                                                        ctx.core.floor.doors, sw->group);
                    deed_on(ctx.consoleCtx.deeds, aimed, game::kVerbSwitch, on ? 0u : 1u);
                }
                if (!handled && aimedEnt &&
                    ctx.focus.kind == game::InteractKind::LiftPanel) {
                    ctx.shell.toggle(UiWindow::Elevator);
                    game::noise_publish(
                        ctx.core.floor.noise, ctx.core.floor.layer, ctx.focus.pos,
                        game::sound_noise(game::SoundRow::TerminalKey),
                        game::noise_actor_token(static_cast<std::uint32_t>(
                            entt::to_integral(ctx.core.floor.player))));
                    handled = true;
                }
                if (!handled && aimedEnt &&
                    ctx.core.floor.reg.all_of<game::Pickup>(aimed)) {
                    deed_on(ctx.consoleCtx.deeds, aimed, game::kVerbTake);
                    handled = true;
                }
            }

            if (!handled && aimedEnt &&
                ctx.focus.kind == game::InteractKind::Serve &&
                ctx.core.floor.layer != kInvalidLayer) {
                handled = true;
                const auto* nrF = ctx.core.floor.reg.try_get<const game::NpcRef>(ctx.core.floor.player);
                const auto* ia = ctx.core.floor.reg.try_get<const game::Interactable>(aimed);
                if (nrF != nullptr && ctx.core.tower.pool.valid(nrF->id) &&
                    ia != nullptr) {
                    deed_on(ctx.consoleCtx.deeds, aimed, game::serve_interact_verb(ia->row));
                }
            }
        }
    }
}

}
