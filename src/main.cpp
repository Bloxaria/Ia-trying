#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr CCPoint DEFAULT_AI_POS = { 0.f, 0.f };

    struct BotState {
        bool aiEnabled = false;
        bool attemptInvalidated = false;
        float lookaheadSeconds = 20.0f;

        // Déplacement du bouton IA
        bool isDraggingButton = false;
        bool moveModeActive = false;
        CCPoint buttonOffset = DEFAULT_AI_POS;
        CCPoint dragStartTouch = { 0.f, 0.f };
        CCPoint dragStartOffset = { 0.f, 0.f };

        // État d'input simulé par l'IA
        bool aiHoldingJump = false;
    };

    BotState& getBotState() {
        static BotState state;
        return state;
    }

    void resetLevelSessionState() {
        auto& state = getBotState();
        state.aiEnabled = false;
        state.moveModeActive = false;
        state.isDraggingButton = false;
        if (state.aiHoldingJump) {
            state.aiHoldingJump = false;
        }
    }

    void styleAiSprite(ButtonSprite* spr, bool active) {
        if (!spr) return;
        if (active) {
            spr->setColor({ 175, 80, 255 });
        } else {
            spr->setColor({ 255, 255, 255 });
        }
    }

    void applyButtonStyle(CCMenuItemSpriteExtra* btn, bool active) {
        if (!btn) return;
        auto spr = ButtonSprite::create(
            "IA",
            "goldFont.fnt",
            active ? "GJ_button_04.png" : "GJ_button_01.png",
            0.8f
        );
        if (spr) {
            styleAiSprite(spr, active);
            btn->setNormalImage(spr);
        }
    }

    bool isMoveSettingEnabled() {
        return Mod::get()->getSettingValue<bool>("move-button");
    }
}

class $modify(IaPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) {
            return false;
        }
        auto& state = getBotState();
        state.attemptInvalidated = false;
        state.aiEnabled = false;
        state.moveModeActive = false;
        state.aiHoldingJump = false;
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        auto& state = getBotState();
        state.attemptInvalidated = false;
        if (state.aiHoldingJump && this->m_player1) {
            this->releaseButton(1, true);
            state.aiHoldingJump = false;
        }
    }

    void onQuit() {
        auto& state = getBotState();
        if (state.aiHoldingJump && this->m_player1) {
            this->releaseButton(1, true);
        }
        state.attemptInvalidated = false;
        resetLevelSessionState();
        PlayLayer::onQuit();
    }

    ~IaPlayLayer() {
        resetLevelSessionState();
    }

    void update(float dt) {
        PlayLayer::update(dt);

        auto& state = getBotState();
        if (state.aiEnabled) {
            state.attemptInvalidated = true;
            runLookaheadAndAct(dt, state.lookaheadSeconds);
        } else if (state.aiHoldingJump) {
            this->releaseButton(1, true);
            state.aiHoldingJump = false;
        }

        if (state.attemptInvalidated) {
            blockProgressionSave();
        }
    }

    void runLookaheadAndAct(float dt, float horizonSeconds) {
        auto* player = this->m_player1;
        if (!player) return;

        auto& state = getBotState();

        // Estimation de la distance parcourue sur les `horizonSeconds` (20s) à venir
        float speedX = std::abs(player->m_playerSpeed);
        if (speedX < 10.f) {
            speedX = 310.f; // vitesse normale de base GD en unités/s
        }

        float currentX = player->getPositionX();
        float currentY = player->getPositionY();
        float lookAheadDist = speedX * horizonSeconds;
        float windowStartX = currentX + 12.f;
        float windowEndX = currentX + std::min(lookAheadDist, 950.f);

        bool hazardAhead = false;

        if (this->m_objects) {
            CCObject* obj = nullptr;
            CCARRAY_FOREACH(this->m_objects, obj) {
                auto* gameObj = typeinfo_cast<GameObject*>(obj);
                if (!gameObj) continue;

                float ox = gameObj->getPositionX();
                if (ox < windowStartX || ox > windowEndX) continue;

                float oy = gameObj->getPositionY();
                // Détection de danger (pics / scies / obstacles de type hazard)
                if (gameObj->m_objectType == GameObjectType::Hazard ||
                    gameObj->m_objectType == GameObjectType::AnimatedHazard) {
                    if (std::abs(oy - currentY) < 120.f) {
                        hazardAhead = true;
                        break;
                    }
                }
            }
        }

        // Si un obstacle est détecté dans la fenêtre d'anticipation et que le joueur est au sol / prêt
        bool shouldJump = hazardAhead && (player->m_isOnGround || player->m_isShip || player->m_isUFO || player->m_isBall || player->m_isWave);

        if (shouldJump && !state.aiHoldingJump) {
            this->pushButton(1, true);
            state.aiHoldingJump = true;
        } else if (!shouldJump && state.aiHoldingJump && !player->m_isShip && !player->m_isWave) {
            this->releaseButton(1, true);
            state.aiHoldingJump = false;
        }

        (void)dt;
    }

    void blockProgressionSave() {
        // Marque la tentative comme non-valide pour la progression normale
        this->m_isPracticeMode = true;
    }
};

