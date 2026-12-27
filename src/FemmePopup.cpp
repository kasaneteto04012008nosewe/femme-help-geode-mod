#include "FemmePopup.hpp"
#include <algorithm>
#include <array>

static size_t g_rotationIndex = 0;
static int g_openPopups = 0;

bool FemmePopup::isOpen() {
    return g_openPopups > 0;
}

void FemmePopup::releaseOpenFlag() {
    if (m_countedOpen) {
        m_countedOpen = false;
        if (g_openPopups > 0) g_openPopups--;
    }
}

FemmePopup::~FemmePopup() {
    this->releaseOpenFlag();
}

void FemmePopup::onClose(CCObject* sender) {
    this->releaseOpenFlag();
    Popup::onClose(sender);
}

std::string FemmePopup::resolveResourcePath(std::string const& relativeName) {
    auto resDir = Mod::get()->getResourcesDir();
    auto fullPath = resDir / relativeName;
    if (fullPath.exists()) {
        return fullPath.string();
    }
    // Geode flattens "resources.files" subfolders into the mod resources root at runtime
    auto slash = relativeName.find_last_of("/\\");
    if (slash != std::string::npos) {
        auto baseName = relativeName.substr(slash + 1);
        auto flatPath = resDir / baseName;
        if (flatPath.exists()) {
            return flatPath.string();
        }
    }
    return "";
}

void FemmePopup::playVoiceForMood(FemmeMood mood) {
    if (!Mod::get()->getSettingValue<bool>("voice-enabled")) return;

    const char* voicePath = "voices/voice_ask.mp3";
    if (mood == FemmeMood::Accepted) voicePath = "voices/voice_yes.mp3";
    else if (mood == FemmeMood::Declined) voicePath = "voices/voice_no.mp3";
    else if (mood == FemmeMood::Surrender) voicePath = "voices/voice_sorry.mp3";

    auto fullPath = this->resolveResourcePath(voicePath);
    if (!fullPath.empty()) {
        FMODAudioEngine::sharedEngine()->playEffect(fullPath);
    } else {
        log::warn("Femme voice file not found: {}", voicePath);
    }
}

std::string FemmePopup::pickSpriteForMood(FemmeMood mood) {
    bool rotateExtras = Mod::get()->getSettingValue<bool>("rotate-extra-sprites");
    static const std::array<const char*, 7> kExtras = {
        "sprites/2f316765d51df8c37f298287403bf5d1.png",
        "sprites/046db9970ff9aafa954295a86b0211dd.png",
        "sprites/0c0d9e9037d9f403a222d14a179c0012.png",
        "sprites/37127db243e47e85d1ec60c595c92b82.png",
        "sprites/39d670a2a33fe966c53e4a6fef7ed7e1.png",
        "sprites/4b8e2034a12584b71788eea5c855b670.png",
        "sprites/51ee64d9dcafceda8865a07ade8c7519.png"
    };

    if (rotateExtras && !kExtras.empty() && (mood == FemmeMood::AskHelp || mood == FemmeMood::Accepted)) {
        const char* chosen = kExtras[g_rotationIndex % kExtras.size()];
        g_rotationIndex++;
        auto resolved = this->resolveResourcePath(chosen);
        if (!resolved.empty()) return resolved;
    }

    const char* baseName = "femme_idle.png";
    if (mood == FemmeMood::Accepted) baseName = "femme_ok.png";
    else if (mood == FemmeMood::Declined) baseName = "femme_bye.png";
    else if (mood == FemmeMood::Surrender) baseName = "femme_sorry.png";

    auto resolved = this->resolveResourcePath(baseName);
    if (!resolved.empty()) return resolved;
    return this->resolveResourcePath("femme_idle.png");
}

std::string FemmePopup::pickTextSpriteForMood(FemmeMood mood) {
    if (mood == FemmeMood::Accepted) return "text_yes.png";
    if (mood == FemmeMood::Declined) return "text_no.png";
    if (mood == FemmeMood::Surrender) return "text_sorry.png";
    return "text_ask.png";
}

