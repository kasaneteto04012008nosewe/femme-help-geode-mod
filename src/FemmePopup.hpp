#pragma once
#include <Geode/Geode.hpp>
#include <functional>
#include <string>

using namespace geode::prelude;

enum class FemmeMood {
    AskHelp,
    Accepted,
    Declined,
    Surrender
};

class FemmePopup : public geode::Popup {
protected:
    FemmeMood m_mood = FemmeMood::AskHelp;
    std::string m_message;
    std::function<void(bool)> m_onChoice;
    bool m_countedOpen = false;

    bool init(FemmeMood mood, std::string message, std::function<void(bool)> onChoice);
    void playVoiceForMood(FemmeMood mood);
    std::string resolveResourcePath(std::string const& relativeName);
    std::string pickSpriteForMood(FemmeMood mood);
    std::string pickTextSpriteForMood(FemmeMood mood);
    void releaseOpenFlag();

    void onYes(CCObject*);
    void onNo(CCObject*);
    void onAck(CCObject*);

public:
    ~FemmePopup() override;
    void onClose(CCObject* sender) override;
    static bool isOpen();

    static FemmePopup* create(
        FemmeMood mood,
        std::string const& message,
        std::function<void(bool)> onChoice = nullptr
    );
};
