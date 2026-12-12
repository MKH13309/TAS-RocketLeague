#include "Plugin.h"
#include "GameMode.h"

void BakkesTasPlugin::renderLoadedTas() {
    auto* tas = session_.loaded();
    if (!tas) {
        ImGui::TextWrapped("No TAS is loaded.");
        return;
    }

    ImGui::TextUnformatted(session_.isDirty() ? "Unsaved changes" : "Saved state");
    ImGui::Separator();
    if (ImGui::InputText("Name", &tas->name)) {
        session_.markDirty();
    }
    renderTracks(*tas, false);
    ImGui::Separator();
    ImGui::Text("Created in: %s", GameMode::displayName(tas->expected.mode).c_str());
    ImGui::Text("Original map: %s", tas->expected.map.c_str());
    ImGui::Text("Original hitbox: %s", tas->expected.hitbox.c_str());
    ImGui::Text("Steer sensitivity: %.3f", tas->expected.steerSensitivity);
    ImGui::Text("Air sensitivity: %.3f", tas->expected.airSensitivity);
    ImGui::Text("Frames: %llu", static_cast<unsigned long long>(tas->frames.size()));
    ImGui::Text("Replay speed: %.2fx", tas->replaySpeed);
    ImGui::Text("Record speed: %.2fx", tas->recordSpeed);
    ImGui::Spacing();

    if (ImGui::Button("Save TAS")) {
        saveTas();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("JSON folder: %s", store_.root().string().c_str());
}

void BakkesTasPlugin::renderFiles() {
    if (ImGui::Button("Refresh")) refreshFiles();
    ImGui::SameLine();
    std::size_t total = 0;
    for (const auto& group : files_) total += group.size();
    ImGui::TextDisabled("%zu saved file%s", total, total == 1 ? "" : "s");

    const auto tabs = maxTasPlayers + (files_[0].empty() ? 0 : 1);
    const auto& style = ImGui::GetStyle();
    const float tabWidth = ImGui::CalcTextSize("8 Player TAS").x +
                           2 * style.FramePadding.x + style.ItemInnerSpacing.x;
    const bool compact = tabWidth * tabs > ImGui::GetContentRegionAvail().x;
    if (!ImGui::BeginTabBar("TASPlayerCounts", ImGuiTabBarFlags_FittingPolicyScroll)) return;
    for (std::size_t i = 1; i <= tabs; ++i) {
        const auto count = i > maxTasPlayers ? 0 : i;
        const auto title = count ? std::to_string(count) + " Player TAS" : std::string("Other");
        const auto label = (compact && count ? std::to_string(count) + "P" : title) +
                           "###count" + std::to_string(count);
        const auto flags = requestedFileTab_ == static_cast<int>(count) ? ImGuiTabItemFlags_SetSelected : 0;
        const bool active = ImGui::BeginTabItem(label.c_str(), nullptr, flags);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s (%zu)", title.c_str(), files_[count].size());
        if (active) {
            if (compact && count) ImGui::TextUnformatted(title.c_str());
            renderFileGroup(count);
            ImGui::EndTabItem();
        }
    }
    requestedFileTab_ = -1;
    ImGui::EndTabBar();
}

void BakkesTasPlugin::renderFileGroup(std::size_t count) {
    auto& selectedFile = selectedFiles_[count];
    const auto& group = files_[count];
    if (!count) {
        ImGui::TextWrapped("Could not read the player count for these files.");
    }
    ImGui::BeginChild("TASFiles", ImVec2(0, 220), true);
    if (group.empty()) ImGui::TextDisabled("No runs saved for this player count.");
    for (const auto& file : group) {
        if (ImGui::Selectable(file.stem().string().c_str(), file == selectedFile)) {
            selectedFile = file;
        }
    }
    ImGui::EndChild();
    if (selectedFile.empty()) return;

    ImGui::TextWrapped("Selected: %s", selectedFile.filename().string().c_str());
    if (ImGui::Button("Load")) {
        if (settings_.popups.confirmLoad && session_.isDirty()) {
            requestConfirmation(PendingAction::load, selectedFile);
        } else {
            const auto file = selectedFile;
            enqueue([this, file] { loadTas(file); });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete")) {
        if (settings_.popups.confirmDelete) {
            requestConfirmation(PendingAction::remove, selectedFile);
        } else {
            const auto file = selectedFile;
            enqueue([this, file] { deleteTas(file); });
        }
    }
}
