#include "TrajectoryBot.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using namespace geode::prelude;

namespace {
    constexpr float kBaseGroundTop = 90.f;
    constexpr float kNegInf = -1e9f;

    // Real GD physics calibrated in cocos units/sec (1 block = 30 units)
    struct ModePhysics {
        float cubeJump;
        float cubeGrav;
        float maxFall;
        float robotJumpInit;
        float robotBoost;
        float ballGrav;
        float ufoHop;
        float ufoGrav;
        float shipAccel;
        float shipGrav;
        float shipMaxVy;
        float swingAccel;
        float swingMaxVy;
        float waveSlope;
    };

    ModePhysics getPhysics(bool mini) {
        if (mini) {
            return ModePhysics {
                515.f,   // cubeJump (~1.6 block peak)
                2760.f,  // cubeGrav
                820.f,   // maxFall
                380.f,   // robotJumpInit
                1480.f,  // robotBoost
                2400.f,  // ballGrav
                430.f,   // ufoHop
                1950.f,  // ufoGrav
                1220.f,  // shipAccel
                1040.f,  // shipGrav
                490.f,   // shipMaxVy
                1550.f,  // swingAccel
                510.f,   // swingMaxVy
                2.0f     // mini wave ~63 deg
            };
        }
        return ModePhysics {
            670.f,   // cubeJump (~2.23 block peak, ~125px span at 1x)
            3350.f,  // cubeGrav
            920.f,   // maxFall
            430.f,   // robotJumpInit
            1650.f,  // robotBoost
            2900.f,  // ballGrav
            515.f,   // ufoHop
            2050.f,  // ufoGrav
            1100.f,  // shipAccel
            940.f,   // shipGrav
            450.f,   // shipMaxVy
            1380.f,  // swingAccel
            470.f,   // swingMaxVy
            1.0f     // normal wave 45 deg
        };
    }

    float circleRectDistSq(float cx, float cy, float minX, float maxX, float minY, float maxY) {
        float closestX = std::clamp(cx, minX, maxX);
        float closestY = std::clamp(cy, minY, maxY);
        float dx = cx - closestX;
        float dy = cy - closestY;
        return dx * dx + dy * dy;
    }

    float scoreRollout(RolloutResult const& r) {
        float clearBonus = std::clamp(r.minClearance, -20.f, 22.f) * 1.4f;
        float jumpPenalty = static_cast<float>(r.jumpsUsed) * 2.5f;
        return r.endX + clearBonus - jumpPenalty + (r.survived ? 500.f : 0.f);
    }
}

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
    m_lastY = 0.f;
    m_hasLastPos = false;
    m_estVx = 311.58f;
    m_estVy = 0.f;
    m_arenaCeilY = 390.f;
    m_cacheCenterX = -99999.f;
    m_cacheAge = 999.f;
    m_trace.clear();
}

void TrajectoryBot::clearLevelMemory() {
    m_deathHints.clear();
    this->reset();
}

void TrajectoryBot::recordDeath(float deathX) {
    float targetX = deathX - 55.f;
    BotMode targetMode = BotMode::Cube;
    if (!m_trace.empty()) {
        for (int i = static_cast<int>(m_trace.size()) - 1; i >= 0; --i) {
            float dx = deathX - m_trace[i].x;
            if (dx >= 20.f && dx <= 150.f) {
                targetX = m_trace[i].x;
                targetMode = m_trace[i].mode;
                if (m_trace[i].held) break;
            }
        }
    }

    for (auto& h : m_deathHints) {
        if (std::fabs(h.x - targetX) < 36.f && h.mode == targetMode) {
            h.deaths++;
            h.variant = (h.variant + 1) % 6;
            m_trace.clear();
            return;
        }
    }

    if (m_deathHints.size() >= 64) {
        m_deathHints.erase(m_deathHints.begin());
    }
    m_deathHints.push_back(DeathHint { targetX, targetMode, 1, 1 });
    m_trace.clear();
}