class $modify(IaPauseLayer, PauseLayer) {
    struct Fields {
        CCMenu* m_iaMenu = nullptr;
        CCMenuItemSpriteExtra* m_aiBtn = nullptr;
        CCMenuItemSpriteExtra* m_resetBtn = nullptr;
        CCMenuItemSpriteExtra* m_confirmBtn = nullptr;
        CCScheduler* m_holdScheduler = nullptr;
        float m_holdElapsed = 0.f;
        bool m_holdTriggered = false;
        bool m_touchingAi = false;
    };

    void customSetup() {
        PauseLayer::customSetup();

        auto& state = getBotState();
        // À chaque ouverture du menu pause, l'IA repart en doré/vert si non active sur le niveau
        auto* fields = m_fields.self();

        auto menu = CCMenu::create();
        menu->setID("ia-trying-overlay-menu");
        menu->setPosition({ 0.f, 0.f });
        this->addChild(menu, 100);
        fields->m_iaMenu = menu;

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        CCPoint baseCenter = { winSize.width * 0.82f, winSize.height * 0.5f };

        auto spr = ButtonSprite::create(
            "IA",
            "goldFont.fnt",
            state.aiEnabled ? "GJ_button_04.png" : "GJ_button_01.png",
            0.8f
        );
        if (spr) {
            styleAiSprite(spr, state.aiEnabled);
        }

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(IaPauseLayer::onAiButtonClicked)
        );
        btn->setID("ia-toggle-button");
        btn->setPosition(baseCenter + state.buttonOffset);
        menu->addChild(btn);
        fields->m_aiBtn = btn;

        // Bouton R (reset position de base du mod)
        auto sprR = ButtonSprite::create("R", "goldFont.fnt", "GJ_button_01.png", 0.75f);
        auto btnR = CCMenuItemSpriteExtra::create(
            sprR,
            this,
            menu_selector(IaPauseLayer::onResetPosition)
        );
        btnR->setID("ia-reset-pos-button");
        btnR->setVisible(state.moveModeActive);
        menu->addChild(btnR);
        fields->m_resetBtn = btnR;

        // Bouton X (valider / quitter le mode déplacement)
        auto sprX = ButtonSprite::create("X", "goldFont.fnt", "GJ_button_04.png", 0.75f);
        if (sprX) {
            sprX->setColor({ 255, 90, 90 });
        }
        auto btnX = CCMenuItemSpriteExtra::create(
            sprX,
            this,
            menu_selector(IaPauseLayer::onConfirmPosition)
        );
        btnX->setID("ia-confirm-pos-button");
        btnX->setVisible(state.moveModeActive);
        menu->addChild(btnX);
        fields->m_confirmBtn = btnX;

        updateControlButtonsPosition();