bool FemmePopup::init(FemmeMood mood, std::string message, std::function<void(bool)> onChoice) {
    if (!Popup::init(310.f, 226.f)) return false;

    m_countedOpen = true;
    g_openPopups++;

    m_mood = mood;
    m_message = std::move(message);
    m_onChoice = std::move(onChoice);

    this->setTitle("Femme");
    this->playVoiceForMood(m_mood);

    auto size = m_mainLayer->getContentSize();
    auto portraitPath = this->pickSpriteForMood(m_mood);
    CCSprite* portrait = nullptr;
    if (!portraitPath.empty()) {
        portrait = CCSprite::create(portraitPath.c_str());
    }
    if (portrait && portrait->getContentSize().width > 0.f && portrait->getContentSize().height > 0.f) {
        portrait->setScale(std::min(96.f / portrait->getContentSize().width, 96.f / portrait->getContentSize().height));
        portrait->setPosition({ size.width / 2.f, size.height - 82.f });
        m_mainLayer->addChild(portrait);
    }

    // Use custom dialogue text sprite if provided under resources/text/, otherwise BMFont label
    auto textSprPath = this->resolveResourcePath(this->pickTextSpriteForMood(m_mood));
    CCSprite* textSpr = !textSprPath.empty() ? CCSprite::create(textSprPath.c_str()) : nullptr;
    if (textSpr && textSpr->getContentSize().width > 0.f && textSpr->getContentSize().height > 0.f) {
        textSpr->setScale(std::min((size.width - 44.f) / textSpr->getContentSize().width, 44.f / textSpr->getContentSize().height));
        textSpr->setPosition({ size.width / 2.f, 82.f });
        m_mainLayer->addChild(textSpr);
    } else {
        auto* label = CCLabelBMFont::create(m_message.c_str(), "bigFont.fnt");
        if (label) {
            label->limitLabelWidth(size.width - 42.f, 0.55f, 0.2f);
            label->setAlignment(kCCTextAlignmentCenter);
            label->setPosition({ size.width / 2.f, 82.f });
            m_mainLayer->addChild(label);
        }
    }

    auto* menu = CCMenu::create();
    menu->setPosition({ size.width / 2.f, 34.f });

    if (m_mood == FemmeMood::AskHelp) {
        auto* yesSpr = ButtonSprite::create("Yes", 80, true, "goldFont.fnt", "GJ_button_01.png", 32.f, 0.8f);
        auto* noSpr = ButtonSprite::create("No", 80, true, "goldFont.fnt", "GJ_button_06.png", 32.f, 0.8f);
        auto* yesBtn = CCMenuItemSpriteExtra::create(yesSpr, this, menu_selector(FemmePopup::onYes));
        auto* noBtn = CCMenuItemSpriteExtra::create(noSpr, this, menu_selector(FemmePopup::onNo));
        yesBtn->setPosition({ -54.f, 0.f });
        noBtn->setPosition({ 54.f, 0.f });
        menu->addChild(yesBtn);
        menu->addChild(noBtn);
    } else {
        auto* okSpr = ButtonSprite::create("OK", 90, true, "goldFont.fnt", "GJ_button_01.png", 32.f, 0.8f);
        auto* okBtn = CCMenuItemSpriteExtra::create(okSpr, this, menu_selector(FemmePopup::onAck));
        menu->addChild(okBtn);
    }

    m_mainLayer->addChild(menu);
    return true;
}

void FemmePopup::onYes(CCObject*) {
    auto cb = std::move(m_onChoice);
    this->releaseOpenFlag();
    this->onClose(nullptr);
    if (cb) cb(true);
}

void FemmePopup::onNo(CCObject*) {
    auto cb = std::move(m_onChoice);
    this->releaseOpenFlag();
    this->onClose(nullptr);
    if (cb) cb(false);
}

void FemmePopup::onAck(CCObject*) {
    this->onClose(nullptr);
}

FemmePopup* FemmePopup::create(
    FemmeMood mood,
    std::string const& message,
    std::function<void(bool)> onChoice
) {
    auto* ret = new FemmePopup();
    if (ret && ret->init(mood, message, std::move(onChoice))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}
