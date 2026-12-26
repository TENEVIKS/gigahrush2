#include "app/settings_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>

#include "app/app_paths.h"
#include "app/hud_ui.h"
#include "render/imgui_layer.h"

namespace giga {

namespace {

using Limits = crt::CrtConfigLimits;

constexpr float kSensDef = 0.0025f;
constexpr float kAberrationMax = 0.010f;
constexpr std::uint8_t kNoTab = 0xFF;
constexpr const char* kHudPrefix = "hud.";

constexpr const char* kTabs[kSettingsTabs] = {"Экран", "Звук", "Управление", "Доступность"};
constexpr const char* kQuality[] = {"Авто", "Высокое", "Среднее", "Низкое"};
constexpr int kFpsCaps[] = {0, 30, 40, 60, 90, 120, 144};
constexpr const char* kFpsNames[] = {"Без лимита", "30 кадр/с",  "40 кадр/с", "60 кадр/с",
                                     "90 кадр/с",  "120 кадр/с", "144 кадр/с"};
constexpr const char* kPalettes[] = {"Фосфор", "Протанопия", "Дейтеранопия", "Тританопия"};

enum class Unit : std::uint8_t { Percent, SignedPercent, Times };

struct SettingRow {
    const char* key;
    std::uint8_t tab;
    const char* label;
    bool UiConfig::* flag = nullptr;
    int UiConfig::* list = nullptr;
    float UiConfig::* number = nullptr;
    float lo = 0.0f;
    float hi = 0.0f;
    float step = 0.0f;
    float scale = 1.0f;
    Unit unit = Unit::Percent;
    int count = 0;
    const char* const* names = nullptr;
    const int* values = nullptr;
};

constexpr SettingRow kRows[] = {
    {.key = "tex_quality", .tab = 0, .label = "Качество поверхностей", .list = &UiConfig::texQuality,
     .count = 4, .names = kQuality},
    {.key = "fullscreen", .tab = 0, .label = "Во весь экран", .flag = &UiConfig::fullscreen},
    {.key = "render_scale", .tab = 0, .label = "Масштаб разрешения", .number = &UiConfig::renderScale,
     .lo = 0.50f, .hi = 1.00f, .step = 0.05f, .scale = 100.0f},
    {.key = "fps_cap", .tab = 0, .label = "Ограничение кадров", .list = &UiConfig::fpsCap,
     .count = 7, .names = kFpsNames, .values = kFpsCaps},
    {.key = "gamma_lift", .tab = 0, .label = "Яркость", .number = &UiConfig::gammaLift,
     .lo = -0.30f, .hi = 0.40f, .step = 0.05f, .scale = 100.0f, .unit = Unit::SignedPercent},
    {.key = "crt", .tab = 0, .label = "ЭЛТ-трубка", .flag = &UiConfig::crtEnabled},
    {.key = "crt_scanline", .tab = 0, .label = "Сила развёртки", .number = &UiConfig::crtScanline,
     .hi = Limits::kScanlineMax, .step = Limits::kScanlineMax / 20.0f,
     .scale = 100.0f / Limits::kScanlineMax},
    {.key = "crt_vignette", .tab = 0, .label = "Затемнение краёв", .number = &UiConfig::crtVignette,
     .hi = Limits::kVignetteMax, .step = Limits::kVignetteMax / 20.0f,
     .scale = 100.0f / Limits::kVignetteMax},
    {.key = "crt_aberration", .tab = 0, .label = "Хроматическая аберрация",
     .number = &UiConfig::crtAberration, .hi = kAberrationMax, .step = kAberrationMax / 20.0f,
     .scale = 100.0f / kAberrationMax},
    {.key = "crt_curvature", .tab = 0, .label = "Выпуклость экрана", .number = &UiConfig::crtCurvature,
     .hi = Limits::kCurvatureMax, .step = Limits::kCurvatureMax / 20.0f,
     .scale = 100.0f / Limits::kCurvatureMax},
    {.key = "vol_master", .tab = 1, .label = "Общая", .number = &UiConfig::volMaster, .hi = 1.0f,
     .step = 0.05f, .scale = 100.0f},
    {.key = "vol_sfx", .tab = 1, .label = "Эффекты", .number = &UiConfig::volSfx, .hi = 1.0f,
     .step = 0.05f, .scale = 100.0f},
    {.key = "mouse_sens", .tab = 2, .label = "Чувствительность мыши",
     .number = &UiConfig::mouseSensitivity, .lo = 0.20f * kSensDef, .hi = 3.00f * kSensDef,
     .step = 0.05f * kSensDef, .scale = 1.0f / kSensDef, .unit = Unit::Times},
    {.key = "invert_y", .tab = 2, .label = "Инвертировать ось Y", .flag = &UiConfig::invertY},
    {.key = "gamepad_sens", .tab = 2, .label = "Скорость стика",
     .number = &UiConfig::gamepadSensitivity, .lo = 0.30f, .hi = 2.50f, .step = 0.05f,
     .unit = Unit::Times},
    {.key = "gamepad_deadzone", .tab = 2, .label = "Мёртвая зона стика",
     .number = &UiConfig::gamepadDeadzone, .lo = 0.05f, .hi = 0.40f, .step = 0.01f, .scale = 100.0f,
     },
    {.key = "ui_scale", .tab = 3, .label = "Масштаб интерфейса", .number = &UiConfig::uiScale,
     .lo = 0.75f, .hi = 1.75f, .step = 0.05f, .scale = 100.0f},
    {.key = "colorblind_mode", .tab = 3, .label = "Палитра", .list = &UiConfig::colorblindMode,
     .count = 4, .names = kPalettes},
    {.key = "safe_no_flicker", .tab = 3, .label = "Без мерцаний и вспышек",
     .flag = &UiConfig::safeNoFlicker},
    {.key = "pause_on_focus_lost", .tab = 3, .label = "Пауза при сворачивании",
     .flag = &UiConfig::pauseOnFocusLost},
    {.key = "death_mode", .tab = kNoTab, .label = "После смерти", .list = &UiConfig::deathMode,
     .count = 3},
};

UiConfig g_cfg{};

int choices(const SettingRow& r) {
    if (r.flag != nullptr) return 2;
    if (r.list != nullptr) return r.count;
    return static_cast<int>(std::lround((r.hi - r.lo) / r.step)) + 1;
}

int choice(const SettingRow& r) {
    if (r.flag != nullptr) return g_cfg.*r.flag ? 1 : 0;
    if (r.number != nullptr)
        return std::clamp(static_cast<int>(std::lround((g_cfg.*r.number - r.lo) / r.step)), 0,
                          choices(r) - 1);
    if (r.values == nullptr) return std::clamp(g_cfg.*r.list, 0, r.count - 1);
    for (int i = 0; i < r.count; ++i)
        if (r.values[i] == g_cfg.*r.list) return i;
    return 0;
}

void choose(const SettingRow& r, int index) {
    const int i = std::clamp(index, 0, choices(r) - 1);
    if (r.flag != nullptr) g_cfg.*r.flag = i != 0;
    else if (r.list != nullptr) g_cfg.*r.list = r.values != nullptr ? r.values[i] : i;
    else g_cfg.*r.number = r.lo + r.step * static_cast<float>(i);
    gpu::imgui_set_user_scale(g_cfg.uiScale);
    gpu::imgui_set_colorblind_mode(g_cfg.colorblindMode);
}

bool parse(const SettingRow& r, const char* text) {
    char* end = nullptr;
    const float v = std::strtof(text, &end);
    if (end == text || !std::isfinite(v)) return false;
    if (r.number != nullptr) {
        choose(r, static_cast<int>(std::lround((std::clamp(v, r.lo, r.hi) - r.lo) / r.step)));
        return true;
    }
    const int iv = static_cast<int>(std::lround(v));
    if (r.values == nullptr) {
        if (iv < 0 || iv >= choices(r)) return false;
        choose(r, iv);
        return true;
    }
    for (int i = 0; i < r.count; ++i)
        if (r.values[i] == iv) {
            choose(r, i);
            return true;
        }
    return false;
}

void print(const SettingRow& r, char* out, std::size_t cap) {
    if (r.flag != nullptr) std::snprintf(out, cap, "%d", g_cfg.*r.flag ? 1 : 0);
    else if (r.list != nullptr) std::snprintf(out, cap, "%d", g_cfg.*r.list);
    else std::snprintf(out, cap, "%.5f", static_cast<double>(g_cfg.*r.number));
}

void show(const SettingRow& r, char* out, std::size_t cap) {
    if (r.flag != nullptr) std::snprintf(out, cap, "%s", g_cfg.*r.flag ? "да" : "нет");
    else if (r.list != nullptr) std::snprintf(out, cap, "%s", r.names != nullptr ? r.names[choice(r)] : "");
    else if (r.unit == Unit::SignedPercent)
        std::snprintf(out, cap, "%+.0f%%", static_cast<double>(g_cfg.*r.number * r.scale));
    else if (r.unit == Unit::Times)
        std::snprintf(out, cap, "%.2f×", static_cast<double>(g_cfg.*r.number * r.scale));
    else
        std::snprintf(out, cap, "%.0f%%", static_cast<double>(g_cfg.*r.number * r.scale));
}

const SettingRow* find(const char* key) {
    for (const SettingRow& r : kRows)
        if (std::strcmp(r.key, key) == 0) return &r;
    return nullptr;
}

HudElement* hud_of(const char* key) {
    const std::size_t prefix = std::strlen(kHudPrefix);
    if (std::strncmp(key, kHudPrefix, prefix) != 0) return nullptr;
    std::size_t n = 0;
    HudElement* els = hud_elements(n);
    for (std::size_t i = 0; i < n; ++i)
        if (std::strcmp(els[i].id, key + prefix) == 0) return &els[i];
    return nullptr;
}

struct BindLabelRow {
    const char* action;
    const char* label;
};

constexpr BindLabelRow kBindLabels[] = {
    {"menu", "Меню"},
    {"console", "Консоль"},
    {"hud", "Частота кадров"},
    {"inventory", "Рюкзак"},
    {"mouselook", "Захват мыши"},
    {"interact", "Действие"},
    {"relief", "Нужда"},
    {"save", "Быстрое сохранение"},
    {"load", "Быстрая загрузка"},
    {"move_fwd", "Вперёд"},
    {"move_back", "Назад"},
    {"move_left", "Влево"},
    {"move_right", "Вправо"},
    {"move_up", "Вверх"},
    {"move_down", "Вниз"},
    {"run", "Бег"},
    {"fill", "Пополнить"},
};

std::string file_url_from_dir(const std::string& utf8Dir) {
    std::error_code ec;
    const std::filesystem::path abs =
        std::filesystem::absolute(app::fs_path_from_utf8(utf8Dir), ec);
    const std::u8string u8 = (ec ? app::fs_path_from_utf8(utf8Dir) : abs).u8string();
    std::string raw(reinterpret_cast<const char*>(u8.data()), u8.size());
    for (char& ch : raw)
        if (ch == '\\') ch = '/';
    std::string url = (!raw.empty() && raw[0] == '/') ? "file://" : "file:///";
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (const char ch : raw) {
        const std::uint8_t b = static_cast<std::uint8_t>(ch);
        if (ch == ' ' || ch == '#' || ch == '%' || ch == '?' || b >= 0x80u) {
            url.push_back('%');
            url.push_back(kHex[b >> 4]);
            url.push_back(kHex[b & 0x0Fu]);
        } else {
            url.push_back(ch);
        }
    }
    return url;
}

}

const UiConfig& ui_runtime_config() noexcept { return g_cfg; }

const char* settings_tab_name(int tab) { return kTabs[std::clamp(tab, 0, kSettingsTabs - 1)]; }

int settings_view(int tab, SettingView* out, int cap) {
    int n = 0;
    for (const SettingRow& r : kRows) {
        if (r.tab != tab || n >= cap) continue;
        SettingView& v = out[n++];
        std::snprintf(v.key, sizeof v.key, "%s", r.key);
        v.label = r.label;
        show(r, v.value, sizeof v.value);
        v.at = choice(r);
        v.of = choices(r);
        v.ring = r.number == nullptr;
    }
    if (tab != kSettingsTabs - 1) return n;
    std::size_t count = 0;
    const HudElement* els = hud_elements(count);
    for (std::size_t i = 0; i < count && n < cap; ++i) {
        SettingView& v = out[n++];
        std::snprintf(v.key, sizeof v.key, "%s%s", kHudPrefix, els[i].id);
        v.label = els[i].label;
        std::snprintf(v.value, sizeof v.value, "%s", els[i].on ? "да" : "нет");
        v.at = els[i].on ? 1 : 0;
        v.of = 2;
        v.ring = true;
    }
    return n;
}

bool settings_set(const char* key, const char* value) {
    if (const SettingRow* r = find(key)) return parse(*r, value);
    HudElement* el = hud_of(key);
    if (el == nullptr) return false;
    el->on = std::atoi(value) != 0;
    return true;
}

bool settings_turn(const char* key, int index) {
    if (const SettingRow* r = find(key)) {
        choose(*r, index);
        return true;
    }
    HudElement* el = hud_of(key);
    if (el == nullptr) return false;
    el->on = index != 0;
    return true;
}

bool settings_load(const char* path) {
    std::FILE* f = app::fopen_utf8(path, "rb");
    if (!f) return false;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char key[64];
        char value[64];
        if (std::sscanf(line, "%63s %63s", key, value) == 2) (void)settings_set(key, value);
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) std::fprintf(stderr, "[settings] WARN: read error while loading %s\n", path);
    return ok;
}

