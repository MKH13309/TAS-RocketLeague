#include "Plugin.h"
#include "GameContext.h"
#include "GameMode.h"
#include "WorldState.h"

#include "bakkesmod/wrappers/GameObject/BallWrapper.h"

#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>

namespace {
struct BallCarTouchParams {
    std::uintptr_t hitCar{};
    unsigned char hitType{};
};
}

BAKKESMOD_PLUGIN(
    BakkesTasPlugin,
    "TAS",
    TAS_VERSION,
    PLUGINTYPE_FREEPLAY | PLUGINTYPE_CUSTOM_TRAINING
)

void BakkesTasPlugin::onLoad() {
    const auto dataFolder = gameWrapper->GetDataFolder();
    const auto root = dataFolder / "TAS";
    const auto legacyRoot = dataFolder / "BakkesTAS";
    std::error_code migrationError;
    if (!std::filesystem::exists(root) && std::filesystem::exists(legacyRoot)) {
        std::filesystem::copy(
            legacyRoot,
            root,
            std::filesystem::copy_options::recursive,
            migrationError
        );
    }

    std::string error;
    store_.setRoot(root);
    if (!store_.initialize(error)) {
        notify("Storage initialization failed: " + error, true);
    }
    if (auto savedSettings = store_.loadSettings(error)) {
        settings_ = *savedSettings;
    } else if (!error.empty()) {
        notify("Settings could not be loaded: " + error, true);
    }
    session_.setHistoryLimitMb(settings_.historyLimitMb);

    if (settings_.checkUpdates) updater_.start(settings_.autoInstall);
    refreshFiles();
    registerCommands();
    gameWrapper->HookEventWithCaller<CarWrapper>(
        "Function TAGame.Car_TA.SetVehicleInput",
        [this](CarWrapper car, void* params, std::string eventName) {
            try { handleInput(car, params, eventName); }
            catch (const StorageError& error) { storageFailure(error); }
        }
    );
    gameWrapper->HookEventWithCallerPost<BallWrapper>(
        "Function TAGame.Ball_TA.OnCarTouch",
        [this](BallWrapper ball, void* params, std::string) {
            try { handleBallTouch(ball, params); }
            catch (const StorageError& error) { storageFailure(error); }
        }
    );
    const auto onExplode = [this](BallWrapper ball, void*, std::string eventName) {
        handleBallExploded(ball, eventName);
    };
    gameWrapper->HookEventWithCallerPost<BallWrapper>("Function TAGame.Ball_TA.Explode", onExplode);
    gameWrapper->HookEventWithCallerPost<BallWrapper>("Function TAGame.Ball_TA.DoExplode", onExplode);
    gameWrapper->HookEventWithCallerPost<BallWrapper>(
        "Function TAGame.Ball_TA.EventHitGoal",
        [this](BallWrapper ball, void*, std::string eventName) {
            std::lock_guard<std::recursive_mutex> lock(stateMutex_);
            if (!ball || !session_.isRunning()) {
                return;
            }
            const auto loc = ball.GetLocation();
            cvarManager->log(
                "[TAS] EventHitGoal (" + eventName +
                ") hidden=" + std::to_string(ball.GetbHidden() != 0) +
                " hiddenSelf=" + std::to_string(ball.GetbHiddenSelf() != 0) +
                " endHidden=" + std::to_string(ball.GetbEndOfGameHidden() != 0) +
                " fadeOut=" + std::to_string(ball.GetbFadeOut() != 0) +
                " frozen=" + std::to_string(ball.GetbFrozen() != 0) +
                " sleep=" + std::to_string(ball.GetRBState().bSleeping != 0) +
                " loc=(" + std::to_string(loc.X) + "," +
                std::to_string(loc.Y) + "," + std::to_string(loc.Z) + ")"
            );
        }
    );
    const auto onBallReset = [this](const std::string&) {
        handleBallReset();
    };
    gameWrapper->HookEvent("Function TAGame.GameEvent_Soccar_TA.StartNewRound", onBallReset);
    gameWrapper->HookEvent("Function TAGame.GameEvent_TrainingEditor_TA.StartNewRound", onBallReset);
    gameWrapper->HookEvent("Function TAGame.GameEvent_Tutorial_TA.StartNewRound", onBallReset);
    gameWrapper->HookEvent("Function TAGame.GameEvent_Soccar_TA.ResetBalls", onBallReset);
    gameWrapper->HookEvent("Function TAGame.GameEvent_TrainingEditor_TA.ResetBalls", onBallReset);
    gameWrapper->HookEvent("Function TAGame.GameEvent_Tutorial_TA.ResetBalls", onBallReset);
    const auto stopOnDestroy = [this](const std::string&) {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        if (session_.isRunning()) {
            stopTas();
        }
    };
    gameWrapper->HookEvent("Function TAGame.GameEvent_Tutorial_TA.Destroyed", stopOnDestroy);
    gameWrapper->HookEvent("Function TAGame.GameEvent_Soccar_TA.Destroyed", stopOnDestroy);
    notify("TAS loaded");
}

