#include "TrajectoryBot.hpp"
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

void TrajectoryBot::configure(int lookaheadJumps, bool internalOnly) {
    m_lookaheadJumps = std::clamp(lookaheadJumps, 1, 8);
    m_internalOnly = internalOnly;
}

void TrajectoryBot::reset() {
    m_holding = false;
}

BotMode TrajectoryBot::detectMode(PlayerObject* player) const {
    if (!player) return BotMode::Cube;
    if (player->m_isShip) return BotMode::Ship;
    if (player->m_isBall) return BotMode::Ball;
    if (player->m_isBird) return BotMode::UFO;
    if (player->m_isDart) return BotMode::Wave;
    return BotMode::Cube;
}

bool TrajectoryBot::isHazardAt(PlayLayer* playLayer, float x, float y, float hitboxHalf) const {
    if (!playLayer || !playLayer->m_objects) return false;

    for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
        if (!obj) continue;
        float dx = obj->getPositionX() - x;
        if (dx < -45.f || dx > 45.f) continue;

        if (obj->m_objectType != GameObjectType::Hazard &&
            obj->m_objectType != GameObjectType::AnimatedHazard) {
            continue;
        }

        auto box = obj->getObjectRect();
        float padX = box.size.width * 0.25f;
        float padY = box.size.height * 0.22f;
        cocos2d::CCRect hazardRect(
            box.origin.x + padX,
            box.origin.y + padY,
            std::max(4.f, box.size.width - padX * 2.f),
            std::max(4.f, box.size.height - padY * 2.f)
        );
        cocos2d::CCRect playerRect(x - hitboxHalf, y - hitboxHalf, hitboxHalf * 2.f, hitboxHalf * 2.f);
        if (hazardRect.intersectsRect(playerRect)) {
            return true;
        }
    }
    return false;
}

float TrajectoryBot::groundYAt(PlayLayer* playLayer, float x, float currentY) const {
    float floorY = 105.f;
    if (!playLayer || !playLayer->m_objects) return floorY;

    for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
        if (!obj || obj->m_objectType != GameObjectType::Solid) continue;
        auto box = obj->getObjectRect();
        if (x + 12.f < box.getMinX() || x - 12.f > box.getMaxX()) continue;
        float topY = box.getMaxY() + 15.f;
        if (currentY >= topY - 12.f && topY > floorY) {
            floorY = topY;
        }
    }
    return floorY;
}

float TrajectoryBot::ceilingYAt(PlayLayer* playLayer, float /*x*/) const {
    return 375.f;
}

bool TrajectoryBot::simulateCubeBranch(
    PlayLayer* playLayer,
    PredictedState state,
    bool startWithJump,
    int remainingJumps,
    float horizontalSpeed
) {
    if (remainingJumps <= 0) return true;
    const float gravDir = state.flipped ? -1.f : 1.f;
    if (startWithJump && state.onGround) {
        state.vy = kJumpVelocity * gravDir;
        state.onGround = false;
    }

    constexpr int kMaxSteps = 260;
    for (int step = 0; step < kMaxSteps; ++step) {
        state.x += horizontalSpeed * kDt;
        state.vy += kGravity * gravDir * kDt;
        state.y += state.vy * kDt;

        float supportY = groundYAt(playLayer, state.x, state.y);
        if (!state.flipped && state.y <= supportY) {
            state.y = supportY;
            state.vy = 0.f;
            state.onGround = true;
        } else if (state.flipped && state.y >= ceilingYAt(playLayer, state.x)) {
            state.y = ceilingYAt(playLayer, state.x);
            state.vy = 0.f;
            state.onGround = true;
        }

        if (isHazardAt(playLayer, state.x, state.y)) return false;

        if (step > 12 && state.onGround) {
            if (remainingJumps == 1) return true;
            if (simulateCubeBranch(playLayer, state, false, remainingJumps - 1, horizontalSpeed)) return true;
            if (simulateCubeBranch(playLayer, state, true, remainingJumps - 1, horizontalSpeed)) return true;
            return false;
        }
    }
    return true;
}

