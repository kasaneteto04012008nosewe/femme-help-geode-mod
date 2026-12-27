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
    float radius;
    int objectId;
    bool hazard;
    bool circleHazard;
    bool solid;
    bool passable;
    bool orb;
    bool pad;
};

struct PredictedState {
    float x;
    float y;
    float vy;
    bool onGround;
    bool flipped;
    bool alive;
};

struct ActionRecord {
    float x;
    BotMode mode;
    bool held;
};

struct DeathHint {
    float x;
    BotMode mode;
    int variant;
    int deaths;
};

struct RolloutResult {
    bool survived;
    float endX;
    float endY;
    float minClearance;
    int jumpsUsed;
};

struct CorridorPath {
    float startX;
    float stepX;
    float minY;
    float stepY;
    int cols;
    int rows;
    std::vector<float> bestY;
    std::vector<bool> validCol;
};

/**
 * Real-time physics lookahead + 2D DP corridor pathfinder + online death-avoidance bot.
 * Supports Cube, Ship, Ball, UFO, Wave, Robot, Spider, Swing + Jump Orbs & Pads.
 * No hardcoded macros: works live on any Geometry Dash level.
 */
class TrajectoryBot {
public:
    static constexpr float kSimDt = 1.f / 120.f;

    TrajectoryBot() = default;

    void configure(int lookaheadJumps, bool internalOnly);
    void reset();
    void clearLevelMemory();
    void recordDeath(float deathX);

    BotMode detectMode(PlayerObject* player) const;
    bool decideInput(PlayLayer* playLayer, PlayerObject* player, float dt);

private:
    static float speedFromPortal(float playerSpeed);
    static bool isJumpOrbId(int id);
    static bool isJumpPadId(int id);

    void refreshCache(PlayLayer* playLayer, float px, float lookAhead, float dt);
    void collectWindow(float minX, float maxX, std::vector<ObjBox>& out) const;

    bool hitsHazard(std::vector<ObjBox> const& objs, float x, float y, float halfW, float halfH, float& outClearance) const;
    bool stepPhysics(
        std::vector<ObjBox> const& objs,
        PredictedState& st,
        BotMode mode,
        bool mini,
        float speed,
        float dt,
        float floorY,
        float ceilY,
        bool allowSolidsAsLethalWall,
        bool solidFloorSlide,
        float& minClearance,
        float& lastPadX
    ) const;

    RolloutResult simulateGroundMode(
        std::vector<ObjBox> const& objs,
        PredictedState start,
        BotMode mode,
        bool mini,
        float speed,
        float floorY,
        float ceilY,
        float delayBeforeAction,
        float holdDuration,
        float horizonSec,
        int depthLeft
    ) const;

    RolloutResult simulateAirMode(
        std::vector<ObjBox> const& objs,
        PredictedState start,
        BotMode mode,
        bool mini,
        float speed,
        float floorY,
        float ceilY,
        bool holdOrTap,
        float horizonSec
    ) const;

    CorridorPath buildCorridorDP(
        std::vector<ObjBox> const& objs,
        float startX,
        float startY,
        BotMode mode,
        bool mini,
        float speed,
        float floorY,
        float ceilY,
        float lookDist
    ) const;

    float sampleTargetY(CorridorPath const& path, float x, float fallbackY) const;
    void applyOrbEffect(PredictedState& st, int orbId, bool mini, float speed, std::vector<ObjBox> const& objs, float floorY, float ceilY) const;
    void applyPadEffect(PredictedState& st, int padId, bool mini, std::vector<ObjBox> const& objs, float floorY, float ceilY) const;
    float findOppositeSurfaceY(std::vector<ObjBox> const& objs, float x, float currentY, bool currentlyFlipped, float halfSize, float floorY, float ceilY) const;
    DeathHint const* findHintNear(float x, BotMode mode) const;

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
    float m_lastY = 0.f;
    bool m_hasLastPos = false;
    float m_estVx = 311.58f;
    float m_estVy = 0.f;
    float m_arenaCeilY = 390.f;

    std::vector<ObjBox> m_cachedObjs;
    float m_cacheCenterX = -99999.f;
    float m_cacheAge = 999.f;

    std::vector<ActionRecord> m_trace;
    std::vector<DeathHint> m_deathHints;
};
