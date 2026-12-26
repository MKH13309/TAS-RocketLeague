#include "Plugin.h"
#include "GuiLayout.h"

#include <algorithm>
#include <limits>

namespace {
constexpr ImU32 movement = IM_COL32(103,143,180,255);
constexpr ImU32 activeMovement = IM_COL32(103,191,181,255);
constexpr ImU32 touch = IM_COL32(237,191,119,255);
constexpr ImU32 input = IM_COL32(198,216,231,255);
constexpr ImU32 white = IM_COL32(245,245,245,255);
constexpr ImU32 outline = IM_COL32(18,18,18,255);

std::string players(unsigned mask, int count) {
    std::string names;
    for (int p = 0; p < count; ++p) {
        if (!(mask & (1U << p))) continue;
        if (!names.empty()) names += ", ";
        names += "P" + std::to_string(p + 1);
    }
    return names.empty() ? "None" : names;
}

const char* status(FrameActivity now, FrameActivity past, unsigned bit) {
    if (now.touch & bit) return "Touch";
    if (now.motion & bit) return "Moving";
    if (now.input & bit) return "Input";
    return (past.motion & bit) ? "Moved" : "Still";
}
}

void BakkesTasPlugin::renderTimeline() {
    const auto* tas = session_.loaded();
    if (!tas) {
        ImGui::TextWrapped("Create a TAS in Controls or load a saved shot from Files.");
        return;
    }
    const int count = tas->playerCount;
    const bool pending = session_.hasPendingTake();
    const bool idle = !session_.isRunning() && !pending;
    const int length = static_cast<int>(std::min<std::size_t>(
        session_.timelineLength(), std::numeric_limits<int>::max()));
    ImGui::TextWrapped("%s  /  %d frames", tas->name.c_str(), length);
    ImGui::TextWrapped("Needs a take: %s", players(~tas->recordedPlayers, count).c_str());
    if (!length && idle) {
        ImGui::TextWrapped("Record P1 in Controls to start the timeline.");
        return;
    }

    const int last = std::max(0, length - 1);
    if (idle) {
        startFrame_ = std::clamp(startFrame_, 0, last);
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##timelineFrame", &startFrame_, 0, last, "Start frame %d");
    }
    const auto cursor = session_.cursor();
    const auto live = pending ? session_.branchFrame() + (session_.pendingFrames() ?
        session_.pendingFrames() - 1 : 0) : (cursor > session_.branchFrame() ? cursor - 1 : cursor);
    int frame = idle ? startFrame_ : static_cast<int>(std::min<std::size_t>(live, last));
    if (!idle) ImGui::Text("%s P%zu  /  Frame %d", pending ?
        (session_.isRunning() ? "Recording" : "Pending") : "Replaying", activePlayer_ + 1, frame);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Zoom");
    for (int size : {0, 600, 120, 30}) {
        const auto label = size ? std::to_string(size) : std::string("Fit");
        sameLineIfFits(label.c_str());
        if (ImGui::RadioButton(label.c_str(), timelineSpan_ == size)) {
            timelineSpan_ = size;
            timelineFirst_ = frame - size / 2;
        }
    }
    if (!length) {
        if (ImGui::Button("Stop (Discard)")) enqueue([this] { stopTas(); });
        return;
    }
    const int span = timelineSpan_ ? std::min(length, timelineSpan_) : length;
    if (frame < timelineFirst_ || frame >= timelineFirst_ + span)
        timelineFirst_ = frame - span / 2;
    timelineFirst_ = std::clamp(timelineFirst_, 0, length - span);
    const int first = timelineFirst_;
    const int end = first + span;
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float font = ImGui::GetTextLineHeight();
    const float row = font + 12.f;
    const float left = origin.x + ImGui::CalcTextSize("P8  No take").x + 17.f;
    const float right = origin.x + width - 2.f;
    const float plot = right - left;
    if (plot < 40.f) {
        ImGui::TextWrapped("Widen the panel to see the timeline.");
        return;
    }
    const float top = origin.y + font + 7.f;
    const float bottom = top + row * count;
    const auto xAt = [&](double value) {
        return left + static_cast<float>((value - first) * plot / span);
    };
    ImGui::InvisibleButton("##timelineGrid", {width, bottom - origin.y});
    const auto mouse = ImGui::GetMousePos();
    const bool hover = ImGui::IsItemHovered();
    const int pointed = first + static_cast<int>(std::clamp(
        (mouse.x - left) / plot, 0.f, 1.f) * (span - 1.0e-6));
    if (idle && ImGui::IsItemActive()) {
        if (mouse.y >= top && mouse.y < bottom && ImGui::IsMouseClicked(0))
            activePlayer_ = static_cast<std::size_t>((mouse.y - top) / row);
        if (mouse.x >= left) frame = startFrame_ = pointed;
    }

    const auto now = session_.timelineActivity(frame, frame + 1);
    const auto past = session_.timelineActivity(0, frame);
    // Aggregate every frame, including brief inputs and single-tick touches.
    // Bound the vertex count for BakkesMod's 16-bit ImGui draw lists.
    const int bins = std::min({span, static_cast<int>(plot), 384});
    std::array<FrameActivity, 384> activity{};
    const auto boundary = [&](int i) { return first + static_cast<int>(1LL * i * span / bins); };
    for (int i = 0; i < bins; ++i)
        activity[i] = session_.timelineActivity(boundary(i), boundary(i + 1));

    auto* draw = ImGui::GetWindowDrawList();
    const auto text = ImGui::GetColorU32(ImGuiCol_Text);
    const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const auto background = IM_COL32(29,40,53,255);
    const auto selected = IM_COL32(36,78,80,255);
    const auto cell = [&](int i) { return xAt(boundary(i)); };
    for (int p = 0; p < count; ++p) {
        const unsigned bit = 1U << p;
        const bool active = static_cast<std::size_t>(p) == activePlayer_;
        const bool recorded = (tas->recordedPlayers & bit) != 0;
        const float y = top + row * p;
        const auto label = "P" + std::to_string(p + 1);
        const char* state = active && pending ? "Take" :
            (recorded ? status(now, past, bit) : "No take");
        if (active) draw->AddRectFilled({origin.x,y+1}, {left-3,y+row-1}, selected, 3);
        draw->AddText({origin.x+4,y+6}, active || recorded ? text : muted, label.c_str());
        draw->AddText({origin.x+ImGui::CalcTextSize("P8").x+11,y+6},
                      recorded || active ? text : muted, state);
        draw->AddRectFilled({left,y+2}, {right,y+row-2}, background, 2);
        // Merge neighbouring intervals to avoid seams at high zoom.
        const auto paint = [&](unsigned char FrameActivity::*signal, float a, float b, ImU32 color) {
            for (int i = 0; i < bins;) {
                if (!((activity[i].*signal) & bit)) { ++i; continue; }
                const int start = i++;
                while (i < bins && ((activity[i].*signal) & bit)) ++i;
                draw->AddRectFilled({cell(start), y+a}, {cell(i), y+b}, color);
            }
        };
        paint(&FrameActivity::motion, 6, row-9, active ? activeMovement : movement);
        paint(&FrameActivity::input, row-7, row-4, input);
        paint(&FrameActivity::touch, 2, row-2, touch);
    }

    const float tickWidth = ImGui::CalcTextSize(std::to_string(end-1).c_str()).x + 24;
    const int ticks = std::min(span-1, static_cast<int>(plot / tickWidth));
    for (int i = 0; i <= ticks; ++i) {
        const int tick = first + static_cast<int>(1LL * i * (span-1) / std::max(1,ticks));
        const auto label = std::to_string(tick);
        const float x = xAt(tick + .5);
        const float w = ImGui::CalcTextSize(label.c_str()).x;
        draw->AddText({std::max(left, std::min(right-w,x-w/2)),origin.y}, muted, label.c_str());
        draw->AddLine({x,top-4}, {x,bottom}, IM_COL32(205,205,205,48));
    }
    const float head = xAt(frame + .5);
    draw->AddLine({head,top-3}, {head,bottom}, white, 1.5f);
    draw->AddTriangleFilled({head-4,top-5},{head+4,top-5},{head,top+1}, white);
    for (int p = 0; p < count; ++p) {
        if (!(now.touch & (1U << p))) continue;
        const float y = top + row * (p + .5f);
        draw->AddRectFilled({head-4,y-5},{head+4,y+5},outline);
        draw->AddRectFilled({head-3,y-4},{head+3,y+4},touch);
    }
    if (hover && mouse.x >= left) {
        const auto sample = session_.timelineActivity(pointed, pointed + 1);
        draw->AddLine({mouse.x,top}, {mouse.x,bottom}, IM_COL32(255,255,255,110));
        ImGui::SetTooltip("Frame %d\nMoving: %s\nInput: %s\nBall touch: %s", pointed,
            players(sample.motion,count).c_str(), players(sample.input,count).c_str(),
            players(sample.touch,count).c_str());
    }
    if (!idle) {
        if (ImGui::Button("Stop (Discard)")) enqueue([this] { stopTas(); });
        if (pending) {
            sameLineIfFits("Stop & Update");
            if (ImGui::Button("Stop & Update")) enqueue([this] { stopAndUpdate(); });
        }
    }
}