bool TrajectoryBot::simulateHoldMode(
    PlayLayer* playLayer,
    PredictedState state,
    BotMode mode,
    bool hold,
    float horizontalSpeed
) {
    constexpr int kHorizon = 110;
    const float floorY = 105.f;
    const float ceilY = 375.f;

    if (mode == BotMode::Ball && hold && state.onGround) {
        state.flipped = !state.flipped;
        state.onGround = false;
    }
    if (mode == BotMode::UFO && hold) {
        state.vy = kUfoHopVelocity * (state.flipped ? -1.f : 1.f);
    }

    for (int step = 0; step < kHorizon; ++step) {
        state.x += horizontalSpeed * kDt;
        if (mode == BotMode::Ship) {
            float dir = hold ? 1.f : -1.f;
            if (state.flipped) dir = -dir;
            state.vy = std::clamp(state.vy + kShipAccel * dir * kDt, -420.f, 420.f);
        } else if (mode == BotMode::Wave) {
            float slope = hold ? horizontalSpeed : -horizontalSpeed;
            if (state.flipped) slope = -slope;
            state.vy = slope;
        } else {
            float g = (mode == BotMode::Ball) ? -1950.f : -1550.f;
            state.vy += g * (state.flipped ? -1.f : 1.f) * kDt;
        }

        state.y += state.vy * kDt;
        if (state.y < floorY) {
            state.y = floorY;
            state.vy = 0.f;
            state.onGround = true;
            if (mode == BotMode::Wave) return false;
        }
        if (state.y > ceilY) {
            state.y = ceilY;
            state.vy = 0.f;
            state.onGround = true;
            if (mode == BotMode::Wave) return false;
        }
        if (isHazardAt(playLayer, state.x, state.y, 8.f)) {
            return false;
        }
    }
    return true;
}

bool TrajectoryBot::decideInput(PlayLayer* playLayer, PlayerObject* player) {
    if (!playLayer || !player) return false;
    (void)m_internalOnly;

    BotMode mode = detectMode(player);
    float speed = 311.58f * std::max(0.5f, player->m_playerSpeed);
    PredictedState now {
        player->getPositionX(),
        player->getPositionY(),
        static_cast<float>(player->m_yVelocity),
        player->m_isOnGround,
        player->m_isUpsideDown,
        true
    };

    if (mode == BotMode::Cube) {
        if (!player->m_isOnGround) return false;

        // Strict safety padding inside planning so Femme clears spike tips cleanly.
        bool hazardInFront = false;
        for (float look = 18.f; look <= 110.f; look += 10.f) {
            if (isHazardAt(playLayer, now.x + look, now.y + 4.f, 13.f)) {
                hazardInFront = true;
                break;
            }
        }
        if (!hazardInFront) return false;

        bool jumpSafe = simulateCubeBranch(playLayer, now, true, m_lookaheadJumps, speed);
        if (!jumpSafe) return false;

        // Look ahead slightly: if waiting 10ms causes immediate death, jump NOW.
        PredictedState delayed = now;
        delayed.x += speed * 0.025f;
        bool delayedJumpSafe = !isHazardAt(playLayer, delayed.x, delayed.y, 13.f) &&
            simulateCubeBranch(playLayer, delayed, true, m_lookaheadJumps, speed);

        if (!delayedJumpSafe) return true;

        // Otherwise commit cleanly once within optimal clearance window (~76px).
        return isHazardAt(playLayer, now.x + 76.f, now.y + 4.f, 13.f);
    }

    // Ship, Ball, UFO, Wave: evaluate press vs release horizon with corridor centering.
    bool pressSafe = simulateHoldMode(playLayer, now, mode, true, speed);
    bool releaseSafe = simulateHoldMode(playLayer, now, mode, false, speed);

    if (pressSafe && !releaseSafe) return true;
    if (!pressSafe && releaseSafe) return false;

    if (mode == BotMode::Ball) {
        if (!player->m_isOnGround) return false;
        return isHazardAt(playLayer, now.x + 78.f, now.y, 12.f);
    }

    if (mode == BotMode::UFO) {
        return (now.y < 145.f && now.vy < 0.f);
    }

    // Ship & Wave: steer smoothly toward the upcoming corridor midpoint
    float safeMin = 115.f;
    float safeMax = 365.f;
    if (playLayer->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
            if (!obj || obj->m_objectType != GameObjectType::Solid) continue;
            float dx = obj->getPositionX() - now.x;
            if (dx < 0.f || dx > 280.f) continue;
            auto box = obj->getObjectRect();
            if (box.getMinY() <= 140.f) safeMin = std::max(safeMin, box.getMaxY() + 26.f);
            else safeMax = std::min(safeMax, box.getMinY() - 26.f);
        }
    }
    float targetY = (safeMin + safeMax) * 0.5f;
    return now.y < targetY;
}
