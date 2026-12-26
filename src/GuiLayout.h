#pragma once

#include "imgui.h"

// Wrap controls only when the BakkesMod panel is narrow.
inline void sameLineIfFits(const char* label) {
    const auto& style = ImGui::GetStyle();
    const float end = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    const float size = style.ItemSpacing.x + ImGui::CalcTextSize(label).x +
                       style.FramePadding.x * 2;
    if (ImGui::GetItemRectMax().x + size <= end) ImGui::SameLine();
}
