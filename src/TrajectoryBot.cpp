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
    m_ufoCooldown = 0.f;
    m_lastX = -9999.f;
}

BotMode TrajectoryBot::detectMode(PlayerObject* player) const {
    if (!player) return BotMode::Cube;
    if (player->m_isShip) return BotMode::Ship;
    if (player->m_isBall) return BotMode::Ball;
    if (player->m_isBird) return BotMode::UFO;
    if (player->m_isDart) return BotMode::Wave;
    return BotMode::Cube;
}

std::vector<ObjBox> TrajectoryBot::collectNearby(PlayLayer* playLayer, float playerX, float maxLook) const {
    std::vector<ObjBox> out;
    if (!playLayer || !playLayer->m_objects) return out;
    out.reserve(48);

    float minBound = playerX - 35.f;
    float maxBound = playerX + maxLook;

    for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
        if (!obj) continue;
        float ox = obj->getPositionX();
        if (ox < minBound || ox > maxBound) continue;

        auto type = obj->m_objectType;
        bool isHaz = (type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard);
        bool isSol = (type == GameObjectType::Solid);
        if (!isHaz && !isSol) continue;

        auto box = obj->getObjectRect();
        if (box.size.width <= 0.5f || box.size.height <= 0.5f) continue;

        if (isHaz) {
            float padX = box.size.width * 0.20f;
            float padY = box.size.height * 0.16f;
            out.push_back(ObjBox {
                box.origin.x + padX,
                box.origin.x + box.size.width - padX,
                box.origin.y + padY,
                box.origin.y + box.size.height - padY,
                true,
                false
            });
        } else {
            out.push_back(ObjBox {
                box.origin.x,
                box.origin.x + box.size.width,
                box.origin.y,
                box.origin.y + box.size.height,
                false,
                true
            });
        }
    }
    return out;
}

bool TrajectoryBot::isHazardAt(std::vector<ObjBox> const& objs, float x, float y, float hitboxHalf) const {
    float pMinX = x - hitboxHalf;
    float pMaxX = x + hitboxHalf;
    float pMinY = y - hitboxHalf;
    float pMaxY = y + hitboxHalf;
    for (auto const& o : objs) {
        if (!o.hazard) continue;
        if (pMaxX >= o.minX && pMinX <= o.maxX && pMaxY >= o.minY && pMinY <= o.maxY) {
            return true;
        }
    }
    return false;
}

bool TrajectoryBot::isWallAhead(std::vector<ObjBox> const& objs, float x, float y, float lookDist, bool flipped) const {
    float pMinX = x + 10.f;
    float pMaxX = x + lookDist;
    float pCenterY = y;
    for (auto const& o : objs) {
        if (!o.solid) continue;
        if (pMaxX < o.minX || pMinX > o.maxX) continue;
        // Solid face blocking the player horizontally at body height
        if (!flipped) {
            if (o.maxY > pCenterY - 6.f && o.minY < pCenterY + 12.f) return true;
        } else {
            if (o.minY < pCenterY + 6.f && o.maxY > pCenterY - 12.f) return true;
        }
    }
    return false;
}

float TrajectoryBot::groundYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackFloor) const {
    float floorY = fallbackFloor;
    for (auto const& o : objs) {
        if (!o.solid) continue;
        if (x + 12.f < o.minX || x - 12.f > o.maxX) continue;
        float topY = o.maxY + 15.f;
        if (currentY >= topY - 14.f && topY > floorY) {
            floorY = topY;
        }
    }
    return floorY;
}

float TrajectoryBot::ceilingYAt(std::vector<ObjBox> const& objs, float x, float currentY, float fallbackCeil) const {
    float ceilY = fallbackCeil;
    for (auto const& o : objs) {
        if (!o.solid) continue;
        if (x + 12.f < o.minX || x - 12.f > o.maxX) continue;
        float botY = o.minY - 15.f;
        if (currentY <= botY + 14.f && botY < ceilY) {
            ceilY = botY;
        }
    }
    return ceilY;
}

bool TrajectoryBot::simulateCubeBranch(
    std::vector<ObjBox> const& objs,
    PredictedState state,
    bool startWithJump,
    int remainingJumps,
    float horizontalSpeed,
    float floorY,
    float ceilY
) {
    if (remainingJumps <= 0) return true;
    const float gravDir = state.flipped ? -1.f : 1.f;
    if (startWithJump && state.onGround) {
        state.vy = kJumpVelocity * gravDir;
        state.onGround = false;
    }

    constexpr int kMaxSteps = 180;
    for (int step = 0; step < kMaxSteps; ++step) {
        state.x += horizontalSpeed * kDt;
        state.vy += kGravity * gravDir * kDt;
        state.y += state.vy * kDt;

        if (!state.flipped) {
            float supportY = groundYAt(objs, state.x, state.y, floorY);
            if (state.y <= supportY) {
                state.y = supportY;
                state.vy = 0.f;
                state.onGround = true;
            }
        } else {
            float supportY = ceilingYAt(objs, state.x, state.y, ceilY);
            if (state.y >= supportY) {
                state.y = supportY;
                state.vy = 0.f;
                state.onGround = true;
            }
        }

        if (isHazardAt(objs, state.x, state.y, 10.f)) return false;

        if (step > 12 && state.onGround) {
            if (remainingJumps == 1) return true;
            if (simulateCubeBranch(objs, state, false, remainingJumps - 1, horizontalSpeed, floorY, ceilY)) return true;
            if (simulateCubeBranch(objs, state, true, remainingJumps - 1, horizontalSpeed, floorY, ceilY)) return true;
            return false;
        }
    }
    return true;
}