DeathHint const* TrajectoryBot::findHintNear(float x, BotMode mode) const {
    for (auto const& h : m_deathHints) {
        if (h.mode == mode && std::fabs(h.x - x) < 42.f) {
            return &h;
        }
    }
    return nullptr;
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

float TrajectoryBot::speedFromPortal(float playerSpeed) {
    if (playerSpeed < 0.8f) return 251.16f;   // 0.5x (internal 0.7)
    if (playerSpeed < 1.0f) return 311.58f;   // 1x   (internal 0.9)
    if (playerSpeed < 1.2f) return 387.42f;   // 2x   (internal 1.1)
    if (playerSpeed < 1.45f) return 468.00f;  // 3x   (internal 1.3)
    return 576.00f;                           // 4x   (internal 1.6)
}

bool TrajectoryBot::isJumpOrbId(int id) {
    // Yellow(36), Blue(84), Pink(141), Green(1022), Red(1333), GreenDash(1704), PinkDash(1751), SpiderOrb(3004)
    return id == 36 || id == 84 || id == 141 || id == 1022 || id == 1333 || id == 1704 || id == 1751 || id == 3004;
}

bool TrajectoryBot::isJumpPadId(int id) {
    // Yellow(35), Blue(67), Pink(140), Red(1332), SpiderPad(3005)
    return id == 35 || id == 67 || id == 140 || id == 1332 || id == 3005;
}

void TrajectoryBot::refreshCache(PlayLayer* playLayer, float px, float lookAhead, float dt) {
    m_cacheAge += dt;
    if (std::fabs(px - m_cacheCenterX) < 42.f && m_cacheAge < 0.05f && !m_cachedObjs.empty()) {
        return;
    }

    m_cachedObjs.clear();
    m_cacheCenterX = px;
    m_cacheAge = 0.f;

    if (!playLayer || !playLayer->m_objects) return;
    m_cachedObjs.reserve(128);

    float minBound = px - 45.f;
    float maxBound = px + lookAhead + 180.f;

    for (auto* obj : CCArrayExt<GameObject*>(playLayer->m_objects)) {
        if (!obj) continue;
        if (obj->m_isGroupDisabled) continue;

        float ox = obj->getPositionX();
        if (ox < minBound || ox > maxBound) continue;

        auto type = obj->m_objectType;
        int id = obj->m_objectID;
        bool isSpike = (type == GameObjectType::Hazard);
        bool isSaw = (type == GameObjectType::AnimatedHazard);
        bool isSol = (type == GameObjectType::Solid);
        bool isOrb = isJumpOrbId(id);
        bool isPad = isJumpPadId(id);
        if (!isSpike && !isSaw && !isSol && !isOrb && !isPad) continue;

        auto box = obj->getObjectRect();
        if (box.size.width <= 0.5f || box.size.height <= 0.5f) continue;

        float cx = box.origin.x + box.size.width * 0.5f;
        float cy = box.origin.y + box.size.height * 0.5f;

        if (isSaw) {
            float rad = std::max(3.f, std::min(box.size.width, box.size.height) * 0.34f);
            m_cachedObjs.push_back(ObjBox {
                cx - rad, cx + rad, cy - rad, cy + rad, cx, cy, rad,
                id, true, true, false, false, false, false
            });
        } else if (isSpike) {
            float padX = box.size.width * 0.34f;
            float padBot = box.size.height * 0.16f;
            float padTop = box.size.height * 0.28f;
            float minX = box.origin.x + padX;
            float maxX = box.origin.x + box.size.width - padX;
            float minY = box.origin.y + padBot;
            float maxY = box.origin.y + box.size.height - padTop;
            if (maxX <= minX) { minX = cx - 2.5f; maxX = cx + 2.5f; }
            if (maxY <= minY) { minY = cy - 2.5f; maxY = cy + 2.5f; }
            m_cachedObjs.push_back(ObjBox {
                minX, maxX, minY, maxY, cx, cy, 0.f,
                id, true, false, false, false, false, false
            });
        } else if (isSol) {
            m_cachedObjs.push_back(ObjBox {
                box.origin.x,
                box.origin.x + box.size.width,
                box.origin.y,
                box.origin.y + box.size.height,
                cx, cy, 0.f,
                id, false, false, true, obj->m_isPassable, false, false
            });
        } else if (isOrb) {
            m_cachedObjs.push_back(ObjBox {
                cx - 19.f, cx + 19.f, cy - 19.f, cy + 19.f, cx, cy, 19.f,
                id, false, false, false, false, true, false
            });
        } else {
            m_cachedObjs.push_back(ObjBox {
                cx - 16.f, cx + 16.f, box.origin.y, box.origin.y + 12.f, cx, cy, 0.f,
                id, false, false, false, false, false, true
            });
        }
    }

    std::sort(m_cachedObjs.begin(), m_cachedObjs.end(), [](ObjBox const& a, ObjBox const& b) {
        return a.minX < b.minX;
    });
}

void TrajectoryBot::collectWindow(float minX, float maxX, std::vector<ObjBox>& out) const {
    out.clear();
    for (auto const& o : m_cachedObjs) {
        if (o.minX > maxX) break;
        if (o.maxX < minX) continue;
        out.push_back(o);
    }
}

bool TrajectoryBot::hitsHazard(
    std::vector<ObjBox> const& objs,
    float x,
    float y,
    float halfW,
    float halfH,
    float& outClearance
) const {
    float pMinX = x - halfW;
    float pMaxX = x + halfW;
    float pMinY = y - halfH;
    float pMaxY = y + halfH;
    outClearance = std::min(outClearance, 30.f);

    for (auto const& o : objs) {
        if (!o.hazard) continue;
        if (o.circleHazard) {
            float dSq = circleRectDistSq(o.cx, o.cy, pMinX, pMaxX, pMinY, pMaxY);
            if (dSq <= o.radius * o.radius) {
                outClearance = -10.f;
                return true;
            }
            float dist = std::sqrt(dSq) - o.radius;
            if (dist < outClearance) outClearance = dist;
        } else {
            if (pMaxX >= o.minX && pMinX <= o.maxX && pMaxY >= o.minY && pMinY <= o.maxY) {
                outClearance = -10.f;
                return true;
            }
            float dx = std::max(0.f, std::max(o.minX - pMaxX, pMinX - o.maxX));
            float dy = std::max(0.f, std::max(o.minY - pMaxY, pMinY - o.maxY));
            float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < outClearance) outClearance = dist;
        }
    }
    return false;
}

float TrajectoryBot::findOppositeSurfaceY(
    std::vector<ObjBox> const& objs,
    float x,
    float currentY,
    bool currentlyFlipped,
    float halfSize,
    float floorY,
    float ceilY
) const {
    if (!currentlyFlipped) {
        float best = ceilY;
        for (auto const& o : objs) {
            if (!o.solid) continue;
            if (x + halfSize * 0.7f < o.minX || x - halfSize * 0.7f > o.maxX) continue;
            float surface = o.minY - halfSize;
            if (surface > currentY + 6.f && surface < best) {
                best = surface;
            }
        }
        return best;
    } else {
        float best = floorY;
        for (auto const& o : objs) {
            if (!o.solid) continue;
            if (x + halfSize * 0.7f < o.minX || x - halfSize * 0.7f > o.maxX) continue;
            float surface = o.maxY + halfSize;
            if (surface < currentY - 6.f && surface > best) {
                best = surface;
            }
        }
        return best;
    }
}

