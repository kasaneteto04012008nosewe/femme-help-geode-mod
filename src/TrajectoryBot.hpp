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

struct ObjBox {
    float minX;
    float maxX;
    float minY;
    float maxY;
    bool hazard;
    bool solid;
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
    bool decideInput(PlayLayer* playLayer, PlayerObject* player);

private:
    std::vector<ObjBox> collectNearby(PlayLayer* playLayer, float playerX, float maxLook) const;
    bool isHazardAt(std::vector<ObjBox> const& objs, float x, float y, float hitboxHalf = 10.f) const;
    bool isWallAhead(std::vector<ObjBox> const& objs, float x, float y, float lookDist, bool flipped) const;
    float groundYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackFloor) const;
    float ceilingYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackCeil) const;

    bool simulateCubeBranch(
        std::vector<ObjBox> const& objs,
        PredictedState state,
        bool startWithJump,
        int remainingJumps,
        float horizontalSpeed,
        float floorY,
        float ceilY
    );

    bool simulateHoldMode(
        std::vector<ObjBox> const& objs,
        PredictedState state,
        BotMode mode,
        bool hold,
        float horizontalSpeed,
        float floorY,
        float ceilY
    );

    int m_lookaheadJumps = 5;
    bool m_internalOnly = true;
    bool m_holding = false;
    float m_ufoCooldown = 0.f;
    float m_lastX = -9999.f;
};
