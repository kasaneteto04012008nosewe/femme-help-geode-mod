#pragma once
#include <Geode/Geode.hpp>
#include <vector>

enum class BotMode {
    Cube,
    Ship,
    Ball,
    UFO,
    Wave,
    Robot,
    Spider,
    Swing
};

struct ObjBox {
    float minX;
    float maxX;
    float minY;
    float maxY;
    float cx;
    float cy;
    int objectId;
    bool hazard;
    bool solid;
    bool orb;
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
 * Physics-based lookahead bot (NOT a macro recorder).
 * Supports Cube, Ship, Ball, UFO, Wave, Robot, Spider, Swing + Jump Orbs.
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
    bool decideInput(PlayLayer* playLayer, PlayerObject* player, float dt);

private:
    std::vector<ObjBox> collectNearby(PlayLayer* playLayer, float playerX, float maxLook) const;
    static bool isJumpOrbId(int id);
    bool isHazardAt(std::vector<ObjBox> const& objs, float x, float y, float halfX, float halfY) const;
    bool findUpcomingHazard(std::vector<ObjBox> const& objs, float px, float py, float minDx, float maxDx, bool flipped, float& outDx) const;
    bool findUpcomingWall(std::vector<ObjBox> const& objs, float px, float py, float minDx, float maxDx, bool flipped, float& outDx, float& outTopY) const;
    float groundYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackFloor) const;
    float ceilingYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackCeil) const;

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
    float m_waveCooldown = 0.f;
    float m_swingCooldown = 0.f;
    float m_robotHoldTimer = 0.f;
    float m_orbTapTimer = 0.f;
    float m_lastOrbX = -99999.f;
    float m_lastX = -99999.f;
};
