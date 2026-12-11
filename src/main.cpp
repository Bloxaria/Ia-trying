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
        // Texte "IA" et police dorée standard GD ("goldFont.fnt")
        auto spr = ButtonSprite::create("IA", "goldFont.fnt", active ? "GJ_button_04.png" : "GJ_button_01.png", 0.8f);
        if (spr) {
            if (active) {
                // Teinte mauve lorsque l'IA est active
                spr->setColor({ 175, 80, 255 });
            }
            btn->setNormalImage(spr);
        }
    }
}

class $modify(IaPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) {
            return false;
        }
        // Nouvelle tentative : on réinitialise l'état d'invalidation
        getBotState().attemptInvalidated = false;
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        // Reset de tentative : on repart proprement pour la nouvelle tentative
        getBotState().attemptInvalidated = false;
    }

    void update(float dt) {
        PlayLayer::update(dt);

        auto& state = getBotState();
        if (state.aiEnabled) {
            // Toute activation (même brève) invalide définitivement la tentative en cours
            state.attemptInvalidated = true;
            runLookaheadSimulation(state.lookaheadSeconds);
        }

        if (state.attemptInvalidated) {
            blockProgressionSave();
        }
    }

    void runLookaheadSimulation(float horizonSeconds) {
        // TODO: Simuler l'état du joueur et des obstacles sur `horizonSeconds` (20.0s)
        // pour décider des sauts / maintiens d'inputs.
        (void)horizonSeconds;
    }

    void blockProgressionSave() {
        // TODO: Marquer la tentative comme practice / non-enregistrable dans les stats/pourcentage
        // selon les champs/méthodes exacts de ta version de GD/Geode.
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
            // Invalidation immédiate dès la première activation
            state.attemptInvalidated = true;
        }

        applyButtonStyle(static_cast<CCMenuItemSpriteExtra*>(sender), state.aiEnabled);
    }
};