void TrajectoryBot::applyPadEffect(
    PredictedState& st,
    int padId,
    bool mini,
    std::vector<ObjBox> const& objs,
    float floorY,
    float ceilY
) const {
    auto phys = getPhysics(mini);
    float halfSize = mini ? 9.f : 15.f;
    float dir = st.flipped ? -1.f : 1.f;
    if (padId == 35) { // Yellow pad
        st.vy = phys.cubeJump * 1.28f * dir;
        st.onGround = false;
    } else if (padId == 140) { // Pink pad
        st.vy = phys.cubeJump * 0.90f * dir;
        st.onGround = false;
    } else if (padId == 1332) { // Red pad
        st.vy = phys.cubeJump * 1.62f * dir;
        st.onGround = false;
    } else if (padId == 67) { // Blue gravity pad
        st.flipped = !st.flipped;
        st.vy = -dir * 180.f;
        st.onGround = false;
    } else if (padId == 3005) { // Spider pad
        st.y = findOppositeSurfaceY(objs, st.x, st.y, st.flipped, halfSize, floorY, ceilY);
        st.flipped = !st.flipped;
        st.vy = 0.f;
        st.onGround = true;
    }
}

void TrajectoryBot::applyOrbEffect(
    PredictedState& st,
    int orbId,
    bool mini,
    float speed,
    std::vector<ObjBox> const& objs,
    float floorY,
    float ceilY
) const {
    auto phys = getPhysics(mini);
    float halfSize = mini ? 9.f : 15.f;
    float dir = st.flipped ? -1.f : 1.f;
    if (orbId == 36) { // Yellow orb
        st.vy = phys.cubeJump * 1.02f * dir;
        st.onGround = false;
    } else if (orbId == 141) { // Pink orb
        st.vy = phys.cubeJump * 0.74f * dir;
        st.onGround = false;
    } else if (orbId == 1333) { // Red orb
        st.vy = phys.cubeJump * 1.38f * dir;
        st.onGround = false;
    } else if (orbId == 84) { // Blue gravity orb
        st.flipped = !st.flipped;
        st.vy = -dir * 240.f;
        st.onGround = false;
    } else if (orbId == 1022) { // Green orb (flip + jump)
        st.flipped = !st.flipped;
        st.vy = phys.cubeJump * 0.96f * (st.flipped ? -1.f : 1.f);
        st.onGround = false;
    } else if (orbId == 1704) { // Green dash orb
        st.vy = 0.f;
        st.onGround = false;
        st.x += speed * 0.08f;
    } else if (orbId == 1751) { // Pink dash orb
        st.flipped = !st.flipped;
        st.vy = 0.f;
        st.onGround = false;
        st.x += speed * 0.08f;
    } else if (orbId == 3004) { // Spider orb
        st.y = findOppositeSurfaceY(objs, st.x, st.y, st.flipped, halfSize, floorY, ceilY);
        st.flipped = !st.flipped;
        st.vy = 0.f;
        st.onGround = true;
    }
}

bool TrajectoryBot::stepPhysics(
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
) const {
    auto phys = getPhysics(mini);
    float halfSize = mini ? 9.f : 15.f;
    float hazHalf = (mode == BotMode::Wave) ? 3.5f : (mini ? 5.2f : 8.5f);
    float dir = st.flipped ? -1.f : 1.f;
    float prevY = st.y;

    st.x += speed * dt;

    if (mode == BotMode::Cube || mode == BotMode::Robot) {
        st.vy = std::clamp(st.vy - phys.cubeGrav * dir * dt, -phys.maxFall, phys.maxFall);
    } else if (mode == BotMode::Ball || mode == BotMode::Spider) {
        st.vy = std::clamp(st.vy - phys.ballGrav * dir * dt, -phys.maxFall, phys.maxFall);
    } else if (mode == BotMode::UFO) {
        st.vy = std::clamp(st.vy - phys.ufoGrav * dir * dt, -520.f, 520.f);
    }
    st.y += st.vy * dt;

    st.onGround = false;

    if (st.y <= floorY) {
        if (mode == BotMode::Wave) {
            st.alive = false;
            return false;
        }
        st.y = floorY;
        if (!st.flipped) {
            st.vy = 0.f;
            st.onGround = true;
        } else if (solidFloorSlide) {
            st.vy = std::max(0.f, st.vy);
        }
    }
    if (st.y >= ceilY) {
        if (mode == BotMode::Wave) {
            st.alive = false;
            return false;
        }
        if (solidFloorSlide || st.flipped || mode == BotMode::Ship || mode == BotMode::UFO || mode == BotMode::Swing || mode == BotMode::Ball || mode == BotMode::Spider) {
            st.y = ceilY;
            st.vy = st.flipped ? 0.f : std::min(0.f, st.vy);
            if (st.flipped) st.onGround = true;
        }
    }

    // Pads
    for (auto const& o : objs) {
        if (!o.pad) continue;
        if (std::fabs(o.cx - lastPadX) < 12.f) continue;
        if (st.x + halfSize >= o.minX && st.x - halfSize <= o.maxX &&
            st.y + halfSize >= o.minY && st.y - halfSize <= o.maxY) {
            lastPadX = o.cx;
            applyPadEffect(st, o.objectId, mini, objs, floorY, ceilY);
        }
    }

    // Separate safe top/bottom landings vs lethal front wall hits
    float solHalfX = halfSize * 0.88f;
    float solHalfY = halfSize * 0.94f;
    for (auto const& o : objs) {
        if (!o.solid) continue;
        if (st.x + solHalfX < o.minX || st.x - solHalfX > o.maxX) continue;
        if (st.y + solHalfY < o.minY || st.y - solHalfY > o.maxY) continue;

        if (!st.flipped) {
            if (prevY - halfSize >= o.maxY - 12.f && st.vy <= 80.f) {
                st.y = o.maxY + halfSize;
                st.vy = 0.f;
                st.onGround = true;
                continue;
            }
            if (solidFloorSlide && prevY + halfSize <= o.minY + 12.f && st.vy >= -80.f) {
                st.y = o.minY - halfSize;
                st.vy = 0.f;
                continue;
            }
        } else {
            if (prevY + halfSize <= o.minY + 12.f && st.vy >= -80.f) {
                st.y = o.minY - halfSize;
                st.vy = 0.f;
                st.onGround = true;
                continue;
            }
            if (solidFloorSlide && prevY - halfSize >= o.maxY - 12.f && st.vy <= 80.f) {
                st.y = o.maxY + halfSize;
                st.vy = 0.f;
                continue;
            }
        }

        if (o.passable) continue;
        if (allowSolidsAsLethalWall) {
            st.alive = false;
            return false;
        }
    }

    if (hitsHazard(objs, st.x, st.y, hazHalf, hazHalf, minClearance)) {
        st.alive = false;
        return false;
    }

    return true;
}

