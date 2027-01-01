#include "TasSession.h"

#include <algorithm>
#include <utility>

void TasSession::setTas(TasData tas, bool dirty) {
    stop();
    tas.playerCount = std::clamp(tas.playerCount, 1, static_cast<int>(maxTasPlayers));
    tas.recordedPlayers &= (1U << tas.playerCount) - 1U;
    tas_ = std::move(tas);
    dirty_ = dirty;
    take_.clear();
    undoStack_.clear();
    redoStack_.clear();
    recordingStarted_ = false;
    takeBallDiverged_ = false;
    takePlayer_ = 0;
}

void TasSession::clear() {
    stop();
    tas_.reset();
    cursor_ = branchFrame_ = 0;
    takePlayer_ = 0;
    replayFrame_ = {};
    take_.clear();
    undoStack_.clear();
    redoStack_.clear();
    dirty_ = false;
    recordingStarted_ = false;
    takeBallDiverged_ = false;
}

bool TasSession::start(std::size_t startFrame, std::size_t playerIndex) {
    if (!tas_ || mode_ != RunMode::idle || recordingStarted_) {
        return false;
    }
    cursor_ = tas_->frames.empty()
        ? 0
        : std::min(startFrame, tas_->frames.size() - 1);
    branchFrame_ = cursor_;
    takePlayer_ = std::min(playerIndex, static_cast<std::size_t>(tas_->playerCount - 1));
    take_ = tas_->frames.newTake();
    mode_ = tas_->frames.empty() ? RunMode::recording : RunMode::replaying;
    recordingStarted_ = mode_ == RunMode::recording;
    takeBallDiverged_ = tas_->frames.empty();
    return true;
}

void TasSession::stop() {
    mode_ = RunMode::idle;
}

TasSession::TickDecision TasSession::advance(
    const ControllerInput& input,
    const TriggerSettings& triggers
) {
    if (!tas_ || mode_ == RunMode::idle) {
        return {};
    }
    if (mode_ == RunMode::recording) {
        return {nullptr, true, false};
    }

    const auto liveInput = InputFrame::capture(input);
    if (triggers.matches(liveInput) || cursor_ >= tas_->frames.size()) {
        beginRecording();
        return {nullptr, true, true};
    }

    replayFrame_ = tas_->frames[cursor_];
    ++cursor_;
    return {&replayFrame_, false, false};
}

void TasSession::appendRecordedFrame(TasFrame frame, bool ballDiverged) {
    if (mode_ == RunMode::recording && recordingStarted_) {
        if (ballDiverged || frame.ballTouchedBy(takePlayer_)) {
            takeBallDiverged_ = true;
        }
        take_.push_back(std::move(frame));
    }
}

bool TasSession::keepsTail(std::size_t playerIndex) const {
    if (!tas_ || tas_->playerCount <= 1 || takeBallDiverged_ ||
        playerIndex >= static_cast<std::size_t>(tas_->playerCount)) {
        return false;
    }
    if ((take_.activity(0, take_.size()).touch & (1U << playerIndex)) != 0) {
        return false;
    }
    const auto branch = std::min(branchFrame_, tas_->frames.size());
    const auto end = branch + take_.size();
    if (end >= tas_->frames.size()) {
        return false;
    }
    const auto tail = tas_->frames.activity(end, tas_->frames.size());
    const unsigned int otherMask =
        ((1U << tas_->playerCount) - 1U) & ~(1U << playerIndex);
    return ((tail.input | tail.touch) & otherMask) != 0;
}

bool TasSession::commitTake(std::size_t playerIndex) {
    if (!tas_ || mode_ != RunMode::idle || !recordingStarted_ || take_.empty() ||
        playerIndex >= static_cast<std::size_t>(tas_->playerCount)) {
        return false;
    }

    const auto branch = std::min(branchFrame_, tas_->frames.size());
    HistoryEntry history;
    history.branchFrame = branch;
    // Keep later frames only for non-divergent multi-car punch-ins when
    // another car still has inputs or ball touches after this take.
    const auto remaining = tas_->frames.size() - branch;
    history.currentLength = keepsTail(playerIndex)
        ? std::min(remaining, take_.size())
        : remaining;
    history.alternateRecordedPlayers = tas_->recordedPlayers | (1U << playerIndex);
    history.alternateFrames = std::move(take_);
    exchangeFrames(history);
    undoStack_.push_back(std::move(history));
    redoStack_.clear();
    take_.clear();
    trimHistory();
    recordingStarted_ = false;
    takeBallDiverged_ = false;
    dirty_ = true;
    cursor_ = 0;
    branchFrame_ = 0;
    return true;
}

bool TasSession::undoLastTake() {
    return swapHistory(undoStack_, redoStack_);
}

bool TasSession::redoLastTake() {
    return swapHistory(redoStack_, undoStack_);
}

bool TasSession::moveHistoryTo(std::size_t position) {
    if (isRunning() || hasPendingTake()) return false;
    const auto target = std::min(position, historyLength());
    bool changed = false;
    while (undoStack_.size() > target) {
        changed = undoLastTake() || changed;
    }
    while (undoStack_.size() < target && !redoStack_.empty()) {
        changed = redoLastTake() || changed;
    }
    return changed;
}

void TasSession::discardTake() {
    if (mode_ != RunMode::idle) {
        return;
    }
    take_.clear();
    recordingStarted_ = false;
    takeBallDiverged_ = false;
    cursor_ = 0;
    branchFrame_ = 0;
}