bool settings_save(const char* path) {
    std::FILE* f = app::fopen_utf8(path, "wb");
    if (!f) return false;
    bool ok = true;
    char value[32];
    for (const SettingRow& r : kRows) {
        print(r, value, sizeof value);
        ok = ok && std::fprintf(f, "%s %s\n", r.key, value) >= 0;
    }
    std::size_t n = 0;
    const HudElement* els = hud_elements(n);
    for (std::size_t i = 0; i < n; ++i)
        ok = ok && std::fprintf(f, "%s%s %d\n", kHudPrefix, els[i].id, els[i].on ? 1 : 0) >= 0;
    ok = std::fclose(f) == 0 && ok;
    if (!ok) std::fprintf(stderr, "[settings] ERROR: failed to write %s\n", path);
    return ok;
}

const char* bind_action_label(const char* action) {
    for (const BindLabelRow& row : kBindLabels)
        if (std::strcmp(row.action, action) == 0) return row.label;
    return action;
}

void settings_open_logs() {
    const std::string logsDir = app::app_paths().logs_dir();
    if (!app::ensure_directory(logsDir)) {
        std::fprintf(stderr, "[settings] failed to create logs dir: %s\n", logsDir.c_str());
    } else if (const std::string url = file_url_from_dir(logsDir); !SDL_OpenURL(url.c_str())) {
        std::fprintf(stderr, "[settings] SDL_OpenURL(%s) failed: %s\n", url.c_str(),
                     SDL_GetError());
    }
}

}
