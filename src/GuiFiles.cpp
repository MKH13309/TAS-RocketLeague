#include "Plugin.h"
#include "GuiLayout.h"
#include "GameMode.h"

namespace {
bool fileShortcut(ImGuiKey key) {
    const auto& io = ImGui::GetIO();
    return io.KeyCtrl && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
           ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
           ImGui::IsKeyPressed(ImGui::GetKeyIndex(key), false);
}
}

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

    folderPicker("Save folder", saveFolder_, false);
    if (ImGui::Button("Save TAS")) {
        saveTas();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("JSON folder: %s", store_.root().string().c_str());
}

bool BakkesTasPlugin::folderPicker(const char* id, JsonStore::Path& folder, bool allowAll) {
    const auto label = [this](const JsonStore::Path& path) {
        return path == store_.root() ? std::string("TAS /") : "TAS / " + store_.relativeName(path);
    };
    const auto preview = folder.empty() ? std::string("All folders") : label(folder);
    bool changed = false;
    if (ImGui::BeginCombo(id, preview.c_str())) {
        if (allowAll && ImGui::Selectable("All folders", folder.empty())) {
            folder.clear();
            changed = true;
        }
        for (const auto& path : folders_) {
            if (ImGui::Selectable(label(path).c_str(), folder == path)) {
                folder = path;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

void BakkesTasPlugin::renderFiles() {
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(width * 0.53f);
    ImGui::InputTextWithHint("##shotSearch", "Search shots or folders", shotSearch_, sizeof(shotSearch_));
    ImGui::SameLine();
    ImGui::Checkbox("Favourites", &favouritesOnly_);
    ImGui::SetNextItemWidth(width * 0.53f);
    folderPicker("##folderFilter", folderFilter_, true);
    sameLineIfFits("New folder");
    if (ImGui::Button("New folder")) {
        newFolderName_.clear();
        ImGui::OpenPopup("Create folder");
    }
    if (!folderFilter_.empty() && folderFilter_ != store_.root()) {
        sameLineIfFits("Delete folder");
        if (ImGui::Button("Delete folder")) {
            if (settings_.popups.confirmDelete)
                requestConfirmation(PendingAction::removeFolder, folderFilter_);
            else
                enqueue([this, folder = folderFilter_] { deleteFolder(folder); });
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only empty folders can be deleted");
    }
    sameLineIfFits("Refresh");
    if (ImGui::Button("Refresh")) refreshFiles();
    if (ImGui::BeginPopup("Create folder")) {
        const auto parent = folderFilter_.empty() ? store_.root() : folderFilter_;
        ImGui::Text("Inside TAS / %s", parent == store_.root() ? "" : store_.relativeName(parent).c_str());
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("Name", &newFolderName_, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Create") || enter) {
            std::string error;
            const auto created = store_.createFolder(parent, newFolderName_, error);
            if (created.empty()) {
                notify(error, true);
            } else {
                folderFilter_ = created;
                shotSearch_[0] = 0;
                favouritesOnly_ = false;
                refreshFiles();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (!cutFile_.empty()) {
        ImGui::TextWrapped("Cut: %s", store_.relativeName(cutFile_).c_str());
        const auto destination = folderFilter_.empty() ? store_.root() : folderFilter_;
        const bool paste = ImGui::Button(destination == store_.root() ? "Paste in TAS root" : "Paste here");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the cut shot here (Ctrl+V)");
        sameLineIfFits("Cancel cut");
        if (ImGui::Button("Cancel cut")) {
            cutFile_.clear();
        } else if (paste || fileShortcut(ImGuiKey_V)) {
            if (cutFile_.parent_path() == destination) {
                notify("Choose a different folder to paste this shot", true);
            } else {
                moveShot(cutGroup_, cutFile_, destination);
                if (cutFile_.empty()) {
                    requestedFileTab_ = static_cast<int>(cutGroup_);
                    favouritesOnly_ = false;
                    notify("Moved " + store_.relativeName(selectedFiles_[cutGroup_]));
                }
            }
        }
    }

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
    bool selectionVisible = false;
    std::size_t visible = 0;
    for (const auto& file : group) {
        if (!store_.matches(file, folderFilter_, shotSearch_)) continue;
        const auto key = store_.relativeName(file);
        const bool favourite = settings_.favourites.contains(key);
        if (favouritesOnly_ && !favourite) continue;
        ++visible;
        ImGui::PushID(key.c_str());
        if (favourite) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.8f, 0.23f, 1.0f));
        const bool clicked = ImGui::SmallButton(favourite ? "[*]" : "[ ]");
        if (favourite) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", favourite ? "Remove favourite" : "Add favourite");
        if (clicked) {
            if (favourite) changeFavourite(file, {});
            else changeFavourite({}, file);
        }
        ImGui::SameLine();
        const auto name = key.substr(0, key.size() - 5);
        if (ImGui::Selectable(name.c_str(), file == selectedFile)) selectedFile = file;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", key.c_str());
        ImGui::PopID();
        if (file == selectedFile && !(clicked && favouritesOnly_)) selectionVisible = true;
    }
    if (!visible) ImGui::TextDisabled(group.empty() ? "No runs saved for this player count." :
        "No matches. Check search, folder and favourites.");
    ImGui::EndChild();
    if (!selectionVisible) return;

    ImGui::TextWrapped("Selected: %s", store_.relativeName(selectedFile).c_str());
    if (ImGui::Button("Load")) {
        if (settings_.popups.confirmLoad && session_.isDirty()) {
            requestConfirmation(PendingAction::load, selectedFile);
        } else {
            const auto file = selectedFile;
            enqueue([this, file] { loadTas(file); });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cut") || fileShortcut(ImGuiKey_X)) {
        cutFile_ = selectedFile;
        cutGroup_ = count;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cut this shot (Ctrl+X), then choose a folder and paste");
    ImGui::SameLine();
    if (ImGui::Button("Delete")) {
        if (settings_.popups.confirmDelete) {
            requestConfirmation(PendingAction::remove, selectedFile);
        } else {
            const auto file = selectedFile;
            enqueue([this, file] { deleteTas(file); });
        }
    }
    auto destination = selectedFile.parent_path();
    if (folderPicker("Move to", destination, false) && destination != selectedFile.parent_path())
        moveShot(count, selectedFile, destination);
}
