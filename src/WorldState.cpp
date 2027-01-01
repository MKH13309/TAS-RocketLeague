#include "WorldState.h"
#include "GameContext.h"
#include "GameMode.h"

#include "bakkesmod/wrappers/ArrayWrapper.h"
#include "bakkesmod/wrappers/GameEvent/ServerWrapper.h"
#include "bakkesmod/wrappers/GameObject/BallWrapper.h"
#include "bakkesmod/wrappers/GameObject/CarComponent/BoostWrapper.h"
#include "bakkesmod/wrappers/GameObject/CarWrapper.h"
#include "bakkesmod/wrappers/GameObject/RBActorWrapper.h"
#include "bakkesmod/wrappers/SettingsWrapper.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {
VectorState toState(const Vector& value) {
    return {value.X, value.Y, value.Z};
}

Vector toVector(const VectorState& value) {
    return {value.x, value.y, value.z};
}

float hitboxError(Vector extent, Vector dimensions, float scale) {
    const auto dx = (extent.X * scale - dimensions.X) / dimensions.X;
    const auto dy = (extent.Y * scale - dimensions.Y) / dimensions.Y;
    const auto dz = (extent.Z * scale - dimensions.Z) / dimensions.Z;
    return dx * dx + dy * dy + dz * dz;
}
}

bool WorldState::capture(GameWrapper& game, TasData& tas, std::string& error) {
    if (!GameMode::requireSupported(game, error)) {
        return false;
    }
    auto local = GameContext::localCar(game);
    auto server = GameContext::server(game);
    auto currentBall = GameContext::ball(game, server);
    if (!local || !server) {
        error = "The local car or game state is not available";
        return false;
    }
    if (!currentBall) {
        error = "The ball is not available";
        return false;
    }

    TrackRoster roster;
    if (!bind(game, local, tas, 0, roster, error)) return false;
    tas.expected = currentCompatibility(game, local);
    tas.ball = captureRigid(currentBall);
    tas.recordedPlayers = 0;
    for (std::size_t i = 0; i < roster.count; ++i) {
        tas.startCars[i] = captureCar(CarWrapper(roster.ids[i]));
    }
    return true;
}

TrackRoster WorldState::collect(GameWrapper& game, CarWrapper local, int count) {
    TrackRoster live;
    if (!local) return live;
    live.add(local.memory_address);
    if (count <= 1) return live;
    auto server = GameContext::server(game);
    if (!server) return live;
    auto cars = server.GetCars();
    for (int i = 0; i < cars.Count() && live.count < maxTasPlayers; ++i) {
        auto car = cars.Get(i);
        if (!car || car.memory_address == local.memory_address) continue;
        auto pri = car.GetPRI();
        if (pri && pri.GetbBot()) live.add(car.memory_address);
    }
    return live;
}

bool WorldState::bind(GameWrapper& game, CarWrapper local, const TasData& tas,
                      std::size_t active, TrackRoster& roster, std::string& error) {
    if (tas.playerCount > 1 && GameMode::current(game).id != "exhibition") {
        error = "Multiple cars require an offline Exhibition with bots";
        return false;
    }
    auto live = collect(game, local, tas.playerCount);
    if (!live.select(tas.playerCount, active)) {
        error = "TAS needs " + std::to_string(tas.playerCount - 1) +
                " bots. Found " + std::to_string(live.count ? live.count - 1 : 0);
        return false;
    }
    roster = live;
    return true;
}

bool WorldState::restore(GameWrapper& game, const TasData& tas, const TasFrame* frame,
                         std::size_t activePlayer, std::string& error) {
    if (!GameMode::requireSupported(game, error)) return false;
    auto local = GameContext::localCar(game);
    auto currentBall = GameContext::ball(game);
    if (!local || !currentBall) {
        error = "The local car or ball is not available";
        return false;
    }
    if (!bind(game, local, tas, activePlayer, roster_, error)) return false;
    botInputs_ = {};
    for (std::size_t i = 0; i < roster_.count; ++i) {
        CarWrapper car(roster_.ids[i]);
        applyCar(car, frame ? frame->players[i].car : tas.startCars[i]);
        setCollision(car, true);
        car.SetInput(botInputs_[i]);
    }
    const bool ballHidden = frame ? frame->ballHidden : false;
    appliedBallHidden_ = ballHidden;
    explodedBall_ = ballHidden ? currentBall.memory_address : 0;
    applyBall(
        currentBall,
        frame ? frame->ball : tas.ball,
        true,
        ballHidden,
        true
    );
    return true;
}

