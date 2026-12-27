#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include "FemmePopup.hpp"
#include "TrajectoryBot.hpp"

using namespace geode::prelude;

namespace femme_state {
    bool botActive = false;
    bool declinedAutoOffer = false;
    bool surrendered = false;
    bool p1Holding = false;
    bool p2Holding = false;
    int playerDeaths = 0;
    int femmeAttempts = 0;
    TrajectoryBot botP1;
    TrajectoryBot botP2;

    std::pair<float, float> parseRange(std::string const& raw) {
        int a = 0, b = 100;
        std::string cleaned;
        for (char c : raw) {
            if (c != '%' && c != ' ') cleaned.push_back(c);
        }
        auto dash = cleaned.find('-');
        if (dash != std::string::npos) {
            try {
                a = std::clamp(std::stoi(cleaned.substr(0, dash)), 0, 99);
                b = std::clamp(std::stoi(cleaned.substr(dash + 1)), 1, 100);
            } catch (...) {
                return { 0.f, 100.f };
            }
        }
        if (a >= b) return { 0.f, 100.f };
        return { static_cast<float>(a), static_cast<float>(b) };
    }

    void promptFemme(bool fromPause) {
        if (fromPause) surrendered = false;
        auto* popup = FemmePopup::create(
            FemmeMood::AskHelp,
            "need help?",
            [](bool accepted) {
                if (accepted) {
                    botActive = true;
                    femmeAttempts = 0;
                    surrendered = false;
                    botP1.reset();
                    botP2.reset();
                    if (auto* p = FemmePopup::create(FemmeMood::Accepted, "okay!")) {
                        p->show();
                    }
                } else {
                    botActive = false;
                    declinedAutoOffer = true;
                    if (auto* p = FemmePopup::create(FemmeMood::Declined, "ok! tell me when you need help")) {
                        p->show();
                    }
                }
            }
        );
        if (popup) popup->show();
    }
}

class $modify(FemmePlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;
        femme_state::botActive = false;
        femme_state::declinedAutoOffer = false;
        femme_state::surrendered = false;
        femme_state::p1Holding = false;
        femme_state::p2Holding = false;
        femme_state::playerDeaths = 0;
        femme_state::femmeAttempts = 0;

        int lookahead = static_cast<int>(Mod::get()->getSettingValue<int64_t>("lookahead-jumps"));
        bool internalOnly = Mod::get()->getSettingValue<bool>("internal-trajectory-only");
        femme_state::botP1.configure(lookahead, internalOnly);
        femme_state::botP2.configure(lookahead, internalOnly);
        return true;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = m_player1 && m_player1->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        if (wasDead || !m_player1 || !m_player1->m_isDead) return;

        int maxAttempts = static_cast<int>(Mod::get()->getSettingValue<int64_t>("max-bot-attempts"));
        int threshold = static_cast<int>(Mod::get()->getSettingValue<int64_t>("death-threshold"));

        if (femme_state::botActive) {
            femme_state::femmeAttempts++;
            if (femme_state::femmeAttempts >= maxAttempts) {
                femme_state::botActive = false;
                femme_state::surrendered = true;
                if (auto* p = FemmePopup::create(
                    FemmeMood::Surrender,
                    "darling, this level is too hard for me, i cant, sorry"
                )) {
                    p->show();
                }
            }
        } else {
            femme_state::playerDeaths++;
            if (!femme_state::declinedAutoOffer &&
                !femme_state::surrendered &&
                femme_state::playerDeaths >= threshold) {
                femme_state::promptFemme(false);
            }
        }
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (!femme_state::botActive || !m_player1 || m_player1->m_isDead) return;

        bool sectionOnly = Mod::get()->getSettingValue<bool>("section-enabled");
        if (sectionOnly) {
            float pct = this->getCurrentPercent();
            auto [startPct, endPct] = femme_state::parseRange(
                Mod::get()->getSettingValue<std::string>("section-range")
            );
            if (pct < startPct || pct > endPct) return;
        }

        bool dualCoop = Mod::get()->getSettingValue<bool>("dual-coop-enabled");
        bool isTwoPlayerDual = m_gameState.m_isDualMode && m_levelSettings && m_levelSettings->m_twoPlayerMode;

        if (dualCoop && isTwoPlayerDual && m_player2) {
            bool wantP2 = femme_state::botP2.decideInput(this, m_player2);
            if (wantP2 != femme_state::p2Holding) {
                femme_state::p2Holding = wantP2;
                this->handleButton(wantP2, static_cast<int>(PlayerButton::Jump), false);
            }
        } else {
            bool wantP1 = femme_state::botP1.decideInput(this, m_player1);
            if (wantP1 != femme_state::p1Holding) {
                femme_state::p1Holding = wantP1;
                this->handleButton(wantP1, static_cast<int>(PlayerButton::Jump), true);
            }
            if (m_gameState.m_isDualMode && m_player2) {
                bool wantP2 = femme_state::botP2.decideInput(this, m_player2);
                if (wantP2 != femme_state::p2Holding) {
                    femme_state::p2Holding = wantP2;
                    this->handleButton(wantP2, static_cast<int>(PlayerButton::Jump), false);
                }
            }
        }
    }
};

class $modify(FemmePauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto* menu = this->getChildByID("left-button-menu");
        if (!menu) return;

        CCNode* spr = nullptr;
        auto btnPath = Mod::get()->getResourcesDir() / "femme_pause_btn.png";
        std::error_code ec;
        if (std::filesystem::exists(btnPath, ec) && !ec) {
            spr = CCSprite::create(btnPath.string().c_str());
        }
        if (spr && spr->getContentSize().width > 0.f && spr->getContentSize().height > 0.f) {
            spr->setScale(std::min(38.f / spr->getContentSize().width, 38.f / spr->getContentSize().height));
        } else {
            spr = CircleButtonSprite::createWithSpriteFrameName(
                "GJ_starsIcon_001.png",
                1.f,
                CircleBaseColor::Pink,
                CircleBaseSize::Small
            );
        }

        auto* btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(FemmePauseLayer::onCallFemme)
        );
        btn->setID("femme-help-button"_spr);
        menu->addChild(btn);
        menu->updateLayout();
    }

    void onCallFemme(CCObject*) {
        femme_state::promptFemme(true);
    }
};
