#pragma once

#include "render/crt_style.h"

namespace giga {

inline constexpr int kTexQualityAuto = 0;

struct UiConfig {
    int texQuality = kTexQualityAuto;
    bool fullscreen = false;
    float renderScale = 1.0f;
    int fpsCap = 0;
    float gammaLift = 0.0f;
    bool crtEnabled = true;
    float crtScanline = crt::CrtConfigLimits::kScanlineDef;
    float crtVignette = crt::CrtConfigLimits::kVignetteDef;
    float crtAberration = crt::CrtConfigLimits::kChromaticAberrationDef;
    float crtCurvature = crt::CrtConfigLimits::kCurvatureDef;
    float volMaster = 0.8f;
    float volSfx = 1.0f;
    float mouseSensitivity = 0.0025f;
    bool invertY = false;
    float gamepadSensitivity = 1.0f;
    float gamepadDeadzone = 0.15f;
    float uiScale = 1.0f;
    int colorblindMode = 0;
    bool safeNoFlicker = false;
    bool pauseOnFocusLost = true;
    int deathMode = 0;
};

const UiConfig& ui_runtime_config() noexcept;

inline constexpr int kSettingsTabs = 4;
const char* settings_tab_name(int tab);

struct SettingView {
    char key[40] = {};
    const char* label = "";
    char value[48] = {};
    int at = 0;
    int of = 0;
    bool ring = false;
};

int settings_view(int tab, SettingView* out, int cap);

bool settings_set(const char* key, const char* value);
bool settings_turn(const char* key, int index);

bool settings_load(const char* path);
bool settings_save(const char* path);

const char* bind_action_label(const char* action);
void settings_open_logs();

}
