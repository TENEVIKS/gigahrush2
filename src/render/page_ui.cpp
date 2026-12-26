#include "render/page_ui.h"

#include <algorithm>
#include <cstdio>

#include <imgui.h>

#include "core/wrap.h"
#include "render/crt_style.h"
#include "render/imgui_layer.h"

namespace giga {

namespace {

bool live(const PageRow& r) {
    return !r.off && (r.command != nullptr || r.deed.verb != game::kVerbNone || r.of > 0);
}

int held(ImGuiKey key, ImGuiKey pad) {
    return ImGui::IsKeyPressed(key, true) || ImGui::IsKeyPressed(pad, true) ? 1 : 0;
}

int next_row(const PageRow* rows, int n, int row, int dy) {
    for (int i = 0; i < n; ++i) {
        row = grid_step(row, 0, dy, 1, n);
        if (live(rows[row])) break;
    }
    return row;
}

int turned(const PageRow& r, int d) {
    return r.ring ? wrapi(r.at + d, r.of) : std::clamp(r.at + d, 0, r.of - 1);
}

}

PageHit page_draw(const PageRow* rows, int n, float width, PageState& st) {
    PageHit hit;
    if (n <= 0) return hit;
    const ImGuiIO& io = ImGui::GetIO();
    st.row = std::clamp(st.row, 0, n - 1);
    if (!live(rows[st.row])) st.row = next_row(rows, n, st.row, 1);
    const bool keys = !st.hold && !io.WantTextInput;
    st.hold = false;
    const int dy = keys ? held(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown) -
                              held(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp)
                        : 0;
    if (dy != 0) st.row = next_row(rows, n, st.row, dy);
    const int dx = keys ? held(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight) -
                              held(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft)
                        : 0;
    const bool go = keys && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                             ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false));
    const bool mouseMoved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    const float h = ImGui::GetFrameHeight();
    const float textY = (h - ImGui::GetFontSize()) * 0.5f;
    const float valueX = width * 0.45f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < n; ++i) {
        const PageRow& r = rows[i];
        const bool on = live(r);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const ImU32 ink = r.off ? ImGui::GetColorU32(crt::kMuted) : grid_ink(r.tone);
        ImGui::PushID(i);
        if (on && i == st.row)
            dl->AddRectFilled(a, ImVec2(a.x + width, a.y + h), ImGui::GetColorU32(crt::kFrameActive));
        bool clicked = false;
        if (on) {
            clicked = ImGui::InvisibleButton("row", ImVec2(r.of > 0 ? valueX : width, h));
            if (ImGui::IsItemHovered() && mouseMoved) st.row = i;
        } else {
            ImGui::Dummy(ImVec2(width, h));
        }
        dl->AddText(ImVec2(a.x + 6.0f, a.y + textY), ink, r.label);
        if (r.of > 0 && on) {
            int d = i == st.row ? dx : 0;
            ImGui::SameLine(0.0f, 0.0f);
            if (ImGui::Button("<", ImVec2(h, h))) d = -1;
            if (ImGui::IsItemHovered() && mouseMoved) st.row = i;
            ImGui::SameLine(0.0f, 0.0f);
            const float mid = width - valueX - 2.0f * h;
            const ImVec2 v = ImGui::GetCursorScreenPos();
            const float tw = ImGui::CalcTextSize(r.value).x;
            ImGui::Dummy(ImVec2(mid, h));
            dl->AddText(ImVec2(v.x + std::max(0.0f, (mid - tw) * 0.5f), v.y + textY), ink, r.value);
            ImGui::SameLine(0.0f, 0.0f);
            if (ImGui::Button(">", ImVec2(h, h)) || clicked) d = 1;
            if (ImGui::IsItemHovered() && mouseMoved) st.row = i;
            if (d != 0 && turned(r, d) != r.at) {
                hit.row = i;
                hit.at = turned(r, d);
            }
        } else {
            if (r.value[0] != '\0') dl->AddText(ImVec2(a.x + valueX, a.y + textY), ink, r.value);
            if (on && (clicked || (go && i == st.row))) hit.row = i;
        }
        if (on && r.key != 0 && keys && ImGui::IsKeyPressed(static_cast<ImGuiKey>(r.key), false))
            hit.row = i;
        ImGui::PopID();
    }
    return hit;
}

void page_begin(const PageFrame& f) {
    const ImGuiIO& io = ImGui::GetIO();
    if (f.backdrop != 0)
        ImGui::GetBackgroundDrawList()->AddRectFilled(
            ImVec2(0.0f, 0.0f), io.DisplaySize,
            (crt::kBackdropU32 & ~IM_COL32_A_MASK) |
                (static_cast<ImU32>(f.backdrop) << IM_COL32_A_SHIFT));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0.0f, 0.0f), ImVec2(io.DisplaySize.x - 16.0f, io.DisplaySize.y - 16.0f));
    ImGui::Begin(f.id, nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavInputs);
    if (f.title[0] == '\0') return;
    ImFont* heading = gpu::imgui_font_heading();
    if (heading) ImGui::PushFont(heading);
    ImGui::TextUnformatted(f.title);
    if (heading) ImGui::PopFont();
}

void page_end() { ImGui::End(); }

void page_acts(const PageAct* acts, std::size_t n, std::vector<game::Deed>& out) {
    // WantTextInput, а не IsAnyItemActive: в кадре Enter поле консоли уже не активно, а набор ещё идёт
    const bool typing = ImGui::GetIO().WantTextInput;
    for (std::size_t i = 0; i < n; ++i) {
        const ImGuiKey key = static_cast<ImGuiKey>(acts[i].key);
        char label[96];
        std::snprintf(label, sizeof label, "%s [%s]", acts[i].label, ImGui::GetKeyName(key));
        if (i > 0) ImGui::SameLine();
        if (ImGui::Button(label) || (!typing && ImGui::IsKeyPressed(key, false)))
            out.push_back(acts[i].deed);
    }
}

}
