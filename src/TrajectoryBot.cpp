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
    m_waveCooldown = 0.f;
    m_swingCooldown = 0.f;
    m_robotHoldTimer = 0.f;
    m_orbTapTimer = 0.f;
    m_lastOrbX = -99999.f;
    m_lastX = -99999.f;
}

BotMode TrajectoryBot::detectMode(PlayerObject* player) const {
    if (!player) return BotMode::Cube;
    if (player->m_isSwing) return BotMode::Swing;
    if (player->m_isSpider) return BotMode::Spider;
    if (player->m_isRobot) return BotMode::Robot;
    if (player->m_isDart) return BotMode::Wave;
    if (player->m_isBird) return BotMode::UFO;
    if (player->m_isBall) return BotMode::Ball;
    if (player->m_isShip) return BotMode::Ship;
    return BotMode::Cube;
}

bool TrajectoryBot::isJumpOrbId(int id) {
    // Yellow, Blue, Pink, Green, Red, Green/Pink Dash, Spider Orb
    return id == 36 || id == 84 || id == 141 || id == 1022 || id == 1333 || id == 1704 || id == 1751 || id == 3004;
}

std::vector<ObjBox> TrajectoryBot::collectNearby(PlayLayer* playLayer, float playerX, float maxLook) const {
    std::vector<ObjBox> out;
    if (!playLayer || !playLayer->m_objects) return out;
    out.reserve(64);

    float minBound = playerX - 24.f;
    float maxBound = playerX + maxLook;

    for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
        if (!obj) continue;
        float ox = obj->getPositionX();
        if (ox < minBound || ox > maxBound) continue;

        auto type = obj->m_objectType;
        int id = obj->m_objectID;
        bool isHaz = (type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard);
        bool isSol = (type == GameObjectType::Solid);
        bool isOrb = isJumpOrbId(id);
        if (!isHaz && !isSol && !isOrb) continue;

        auto box = obj->getObjectRect();
        if (box.size.width <= 0.5f || box.size.height <= 0.5f) continue;

        float cx = box.origin.x + box.size.width * 0.5f;
        float cy = box.origin.y + box.size.height * 0.5f;

        if (isHaz) {
            // Closer to real GD slim spike/saw hitbox to prevent phantom jumps over distant spikes
            float padX = box.size.width * 0.30f;
            float padBot = box.size.height * 0.12f;
            float padTop = box.size.height * 0.24f;
            float minX = box.origin.x + padX;
            float maxX = box.origin.x + box.size.width - padX;
            float minY = box.origin.y + padBot;
            float maxY = box.origin.y + box.size.height - padTop;
            if (maxX <= minX) { minX = cx - 2.f; maxX = cx + 2.f; }
            if (maxY <= minY) { minY = cy - 2.f; maxY = cy + 2.f; }
            out.push_back(ObjBox { minX, maxX, minY, maxY, cx, cy, id, true, false, false });
        } else if (isSol) {
            out.push_back(ObjBox {
                box.origin.x,
                box.origin.x + box.size.width,
                box.origin.y,
                box.origin.y + box.size.height,
                cx,
                cy,
                id,
                false,
                true,
                false
            });
        } else {
            out.push_back(ObjBox {
                cx - 18.f,
                cx + 18.f,
                cy - 18.f,
                cy + 18.f,
                cx,
                cy,
                id,
                false,
                false,
                true
            });
        }
    }
    return out;
}

bool TrajectoryBot::isHazardAt(std::vector<ObjBox> const& objs, float x, float y, float halfX, float halfY) const {
    float pMinX = x - halfX;
    float pMaxX = x + halfX;
    float pMinY = y - halfY;
    float pMaxY = y + halfY;
    for (auto const& o : objs) {
        if (!o.hazard && !o.solid) continue;
        if (pMaxX >= o.minX && pMinX <= o.maxX && pMaxY >= o.minY && pMinY <= o.maxY) {
            return true;
        }
    }
    return false;
}