void BakkesTasPlugin::onUnload() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    // Release every mapped take on unload, even if the plugin object stays alive.
    session_.clear();
    updater_.wait();
    world_.setSessionProtection(*gameWrapper, false);
    world_.onBallReset(*gameWrapper);
    setGameSpeed(1.0f);
    gameWrapper->UnhookEvent("Function TAGame.Car_TA.SetVehicleInput");
    gameWrapper->UnhookEventPost("Function TAGame.Ball_TA.OnCarTouch");
    gameWrapper->UnhookEventPost("Function TAGame.Ball_TA.Explode");
    gameWrapper->UnhookEventPost("Function TAGame.Ball_TA.DoExplode");
    gameWrapper->UnhookEventPost("Function TAGame.Ball_TA.EventHitGoal");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Soccar_TA.StartNewRound");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_TrainingEditor_TA.StartNewRound");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Tutorial_TA.StartNewRound");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Soccar_TA.ResetBalls");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_TrainingEditor_TA.ResetBalls");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Tutorial_TA.ResetBalls");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Tutorial_TA.Destroyed");
    gameWrapper->UnhookEvent("Function TAGame.GameEvent_Soccar_TA.Destroyed");
}

void BakkesTasPlugin::registerCommands() {
    const auto start = [this](std::vector<std::string> args) {
        enqueue([this, args = std::move(args)] {
            if (args.size() > 1) {
                try {
                    startFrame_ = std::max(0, std::stoi(args.back()));
                } catch (...) {
                    notify("Start frame must be a whole number", true);
                    return;
                }
            }
            startTas();
        });
    };
    cvarManager->registerNotifier(
        "tas_start", start, "Start or restart TAS: tas_start [frame]", PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tas_play", start, "Play or restart TAS: tas_play [frame]", PERMISSION_ALL
    );
    cvarManager->registerNotifier("tas_stop", [this](std::vector<std::string>) {
        enqueue([this] { stopTas(); });
    }, "Stop TAS replay or recording", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_update", [this](std::vector<std::string>) {
        enqueue([this] { updateTas(); });
    }, "Commit the recorded take", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_stopandupdate", [this](std::vector<std::string>) {
        enqueue([this] { stopAndUpdate(); });
    }, "Stop and commit the recorded take", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_undo", [this](std::vector<std::string>) {
        enqueue([this] { undoLastTake(); });
    }, "Undo the last committed take", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_redo", [this](std::vector<std::string>) {
        enqueue([this] { redoLastTake(); });
    }, "Redo the last reverted take", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_changespeed", [this](std::vector<std::string>) {
        enqueue([this] { toggleSpeed(); });
    }, "Toggle replay and record speed", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_memory", [this](std::vector<std::string> args) {
        if (args.size() == 1) {
            enqueue([this] {
                char buffer[96]{};
                std::snprintf(
                    buffer,
                    sizeof(buffer),
                    "History disk: %.2f MB / %zu MB",
                    session_.historyDiskBytes() / (1024.0 * 1024.0),
                    session_.historyLimitMb()
                );
                notify(buffer);
            });
            return;
        }
        if (args.size() != 2) {
            notify(
                "Usage: tas_memory [" + std::to_string(minHistoryLimitMb) + "-" +
                std::to_string(maxHistoryLimitMb) + "]",
                true
            );
            return;
        }
        std::size_t limitMb = 0;
        const auto& raw = args[1];
        const auto* begin = raw.data();
        const auto* end = begin + raw.size();
        const auto [ptr, ec] = std::from_chars(begin, end, limitMb);
        if (ec != std::errc{} || ptr != end ||
            limitMb < minHistoryLimitMb || limitMb > maxHistoryLimitMb) {
            notify(
                "Disk limit must be " + std::to_string(minHistoryLimitMb) + "-" +
                std::to_string(maxHistoryLimitMb) + " MB",
                true
            );
            return;
        }
        enqueue([this, limitMb] { setDiskLimitMb(limitMb); });
    }, "View or set history disk limit in MB: tas_memory [mb]", PERMISSION_ALL);
    cvarManager->registerNotifier("tas_player", [this](std::vector<std::string> args) {
        if (args.size() < 2) {
            notify("Usage: tas_player 1-8", true);
            return;
        }
        int player = 0;
        try {
            std::size_t end{};
            player = std::stoi(args.back(), &end);
            if (end != args.back().size()) player = 0;
        } catch (...) {
            notify("Player must be 1-8", true);
            return;
        }
        enqueue([this, player] {
            const auto* tas = session_.loaded();
            if (!tas || player < 1 || player > tas->playerCount) {
                notify("That player track is not available", true);
                return;
            }
            if (session_.isRunning() || session_.hasPendingTake()) {
                notify("Finish the current take before switching players", true);
                return;
            }
            activePlayer_ = static_cast<std::size_t>(player - 1);
            notify("Active track: Player " + std::to_string(player));
        });
    }, "Select active track: tas_player 1-8", PERMISSION_ALL);
}