void WorldState::overrideBotInput(std::uintptr_t id, ControllerInput& input) const {
    // Bots can send their own input again after the local car's tick.
    if (auto track = trackOf(id)) input = botInputs_[*track];
}

bool WorldState::validate(GameWrapper& game, const TasData& tas, std::string& error) {
    if (!GameMode::requireSupported(game, error)) {
        return false;
    }
    auto local = GameContext::localCar(game);
    if (!local) {
        error = "The local car is not available";
        return false;
    }
    const auto current = currentCompatibility(game, local);
    if (std::abs(current.steerSensitivity - tas.expected.steerSensitivity) > 0.001f) {
        error = "Steering sensitivity mismatch";
        return false;
    }
    if (std::abs(current.airSensitivity - tas.expected.airSensitivity) > 0.001f) {
        error = "Air sensitivity mismatch";
        return false;
    }
    return true;
}

void WorldState::setSessionProtection(GameWrapper& game, bool active) {
    auto server = GameContext::server(game);
    if (!roster_.count) return;
    if (!server || !GameMode::isSupported(game)) {
        roster_ = {};
        return;
    }
    if (GameMode::current(game).id == "exhibition") {
        if (active) {
            server.DisableGoalReset();
            server.SetbRoundActive(true);
        } else {
            server.EnableGoalReset();
        }
    }

    if (!active) {
        auto cars = server.GetCars();
        for (int i = 0; i < cars.Count(); ++i) {
            auto car = cars.Get(i);
            if (car && trackOf(car.memory_address)) setCollision(car, true);
        }
        roster_ = {};
        auto currentBall = GameContext::ball(game, server);
        if (currentBall && !isBallMarkedHidden(currentBall)) {
            setBallActive(currentBall, true);
        }
        appliedBallHidden_ = false;
        explodedBall_ = 0;
    }
}

bool WorldState::onBallExploded(BallWrapper ball) {
    if (!ball) {
        return false;
    }
    const bool newlyExploded = explodedBall_ != ball.memory_address;
    if (newlyExploded) {
        ballScaleZeroed_ = false;
    }
    explodedBall_ = ball.memory_address;
    setBallHidden(ball);
    return newlyExploded;
}

void WorldState::onBallReset(GameWrapper& game) {
    if (ballScaleZeroed_) {
        auto currentBall = GameContext::ball(game);
        if (currentBall && !currentBall.GetbDeleteMe() && currentBall.GetDrawScale() <= 0.01f) {
            setBallActive(currentBall, true);
        }
        ballScaleZeroed_ = false;
    }
    explodedBall_ = 0;
    appliedBallHidden_ = false;
}

void WorldState::restoreReferenceBall(
    BallWrapper ball,
    const RigidState& state,
    bool hidden
) {
    if (ball) {
        applyBall(ball, state, true, hidden, false);
    }
}

bool WorldState::captureFrame(
    GameWrapper& game,
    CarWrapper local,
    const ControllerInput& input,
    const TasData& tas,
    const TasFrame* reference,
    bool continuePastReference,
    bool beganRecording,
    std::size_t activePlayer,
    BallTrackLock& ballLock,
    TasFrame& frame
) {
    auto currentBall = GameContext::ball(game);
    if (!local || !currentBall ||
        !roster_.availableIn(collect(game, local, tas.playerCount), activePlayer)) {
        return false;
    }

    keepSessionAlive(game);
    const auto active = activePlayer;
    if (beganRecording && reference) {
        applyCar(local, reference->players[active].car);
    }
    setCollision(local, true);
    if (!reference) {
        ballLock.reset(false);
    }

    if (reference && !ballLock.released && reference->ballTouchedBy(active)) {
        ballLock.release();
    }
    const bool referenceBallLocked = reference && !ballLock.released;
    frame = reference ? *reference : TasFrame{};
    if (referenceBallLocked) {
        frame.clearBallTouch(active);
    } else {
        // Old touches from other cars belong to the old ball path.
        frame.ballTouchPlayers = 0;
    }
    frame.players[active].input = InputFrame::capture(input);
    frame.players[active].car = captureCar(local);

    for (std::size_t i = 0; i < roster_.count; ++i) {
        if (i == active) continue;
        CarWrapper bot(roster_.ids[i]);
        if (reference) {
            applyCar(bot, frame.players[i].car);
        } else if (!continuePastReference) {
            applyCar(bot, tas.startCars[i]);
        }
        setCollision(bot, !referenceBallLocked);
        botInputs_[i] = {};
        frame.players[i].input.apply(botInputs_[i]);
        bot.SetInput(botInputs_[i]);
        if (!reference) frame.players[i].car = captureCar(bot);
    }

    if (referenceBallLocked) {
        applyBall(
            currentBall,
            reference->ball,
            true,
            reference->ballHidden,
            appliedBallHidden_ && !reference->ballHidden
        );
        appliedBallHidden_ = reference->ballHidden;
        frame.ball = reference->ball;
        frame.ballHidden = reference->ballHidden;
    } else {
        appliedBallHidden_ = false;
        if (explodedBall_ != 0 && currentBall.memory_address != explodedBall_) {
            explodedBall_ = 0;
            ballScaleZeroed_ = false;
        }
        const bool hidden = isBallMarkedHidden(currentBall);
        if (hidden) {
            setBallHidden(currentBall);
        } else {
            setCollision(currentBall, true);
        }
        frame.ball = captureRigid(currentBall);
        frame.ballHidden = hidden;
    }
    return true;
}

