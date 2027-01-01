#pragma once

#include "Model.h"

#include <cstddef>
#include <deque>
#include <optional>
#include <vector>

class TasSession {
public:
    struct TickDecision {
        const TasFrame* replayFrame{};
        bool recordFrame{};
        bool beganRecording{};
    };

    void setTas(TasData tas, bool dirty);
    void clear();
    bool start(std::size_t startFrame = 0, std::size_t playerIndex = 0);
    void stop();
    TickDecision advance(const ControllerInput& input, const TriggerSettings& triggers);
    void appendRecordedFrame(TasFrame frame, bool ballDiverged = false);
    bool keepsTail(std::size_t playerIndex) const;
    bool commitTake(std::size_t playerIndex = 0);
    bool undoLastTake();
    bool redoLastTake();
    bool moveHistoryTo(std::size_t position);
    void discardTake();
    std::size_t setHistoryLimitMb(std::size_t limitMb);
    void markDirty();
    void markSaved();

    TasData* loaded();
    const TasData* loaded() const;
    RunMode mode() const;
    bool isRunning() const;
    bool hasPendingTake() const;
    bool canUndo() const;
    bool canRedo() const;
    bool isDirty() const;
    std::size_t cursor() const;
    std::size_t branchFrame() const;
    std::size_t pendingFrames() const;
    std::size_t timelineLength() const;
    FrameActivity timelineActivity(std::size_t first, std::size_t end) const;
    enum class Signal { motion, input };
    std::optional<std::size_t> firstActivity(std::size_t player, Signal signal) const;
    std::size_t historyPosition() const;
    std::size_t historyLength() const;
    std::size_t historyDiskBytes() const;
    std::size_t historyLimitMb() const;

private:
    struct HistoryEntry {
        std::size_t branchFrame{};
        std::size_t currentLength{};
        unsigned int alternateRecordedPlayers{};
        DiskFrames alternateFrames;
    };

    static constexpr std::size_t bytesPerMb_ = 1024ULL * 1024ULL;
    std::size_t historyLimitBytes_{defaultHistoryLimitMb * bytesPerMb_};
    std::optional<TasData> tas_;
    RunMode mode_{RunMode::idle};
    std::size_t cursor_{};
    std::size_t branchFrame_{};
    std::size_t takePlayer_{};
    DiskFrames take_;
    TasFrame replayFrame_;
    std::deque<HistoryEntry> undoStack_;
    std::deque<HistoryEntry> redoStack_;
    bool recordingStarted_{};
    bool takeBallDiverged_{};
    bool dirty_{};

    void beginRecording();
    bool swapHistory(std::deque<HistoryEntry>& from, std::deque<HistoryEntry>& to);
    void exchangeFrames(HistoryEntry& entry);
    std::size_t trimHistory();
};
