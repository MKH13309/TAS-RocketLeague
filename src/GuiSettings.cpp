#include "Plugin.h"
#include <algorithm>

void BakkesTasPlugin::renderPluginSettings() {
    auto& trigger = settings_.triggers;
    ImGui::TextWrapped("Selected inputs leave replay and begin a new recording branch.");
    ImGui::Separator();
    ImGui::Checkbox("Throttle", &trigger.throttle);
    ImGui::SameLine();
    ImGui::Checkbox("Steer", &trigger.steer);
    ImGui::SameLine();
    ImGui::Checkbox("Pitch", &trigger.pitch);
    ImGui::Checkbox("Yaw", &trigger.yaw);
    ImGui::SameLine();
    ImGui::Checkbox("Roll", &trigger.roll);
    ImGui::Checkbox("Jump", &trigger.jump);
    ImGui::SameLine();
    ImGui::Checkbox("Boost", &trigger.boost);
    ImGui::SameLine();
    ImGui::Checkbox("Handbrake", &trigger.handbrake);
    ImGui::SliderFloat("Analog threshold", &trigger.analogThreshold, 0.01f, 0.95f, "%.2f");

    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Popup Settings")) {
        auto& popup = settings_.popups;
        ImGui::Checkbox("Confirm replacing a TAS", &popup.confirmNew);
        ImGui::Checkbox("Confirm loading over changes", &popup.confirmLoad);
        ImGui::Checkbox("Confirm updating a take", &popup.confirmUpdate);
        ImGui::Checkbox("Confirm deleting a file", &popup.confirmDelete);
    }

    ImGui::Spacing();
    if (!editingLimit_) draftLimit_ = static_cast<int>(session_.historyLimitMb());
    if (ImGui::InputInt("History disk limit (MB)", &draftLimit_, 128, 1024)) {
        editingLimit_ = true;
        draftLimit_ = std::clamp(draftLimit_,
            static_cast<int>(minHistoryLimitMb), static_cast<int>(maxHistoryLimitMb));
    }
    ImGui::TextDisabled("Save Settings applies the limit and trims older revisions.");
    ImGui::Spacing();
    const auto& update = updater_.status();
    ImGui::Text("TAS " TAS_VERSION " updates");
    ImGui::Separator();
    ImGui::TextWrapped("%s", update.message.c_str());
    if (!updater_.busy() && !update.installed) {
        if (ImGui::Button("Check now")) updater_.start(false);
        if (update.available) {
            ImGui::SameLine();
            if (ImGui::Button("Install update")) updater_.start(true);
        }
    }
    if (ImGui::Checkbox("Check GitHub Releases on load", &settings_.checkUpdates) &&
        !settings_.checkUpdates) settings_.autoInstall = false;
    if (settings_.checkUpdates) {
        ImGui::Checkbox("Automatically install newer releases", &settings_.autoInstall);
        ImGui::TextDisabled("Takes effect after restart. Previous DLL saved as TAS.dll.bak.");
    }
    ImGui::Spacing();
    if (ImGui::Button("Save Settings")) {
        editingLimit_ = false;
        if (session_.historyLimitMb() != static_cast<std::size_t>(draftLimit_)) {
            enqueue([this, limitMb = static_cast<std::size_t>(draftLimit_)] { setDiskLimitMb(limitMb); });
            return;
        }
        std::string error;
        if (store_.saveSettings(settings_, error)) {
            notify("Settings saved");
        } else {
            notify("Settings save failed: " + error, true);
        }
    }
}