std::size_t TasSession::setHistoryLimitMb(std::size_t limitMb) {
    const auto clamped = std::clamp(limitMb, minHistoryLimitMb, maxHistoryLimitMb);
    historyLimitBytes_ = clamped * bytesPerMb_;
    return trimHistory();
}

void TasSession::markDirty() {
    dirty_ = true;
}

void TasSession::markSaved() {
    dirty_ = false;
}

TasData* TasSession::loaded() {
    return tas_ ? &*tas_ : nullptr;
}

const TasData* TasSession::loaded() const {
    return tas_ ? &*tas_ : nullptr;
}

RunMode TasSession::mode() const {
    return mode_;
}

bool TasSession::isRunning() const {
    return mode_ != RunMode::idle;
}

bool TasSession::hasPendingTake() const {
    return recordingStarted_;
}

bool TasSession::canUndo() const {
    return mode_ == RunMode::idle && !recordingStarted_ && !undoStack_.empty();
}

bool TasSession::canRedo() const {
    return mode_ == RunMode::idle && !recordingStarted_ && !redoStack_.empty();
}

bool TasSession::isDirty() const {
    return dirty_;
}

std::size_t TasSession::cursor() const {
    return cursor_;
}

std::size_t TasSession::branchFrame() const {
    return branchFrame_;
}

std::size_t TasSession::pendingFrames() const {
    return take_.size();
}

std::size_t TasSession::timelineLength() const {
    if (!tas_) return 0;
    if (take_.empty()) return tas_->frames.size();
    const auto end = branchFrame_ + take_.size();
    return keepsTail(takePlayer_) ? tas_->frames.size() : end;
}

// Show a pending take exactly as it would appear after Stop & Update.
FrameActivity TasSession::timelineActivity(std::size_t first, std::size_t end) const {
    if (!tas_ || first >= end) return {};
    if (take_.empty()) return tas_->frames.activity(first, end);
    auto result = tas_->frames.activity(first, std::min(end, branchFrame_));
    if (end > branchFrame_) {
        result.include(take_.activity(std::max(first, branchFrame_) - branchFrame_, end - branchFrame_));
        if (keepsTail(takePlayer_))
            result.include(tas_->frames.activity(std::max(first, branchFrame_ + take_.size()), end));
    }
    return result;
}

std::optional<std::size_t> TasSession::firstActivity(std::size_t player, Signal signal) const {
    if (!tas_ || player >= static_cast<std::size_t>(tas_->playerCount)) return std::nullopt;
    const auto contains = [&](std::size_t first, std::size_t end) {
        const auto activity = timelineActivity(first, end);
        const auto mask = signal == Signal::motion ? activity.motion : activity.input;
        return (mask & (1U << player)) != 0;
    };
    std::size_t first = 0;
    auto end = timelineLength();
    if (!contains(first, end)) return std::nullopt;
    while (end - first > 1) {
        const auto mid = first + (end - first) / 2;
        if (contains(first, mid)) end = mid;
        else first = mid;
    }
    return first;
}

std::size_t TasSession::historyPosition() const {
    return undoStack_.size();
}

std::size_t TasSession::historyLength() const {
    return undoStack_.size() + redoStack_.size();
}

std::size_t TasSession::historyDiskBytes() const {
    const auto bytes = [](const auto& stack) {
        std::size_t result = 0;
        for (const auto& entry : stack) {
            result += entry.alternateFrames.storageBytes();
        }
        return result;
    };
    return bytes(undoStack_) + bytes(redoStack_);
}

std::size_t TasSession::historyLimitMb() const {
    return historyLimitBytes_ / bytesPerMb_;
}

void TasSession::beginRecording() {
    branchFrame_ = cursor_;
    take_ = tas_->frames.newTake();
    recordingStarted_ = true;
    takeBallDiverged_ = cursor_ >= tas_->frames.size();
    mode_ = RunMode::recording;
}

bool TasSession::swapHistory(
    std::deque<HistoryEntry>& from,
    std::deque<HistoryEntry>& to
) {
    if (!tas_ || mode_ != RunMode::idle || recordingStarted_ || from.empty()) {
        return false;
    }

    auto history = std::move(from.back());
    from.pop_back();
    exchangeFrames(history);
    to.push_back(std::move(history));
    dirty_ = true;
    cursor_ = 0;
    branchFrame_ = 0;
    return true;
}

void TasSession::exchangeFrames(HistoryEntry& entry) {
    auto& frames = tas_->frames;
    auto& replacement = entry.alternateFrames;
    const auto length = replacement.size();
    frames.exchange(entry.branchFrame, entry.currentLength, replacement);
    entry.currentLength = length;
    std::swap(tas_->recordedPlayers, entry.alternateRecordedPlayers);
}

std::size_t TasSession::trimHistory() {
    std::size_t total = historyDiskBytes();
    std::size_t trimmed = 0;
    while (undoStack_.size() > 1 && total > historyLimitBytes_) {
        total -= undoStack_.front().alternateFrames.storageBytes();
        undoStack_.pop_front();
        ++trimmed;
    }
    while (!redoStack_.empty() && total > historyLimitBytes_) {
        total -= redoStack_.front().alternateFrames.storageBytes();
        redoStack_.pop_front();
        ++trimmed;
    }
    return trimmed;
}