RolloutResult TrajectoryBot::simulateGroundMode(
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
) const {
    auto phys = getPhysics(mini);
    float halfSize = mini ? 9.f : 15.f;
    PredictedState st = start;
    float elapsed = 0.f;
    float minClearance = 30.f;
    float lastPadX = -99999.f;
    bool actionTriggered = false;
    float holdLeft = 0.f;
    int jumpsUsed = 0;
    bool doAction = (delayBeforeAction < 0.9f);

    while (elapsed < horizonSec) {
        if (doAction && !actionTriggered && elapsed >= delayBeforeAction && st.onGround) {
            actionTriggered = true;
            jumpsUsed++;
            float dir = st.flipped ? -1.f : 1.f;
            if (mode == BotMode::Cube) {
                st.vy = phys.cubeJump * dir;
                st.onGround = false;
            } else if (mode == BotMode::Robot) {
                st.vy = phys.robotJumpInit * dir;
                holdLeft = holdDuration;
                st.onGround = false;
            } else if (mode == BotMode::Ball) {
                st.flipped = !st.flipped;
                st.vy = -dir * 120.f;
                st.onGround = false;
            } else if (mode == BotMode::Spider) {
                st.y = findOppositeSurfaceY(objs, st.x, st.y, st.flipped, halfSize, floorY, ceilY);
                st.flipped = !st.flipped;
                st.vy = 0.f;
                st.onGround = true;
            }
        }

        if (mode == BotMode::Robot && holdLeft > 0.f) {
            float dir = st.flipped ? -1.f : 1.f;
            st.vy += phys.robotBoost * dir * kSimDt;
            holdLeft -= kSimDt;
        }

        bool alive = stepPhysics(
            objs, st, mode, mini, speed, kSimDt, floorY, ceilY,
            true, false, minClearance, lastPadX
        );
        elapsed += kSimDt;

        if (!alive) {
            return RolloutResult { false, st.x, st.y, minClearance, jumpsUsed };
        }

        if (actionTriggered && st.onGround && depthLeft > 0 && elapsed < horizonSec - 0.10f) {
            float rem = horizonSec - elapsed;
            auto bestSub = simulateGroundMode(objs, st, mode, mini, speed, floorY, ceilY, 99.f, 0.f, rem, 0);
            if (!bestSub.survived) {
                static const std::array<float, 5> kNextDelays = { 0.f, 0.04f, 0.09f, 0.15f, 0.22f };
                float bestScore = scoreRollout(bestSub);
                for (float nd : kNextDelays) {
                    if (nd >= rem) continue;
                    auto cand = simulateGroundMode(objs, st, mode, mini, speed, floorY, ceilY, nd, holdDuration, rem, depthLeft - 1);
                    float sc = scoreRollout(cand);
                    if (sc > bestScore) {
                        bestScore = sc;
                        bestSub = cand;
                    }
                    if (cand.survived) break;
                }
            }
            bestSub.jumpsUsed += jumpsUsed;
            bestSub.minClearance = std::min(bestSub.minClearance, minClearance);
            return bestSub;
        }
    }

    return RolloutResult { true, st.x, st.y, minClearance, jumpsUsed };
}