bool WorldState::applyFrame(
    GameWrapper& game,
    CarWrapper local,
    const TasData& tas,
    const TasFrame& frame,
    std::size_t activePlayer,
    ControllerInput& input
) {
    auto currentBall = GameContext::ball(game);
    if (!local || !currentBall ||
        !roster_.availableIn(collect(game, local, tas.playerCount), activePlayer)) {
        return false;
    }

    keepSessionAlive(game);
    const auto active = activePlayer;
    applyCar(local, frame.players[active].car);
    setCollision(local, false);
    frame.players[active].input.apply(input);
    for (std::size_t i = 0; i < roster_.count; ++i) {
        if (i == active) continue;
        CarWrapper bot(roster_.ids[i]);
        applyCar(bot, frame.players[i].car);
        setCollision(bot, false);
        botInputs_[i] = {};
        frame.players[i].input.apply(botInputs_[i]);
        bot.SetInput(botInputs_[i]);
    }
    if (explodedBall_ != 0 && currentBall.memory_address != explodedBall_) {
        explodedBall_ = 0;
        ballScaleZeroed_ = false;
    }
    if (appliedBallHidden_ && !frame.ballHidden) {
        explodedBall_ = 0;
    }
    const bool hidden = frame.ballHidden ||
        (explodedBall_ != 0 && currentBall.memory_address == explodedBall_);
    if (frame.ballHidden) {
        explodedBall_ = currentBall.memory_address;
    }
    applyBall(
        currentBall,
        frame.ball,
        false,
        hidden,
        appliedBallHidden_ && !hidden
    );
    appliedBallHidden_ = frame.ballHidden;
    return true;
}

void WorldState::keepSessionAlive(GameWrapper& game) {
    auto server = GameContext::server(game);
    if (server && GameMode::current(game).id == "exhibition") {
        server.DisableGoalReset();
        server.SetbRoundActive(true);
    }
}

void WorldState::setCollision(RBActorWrapper actor, bool enabled) {
    if (!actor) {
        return;
    }
    actor.SetbCollideActors(enabled);
    actor.SetbCollideWorld(enabled);
}

bool WorldState::isBallHidden(BallWrapper ball) {
    return ball.GetbHidden() != 0 ||
        ball.GetbHiddenSelf() != 0 ||
        ball.GetbEndOfGameHidden() != 0 ||
        ball.GetbFadeOut() != 0 ||
        ball.GetbDeleteMe() != 0;
}

bool WorldState::isBallMarkedHidden(BallWrapper ball) const {
    return isBallHidden(ball) ||
        (explodedBall_ != 0 && ball.memory_address == explodedBall_);
}

void WorldState::setBallActive(BallWrapper ball, bool collisionsEnabled) {
    ball.SetbEndOfGameHidden(false);
    ball.SetbFadeIn(false);
    ball.SetbFadeOut(false);
    ball.SetbItemFreeze(false);
    ball.SetbHiddenSelf(false);
    ball.SetHidden2(false);
    if (ballScaleZeroed_) {
        ball.SetDrawScale(savedBallDrawScale_);
        ballScaleZeroed_ = false;
    }
    setCollision(ball, collisionsEnabled);
}

void WorldState::setBallHidden(BallWrapper ball) {
    if (!ballScaleZeroed_) {
        const auto scale = ball.GetDrawScale();
        if (scale > 0.01f) {
            savedBallDrawScale_ = scale;
        }
        ballScaleZeroed_ = true;
    }
    ball.SetbEndOfGameHidden(true);
    ball.SetbHiddenSelf(true);
    ball.SetHidden2(true);
    ball.SetDrawScale(0.0f);
    setCollision(ball, false);
}

