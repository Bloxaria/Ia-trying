#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

namespace {
    struct BotState {
        bool aiEnabled = false;
        bool attemptInvalidated = false;
        float lookaheadSeconds = 20.0f;
    };

    BotState& getBotState() {
        static BotState state;
        return state;
    }

    void applyButtonStyle(CCMenuItemSpriteExtra* btn, bool active) {
        if (!btn) return;
        auto spr = ButtonSprite::create("IA", "goldFont.fnt", active ? "GJ_button_04.png" : "GJ_button_01.png", 0.8f);
        if (spr) {
            if (active) {
                spr->setColor({ 175, 80, 255 });
            }
            btn->setNormalImage(spr);
        }
    }
}

class $modify(IaPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) {
            return false;
        }
        getBotState().attemptInvalidated = false;
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        getBotState().attemptInvalidated = false;
    }

    void update(float dt) {
        PlayLayer::update(dt);

        auto& state = getBotState();
        if (state.aiEnabled) {
            state.attemptInvalidated = true;
            runLookaheadSimulation(state.lookaheadSeconds);
        }

        if (state.attemptInvalidated) {
            blockProgressionSave();
        }
    }

    void runLookaheadSimulation(float horizonSeconds) {
        (void)horizonSeconds;
    }

    void blockProgressionSave() {
    }
};

class $modify(IaPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto menu = this->getChildByID("right-button-menu");
        if (!menu) {
            menu = CCMenu::create();
            menu->setID("ia-trying-menu");
            this->addChild(menu);
        }

        auto& state = getBotState();
        auto spr = ButtonSprite::create("IA", "goldFont.fnt", state.aiEnabled ? "GJ_button_04.png" : "GJ_button_01.png", 0.8f);
        if (spr && state.aiEnabled) {
            spr->setColor({ 175, 80, 255 });
        }

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(IaPauseLayer::onToggleAI)
        );
        btn->setID("ia-toggle-button");
        btn->setPosition({ 0.f, 0.f });

        menu->addChild(btn);
        if (menu->getLayout()) {
            menu->updateLayout();
        }
    }

    void onToggleAI(CCObject* sender) {
        auto& state = getBotState();
        state.aiEnabled = !state.aiEnabled;

        if (state.aiEnabled) {
            state.attemptInvalidated = true;
        }

        applyButtonStyle(static_cast<CCMenuItemSpriteExtra*>(sender), state.aiEnabled);
    }
};
