#include "Plugin.h"

#include <algorithm>
#include <limits>
#include <string>

namespace {
const char* modeName(RunMode mode) {
    switch (mode) {
        case RunMode::replaying:
            return "Replaying";
        case RunMode::recording:
            return "Recording";
        default:
            return "Stopped";
    }
}

bool actionButton(const char* label, bool enabled) {
    if (!enabled) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
    const bool pressed = ImGui::Button(label);
    if (!enabled) ImGui::PopStyleVar();
    return enabled && pressed;
}

// Wrap controls only when the BakkesMod panel is narrow.
void sameLineIfFits(const char* label) {
    const auto& style = ImGui::GetStyle();
    const float end = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    const float size = style.ItemSpacing.x + ImGui::CalcTextSize(label).x +
                       style.FramePadding.x * 2;
    if (ImGui::GetItemRectMax().x + size <= end) ImGui::SameLine();
}
}

void BakkesTasPlugin::renderTracks(const TasData& tas, bool selectable) {
    const bool canSwitch = selectable && !session_.isRunning() && !session_.hasPendingTake();
    if (canSwitch) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Record as");
        ImGui::SameLine();
        ImGui::BeginGroup();
        const auto& style = ImGui::GetStyle();
        const float carWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                               ImGui::CalcTextSize("P8").x + style.ItemSpacing.x;
        const int fit = std::max(1, static_cast<int>(
            (ImGui::GetContentRegionAvail().x + style.ItemSpacing.x) / carWidth));
        const int rows = (tas.playerCount + fit - 1) / fit;
        const int columns = (tas.playerCount + rows - 1) / rows;
        for (int i = 0; i < tas.playerCount; ++i) {
            const auto label = "P" + std::to_string(i + 1);
            if (i % columns) ImGui::SameLine();
            if (ImGui::RadioButton(label.c_str(), activePlayer_ == static_cast<std::size_t>(i))) {
                activePlayer_ = static_cast<std::size_t>(i);
            }
        }
        ImGui::EndGroup();
    } else {
        ImGui::Text("Player %d of %d", static_cast<int>(activePlayer_ + 1), tas.playerCount);
    }
    std::string recorded;
    for (int i = 0; i < tas.playerCount; ++i) {
        if (tas.recordedPlayers & (1U << i)) {
            if (!recorded.empty()) recorded += ", ";
            recorded += "P" + std::to_string(i + 1);
        }
    }
    ImGui::TextDisabled("Recorded: %s", recorded.empty() ? "None" : recorded.c_str());
}

void BakkesTasPlugin::renderControls() {
    auto* tas = session_.loaded();
    const bool running = session_.isRunning();
    const bool pending = session_.hasPendingTake();
    const bool idle = !running && !pending;
    if (tas) {
        ImGui::TextWrapped("TAS session: %s%s", tas->name.c_str(), session_.isDirty() ? " *" : "");
    } else {
        ImGui::TextUnformatted("TAS session");
    }
    ImGui::Separator();
    if (actionButton("New TAS", idle)) openNewDialog_ = true;
    if (!tas) {
        ImGui::TextWrapped("Create a TAS in an offline session or load a run from Files.");
        return;
    }
    const bool needsFirst = activePlayer_ && !(tas->recordedPlayers & 1U);
    const auto startLabel = tas->playerCount > 1 ? "Start P" + std::to_string(activePlayer_ + 1) : "Start";
    sameLineIfFits(startLabel.c_str());
    if (actionButton(startLabel.c_str(), idle && !needsFirst)) enqueue([this] { startTas(); });
    sameLineIfFits("Stop (Discard)");
    if (actionButton("Stop (Discard)", !idle)) enqueue([this] { stopTas(); });
    sameLineIfFits("Stop & Update");
    if (actionButton("Stop & Update", pending)) enqueue([this] { stopAndUpdate(); });
    sameLineIfFits("Save TAS");
    if (actionButton("Save TAS", idle)) saveTas();

    ImGui::Spacing();
    if (tas->playerCount > 1) {
        renderTracks(*tas, true);
        if (needsFirst) ImGui::TextWrapped("Record P1 and use Stop & Update first.");
        ImGui::Spacing();
    }
    const auto mode = session_.mode();
    ImGui::Text("Status: %s", modeName(mode));
    ImGui::Text("Frames: %zu", tas->frames.size());
    ImGui::Text("Pending: %zu", session_.pendingFrames());
    if (mode == RunMode::replaying) {
        const auto progress = "Frame " + std::to_string(session_.cursor());
        ImGui::ProgressBar(static_cast<float>(session_.cursor()) / tas->frames.size(),
                           ImVec2(-1, 0), progress.c_str());
    } else if (mode == RunMode::recording && !tas->frames.empty()) {
        ImGui::TextDisabled("Ball path: %s", ballTrackLock_.released ? "Live" : "Following replay");
    }

    const auto maxFrameValue = tas->frames.empty()
        ? std::size_t{0}
        : std::min(tas->frames.size() - 1, static_cast<std::size_t>(std::numeric_limits<int>::max()));
    const auto maxStartFrame = static_cast<int>(maxFrameValue);
    startFrame_ = std::clamp(startFrame_, 0, maxStartFrame);

    ImGui::Spacing();
    if (maxStartFrame > 0) ImGui::SliderInt("Start frame", &startFrame_, 0, maxStartFrame, "%d");

    const auto historyLengthValue = std::min(
        session_.historyLength(),
        static_cast<std::size_t>(std::numeric_limits<int>::max())
    );
    const auto historyLength = static_cast<int>(historyLengthValue);
    const auto limitMb = session_.historyLimitMb();
    if (historyLength > 0) {
        historyTarget_ = std::clamp(historyTarget_, 0, historyLength);
        if (!idle) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
        ImGui::SliderInt("Take history", &historyTarget_, 0, historyLength, "%d");
        if (!idle) {
            ImGui::PopStyleVar();
            historyTarget_ = static_cast<int>(session_.historyPosition());
        } else if (ImGui::IsItemDeactivatedAfterEdit()) {
            const auto target = historyTarget_;
            enqueue([this, target] { moveHistoryTo(target); });
        }
        if (actionButton("Undo", session_.canUndo())) enqueue([this] { undoLastTake(); });
        ImGui::SameLine();
        if (actionButton("Redo", session_.canRedo())) enqueue([this] { redoLastTake(); });
        const auto statusProbe =
            "Revision 000 / 000, 000.00 MB disk (" + std::to_string(limitMb) + " MB limit)";
        sameLineIfFits(statusProbe.c_str());
    }
    ImGui::TextDisabled(
        "Revision %zu / %zu, %.2f MB disk (%zu MB limit)",
        session_.historyPosition(),
        session_.historyLength(),
        session_.historyDiskBytes() / (1024.0 * 1024.0),
        limitMb
    );

    ImGui::TextDisabled("Temp files: %zu MB reserved (all takes)",
        tas->frames.reservedBytes() / (1024 * 1024));

    ImGui::Spacing();
    if (ImGui::SliderFloat("Replay speed", &tas->replaySpeed, 0.05f, 1.0f, "%.2fx")) {
        session_.markDirty();
        if (session_.isRunning()) {
            enqueue([this] { applyModeSpeed(); });
        }
    }
    if (ImGui::SliderFloat("Record speed", &tas->recordSpeed, 0.05f, 1.0f, "%.2fx")) {
        session_.markDirty();
        if (session_.isRunning()) {
            enqueue([this] { applyModeSpeed(); });
        }
    }
    if (actionButton("Toggle replay / record speed", running)) {
        enqueue([this] { toggleSpeed(); });
    }
}
