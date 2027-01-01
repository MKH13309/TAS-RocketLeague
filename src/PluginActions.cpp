#include "Plugin.h"
#include "GameContext.h"
#include "GameMode.h"
#include "WorldState.h"

#include "bakkesmod/wrappers/GameEvent/ServerWrapper.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace {
int lastFrameIndex(const TasData& tas) {
    if (tas.frames.empty()) {
        return 0;
    }
    return static_cast<int>(std::min(
        tas.frames.size() - 1,
        static_cast<std::size_t>(std::numeric_limits<int>::max())
    ));
}
}

void BakkesTasPlugin::createTas(const std::string& name, int playerCount) {
    if (session_.isRunning()) {
        stopTas();
    }
    TasData tas;
    tas.name = name;
    tas.playerCount = std::clamp(playerCount, 1, static_cast<int>(maxTasPlayers));
    if (const auto* previous = session_.loaded()) {
        tas.replaySpeed = previous->replaySpeed;
        tas.recordSpeed = previous->recordSpeed;
    }

    std::string error;
    if (!WorldState::capture(*gameWrapper, tas, error)) {
        notify(error, true);
        return;
    }
    session_.setTas(std::move(tas), true);
    loadedFile_.clear();
    saveFolder_ = folderFilter_.empty() ? store_.root() : folderFilter_;
    ballTrackLock_.reset(false);
    pendingBallTouchPlayers_ = 0;
    activePlayer_ = 0;
    startFrame_ = 0;
    timelineFirst_ = timelineSpan_ = 0;
    historyTarget_ = 0;
    notify("New TAS captured with " + std::to_string(playerCount) + " car(s)");
}

void BakkesTasPlugin::startTas() {
    const auto* tas = session_.loaded();
    if (!tas) {
        notify("Create or load a TAS first", true);
        return;
    }
    activePlayer_ = std::min<std::size_t>(
        activePlayer_, static_cast<std::size_t>(tas->playerCount - 1)
    );
    if (activePlayer_ > 0 && (tas->recordedPlayers & 1U) == 0) {
        notify("Record and update Player 1 before switching tracks", true);
        return;
    }

    const bool discardedTake = session_.hasPendingTake();
    if (session_.isRunning()) {
        session_.stop();
        world_.setSessionProtection(*gameWrapper, false);
    }
    if (session_.hasPendingTake()) {
        session_.discardTake();
    }
    alternateSpeed_ = false;
    setGameSpeed(1.0f);
    if (discardedTake) {
        notify("Uncommitted take discarded for replay");
    }

    startFrame_ = std::clamp(startFrame_, 0, lastFrameIndex(*tas));
    std::string error;
    if (!WorldState::validate(*gameWrapper, *tas, error)) {
        notify(error, true);
        return;
    }

    TasFrame initial;
    if (startFrame_ != 0) initial = tas->frames[startFrame_];
    const auto* start = startFrame_ == 0 ? nullptr : &initial;
    if (!world_.restore(*gameWrapper, *tas, start, activePlayer_, error)) {
        notify(error, true);
        return;
    }
    ballTrackLock_.reset(!tas->frames.empty());
    pendingBallTouchPlayers_ = 0;
    world_.setSessionProtection(*gameWrapper, true);
    if (!session_.start(static_cast<std::size_t>(startFrame_), activePlayer_)) {
        world_.setSessionProtection(*gameWrapper, false);
        ballTrackLock_.reset(false);
        pendingBallTouchPlayers_ = 0;
        notify("TAS could not be started", true);
        return;
    }

    alternateSpeed_ = false;
    applyModeSpeed();
    const auto player = std::to_string(activePlayer_ + 1);
    if (session_.mode() == RunMode::replaying) {
        notify("Player " + player + " replay started at frame " + std::to_string(startFrame_));
    } else {
        notify("Player " + player + " recording started");
    }
}

void BakkesTasPlugin::stopTas() {
    if (!session_.isRunning() && !session_.hasPendingTake()) {
        world_.setSessionProtection(*gameWrapper, false);
        notify("TAS is already stopped", true);
        return;
    }
    const bool discardedTake = session_.hasPendingTake();
    session_.stop();
    world_.setSessionProtection(*gameWrapper, false);
    ballTrackLock_.reset(false);
    pendingBallTouchPlayers_ = 0;
    if (discardedTake) {
        session_.discardTake();
    }
    alternateSpeed_ = false;
    setGameSpeed(1.0f);
    notify(discardedTake ? "Stopped. Take discarded" : "Replay stopped");
}