void BakkesTasPlugin::handleInput(
    CarWrapper car,
    void* params,
    const std::string&
) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!params || !car) {
        return;
    }
    const auto localCar = GameContext::localCar(*gameWrapper);
    if (!localCar) {
        return;
    }

    const auto* tas = session_.loaded();
    if (car.memory_address != localCar.memory_address) {
        if (tas && tas->playerCount > 1 && session_.isRunning() &&
            world_.trackOf(car.memory_address) && GameMode::current(*gameWrapper).id == "exhibition") {
            world_.overrideBotInput(car.memory_address, *static_cast<ControllerInput*>(params));
        }
        return;
    }

    const bool control = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool z = (GetAsyncKeyState('Z') & 0x8000) != 0;
    const bool y = (GetAsyncKeyState('Y') & 0x8000) != 0;
    const bool undoChord = control && z && !shift;
    const bool redoChord = control && (y || (shift && z));
    if (undoChord && !undoChordDown_) {
        undoChordDown_ = true;
        undoLastTake();
    } else if (!undoChord) {
        undoChordDown_ = false;
    }
    if (redoChord && !redoChordDown_) {
        redoChordDown_ = true;
        redoLastTake();
    } else if (!redoChord) {
        redoChordDown_ = false;
    }

    if (!session_.isRunning() || !tas) return;
    const auto mode = GameMode::current(*gameWrapper);
    if (mode.id.empty() || (tas->playerCount > 1 && mode.id != "exhibition")) {
        const bool discardTake = session_.hasPendingTake();
        session_.stop();
        world_.setSessionProtection(*gameWrapper, false);
        if (discardTake) {
            session_.discardTake();
        }
        notify("TAS stopped because the current mode is not supported", true);
        return;
    }

    auto& input = *static_cast<ControllerInput*>(params);
    const auto decision = session_.advance(input, settings_.triggers);
    if (decision.beganRecording) {
        ballTrackLock_.reset(!tas->frames.empty());
        pendingBallTouchPlayers_ = 0;
    }
    bool frameApplied = true;
    if (decision.replayFrame) {
        frameApplied = world_.applyFrame(
            *gameWrapper, car, *tas, *decision.replayFrame, activePlayer_, input
        );
    }
    if (!frameApplied) {
        session_.stop();
        world_.setSessionProtection(*gameWrapper, false);
        setGameSpeed(1.0f);
        notify("Replay stopped because frame state was unavailable", true);
        return;
    }

    if (decision.recordFrame) {
        const auto recordIndex = session_.branchFrame() + session_.pendingFrames();
        const bool continuePastReference = !tas->frames.empty() &&
            recordIndex >= tas->frames.size();
        TasFrame referenceFrame;
        const TasFrame* reference = nullptr;
        if (!tas->frames.empty() && !continuePastReference) {
            referenceFrame = tas->frames[recordIndex];
            reference = &referenceFrame;
        }
        TasFrame frame;
        const bool frameCaptured = world_.captureFrame(
            *gameWrapper, car, input, *tas, reference, continuePastReference,
            decision.beganRecording, activePlayer_, ballTrackLock_, frame
        );
        const auto recordedTouches = pendingBallTouchPlayers_;
        pendingBallTouchPlayers_ = 0;
        if (!frameCaptured) {
            session_.stop();
            world_.setSessionProtection(*gameWrapper, false);
            setGameSpeed(1.0f);
            if (!session_.pendingFrames()) session_.discardTake();
            notify("Recording stopped. Check all cars are still present", true);
            return;
        }
        frame.ballTouchPlayers |= recordedTouches;
        session_.appendRecordedFrame(std::move(frame), ballTrackLock_.released);
    }

    if (decision.beganRecording) {
        alternateSpeed_ = false;
        applyModeSpeed();
        notify("Player " + std::to_string(activePlayer_ + 1) + " recording started");
    }
}