bool TrajectoryBot::findUpcomingHazard(
    std::vector<ObjBox> const& objs,
    float px,
    float py,
    float minDx,
    float maxDx,
    bool flipped,
    float& outDx
) const {
    bool found = false;
    float bestDx = 99999.f;
    // Match player body lane strictly so ceiling spikes above don't trigger floor jumps
    float bodyMinY = flipped ? (py - 14.f) : (py - 13.f);
    float bodyMaxY = flipped ? (py + 13.f) : (py + 14.f);

    for (auto const& o : objs) {
        if (!o.hazard) continue;
        if (o.maxX < px + 8.f) continue;
        float dx = o.minX - px;
        if (dx < minDx || dx > maxDx) continue;
        if (o.maxY < bodyMinY || o.minY > bodyMaxY) continue;
        if (dx < bestDx) {
            bestDx = dx;
            found = true;
        }
    }
    if (found) outDx = bestDx;
    return found;
}

bool TrajectoryBot::findUpcomingWall(
    std::vector<ObjBox> const& objs,
    float px,
    float py,
    float minDx,
    float maxDx,
    bool flipped,
    float& outDx,
    float& outTopY
) const {
    bool found = false;
    float bestDx = 99999.f;
    float bestTop = py;

    for (auto const& o : objs) {
        if (!o.solid) continue;
        // Must be strictly ahead of the player's front edge (ignore floor/ceiling beneath feet)
        if (o.minX <= px + 12.f) continue;
        float dx = o.minX - px;
        if (dx < minDx || dx > maxDx) continue;

        if (!flipped) {
            // Real vertical face blocking upright body (player feet are around py - 15)
            if (o.maxY <= py - 9.f) continue;
            if (o.minY >= py + 11.f) continue;
            if (dx < bestDx) {
                bestDx = dx;
                bestTop = o.maxY;
                found = true;
            }
        } else {
            if (o.minY >= py + 9.f) continue;
            if (o.maxY <= py - 11.f) continue;
            if (dx < bestDx) {
                bestDx = dx;
                bestTop = o.minY;
                found = true;
            }
        }
    }
    if (found) {
        outDx = bestDx;
        outTopY = bestTop;
    }
    return found;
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

bool TrajectoryBot::simulateHoldMode(
    std::vector<ObjBox> const& objs,
    PredictedState state,
    BotMode mode,
    bool hold,
    float horizontalSpeed,
    float floorY,
    float ceilY
) {
    int horizon = (mode == BotMode::Wave) ? 36 : 64;
    for (int step = 0; step < horizon; ++step) {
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
            float g = (mode == BotMode::UFO) ? -1550.f : -1950.f;
            if (mode == BotMode::UFO && step == 0 && hold) {
                state.vy = kUfoHopVelocity * (state.flipped ? -1.f : 1.f);
            }
            state.vy += g * (state.flipped ? -1.f : 1.f) * kDt;
        }

        state.y += state.vy * kDt;
        if (state.y < floorY) {
            if (mode == BotMode::Wave) return false;
            state.y = floorY;
            state.vy = 0.f;
        }
        if (state.y > ceilY) {
            if (mode == BotMode::Wave) return false;
            state.y = ceilY;
            state.vy = 0.f;
        }
        float hx = (mode == BotMode::Wave) ? 5.f : 9.f;
        float hy = (mode == BotMode::Wave) ? 5.f : 9.f;
        if (isHazardAt(objs, state.x, state.y, hx, hy)) {
            return false;
        }
    }
    return true;
}

