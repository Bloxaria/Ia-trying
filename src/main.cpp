#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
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
        float dragStartElapsed = 0.f;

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
        state.aiHoldingJump = false;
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
        auto& state = getBotState();
        if (state.aiHoldingJump) {
            this->handleButton(false, 1, true);
        }
        PlayLayer::resetLevel();
        state.attemptInvalidated = false;
        state.aiHoldingJump = false;
    }

    void onQuit() {
        auto& state = getBotState();
        if (state.aiHoldingJump) {
            this->handleButton(false, 1, true);
        }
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
        } else {
            if (state.aiHoldingJump) {
                this->handleButton(false, 1, true);
            }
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

        float speedX = std::abs(player->m_playerSpeed);
        if (speedX < 10.f) {
            speedX = 310.f;
        }

        float currentX = player->getPositionX();
        float currentY = player->getPositionY();

        // Prévision sur au moins 10-20s devant le joueur
        float effectiveHorizon = std::max(horizonSeconds, 10.0f);
        float lookAheadDist = speedX * effectiveHorizon;
        float scanEndX = currentX + lookAheadDist;

        // Distance à laquelle le saut doit réellement être déclenché
        float jumpTriggerMin = 25.f;
        float jumpTriggerMax = std::max(125.f, speedX * 0.36f);

        bool shouldPressJump = false;

        if (this->m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(this->m_objects)) {
                if (!obj) continue;

                float ox = obj->getPositionX();
                if (ox < currentX || ox > scanEndX) continue;

                float oy = obj->getPositionY();
                if (std::abs(oy - currentY) > 95.f) continue;

                int objID = obj->m_objectID;
                bool isSpikeOrHazard =
                    obj->m_objectType == GameObjectType::Hazard ||
                    obj->m_objectType == GameObjectType::AnimatedHazard ||
                    objID == 8 || objID == 9 || objID == 39 || objID == 103;

                if (!isSpikeOrHazard) continue;

                float distX = ox - currentX;
                if (distX >= jumpTriggerMin && distX <= jumpTriggerMax) {
                    shouldPressJump = true;
                    break;
                }
            }
        }

        if (shouldPressJump && player->m_isOnGround) {
            if (!state.aiHoldingJump) {
                this->handleButton(true, 1, true);
                state.aiHoldingJump = true;
            }
        } else if (!shouldPressJump && state.aiHoldingJump) {
            this->handleButton(false, 1, true);
            state.aiHoldingJump = false;
        }

        (void)dt;
    }

    void blockProgressionSave() {
        this->m_isPracticeMode = true;
    }
};

class $modify(IaPauseLayer, PauseLayer) {
    struct Fields {
        CCMenu* m_iaMenu = nullptr;
        CCMenuItemSpriteExtra* m_aiBtn = nullptr;
        CCMenuItemSpriteExtra* m_resetBtn = nullptr;
        CCMenuItemSpriteExtra* m_confirmBtn = nullptr;
        float m_holdElapsed = 0.f;
        bool m_holdTriggered = false;
        bool m_touchingAi = false;
    };

    void customSetup() {
        PauseLayer::customSetup();

        auto& state = getBotState();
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

        // Bouton R : remet le déplacement à la position de base du mod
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

        // Bouton X : valide / quitte le mode déplacement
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

        if (fields->m_holdTriggered) {
            fields->m_holdTriggered = false;
            return;
        }

        if (state.moveModeActive) {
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
