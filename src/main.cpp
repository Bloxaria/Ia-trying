#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr CCPoint DEFAULT_AI_POS = { 0.f, 0.f };
    constexpr float MIN_LOOKAHEAD_SECONDS = 10.0f;

    enum class BotGamemode {
        Cube,
        Ship,
        Ball,
        Ufo,
        Wave,
        Swing,
        Orbit
    };

    enum class ObjectRole {
        Ignore,
        Hazard,
        Orb,
        Portal
    };

    struct PlannedAction {
        float timeUntilTrigger = 999.f; // secondes avant l'action
        float holdDuration = 0.10f;     // durée d'appui / maintien
        bool requireGround = true;
        bool allowAirOrb = false;
        const char* reason = "hazard";
    };

    struct MindState {
        BotGamemode activeMode = BotGamemode::Cube;
        float horizonSeconds = 20.0f;
        int scannedObjectsCount = 0;
        int movingObjectsCount = 0;
        float nextHazardSeconds = 999.f;
        std::vector<PlannedAction> queue;
    };

    struct BotState {
        bool aiEnabled = false;
        bool attemptInvalidated = false;
        float lookaheadSeconds = 20.0f;

        // Déplacement du bouton IA
        bool isDraggingButton = false;
        bool moveModeActive = false;
        CCPoint buttonOffset = DEFAULT_AI_POS;

        // État d'exécution de l'IA
        MindState mind;
        bool aiHoldingInput = false;
        float currentHoldRemaining = 0.f;
        float actionCooldown = 0.f;
    };

    BotState& getBotState() {
        static BotState state;
        return state;
    }

    const char* modeToName(BotGamemode mode) {
        switch (mode) {
            case BotGamemode::Cube:  return "Cube";
            case BotGamemode::Ship:  return "Ship";
            case BotGamemode::Ball:  return "Ball";
            case BotGamemode::Ufo:   return "UFO";
            case BotGamemode::Wave:  return "Wave";
            case BotGamemode::Swing: return "Swing";
            case BotGamemode::Orbit: return "Orbit";
        }
        return "Cube";
    }

    void resetLevelSessionState() {
        auto& state = getBotState();
        state.aiEnabled = false;
        state.moveModeActive = false;
        state.isDraggingButton = false;
        state.aiHoldingInput = false;
        state.currentHoldRemaining = 0.f;
        state.actionCooldown = 0.f;
        state.mind.queue.clear();
        state.mind.scannedObjectsCount = 0;
        state.mind.movingObjectsCount = 0;
        state.mind.nextHazardSeconds = 999.f;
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

    ObjectRole classifyRole(GameObject* obj, bool& outIsShipPortal, bool& outIsOrbit) {
        outIsShipPortal = false;
        outIsOrbit = false;
        if (!obj) return ObjectRole::Ignore;

        int id = obj->m_objectID;

        // Portails connus (ex: 12 = Ship)
        if (id == 12) {
            outIsShipPortal = true;
            return ObjectRole::Portal;
        }
        if (obj->m_objectType == GameObjectType::InverseGravityPortal ||
            obj->m_objectType == GameObjectType::NormalGravityPortal) {
            return ObjectRole::Portal;
        }

        // Orbes connus (ex: 1333 = orbe rouge, 1594 = orbe vert)
        if (id == 1333 || id == 1594) {
            return ObjectRole::Orb;
        }

        // Dangers / pics / scies
        if (obj->m_objectType == GameObjectType::Hazard ||
            obj->m_objectType == GameObjectType::AnimatedHazard ||
            id == 8 || id == 9 || id == 39 || id == 103) {
            return ObjectRole::Hazard;
        }

        return ObjectRole::Ignore;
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
        state.aiHoldingInput = false;
        state.currentHoldRemaining = 0.f;
        state.actionCooldown = 0.f;
        state.mind = MindState{};
        state.mind.horizonSeconds = std::max(state.lookaheadSeconds, MIN_LOOKAHEAD_SECONDS);
        return true;
    }

    void resetLevel() {
        auto& state = getBotState();
        if (state.aiHoldingInput) {
            this->handleButton(false, 1, true);
        }
        PlayLayer::resetLevel();
        state.attemptInvalidated = false;
        state.aiHoldingInput = false;
        state.currentHoldRemaining = 0.f;
        state.actionCooldown = 0.f;
        state.mind.queue.clear();
        state.mind.nextHazardSeconds = 999.f;
    }

    void onQuit() {
        auto& state = getBotState();
        if (state.aiHoldingInput) {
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
            syncMode(this->m_player1);
            buildPlanAndExecute(dt, state.lookaheadSeconds);
        } else {
            releaseInputIfHolding();
        }

        if (state.attemptInvalidated) {
            blockProgressionSave();
        }
    }

    void syncMode(PlayerObject* player) {
        auto& mind = getBotState().mind;
        if (!player) return;

        if (player->m_isShip) {
            mind.activeMode = BotGamemode::Ship;
        } else if (mind.activeMode != BotGamemode::Orbit) {
            mind.activeMode = BotGamemode::Cube;
        }
    }

    void pushInput(float holdSec) {
        auto& state = getBotState();
        if (!state.aiHoldingInput) {
            this->handleButton(true, 1, true);
            state.aiHoldingInput = true;
            log::info("[IA {}] PUSH (hold={:.2f}s, nextHazard={:.2f}s)",
                modeToName(state.mind.activeMode), holdSec, state.mind.nextHazardSeconds);
        }
        state.currentHoldRemaining = std::max(state.currentHoldRemaining, holdSec);
    }

    void releaseInputIfHolding() {
        auto& state = getBotState();
        if (state.aiHoldingInput) {
            this->handleButton(false, 1, true);
            state.aiHoldingInput = false;
            state.currentHoldRemaining = 0.f;
            log::info("[IA {}] RELEASE", modeToName(state.mind.activeMode));
        }
    }

    void buildPlanAndExecute(float dt, float requestedHorizon) {
        auto* player = this->m_player1;
        if (!player) return;

        auto& state = getBotState();
        auto& mind = state.mind;

        if (state.actionCooldown > 0.f) {
            state.actionCooldown = std::max(0.f, state.actionCooldown - dt);
        }

        if (state.aiHoldingInput) {
            state.currentHoldRemaining -= dt;
            if (state.currentHoldRemaining <= 0.f) {
                releaseInputIfHolding();
            }
        }

        // Toujours anticiper au minimum 10 secondes (20s par défaut)
        float horizon = std::max(requestedHorizon, MIN_LOOKAHEAD_SECONDS);
        mind.horizonSeconds = horizon;
        mind.queue.clear();
        mind.scannedObjectsCount = 0;
        mind.movingObjectsCount = 0;
        mind.nextHazardSeconds = 999.f;

        float speedX = std::abs(player->m_playerSpeed);
        if (speedX < 10.f) {
            speedX = 310.f;
        }

        float currentX = player->getPositionX();
        float currentY = player->getPositionY();
        float maxScanDist = speedX * horizon;

        if (this->m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(this->m_objects)) {
                if (!obj) continue;
                mind.scannedObjectsCount++;

                float ox = obj->getPositionX();
                float oy = obj->getPositionY();

                // Estimation d'un éventuel déplacement d'objet (move trigger / mouvement continu)
                float velX = obj->m_obVelocityX;
                float velY = obj->m_obVelocityY;
                if (std::abs(velX) > 0.01f || std::abs(velY) > 0.01f) {
                    mind.movingObjectsCount++;
                }

                // Distance approximative à l'impact en tenant compte d'un mouvement horizontal
                float relSpeed = speedX - velX;
                if (relSpeed < 40.f) {
                    relSpeed = speedX;
                }

                float distX = ox - currentX;
                if (distX < -15.f || distX > maxScanDist) continue;

                float etaSeconds = std::max(0.f, distX / relSpeed);
                float predictedY = oy + (velY * etaSeconds);

                bool isShipPortal = false;
                bool isOrbit = false;
                ObjectRole role = classifyRole(obj, isShipPortal, isOrbit);
                if (role == ObjectRole::Ignore) continue;

                if (role == ObjectRole::Portal) {
                    if (isShipPortal && etaSeconds <= 3.0f) {
                        mind.activeMode = BotGamemode::Ship;
                    } else if (isOrbit && etaSeconds <= 3.0f) {
                        mind.activeMode = BotGamemode::Orbit;
                    }
                    continue;
                }

                if (std::abs(predictedY - currentY) > 125.f) continue;

                if (role == ObjectRole::Hazard) {
                    mind.nextHazardSeconds = std::min(mind.nextHazardSeconds, etaSeconds);

                    // Fenêtre d'exécution juste avant l'obstacle (adaptée à la vitesse)
                    float jumpLeadDist = std::clamp(speedX * 0.28f, 55.f, 135.f);
                    if (distX >= 18.f && distX <= jumpLeadDist) {
                        PlannedAction act;
                        act.timeUntilTrigger = etaSeconds;
                        act.holdDuration = (mind.activeMode == BotGamemode::Ship) ? 0.18f : 0.11f;
                        act.requireGround = (mind.activeMode == BotGamemode::Cube);
                        act.allowAirOrb = false;
                        act.reason = "hazard";
                        mind.queue.push_back(act);
                    }
                } else if (role == ObjectRole::Orb) {
                    float orbLeadDist = std::clamp(speedX * 0.25f, 45.f, 120.f);
                    if (distX >= 15.f && distX <= orbLeadDist) {
                        PlannedAction act;
                        act.timeUntilTrigger = etaSeconds;
                        act.holdDuration = 0.10f;
                        act.requireGround = false;
                        act.allowAirOrb = true;
                        act.reason = "orb";
                        mind.queue.push_back(act);
                    }
                }
            }
        }

        std::sort(mind.queue.begin(), mind.queue.end(), [](const PlannedAction& a, const PlannedAction& b) {
            return a.timeUntilTrigger < b.timeUntilTrigger;
        });

        if (!mind.queue.empty() && state.actionCooldown <= 0.f) {
            const auto& nextAct = mind.queue.front();
            bool canAct = true;
            if (nextAct.requireGround && !nextAct.allowAirOrb && mind.activeMode == BotGamemode::Cube) {
                canAct = player->m_isOnGround;
            }
            if (canAct) {
                pushInput(nextAct.holdDuration);
                state.actionCooldown = 0.12f;
            }
        }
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
