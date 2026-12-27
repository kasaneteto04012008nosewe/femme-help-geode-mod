#pragma once
#include <Geode/Geode.hpp>
#include <vector>

enum class BotMode {
    Cube,
    Ship,
    Ball,
    UFO,
    Wave
};

struct PredictedState {
    float x;
    float y;
    float vy;
    bool onGround;
    bool flipped;
    bool alive;
};

/**
 * Physics-based recursive lookahead bot (NOT a macro recorder).
 * Supports Cube, Ship, Ball, UFO, and Wave with internal-only trajectories.
 */
class TrajectoryBot {
public:
    static constexpr float kDt = 1.f / 240.f;
    static constexpr float kGravity = -2150.f;
    static constexpr float kJumpVelocity = 690.f;
    static constexpr float kShipAccel = 1150.f;
    static constexpr float kUfoHopVelocity = 520.f;

    TrajectoryBot() = default;

    void configure(int lookaheadJumps, bool internalOnly);
    void reset();

    BotMode detectMode(PlayerObject* player) const;

    // Returns { shouldPressOrHold, shouldRelease } for the current physics tick.
    bool decideInput(PlayLayer* playLayer, PlayerObject* player);

    bool simulateCubeBranch(
        PlayLayer* playLayer,
        PredictedState start,
        bool startWithJump,
        int remainingJumps,
        float horizontalSpeed
    );

    bool simulateHoldMode(
        PlayLayer* playLayer,
        PredictedState start,
        BotMode mode,
        bool hold,
        float horizontalSpeed
    );

    bool isHazardAt(PlayLayer* playLayer, float x, float y, float hitboxHalf = 9.f) const;
    float groundYAt(PlayLayer* playLayer, float x, float currentY) const;
    float ceilingYAt(PlayLayer* playLayer, float x) const;

private:
    int m_lookaheadJumps = 5;
    bool m_internalOnly = true;
    bool m_holding = false;
};