void BakkesTasPlugin::updateTas() {
    if (!session_.isRunning() && session_.hasPendingTake() && !session_.pendingFrames()) {
        session_.discardTake();
        notify("No frames were recorded", true);
        return;
    }
    const bool keptTail = session_.keepsTail(activePlayer_);
    if (!session_.commitTake(activePlayer_)) {
        notify("No stopped take is ready to update", true);
        return;
    }
    ballTrackLock_.reset(false);
    pendingBallTouchPlayers_ = 0;
    const auto* tas = session_.loaded();
    startFrame_ = tas ? std::clamp(startFrame_, 0, lastFrameIndex(*tas)) : 0;
    historyTarget_ = static_cast<int>(session_.historyPosition());
    notify(
        "Player " + std::to_string(activePlayer_ + 1) +
        (keptTail ? " take updated (kept later frames for other players)" : " take updated")
    );
}

void BakkesTasPlugin::stopAndUpdate() {
    if (session_.isRunning()) {
        session_.stop();
        world_.setSessionProtection(*gameWrapper, false);
        alternateSpeed_ = false;
        setGameSpeed(1.0f);
    }
    updateTas();
}

void BakkesTasPlugin::undoLastTake() {
    if (session_.isRunning() || session_.hasPendingTake()) {
        notify("Stop and resolve the pending take before using history", true);
        return;
    }
    if (!session_.undoLastTake()) {
        notify("There is no earlier take revision", true);
        return;
    }
    const auto* tas = session_.loaded();
    startFrame_ = tas ? std::clamp(startFrame_, 0, lastFrameIndex(*tas)) : 0;
    historyTarget_ = static_cast<int>(session_.historyPosition());
    notify("Moved back one take");
}

void BakkesTasPlugin::redoLastTake() {
    if (session_.isRunning() || session_.hasPendingTake()) {
        notify("Stop and resolve the pending take before using history", true);
        return;
    }
    if (!session_.redoLastTake()) {
        notify("There is no later take revision", true);
        return;
    }
    const auto* tas = session_.loaded();
    startFrame_ = tas ? std::clamp(startFrame_, 0, lastFrameIndex(*tas)) : 0;
    historyTarget_ = static_cast<int>(session_.historyPosition());
    notify("Moved forward one take");
}

void BakkesTasPlugin::moveHistoryTo(int position) {
    if (session_.isRunning() || session_.hasPendingTake()) {
        notify("Stop and resolve the pending take before changing history", true);
        historyTarget_ = static_cast<int>(session_.historyPosition());
        return;
    }
    const auto maximum = static_cast<int>(std::min(
        session_.historyLength(),
        static_cast<std::size_t>(std::numeric_limits<int>::max())
    ));
    const auto target = std::clamp(position, 0, maximum);
    if (!session_.moveHistoryTo(static_cast<std::size_t>(target))) {
        historyTarget_ = static_cast<int>(session_.historyPosition());
        return;
    }
    const auto* tas = session_.loaded();
    startFrame_ = tas ? std::clamp(startFrame_, 0, lastFrameIndex(*tas)) : 0;
    historyTarget_ = static_cast<int>(session_.historyPosition());
    notify(
        "Take history " + std::to_string(historyTarget_) +
        " of " + std::to_string(session_.historyLength())
    );
}

void BakkesTasPlugin::setDiskLimitMb(std::size_t limitMb) {
    const auto trimmed = session_.setHistoryLimitMb(limitMb);
    const auto applied = session_.historyLimitMb();
    settings_.historyLimitMb = applied;
    historyTarget_ = static_cast<int>(session_.historyPosition());
    std::string message = "History disk limit set to " + std::to_string(applied) + " MB";
    if (trimmed > 0) {
        message += " (trimmed " + std::to_string(trimmed) +
            (trimmed == 1 ? " revision)" : " revisions)");
    }
    std::string error;
    if (!store_.saveSettings(settings_, error)) {
        notify(message + ", but settings save failed: " + error, true);
        return;
    }
    notify(message);
}

void BakkesTasPlugin::toggleSpeed() {
    if (!session_.isRunning()) {
        notify("Start a TAS before changing speed", true);
        return;
    }
    alternateSpeed_ = !alternateSpeed_;
    applyModeSpeed();
    notify(alternateSpeed_ ? "Alternate speed active" : "Mode speed restored");
}

void BakkesTasPlugin::saveTas() {
    const auto* tas = session_.loaded();
    if (!tas) {
        notify("No TAS is loaded", true);
        return;
    }
    if (session_.isRunning() || session_.hasPendingTake()) {
        notify("Use Stop & Update to keep the take, or Stop to discard it", true);
        return;
    }
    std::string error;
    const auto path = store_.save(*tas, error, saveFolder_, &loadedFile_);
    if (path.empty()) {
        notify("Save failed: " + error, true);
        return;
    }
    loadedFile_ = path;
    saveFolder_ = path.parent_path();
    if (!folderFilter_.empty()) folderFilter_ = saveFolder_;
    shotSearch_[0] = 0;
    favouritesOnly_ = false;
    session_.markSaved();
    refreshFiles();
    selectedFiles_[tas->playerCount] = path;
    requestedFileTab_ = tas->playerCount;
    notify("Saved " + store_.relativeName(path));
}