void BakkesTasPlugin::handleBallTouch(BallWrapper ball, void* params) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!params || !ball || session_.mode() != RunMode::recording) {
        return;
    }

    const auto* tas = session_.loaded();
    if (!tas) return;
    const auto* touch = static_cast<const BallCarTouchParams*>(params);
    const auto track = world_.trackOf(touch->hitCar);
    if (!track) return;
    if (*track == activePlayer_) {
        pendingBallTouchPlayers_ |= 1U << *track;
        if (!ballTrackLock_.released) {
            ballTrackLock_.release();
            cvarManager->log("[TAS] Ball path released by active-player touch");
        }
        return;
    }

    if (ballTrackLock_.released) {
        pendingBallTouchPlayers_ |= 1U << *track;
        return;
    }
    if (tas->frames.empty()) {
        return;
    }

    const auto referenceIndex = session_.branchFrame() + session_.pendingFrames();
    if (referenceIndex >= tas->frames.size()) {
        ballTrackLock_.reset(false);
        return;
    }
    const auto reference = tas->frames[referenceIndex];
    world_.restoreReferenceBall(ball, reference.ball, reference.ballHidden);
}

void BakkesTasPlugin::handleBallExploded(BallWrapper ball, const std::string& eventName) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!ball || !session_.isRunning()) {
        return;
    }
    const bool hidden = ball.GetbHidden() != 0;
    const bool hiddenSelf = ball.GetbHiddenSelf() != 0;
    const bool endHidden = ball.GetbEndOfGameHidden() != 0;
    const bool fadeOut = ball.GetbFadeOut() != 0;
    const bool frozen = ball.GetbFrozen() != 0;
    const bool sleep = ball.GetRBState().bSleeping != 0;
    const auto scale = ball.GetDrawScale();
    const auto loc = ball.GetLocation();
    if (world_.onBallExploded(ball)) {
        cvarManager->log(
            "[TAS] Ball exploded (" + eventName +
            ") hidden=" + std::to_string(hidden) +
            " hiddenSelf=" + std::to_string(hiddenSelf) +
            " endHidden=" + std::to_string(endHidden) +
            " fadeOut=" + std::to_string(fadeOut) +
            " frozen=" + std::to_string(frozen) +
            " sleep=" + std::to_string(sleep) +
            " scale=" + std::to_string(scale) +
            " loc=(" + std::to_string(loc.X) + "," +
            std::to_string(loc.Y) + "," + std::to_string(loc.Z) + ")"
        );
    }
}

void BakkesTasPlugin::handleBallReset() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    world_.onBallReset(*gameWrapper);
}

void BakkesTasPlugin::storageFailure(const StorageError& error) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (session_.isRunning()) {
        session_.stop();
        world_.setSessionProtection(*gameWrapper, false);
        ballTrackLock_.reset(false);
        pendingBallTouchPlayers_ = 0;
        alternateSpeed_ = false;
        setGameSpeed(1.0f);
        if (!session_.pendingFrames()) session_.discardTake();
    }
    notify(std::string(error.what()) + (session_.hasPendingTake()
        ? ". Partial take retained. Update to keep it." : ""), true);
}

void BakkesTasPlugin::enqueue(std::function<void()> action) {
    gameWrapper->Execute([this, action = std::move(action)](GameWrapper*) mutable {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        try { action(); }
        catch (const StorageError& error) { storageFailure(error); }
    });
}