RolloutResult TrajectoryBot::simulateAirMode(
    std::vector<ObjBox> const& objs,
    PredictedState start,
    BotMode mode,
    bool mini,
    float speed,
    float floorY,
    float ceilY,
    bool holdOrTap,
    float horizonSec
) const {
    auto phys = getPhysics(mini);
    float halfSize = mini ? 9.f : 15.f;
    float hazHalf = (mode == BotMode::Wave) ? 3.5f : (mini ? 5.2f : 8.5f);
    PredictedState st = start;
    float elapsed = 0.f;
    float minClearance = 30.f;
    float lastPadX = -99999.f;
    float dir = st.flipped ? -1.f : 1.f;

    if (mode == BotMode::UFO && holdOrTap) {
        st.vy = phys.ufoHop * dir;
    } else if (mode == BotMode::Swing && holdOrTap) {
        st.flipped = !st.flipped;
        dir = st.flipped ? -1.f : 1.f;
    }

    while (elapsed < horizonSec) {
        float prevY = st.y;
        st.x += speed * kSimDt;

        if (mode == BotMode::Ship) {
            float accel = holdOrTap ? (phys.shipAccel * dir) : (-phys.shipGrav * dir);
            st.vy = std::clamp(st.vy + accel * kSimDt, -phys.shipMaxVy, phys.shipMaxVy);
            st.y += st.vy * kSimDt;
        } else if (mode == BotMode::Swing) {
            st.vy = std::clamp(st.vy - phys.swingAccel * dir * kSimDt, -phys.swingMaxVy, phys.swingMaxVy);
            st.y += st.vy * kSimDt;
        } else if (mode == BotMode::UFO) {
            st.vy = std::clamp(st.vy - phys.ufoGrav * dir * kSimDt, -520.f, 520.f);
            st.y += st.vy * kSimDt;
        } else if (mode == BotMode::Wave) {
            st.vy = (holdOrTap ? 1.f : -1.f) * speed * phys.waveSlope * dir;
            st.y += st.vy * kSimDt;
        }

        if (st.y <= floorY) {
            if (mode == BotMode::Wave) return RolloutResult { false, st.x, st.y, -10.f, 0 };
            st.y = floorY;
            st.vy = std::max(0.f, st.vy);
        }
        if (st.y >= ceilY) {
            if (mode == BotMode::Wave) return RolloutResult { false, st.x, st.y, -10.f, 0 };
            st.y = ceilY;
            st.vy = std::min(0.f, st.vy);
        }

        float solHalfX = (mode == BotMode::Wave) ? 3.5f : halfSize * 0.85f;
        float solHalfY = (mode == BotMode::Wave) ? 3.5f : halfSize * 0.90f;
        for (auto const& o : objs) {
            if (!o.solid) continue;
            if (st.x + solHalfX < o.minX || st.x - solHalfX > o.maxX) continue;
            if (st.y + solHalfY < o.minY || st.y - solHalfY > o.maxY) continue;

            if (mode == BotMode::Wave) {
                return RolloutResult { false, st.x, st.y, -10.f, 0 };
            }
            if (prevY - halfSize >= o.maxY - 12.f && st.vy <= 80.f) {
                st.y = o.maxY + halfSize;
                st.vy = 0.f;
                continue;
            }
            if (prevY + halfSize <= o.minY + 12.f && st.vy >= -80.f) {
                st.y = o.minY - halfSize;
                st.vy = 0.f;
                continue;
            }
            if (!o.passable) {
                return RolloutResult { false, st.x, st.y, -10.f, 0 };
            }
        }

        for (auto const& o : objs) {
            if (!o.pad || std::fabs(o.cx - lastPadX) < 12.f) continue;
            if (st.x + halfSize >= o.minX && st.x - halfSize <= o.maxX &&
                st.y + halfSize >= o.minY && st.y - halfSize <= o.maxY) {
                lastPadX = o.cx;
                applyPadEffect(st, o.objectId, mini, objs, floorY, ceilY);
                dir = st.flipped ? -1.f : 1.f;
            }
        }

        if (hitsHazard(objs, st.x, st.y, hazHalf, hazHalf, minClearance)) {
            return RolloutResult { false, st.x, st.y, minClearance, 0 };
        }
        elapsed += kSimDt;
    }

    return RolloutResult { true, st.x, st.y, minClearance, 0 };
}

