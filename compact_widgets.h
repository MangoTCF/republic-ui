#pragma once

#include "imgui.h"

namespace live_ui {

struct ComboPadding {
    float horizontal = .22f;
    float vertical = .08f;
    float popup = .20f;
};

inline ComboPadding comboPadding;

inline bool checkbox(const char* label, bool* value)
{
    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 0.f);
    const bool changed = ImGui::Checkbox(label, value);
    ImGui::PopStyleVar();
    return changed;
}

template<class... Args>
bool radioButton(const char* label, Args... args)
{
    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, 0.f);
    const bool pressed = ImGui::RadioButton(label, args...);
    ImGui::PopStyleVar();
    return pressed;
}

inline void pushComboPadding()
{
    const float font = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {font * comboPadding.horizontal, font * comboPadding.vertical});
    ImGui::PushStyleVarY(ImGuiStyleVar_WindowPadding, font * comboPadding.popup);
}

inline bool beginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0)
{
    pushComboPadding();
    const bool open = ImGui::BeginCombo(label, preview, flags);
    ImGui::PopStyleVar(2);
    return open;
}

template<class... Args>
bool combo(const char* label, int* value, Args... args)
{
    pushComboPadding();
    const bool changed = ImGui::Combo(label, value, args...);
    ImGui::PopStyleVar(2);
    return changed;
}

} // namespace live_ui
