#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <algorithm>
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
    CCLabelBMFont* statusLabel = nullptr;
    TrajectoryBot botP1;
    TrajectoryBot botP2;

    void releaseAllInputs(PlayLayer* pl) {
        if (!pl) {
            p1Holding = false;
            p2Holding = false;
            return;
        }
        if (p1Holding) {
            pl->handleButton(false, static_cast<int>(PlayerButton::Jump), true);
            p1Holding = false;
        }
        if (p2Holding) {
            pl->handleButton(false, static_cast<int>(PlayerButton::Jump), false);
            p2Holding = false;
        }
    }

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
        if (FemmePopup::isOpen()) return;
        if (fromPause) surrendered = false;
        playerDeaths = 0;
        auto* popup = FemmePopup::create(
            FemmeMood::AskHelp,
            "need help?",
            [](bool accepted) {
                auto* pl = PlayLayer::get();
                if (accepted) {
                    botActive = true;
                    femmeAttempts = 0;
                    surrendered = false;
                    p1Holding = false;
                    p2Holding = false;
                    botP1.reset();
                    botP2.reset();
                    if (auto* p = FemmePopup::create(FemmeMood::Accepted, "okay!")) {
                        p->show();
                    }
                } else {
                    botActive = false;
                    declinedAutoOffer = true;
                    releaseAllInputs(pl);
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
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        femme_state::botActive = false;
        femme_state::declinedAutoOffer = false;
        femme_state::surrendered = false;
        femme_state::p1Holding = false;
        femme_state::p2Holding = false;
        femme_state::playerDeaths = 0;
        femme_state::femmeAttempts = 0;
        femme_state::statusLabel = nullptr;

        int lookahead = static_cast<int>(Mod::get()->getSettingValue<int64_t>("lookahead-jumps"));
        bool internalOnly = Mod::get()->getSettingValue<bool>("internal-trajectory-only");
        femme_state::botP1.clearLevelMemory();
        femme_state::botP2.clearLevelMemory();
        femme_state::botP1.configure(lookahead, internalOnly);
        femme_state::botP2.configure(lookahead, internalOnly);

        auto winSize = CCDirector::get()->getWinSize();
        auto* lbl = CCLabelBMFont::create("FEMME ON", "bigFont.fnt");
        if (lbl) {
            lbl->setScale(0.35f);
            lbl->setColor({ 248, 128, 168 });
            lbl->setOpacity(210);
            lbl->setAnchorPoint({ 1.f, 1.f });
            lbl->setPosition({ winSize.width - 12.f, winSize.height - 10.f });
            lbl->setVisible(false);
            lbl->setID("femme-status-label"_spr);
            this->addChild(lbl, 999);
            femme_state::statusLabel = lbl;
        }
        return true;
    }

    void resetLevel() {
        femme_state::releaseAllInputs(this);
        femme_state::botP1.reset();
        femme_state::botP2.reset();
        PlayLayer::resetLevel();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = m_player1 && m_player1->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        if (wasDead || !m_player1 || !m_player1->m_isDead) return;

        femme_state::releaseAllInputs(this);

        if (FemmePopup::isOpen()) return;

        int maxAttempts = static_cast<int>(Mod::get()->getSettingValue<int64_t>("max-bot-attempts"));
        int threshold = static_cast<int>(Mod::get()->getSettingValue<int64_t>("death-threshold"));

        if (femme_state::botActive) {
            if (m_player1) femme_state::botP1.recordDeath(m_player1->getPositionX());
            if (m_gameState.m_isDualMode && m_player2) femme_state::botP2.recordDeath(m_player2->getPositionX());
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

        if (femme_state::statusLabel) {
            femme_state::statusLabel->setVisible(femme_state::botActive);
        }

        if (!femme_state::botActive || !m_player1 || m_player1->m_isDead) return;

        bool sectionOnly = Mod::get()->getSettingValue<bool>("section-enabled");
        if (sectionOnly) {
            float pct = this->getCurrentPercent();
            auto [startPct, endPct] = femme_state::parseRange(
                Mod::get()->getSettingValue<std::string>("section-range")
            );
            if (pct < startPct || pct > endPct) {
                femme_state::releaseAllInputs(this);
                return;
            }
        }

        bool dualCoop = Mod::get()->getSettingValue<bool>("dual-coop-enabled");
        bool isTwoPlayerDual = m_gameState.m_isDualMode && m_levelSettings && m_levelSettings->m_twoPlayerMode;

        if (dualCoop && isTwoPlayerDual && m_player2) {
            bool wantP2 = femme_state::botP2.decideInput(this, m_player2, dt);
            if (wantP2 != femme_state::p2Holding) {
                femme_state::p2Holding = wantP2;
                this->handleButton(wantP2, static_cast<int>(PlayerButton::Jump), false);
            }
        } else {
            bool wantP1 = femme_state::botP1.decideInput(this, m_player1, dt);
            if (wantP1 != femme_state::p1Holding) {
                femme_state::p1Holding = wantP1;
                this->handleButton(wantP1, static_cast<int>(PlayerButton::Jump), true);
            }
            if (m_gameState.m_isDualMode && m_player2) {
                bool wantP2 = femme_state::botP2.decideInput(this, m_player2, dt);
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

        CCNode* spr = nullptr;
        auto btnPath = Mod::get()->getResourcesDir() / "femme_pause_btn.png";
        if (btnPath.exists()) {
            spr = CCSprite::create(btnPath.c_str());
        }
        if (spr && spr->getContentSize().width > 0.f && spr->getContentSize().height > 0.f) {
            auto* circle = CircleButtonSprite::create(
                spr,
                CircleBaseColor::Pink,
                CircleBaseSize::Medium
            );
            spr = circle;
        } else {
            spr = CircleButtonSprite::createWithSpriteFrameName(
                "GJ_starsIcon_001.png",
                1.f,
                CircleBaseColor::Pink,
                CircleBaseSize::Medium
            );
        }

        auto* btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(FemmePauseLayer::onCallFemme)
        );
        btn->setID("femme-help-button"_spr);

        auto* menu = this->getChildByID("left-button-menu");
        if (menu) {
            menu->addChild(btn);
            menu->updateLayout();
            return;
        }

        // Fallback when Node IDs is unavailable: create our own visible CCMenu on the left edge.
        auto winSize = CCDirector::get()->getWinSize();
        auto* fallbackMenu = CCMenu::create();
        fallbackMenu->setID("femme-help-fallback-menu"_spr);
        fallbackMenu->setPosition({ 42.f, winSize.height * 0.5f });
        fallbackMenu->addChild(btn);

        auto* caption = CCLabelBMFont::create("Femme", "goldFont.fnt");
        if (caption) {
            caption->setScale(0.42f);
            caption->setPosition({ 42.f, winSize.height * 0.5f - 32.f });
            this->addChild(caption, 101);
        }
        this->addChild(fallbackMenu, 100);
    }

    void onCallFemme(CCObject*) {
        femme_state::promptFemme(true);
    }
};