CorridorPath TrajectoryBot::buildCorridorDP(
    std::vector<ObjBox> const& objs,
    float startX,
    float startY,
    BotMode mode,
    bool mini,
    float speed,
    float floorY,
    float ceilY,
    float lookDist
) const {
    auto phys = getPhysics(mini);
    float stepX = 15.f;
    int cols = std::clamp(static_cast<int>(lookDist / stepX), 10, 26);
    float stepY = (mode == BotMode::Wave) ? 10.f : 12.f;
    float usableMin = floorY;
    float usableMax = std::max(floorY + stepY * 2.f, ceilY);
    int rows = std::clamp(static_cast<int>((usableMax - usableMin) / stepY) + 1, 8, 34);

    float halfW = (mode == BotMode::Wave) ? 6.f : (mini ? 8.5f : 12.f);
    float halfH = (mode == BotMode::Wave) ? 6.f : (mini ? 8.5f : 12.f);
    float maxDy = (mode == BotMode::Wave)
        ? (stepX * phys.waveSlope + 1.5f)
        : (stepX * (std::max(380.f, phys.shipMaxVy) / std::max(180.f, speed)) * 1.15f);
    int maxRowStep = std::max(1, static_cast<int>(std::ceil(maxDy / stepY)));

    CorridorPath path;
    path.startX = startX;
    path.stepX = stepX;
    path.minY = usableMin;
    path.stepY = stepY;
    path.cols = cols;
    path.rows = rows;
    path.bestY.assign(cols, startY);
    path.validCol.assign(cols, false);

    std::vector<float> clearance(static_cast<size_t>(cols * rows), 40.f);
    std::vector<bool> safe(static_cast<size_t>(cols * rows), true);

    for (int c = 0; c < cols; ++c) {
        float x = startX + static_cast<float>(c + 1) * stepX;
        for (int r = 0; r < rows; ++r) {
            float y = usableMin + static_cast<float>(r) * stepY;
            size_t idx = static_cast<size_t>(c * rows + r);
            float cl = std::min(y - usableMin, usableMax - y);

            bool blocked = false;
            for (auto const& o : objs) {
                if (!o.solid && !o.hazard) continue;
                if (o.maxX < x - halfW || o.minX > x + halfW) continue;

                if (o.circleHazard) {
                    float dSq = circleRectDistSq(o.cx, o.cy, x - halfW, x + halfW, y - halfH, y + halfH);
                    if (dSq <= o.radius * o.radius) { blocked = true; break; }
                    cl = std::min(cl, std::sqrt(dSq) - o.radius);
                } else if (o.hazard) {
                    if (y + halfH >= o.minY && y - halfH <= o.maxY) { blocked = true; break; }
                    float dy = std::max(0.f, std::max(o.minY - (y + halfH), (y - halfH) - o.maxY));
                    cl = std::min(cl, dy);
                } else if (o.solid) {
                    if (o.passable && mode != BotMode::Wave) continue;
                    if (y + halfH >= o.minY && y - halfH <= o.maxY) { blocked = true; break; }
                    float dy = std::max(0.f, std::max(o.minY - (y + halfH), (y - halfH) - o.maxY));
                    cl = std::min(cl, dy);
                }
            }

            if (blocked) {
                safe[idx] = false;
                clearance[idx] = -100.f;
            } else {
                clearance[idx] = std::clamp(cl, 0.f, 42.f);
            }
        }
    }

    std::vector<float> dp(static_cast<size_t>(cols * rows), kNegInf);
    std::vector<int> nextRow(static_cast<size_t>(cols * rows), -1);

    for (int r = 0; r < rows; ++r) {
        size_t idx = static_cast<size_t>((cols - 1) * rows + r);
        if (safe[idx]) dp[idx] = clearance[idx];
    }

    for (int c = cols - 2; c >= 0; --c) {
        for (int r = 0; r < rows; ++r) {
            size_t idx = static_cast<size_t>(c * rows + r);
            if (!safe[idx]) continue;

            float bestNext = kNegInf;
            int bestNr = -1;
            int rLo = std::max(0, r - maxRowStep);
            int rHi = std::min(rows - 1, r + maxRowStep);
            for (int nr = rLo; nr <= rHi; ++nr) {
                size_t nIdx = static_cast<size_t>((c + 1) * rows + nr);
                if (!safe[nIdx] || dp[nIdx] <= kNegInf * 0.5f) continue;
                float turnCost = std::fabs(static_cast<float>(nr - r)) * (mode == BotMode::Wave ? 1.2f : 2.1f);
                float cand = dp[nIdx] - turnCost;
                if (cand > bestNext) {
                    bestNext = cand;
                    bestNr = nr;
                }
            }
            if (bestNr >= 0) {
                dp[idx] = clearance[idx] + bestNext;
                nextRow[idx] = bestNr;
            }
        }
    }

    int startRow = std::clamp(static_cast<int>(std::round((startY - usableMin) / stepY)), 0, rows - 1);
    int curRow = -1;
    float bestStart = kNegInf;
    for (int r = std::max(0, startRow - maxRowStep); r <= std::min(rows - 1, startRow + maxRowStep); ++r) {
        size_t idx = static_cast<size_t>(r);
        if (dp[idx] > bestStart) {
            bestStart = dp[idx];
            curRow = r;
        }
    }

    if (curRow < 0) {
        float lastY = startY;
        for (int c = 0; c < cols; ++c) {
            float bestScore = kNegInf;
            float bestColY = lastY;
            bool found = false;
            for (int r = 0; r < rows; ++r) {
                size_t idx = static_cast<size_t>(c * rows + r);
                if (!safe[idx]) continue;
                float y = usableMin + static_cast<float>(r) * stepY;
                float sc = clearance[idx] - std::fabs(y - lastY) * 0.25f;
                if (sc > bestScore) {
                    bestScore = sc;
                    bestColY = y;
                    found = true;
                }
            }
            path.bestY[c] = bestColY;
            path.validCol[c] = found;
            lastY = bestColY;
        }
        return path;
    }

    for (int c = 0; c < cols && curRow >= 0; ++c) {
        path.bestY[c] = usableMin + static_cast<float>(curRow) * stepY;
        path.validCol[c] = true;
        curRow = nextRow[static_cast<size_t>(c * rows + curRow)];
    }

    return path;
}

float TrajectoryBot::sampleTargetY(CorridorPath const& path, float x, float fallbackY) const {
    if (path.cols <= 0) return fallbackY;
    float rel = (x - path.startX) / path.stepX - 1.f;
    int idx = std::clamp(static_cast<int>(std::round(rel)), 0, path.cols - 1);
    return path.validCol[idx] ? path.bestY[idx] : fallbackY;
}

