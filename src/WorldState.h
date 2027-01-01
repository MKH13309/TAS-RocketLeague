#pragma once

#include "TrackRoster.h"
#include "bakkesmod/wrappers/GameWrapper.h"

#include <cstddef>
#include <string>

class WorldState {
public:
    static bool capture(GameWrapper& game, TasData& tas, std::string& error);
    bool restore(GameWrapper& game, const TasData& tas, const TasFrame* frame,
                 std::size_t activePlayer, std::string& error);
    static bool validate(GameWrapper& game, const TasData& tas, std::string& error);
    void setSessionProtection(GameWrapper& game, bool active);
    bool onBallExploded(class BallWrapper ball);
    void onBallReset(GameWrapper& game);
    std::optional<std::size_t> trackOf(std::uintptr_t id) const { return roster_.find(id); }
    void overrideBotInput(std::uintptr_t id, ControllerInput& input) const;
    void restoreReferenceBall(
        class BallWrapper ball,
        const RigidState& state,
        bool hidden
    );
    bool captureFrame(
        GameWrapper& game,
        class CarWrapper localCar,
        const ControllerInput& input,
        const TasData& tas,
        const TasFrame* reference,
        bool continuePastReference,
        bool beganRecording,
        std::size_t activePlayer,
        BallTrackLock& ballLock,
        TasFrame& frame
    );
    bool applyFrame(
        GameWrapper& game,
        class CarWrapper localCar,
        const TasData& tas,
        const TasFrame& frame,
        std::size_t activePlayer,
        ControllerInput& input
    );

private:
    TrackRoster roster_;
    std::array<ControllerInput, maxTasPlayers> botInputs_{};
    bool appliedBallHidden_{};
    std::uintptr_t explodedBall_{};
    float savedBallDrawScale_{1.0f};
    bool ballScaleZeroed_{};
    static TrackRoster collect(GameWrapper& game, class CarWrapper local, int count);
    static bool bind(GameWrapper& game, class CarWrapper local, const TasData& tas,
                     std::size_t active, TrackRoster& roster, std::string& error);
    static void keepSessionAlive(GameWrapper& game);
    static void setCollision(class RBActorWrapper actor, bool enabled);
    static bool isBallHidden(class BallWrapper ball);
    bool isBallMarkedHidden(class BallWrapper ball) const;
    void setBallActive(class BallWrapper ball, bool collisionsEnabled);
    void setBallHidden(class BallWrapper ball);
    static RigidState captureRigid(class RBActorWrapper actor);
    static void applyRigid(class RBActorWrapper actor, const RigidState& state);
    void applyBall(
        class BallWrapper ball,
        const RigidState& state,
        bool collisionsEnabled,
        bool hidden,
        bool forceVisibility
    );
    static CarState captureCar(class CarWrapper car);
    static void applyCar(class CarWrapper car, const CarState& state);
    static Compatibility currentCompatibility(GameWrapper& game, class CarWrapper car);
    static std::string classifyHitbox(Vector extent);
};