        this->schedule(schedule_selector(IaPauseLayer::tickHoldAndDrag), 0.f);
    }

    void updateControlButtonsPosition() {
        auto* fields = m_fields.self();
        if (!fields->m_aiBtn || !fields->m_resetBtn || !fields->m_confirmBtn) return;

        CCPoint aiPos = fields->m_aiBtn->getPosition();
        fields->m_resetBtn->setPosition({ aiPos.x - 36.f, aiPos.y + 44.f });
        fields->m_confirmBtn->setPosition({ aiPos.x + 36.f, aiPos.y + 44.f });
    }

    void tickHoldAndDrag(float dt) {
        auto* fields = m_fields.self();
        auto& state = getBotState();
        if (!fields->m_aiBtn) return;

        if (!isMoveSettingEnabled()) {
            state.moveModeActive = false;
            state.isDraggingButton = false;
            if (fields->m_resetBtn) fields->m_resetBtn->setVisible(false);
            if (fields->m_confirmBtn) fields->m_confirmBtn->setVisible(false);
            return;
        }

        // Détection du maintien (hold > 0.35s) si l'utilisateur appuie sur le bouton IA
        if (fields->m_aiBtn->isSelected()) {
            if (!fields->m_touchingAi) {
                fields->m_touchingAi = true;
                fields->m_holdElapsed = 0.f;
                fields->m_holdTriggered = false;
            } else {
                fields->m_holdElapsed += dt;
                if (fields->m_holdElapsed >= 0.35f && !fields->m_holdTriggered) {
                    fields->m_holdTriggered = true;
                    state.moveModeActive = true;
                    state.isDraggingButton = true;
                    if (fields->m_resetBtn) fields->m_resetBtn->setVisible(true);
                    if (fields->m_confirmBtn) fields->m_confirmBtn->setVisible(true);
                    updateControlButtonsPosition();
                }
            }
        } else {
            fields->m_touchingAi = false;
            fields->m_holdElapsed = 0.f;
            state.isDraggingButton = false;
        }
    }

    void onAiButtonClicked(CCObject* sender) {
        auto* fields = m_fields.self();
        auto& state = getBotState();

        // Si le hold vient d'activer le mode déplacement, on ne toggle pas l'IA sur le relâchement
        if (fields->m_holdTriggered) {
            fields->m_holdTriggered = false;
            return;
        }

        if (state.moveModeActive) {
            // En mode déplacement, déplacer le bouton vers le centre/décalage ou cliquer sur R / X
            return;
        }

        state.aiEnabled = !state.aiEnabled;
        if (state.aiEnabled) {
            state.attemptInvalidated = true;
        }

        applyButtonStyle(static_cast<CCMenuItemSpriteExtra*>(sender), state.aiEnabled);
    }

    void onResetPosition(CCObject*) {
        auto& state = getBotState();
        auto* fields = m_fields.self();
        state.buttonOffset = DEFAULT_AI_POS;

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        CCPoint baseCenter = { winSize.width * 0.82f, winSize.height * 0.5f };

        if (fields->m_aiBtn) {
            fields->m_aiBtn->setPosition(baseCenter);
        }
        updateControlButtonsPosition();
    }

    void onConfirmPosition(CCObject*) {
        auto& state = getBotState();
        auto* fields = m_fields.self();
        state.moveModeActive = false;
        state.isDraggingButton = false;

        if (fields->m_aiBtn) {
            auto winSize = CCDirector::sharedDirector()->getWinSize();
            CCPoint baseCenter = { winSize.width * 0.82f, winSize.height * 0.5f };
            state.buttonOffset = fields->m_aiBtn->getPosition() - baseCenter;
        }

        if (fields->m_resetBtn) fields->m_resetBtn->setVisible(false);
        if (fields->m_confirmBtn) fields->m_confirmBtn->setVisible(false);
    }

    void onQuit(CCObject* sender) {
        resetLevelSessionState();
        PauseLayer::onQuit(sender);
    }
};