bool TrajectoryBot::decideInput(PlayLayer* playLayer, PlayerObject* player, float dt) {
    if (!playLayer || !player) return false;
    (void)m_internalOnly;

    float safeDt = std::clamp(dt, 0.0005f, 0.05f);
    BotMode mode = detectMode(player);
    bool mini = (player->m_vehicleSize < 0.85f);
    float halfSize = mini ? 9.f : 15.f;
    float px = player->getPositionX();
    float py = player->getPositionY();

    if (px < m_lastX - 10.f) {
        this->reset();
    }

    // Measure REAL px/s velocity directly from player positions (no 60x unit mismatch)
    float portalSpeed = speedFromPortal(static_cast<float>(player->m_playerSpeed));
    if (m_hasLastPos && safeDt > 0.0005f) {
        float measVx = (px - m_lastX) / safeDt;
        if (measVx > 100.f && measVx < 900.f) {
            m_estVx = m_estVx * 0.6f + measVx * 0.4f;
        } else {
            m_estVx = portalSpeed;
        }
        float measVy = std::clamp((py - m_lastY) / safeDt, -1350.f, 1350.f);
        m_estVy = m_estVy * 0.35f + measVy * 0.65f;
    } else {
        m_estVx = portalSpeed;
        m_estVy = static_cast<float>(player->m_yVelocity) * 60.f;
    }
    m_lastX = px;
    m_lastY = py;
    m_hasLastPos = true;

    float speed = std::clamp((portalSpeed * 0.65f + m_estVx * 0.35f), 220.f, 650.f);

    m_ufoCooldown = std::max(0.f, m_ufoCooldown - safeDt);
    m_waveCooldown = std::max(0.f, m_waveCooldown - safeDt);
    m_swingCooldown = std::max(0.f, m_swingCooldown - safeDt);
    m_robotHoldTimer = std::max(0.f, m_robotHoldTimer - safeDt);
    m_orbTapTimer = std::max(0.f, m_orbTapTimer - safeDt);

    float floorY = kBaseGroundTop + halfSize;
    if (py + halfSize + 15.f > m_arenaCeilY) {
        m_arenaCeilY = py + halfSize + 15.f;
    }
    float ceilY = m_arenaCeilY - halfSize;

    float lookDist = std::clamp(speed * 1.15f, 340.f, 580.f);
    this->refreshCache(playLayer, px, lookDist, safeDt);

    static thread_local std::vector<ObjBox> window;
    this->collectWindow(px - 24.f, px + lookDist, window);

    PredictedState now {
        px,
        py,
        m_estVy,
        player->m_isOnGround,
        player->m_isUpsideDown,
        true
    };

    auto recordAndReturn = [&](bool hold) -> bool {
        m_holding = hold;
        if (m_trace.size() >= 220) {
            m_trace.erase(m_trace.begin());
        }
        m_trace.push_back(ActionRecord { px, mode, hold });
        return hold;
    };

    if (m_orbTapTimer > 0.f) {
        return recordAndReturn(true);
    }

    // 0. SMART JUMP ORBS: click only if clicking survives better than skipping
    if (mode == BotMode::Cube || mode == BotMode::Robot || mode == BotMode::Ball || mode == BotMode::UFO || mode == BotMode::Spider) {
        for (auto const& o : window) {
            if (!o.orb) continue;
            if (std::fabs(o.cx - m_lastOrbX) < 14.f) continue;
            if (std::fabs(o.cx - px) > 19.f || std::fabs(o.cy - py) > 22.f) continue;

            float orbHorizon = 0.72f;
            auto skipRes = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 99.f, 0.f, orbHorizon, 1);

            PredictedState afterOrb = now;
            applyOrbEffect(afterOrb, o.objectId, mini, speed, window, floorY, ceilY);
            auto clickRes = simulateGroundMode(window, afterOrb, mode, mini, speed, floorY, ceilY, 99.f, 0.f, orbHorizon, 1);

            bool forceFromHint = false;
            if (auto const* h = findHintNear(px, mode)) {
                forceFromHint = (h->variant % 2 == 1);
            }

            if (forceFromHint || (!skipRes.survived && clickRes.endX > skipRes.endX + 18.f) || (clickRes.survived && !skipRes.survived)) {
                m_lastOrbX = o.cx;
                m_orbTapTimer = (o.objectId == 1704 || o.objectId == 1751) ? 0.14f : 0.055f;
                return recordAndReturn(true);
            }
            m_lastOrbX = o.cx;
        }
    }

    // 1. CUBE: true trajectory lookahead (zero phantom jumps!)
    if (mode == BotMode::Cube) {
        if (!player->m_isOnGround) return recordAndReturn(false);

        float horizonSec = std::clamp(0.75f + 0.08f * m_lookaheadJumps, 0.85f, 1.25f);
        int depth = std::clamp(m_lookaheadJumps - 1, 1, 2);

        auto noJump = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 99.f, 0.f, horizonSec, 0);
        float hintBias = 0.f;
        if (auto const* h = findHintNear(px, mode)) {
            if (h->variant == 1) hintBias = -0.03f;
            else if (h->variant == 2) hintBias = 0.035f;
            else if (h->variant == 3) hintBias = -0.06f;
            else if (h->variant == 4) hintBias = 0.07f;
            else if (h->variant == 5) return recordAndReturn(true);
        }

        if (noJump.survived && noJump.minClearance > 3.5f && hintBias == 0.f) {
            return recordAndReturn(false);
        }

        auto jumpNow = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 0.f, 0.f, horizonSec, depth);
        float nowScore = scoreRollout(jumpNow);
        bool anyWaitBetter = false;

        static const std::array<float, 8> kDelays = { 0.025f, 0.050f, 0.080f, 0.115f, 0.155f, 0.200f, 0.260f, 0.340f };
        for (float d : kDelays) {
            float adjD = std::max(0.015f, d + hintBias);
            auto cand = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, adjD, 0.f, horizonSec, depth);
            if (scoreRollout(cand) > nowScore + 10.f) {
                anyWaitBetter = true;
            }
        }

        if (!noJump.survived && !anyWaitBetter && jumpNow.endX >= noJump.endX - 6.f) {
            return recordAndReturn(true);
        }
        if (!noJump.survived && noJump.endX < px + 26.f && jumpNow.endX > noJump.endX + 10.f) {
            return recordAndReturn(true);
        }
        return recordAndReturn(false);
    }

    // 2. ROBOT: variable-height jump hold sized by physics simulation
    if (mode == BotMode::Robot) {
        if (m_robotHoldTimer > 0.f && !player->m_isOnGround) {
            return recordAndReturn(true);
        }
        if (!player->m_isOnGround) return recordAndReturn(false);

        float horizonSec = 0.95f;
        int depth = std::clamp(m_lookaheadJumps - 1, 1, 2);
        auto noJump = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 99.f, 0.f, horizonSec, 0);
        if (noJump.survived && noJump.minClearance > 3.5f) {
            return recordAndReturn(false);
        }

        static const std::array<float, 5> kHolds = { 0.05f, 0.11f, 0.17f, 0.24f, 0.31f };
        float bestNowScore = kNegInf;
        float bestNowHold = 0.11f;
        for (float h : kHolds) {
            auto cand = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 0.f, h, horizonSec, depth);
            float sc = scoreRollout(cand);
            if (sc > bestNowScore) {
                bestNowScore = sc;
                bestNowHold = h;
            }
        }

        bool waitBetter = false;
        for (float d : { 0.04f, 0.08f, 0.13f, 0.20f }) {
            for (float h : { 0.08f, 0.18f, 0.28f }) {
                auto cand = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, d, h, horizonSec, 1);
                if (scoreRollout(cand) > bestNowScore + 12.f) {
                    waitBetter = true;
                }
            }
        }

        if (!waitBetter && bestNowScore > scoreRollout(noJump) + 4.f) {
            m_robotHoldTimer = bestNowHold;
            return recordAndReturn(true);
        }
        return recordAndReturn(false);
    }

    // 3. BALL & SPIDER: flip only when staying kills and flipping survives better
    if (mode == BotMode::Ball || mode == BotMode::Spider) {
        if (!player->m_isOnGround) return recordAndReturn(false);

        float horizonSec = 0.85f;
        auto stayRes = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 99.f, 0.f, horizonSec, 0);
        if (stayRes.survived && stayRes.minClearance > 3.5f) {
            return recordAndReturn(false);
        }

        auto flipNow = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, 0.f, 0.f, horizonSec, 1);
        float nowScore = scoreRollout(flipNow);
        bool waitBetter = false;
        for (float d : { 0.03f, 0.07f, 0.12f, 0.18f }) {
            auto cand = simulateGroundMode(window, now, mode, mini, speed, floorY, ceilY, d, 0.f, horizonSec, 1);
            if (scoreRollout(cand) > nowScore + 12.f) waitBetter = true;
        }
        if (!waitBetter && nowScore > scoreRollout(stayRes) + 5.f) {
            return recordAndReturn(true);
        }
        return recordAndReturn(false);
    }

    // 4-7. FLYING MODES (Wave, Ship, UFO, Swing): real 2D backward DP pathfinder
    float dpLook = (mode == BotMode::Wave) ? std::clamp(speed * 0.90f, 270.f, 360.f) : std::clamp(speed * 1.05f, 315.f, 390.f);
    CorridorPath path = buildCorridorDP(window, px, py, mode, mini, speed, floorY, ceilY, dpLook);

    // Wave: DP follower with anti-spam hysteresis (ZERO 240 CPS autoclick!)
    if (mode == BotMode::Wave) {
        auto holdRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, true, 0.24f);
        auto relRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, false, 0.24f);

        bool holdDanger = !holdRes.survived;
        bool relDanger = !relRes.survived;
        if (holdDanger && !relDanger) {
            m_waveCooldown = 0.045f;
            return recordAndReturn(false);
        }
        if (!holdDanger && relDanger) {
            m_waveCooldown = 0.045f;
            return recordAndReturn(true);
        }

        float targetY = sampleTargetY(path, px + 45.f, py);
        if (m_waveCooldown > 0.f) {
            return recordAndReturn(m_holding);
        }

        float diff = targetY - py;
        bool wantUp = m_holding;
        float deadband = mini ? 8.f : 11.f;
        if (diff > deadband) wantUp = true;
        else if (diff < -deadband) wantUp = false;

        bool wantHold = now.flipped ? !wantUp : wantUp;
        if (wantHold != m_holding) {
            m_waveCooldown = 0.065f;
        }
        return recordAndReturn(wantHold);
    }

    // UFO: discrete hop guided by DP path + lookahead safety
    if (mode == BotMode::UFO) {
        if (m_ufoCooldown > 0.f) return recordAndReturn(false);

        auto hopRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, true, 0.45f);
        auto fallRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, false, 0.45f);

        if (hopRes.survived && !fallRes.survived) {
            m_ufoCooldown = 0.13f;
            return recordAndReturn(true);
        }
        if (!hopRes.survived && fallRes.survived) {
            return recordAndReturn(false);
        }

        float targetY = sampleTargetY(path, px + 75.f, py);
        bool belowPath = !now.flipped ? (py < targetY - 12.f && m_estVy < 60.f)
                                      : (py > targetY + 12.f && m_estVy > -60.f);
        if (belowPath && hopRes.endX >= fallRes.endX) {
            m_ufoCooldown = 0.14f;
            return recordAndReturn(true);
        }
        return recordAndReturn(false);
    }

    // Swing: discrete gravity toggle guided by DP path (never holds continuously!)
    if (mode == BotMode::Swing) {
        if (m_swingCooldown > 0.f) return recordAndReturn(false);

        auto flipRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, true, 0.45f);
        auto keepRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, false, 0.45f);

        if (flipRes.survived && !keepRes.survived) {
            m_swingCooldown = 0.14f;
            return recordAndReturn(true);
        }
        if (!flipRes.survived && keepRes.survived) {
            m_swingCooldown = 0.14f;
            return recordAndReturn(false);
        }

        float targetY = sampleTargetY(path, px + 90.f, py);
        float projectedKeep = py + m_estVy * 0.20f;
        float projectedFlip = py + m_estVy * 0.12f;
        bool wantToggle = false;
        if (!now.flipped) {
            wantToggle = (projectedKeep > targetY + 16.f && m_estVy > 0.f && projectedFlip > targetY - 8.f);
        } else {
            wantToggle = (projectedKeep < targetY - 16.f && m_estVy < 0.f && projectedFlip < targetY + 8.f);
        }
        if (wantToggle) {
            m_swingCooldown = 0.15f;
            return recordAndReturn(true);
        }
        return recordAndReturn(false);
    }

    // Ship: smooth PD flight tracking DP corridor centerline with safety override
    auto holdRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, true, 0.42f);
    auto relRes = simulateAirMode(window, now, mode, mini, speed, floorY, ceilY, false, 0.42f);
    if (holdRes.survived && !relRes.survived) {
        return recordAndReturn(true);
    }
    if (!holdRes.survived && relRes.survived) {
        return recordAndReturn(false);
    }

    float targetY = sampleTargetY(path, px + 90.f, py);
    float desiredVy = std::clamp((targetY - py) * 5.2f, -380.f, 380.f);
    bool wantUp = (m_estVy < desiredVy);
    return recordAndReturn(now.flipped ? !wantUp : wantUp);
}