bool TrajectoryBot::simulateHoldMode(
    std::vector<ObjBox> const& objs,
    PredictedState state,
    BotMode mode,
    bool hold,
    float horizontalSpeed,
    float floorY,
    float ceilY
) {
    constexpr int kHorizon = 75;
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
        if (isHazardAt(objs, state.x, state.y, 9.f)) {
            return false;
        }
    }
    return true;
}

bool TrajectoryBot::decideInput(PlayLayer* playLayer, PlayerObject* player) {
    if (!playLayer || !player) return false;
    (void)m_internalOnly;

    BotMode mode = detectMode(player);
    float speedMult = std::max(0.5f, static_cast<float>(player->m_playerSpeed));
    float speed = 311.58f * speedMult;
    float px = player->getPositionX();
    float py = player->getPositionY();

    if (px < m_lastX - 10.f) {
        m_ufoCooldown = 0.f;
    }
    float dxFrame = (m_lastX > -9000.f && px > m_lastX) ? (px - m_lastX) : 0.f;
    m_lastX = px;
    if (m_ufoCooldown > 0.f) {
        m_ufoCooldown = std::max(0.f, m_ufoCooldown - (dxFrame / speed));
    }

    float floorY = 105.f;
    float ceilY = std::max(375.f, py + 150.f);
    auto nearby = collectNearby(playLayer, px, 340.f * speedMult);

    PredictedState now {
        px,
        py,
        static_cast<float>(player->m_yVelocity),
        player->m_isOnGround,
        player->m_isUpsideDown,
        true
    };

    if (mode == BotMode::Cube) {
        if (!player->m_isOnGround) return false;

        float hazardNearDist = 72.f * speedMult;
        float hazardScanDist = 112.f * speedMult;
        bool hazardImmediate = false;
        bool hazardAhead = false;

        for (float look = 12.f; look <= hazardScanDist; look += 10.f) {
            if (isHazardAt(nearby, px + look, py, 14.f)) {
                hazardAhead = true;
                if (look <= hazardNearDist) hazardImmediate = true;
                break;
            }
        }

        bool wallBlocking = isWallAhead(nearby, px, py, 64.f * speedMult, now.flipped);
        if (!hazardAhead && !wallBlocking) {
            return false;
        }

        // If a spike or solid wall is right in front of the cube, ALWAYS jump rather than freezing!
        if (wallBlocking || hazardImmediate) {
            return true;
        }

        bool jumpSafe = simulateCubeBranch(nearby, now, true, m_lookaheadJumps, speed, floorY, ceilY);
        if (!jumpSafe) {
            return isHazardAt(nearby, px + 62.f * speedMult, py, 14.f);
        }

        PredictedState delayed = now;
        delayed.x += speed * 0.03f;
        bool delayedSafe = !isHazardAt(nearby, delayed.x, delayed.y, 13.f) &&
            simulateCubeBranch(nearby, delayed, true, m_lookaheadJumps, speed, floorY, ceilY);
        if (!delayedSafe) return true;

        return isHazardAt(nearby, px + 76.f * speedMult, py, 14.f);
    }

    // Compute corridor target Y from upcoming solids and hazards for Ship/Wave/UFO/Ball
    float safeMin = floorY + 26.f;
    float safeMax = std::min(ceilY - 26.f, 345.f);
    for (auto const& o : nearby) {
        float dx = o.minX - px;
        if (dx < -10.f || dx > 250.f * speedMult) continue;
        float midY = (o.minY + o.maxY) * 0.5f;
        if (midY <= py) {
            safeMin = std::max(safeMin, o.maxY + 26.f);
        } else {
            safeMax = std::min(safeMax, o.minY - 26.f);
        }
    }
    if (safeMax < safeMin) {
        float avg = (safeMin + safeMax) * 0.5f;
        safeMin = avg - 12.f;
        safeMax = avg + 12.f;
    }
    float targetY = (safeMin + safeMax) * 0.5f;

    bool pressSafe = simulateHoldMode(nearby, now, mode, true, speed, floorY, ceilY);
    bool releaseSafe = simulateHoldMode(nearby, now, mode, false, speed, floorY, ceilY);

    if (mode == BotMode::Ball) {
        if (!player->m_isOnGround) return false;
        if (pressSafe && !releaseSafe) return true;
        if (!pressSafe && releaseSafe) return false;
        for (float look = 16.f; look <= 86.f * speedMult; look += 12.f) {
            if (isHazardAt(nearby, px + look, py, 13.f)) return true;
        }
        return isWallAhead(nearby, px, py, 66.f * speedMult, now.flipped);
    }

    if (mode == BotMode::UFO) {
        if (m_ufoCooldown > 0.f) return false;
        bool wantHop = false;
        if (pressSafe && !releaseSafe) wantHop = true;
        else if (!pressSafe && releaseSafe) wantHop = false;
        else if (!now.flipped) wantHop = (py < targetY - 10.f && now.vy < 45.f);
        else wantHop = (py > targetY + 10.f && now.vy > -45.f);

        if (wantHop) m_ufoCooldown = 0.14f;
        return wantHop;
    }

    // Ship & Wave
    if (pressSafe && !releaseSafe) return true;
    if (!pressSafe && releaseSafe) return false;

    if (mode == BotMode::Wave) {
        bool below = py < targetY - 4.f;
        bool above = py > targetY + 4.f;
        if (!now.flipped) {
            if (below) return true;
            if (above) return false;
        } else {
            if (above) return true;
            if (below) return false;
        }
        return m_holding;
    }

    // Ship PD control
    float projectedY = py + now.vy * 0.14f;
    m_holding = now.flipped ? (projectedY > targetY) : (projectedY < targetY);
    return m_holding;
}