bool TrajectoryBot::decideInput(PlayLayer* playLayer, PlayerObject* player, float dt) {
    if (!playLayer || !player) return false;
    (void)m_internalOnly;

    float safeDt = std::clamp(dt, 0.f, 0.05f);
    BotMode mode = detectMode(player);
    float speedMult = std::clamp(static_cast<float>(player->m_playerSpeed), 0.5f, 2.5f);
    float speed = 311.58f * speedMult;
    float px = player->getPositionX();
    float py = player->getPositionY();

    if (px < m_lastX - 10.f) {
        this->reset();
    }
    m_lastX = px;

    m_ufoCooldown = std::max(0.f, m_ufoCooldown - safeDt);
    m_waveCooldown = std::max(0.f, m_waveCooldown - safeDt);
    m_swingCooldown = std::max(0.f, m_swingCooldown - safeDt);
    m_robotHoldTimer = std::max(0.f, m_robotHoldTimer - safeDt);
    m_orbTapTimer = std::max(0.f, m_orbTapTimer - safeDt);

    float floorY = 105.f;
    float ceilY = std::max(380.f, py + 150.f);
    auto nearby = collectNearby(playLayer, px, 320.f * speedMult);

    PredictedState now {
        px,
        py,
        static_cast<float>(player->m_yVelocity),
        player->m_isOnGround,
        player->m_isUpsideDown,
        true
    };

    // Continue active orb tap cleanly so GD registers the ring click
    if (m_orbTapTimer > 0.f) {
        m_holding = true;
        return true;
    }

    // Trigger jump orbs cleanly when overlapping (ignore Ship/Wave/Swing where flying steers naturally)
    if (mode == BotMode::Cube || mode == BotMode::Robot || mode == BotMode::Ball || mode == BotMode::UFO || mode == BotMode::Spider) {
        for (auto const& o : nearby) {
            if (!o.orb) continue;
            if (std::fabs(o.cx - m_lastOrbX) < 12.f) continue;
            if (std::fabs(o.cx - px) <= 18.f && std::fabs(o.cy - py) <= 22.f) {
                m_lastOrbX = o.cx;
                m_orbTapTimer = (o.objectId == 1704 || o.objectId == 1751) ? 0.14f : 0.055f;
                m_holding = true;
                return true;
            }
        }
    }

    // 1. CUBE: crisp single jump right in the sweet spot before real spikes or blocking walls
    if (mode == BotMode::Cube) {
        m_holding = false;
        if (!player->m_isOnGround) return false;

        float hazDx = 0.f;
        float wallDx = 0.f;
        float wallTop = py;
        float maxHazDx = 68.f * speedMult;
        float maxWallDx = 56.f * speedMult;

        bool hasHaz = findUpcomingHazard(nearby, px, py, 10.f, maxHazDx, now.flipped, hazDx);
        bool hasWall = findUpcomingWall(nearby, px, py, 12.f, maxWallDx, now.flipped, wallDx, wallTop);

        if (hasHaz || hasWall) {
            m_holding = true;
            return true;
        }
        return false;
    }

    // 2. ROBOT: variable-height jump hold sized to the obstacle ahead
    if (mode == BotMode::Robot) {
        if (m_robotHoldTimer > 0.f && !player->m_isOnGround) {
            m_holding = true;
            return true;
        }
        m_holding = false;
        if (!player->m_isOnGround) return false;

        float hazDx = 0.f;
        float wallDx = 0.f;
        float wallTop = py;
        bool hasHaz = findUpcomingHazard(nearby, px, py, 10.f, 70.f * speedMult, now.flipped, hazDx);
        bool hasWall = findUpcomingWall(nearby, px, py, 12.f, 60.f * speedMult, now.flipped, wallDx, wallTop);

        if (hasHaz || hasWall) {
            float neededLift = hasWall ? std::fabs(wallTop - py) : 34.f;
            m_robotHoldTimer = std::clamp(0.08f + (neededLift / 380.f), 0.10f, 0.28f);
            m_holding = true;
            return true;
        }
        return false;
    }

    // 3. BALL & SPIDER: calm gravity switch on ground only when blocked ahead
    if (mode == BotMode::Ball || mode == BotMode::Spider) {
        m_holding = false;
        if (!player->m_isOnGround) return false;

        float hazDx = 0.f;
        float wallDx = 0.f;
        float wallTop = py;
        float hazRange = (mode == BotMode::Spider) ? 58.f * speedMult : 66.f * speedMult;
        float wallRange = 54.f * speedMult;

        bool hasHaz = findUpcomingHazard(nearby, px, py, 12.f, hazRange, now.flipped, hazDx);
        bool hasWall = findUpcomingWall(nearby, px, py, 14.f, wallRange, now.flipped, wallDx, wallTop);

        if (hasHaz || hasWall) {
            m_holding = true;
            return true;
        }
        return false;
    }

    // Compute real corridor bounds [safeMin, safeMax] ahead for flying modes (Ship, UFO, Wave, Swing)
    float safeMin = floorY + 24.f;
    float safeMax = std::min(ceilY - 24.f, 345.f);
    float lookAheadX = (mode == BotMode::Wave) ? 140.f * speedMult : 230.f * speedMult;
    for (auto const& o : nearby) {
        if (!o.solid && !o.hazard) continue;
        if (o.maxX < px - 6.f || o.minX > px + lookAheadX) continue;
        if (o.cy <= py) {
            safeMin = std::max(safeMin, o.maxY + 22.f);
        } else {
            safeMax = std::min(safeMax, o.minY - 22.f);
        }
    }
    if (safeMax < safeMin) {
        float mid = (safeMin + safeMax) * 0.5f;
        safeMin = mid - 10.f;
        safeMax = mid + 10.f;
    }
    float targetY = (safeMin + safeMax) * 0.5f;
    float corridorHalf = std::max(8.f, (safeMax - safeMin) * 0.5f);

    // 4. UFO: calm discrete hops with cooldown
    if (mode == BotMode::UFO) {
        m_holding = false;
        if (m_ufoCooldown > 0.f) return false;

        bool pressSafe = simulateHoldMode(nearby, now, mode, true, speed, floorY, ceilY);
        bool releaseSafe = simulateHoldMode(nearby, now, mode, false, speed, floorY, ceilY);

        bool wantHop = false;
        if (pressSafe && !releaseSafe) wantHop = true;
        else if (!pressSafe && releaseSafe) wantHop = false;
        else if (!now.flipped) wantHop = (py < targetY - 10.f && now.vy < 35.f);
        else wantHop = (py > targetY + 10.f && now.vy > -35.f);

        if (wantHop) {
            m_ufoCooldown = 0.16f;
            m_holding = true;
            return true;
        }
        return false;
    }

    // 5. SWING: tap to toggle gravity (never continuous hold!), calm cooldown
    if (mode == BotMode::Swing) {
        m_holding = false;
        if (m_swingCooldown > 0.f) return false;

        float predictedY = py + now.vy * 0.18f;
        bool goingWrongWay = now.flipped ? (predictedY < targetY - 18.f && now.vy < 0.f)
                                         : (predictedY > targetY + 18.f && now.vy > 0.f);
        if (goingWrongWay) {
            m_swingCooldown = 0.17f;
            m_holding = true;
            return true;
        }
        return false;
    }

    // 6. WAVE: smooth corridor glide with real hysteresis & cooldown (ZERO autoclick spam!)
    if (mode == BotMode::Wave) {
        float dirSign = now.flipped ? -1.f : 1.f;
        float deadband = std::clamp(corridorHalf * 0.48f, 9.f, 24.f);
        bool imminentDanger = isHazardAt(nearby, px + 24.f * speedMult, py + (m_holding ? dirSign : -dirSign) * 18.f, 7.f, 7.f);

        if (imminentDanger) {
            m_holding = !m_holding;
            m_waveCooldown = 0.06f;
            return m_holding;
        }

        if (m_waveCooldown > 0.f) {
            return m_holding;
        }

        bool wantHold = m_holding;
        if (!now.flipped) {
            if (py < targetY - deadband) wantHold = true;
            else if (py > targetY + deadband) wantHold = false;
        } else {
            if (py > targetY + deadband) wantHold = true;
            else if (py < targetY - deadband) wantHold = false;
        }

        if (wantHold != m_holding) {
            m_holding = wantHold;
            m_waveCooldown = 0.085f;
        }
        return m_holding;
    }

    // 7. SHIP (default flying): smooth PD flight with lookahead safety override
    bool pressSafe = simulateHoldMode(nearby, now, mode, true, speed, floorY, ceilY);
    bool releaseSafe = simulateHoldMode(nearby, now, mode, false, speed, floorY, ceilY);
    if (pressSafe && !releaseSafe) {
        m_holding = true;
        return true;
    }
    if (!pressSafe && releaseSafe) {
        m_holding = false;
        return false;
    }

    float projectedY = py + now.vy * 0.14f;
    m_holding = now.flipped ? (projectedY > targetY) : (projectedY < targetY);
    return m_holding;
}