void BakkesTasPlugin::loadTas(const std::filesystem::path& path) {
    if (session_.isRunning()) {
        stopTas();
    }
    std::string error;
    auto tas = store_.load(path, error);
    if (!tas) {
        notify("Load failed: " + error, true);
        return;
    }
    session_.setTas(std::move(*tas), false);
    loadedFile_ = path;
    saveFolder_ = path.parent_path();
    ballTrackLock_.reset(false);
    pendingBallTouchPlayers_ = 0;
    activePlayer_ = 0;
    startFrame_ = 0;
    timelineFirst_ = timelineSpan_ = 0;
    historyTarget_ = 0;
    alternateSpeed_ = false;
    notify("Loaded " + store_.relativeName(path));
}

void BakkesTasPlugin::deleteFolder(const JsonStore::Path& folder) {
    std::string error;
    if (!store_.deleteFolder(folder, error)) {
        notify(error, true);
        return;
    }
    if (folderFilter_ == folder) folderFilter_ = folder.parent_path();
    if (saveFolder_ == folder) saveFolder_ = folder.parent_path();
    refreshFiles();
    notify("Deleted folder " + store_.relativeName(folder));
}

void BakkesTasPlugin::deleteTas(const std::filesystem::path& path) {
    std::string error;
    if (!store_.erase(path, error)) {
        notify("Delete failed: " + error, true);
        return;
    }
    changeFavourite(path, {});
    if (loadedFile_ == path) {
        loadedFile_.clear();
        session_.markDirty();
    }
    refreshFiles();
    notify("Deleted " + store_.relativeName(path));
}

void BakkesTasPlugin::changeFavourite(const JsonStore::Path& oldFile, const JsonStore::Path& newFile) {
    std::string error;
    if (!store_.changeFavourite(settings_, oldFile, newFile, error)) {
        notify("Could not save favourites: " + error, true);
    }
}

void BakkesTasPlugin::moveShot(std::size_t count, JsonStore::Path file, const JsonStore::Path& folder) {
    std::string error;
    const auto target = store_.moveShot(file, folder, error);
    if (target.empty()) {
        notify(error, true);
        return;
    }
    if (cutFile_ == file) cutFile_.clear();
    changeFavourite(file, target);
    if (loadedFile_ == file) {
        loadedFile_ = target;
        saveFolder_ = target.parent_path();
    }
    selectedFiles_[count] = target;
    if (!folderFilter_.empty()) folderFilter_ = target.parent_path();
    shotSearch_[0] = 0;
    refreshFiles();
}

void BakkesTasPlugin::refreshFiles() {
    std::string error;
    files_ = store_.list(error, &folders_);
    const auto& cutGroup = files_[cutGroup_];
    if (!cutFile_.empty() && !std::binary_search(cutGroup.begin(), cutGroup.end(), cutFile_))
        cutFile_.clear();
    if (!std::binary_search(folders_.begin(), folders_.end(), folderFilter_)) folderFilter_.clear();
    for (std::size_t i = 0; i < files_.size(); ++i) {
        const auto& group = files_[i];
        auto& selected = selectedFiles_[i];
        if (!std::binary_search(group.begin(), group.end(), selected)) selected.clear();
    }
    if (!error.empty()) {
        notify("File scan failed: " + error, true);
    }
}

void BakkesTasPlugin::setGameSpeed(float speed) {
    if (!GameMode::isSupported(*gameWrapper)) {
        return;
    }
    auto server = GameContext::server(*gameWrapper);
    if (server) {
        server.SetGameSpeed(std::clamp(speed, 0.01f, 2.0f));
    }
}

void BakkesTasPlugin::applyModeSpeed() {
    const auto* tas = session_.loaded();
    if (!tas || !session_.isRunning()) {
        return;
    }
    const bool replaying = session_.mode() == RunMode::replaying;
    const float normal = replaying ? tas->replaySpeed : tas->recordSpeed;
    const float alternate = replaying ? tas->recordSpeed : tas->replaySpeed;
    setGameSpeed(alternateSpeed_ ? alternate : normal);
}

void BakkesTasPlugin::notify(const std::string& message, bool error) {
    const auto manager = cvarManager;
    gameWrapper->Execute([manager, message, error](GameWrapper* game) {
        manager->log("[TAS] " + message);
        game->Toast("TAS", message, "default", 4.0f, error ? 1 : 0);
    });
}

void BakkesTasPlugin::requestConfirmation(
    PendingAction action,
    std::filesystem::path file
) {
    pendingAction_ = action;
    actionFile_ = std::move(file);
    openConfirmDialog_ = true;
}