RigidState WorldState::captureRigid(RBActorWrapper actor) {
    const auto body = actor.GetRBState();
    return {
        {body.Quaternion.X, body.Quaternion.Y, body.Quaternion.Z, body.Quaternion.W},
        toState(body.Location), toState(body.LinearVelocity),
        toState(body.AngularVelocity), body.bSleeping != 0
    };
}

void WorldState::applyRigid(RBActorWrapper actor, const RigidState& value) {
    auto body = actor.GetRBState();
    body.Quaternion = {
        value.rotation.w, value.rotation.x, value.rotation.y, value.rotation.z
    };
    body.Location = toVector(value.location);
    body.LinearVelocity = toVector(value.velocity);
    body.AngularVelocity = toVector(value.angularVelocity);
    body.bSleeping = value.sleeping;
    body.bNewData = true;
    actor.SetRBState(body);
    actor.SetPhysicsState(body);
    actor.SetLocation(body.Location);
    actor.SetVelocity(body.LinearVelocity);
    actor.SetAngularVelocity(body.AngularVelocity, false);
}

void WorldState::applyBall(
    BallWrapper ball,
    const RigidState& state,
    bool collisionsEnabled,
    bool hidden,
    bool forceVisibility
) {
    if (ball.GetbDeleteMe()) {
        return;
    }
    const auto location = toVector(state.location);
    if (hidden) {
        setBallHidden(ball);
        return;
    }
    if (forceVisibility) {
        setBallActive(ball, collisionsEnabled);
    } else if (!isBallHidden(ball)) {
        setCollision(ball, collisionsEnabled);
    }
    ball.SetOldLocation(location);
    applyRigid(ball, state);
    ball.SetOldLocation(location);
}

CarState WorldState::captureCar(CarWrapper car) {
    CarState state;
    state.rigidBody = captureRigid(car);
    auto boost = car.GetBoostComponent();
    state.boost = boost ? boost.GetCurrentBoostAmount() : 0.0f;
    state.jumped = car.GetbJumped() != 0;
    state.doubleJumped = car.GetbDoubleJumped() != 0;
    state.onGround = car.GetbOnGround() != 0;
    state.canJump = car.GetbCanJump() != 0;
    return state;
}

void WorldState::applyCar(CarWrapper car, const CarState& state) {
    applyRigid(car, state.rigidBody);
    car.SetbJumped(state.jumped);
    car.SetbDoubleJumped(state.doubleJumped);
    car.SetbOnGround(state.onGround);
    car.SetbCanJump(state.canJump);
    auto boost = car.GetBoostComponent();
    if (boost) {
        boost.SetCurrentBoostAmount(state.boost);
    }
}

Compatibility WorldState::currentCompatibility(GameWrapper& game, CarWrapper car) {
    const auto extent = car.GetLocalCollisionExtent();
    const auto gamepad = game.GetSettings().GetGamepadSettings();
    const auto mode = GameMode::current(game);
    Compatibility result;
    result.mode = mode.id;
    result.map = game.GetCurrentMap();
    result.matchType = mode.matchType;
    result.trainingShot = mode.trainingShot;
    result.hitbox = classifyHitbox(extent);
    result.hitboxExtent = toState(extent);
    result.steerSensitivity = gamepad.SteeringSensitivity;
    result.airSensitivity = gamepad.AirControlSensitivity;
    return result;
}

std::string WorldState::classifyHitbox(Vector extent) {
    struct Hitbox {
        const char* name;
        Vector dimensions;
    };
    const std::array<Hitbox, 6> hitboxes{{
        {"Octane", {118.01f, 84.20f, 36.16f}},
        {"Dominus", {127.93f, 83.28f, 31.30f}},
        {"Plank", {128.82f, 84.67f, 29.39f}},
        {"Breakout", {131.49f, 80.52f, 30.30f}},
        {"Hybrid", {127.02f, 82.19f, 34.16f}},
        {"Merc", {120.72f, 76.71f, 41.66f}}
    }};

    const Hitbox* best = nullptr;
    float bestError = 1000.0f;
    for (const auto& hitbox : hitboxes) {
        const auto error = std::min(
            hitboxError(extent, hitbox.dimensions, 1.0f),
            hitboxError(extent, hitbox.dimensions, 2.0f)
        );
        if (error < bestError) {
            best = &hitbox;
            bestError = error;
        }
    }
    return best && bestError < 0.08f ? best->name : "Unknown";
}
