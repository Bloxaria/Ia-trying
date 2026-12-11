#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr CCPoint DEFAULT_AI_POS = { 0.f, 0.f };
    constexpr float MIN_LOOKAHEAD_SECONDS = 10.0f;
    constexpr int MAX_OBJECTS_PER_FRAME_SCAN = 2500;

    enum class BotGamemode {
        Cube,
        Ship,
        Ball,
        Ufo,
        Wave,
        Swing,
        Orbit
    };

    enum class ScanPhase {
        Idle,
        Scanning,
        Ready,
        CancellingConfirm
    };

    struct PlannedMove {
        float startX = 0.f;
        float endX = 0.f;
        float holdSeconds = 0.10f;
        bool requireGround = true;
        bool executed = false;
        const char* kind = "tap"; // "tap", "hold", "release"
    };

    struct LevelAnalysis {
        ScanPhase phase = ScanPhase::Idle;
        int totalObjects = 0;
        int scannedIndex = 0;
        float progress = 0.f;
        BotGamemode detectedMode = BotGamemode::Cube;
        std::vector<PlannedMove> moves;
    };

    struct BotState {
        bool aiEnabled = false;
        bool attemptInvalidated = false;
        float lookaheadSeconds = 20.0f;

        // Déplacement du bouton IA
        bool isDraggingButton = false;
        bool moveModeActive = false;
        CCPoint buttonOffset = DEFAULT_AI_POS;

        // Analyse rapide & exécution pré-calculée
        LevelAnalysis analysis;
        bool aiHoldingInput = false;
        float holdRemaining = 0.f;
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
        state.holdRemaining = 0.f;
        state.actionCooldown = 0.f;
        state.analysis = LevelAnalysis{};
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

    bool isHazardObject(GameObject* obj) {
        if (!obj) return false;
        int id = obj->m_objectID;
        return obj->m_objectType == GameObjectType::Hazard ||
               obj->m_objectType == GameObjectType::AnimatedHazard ||
               id == 8 || id == 9 || id == 39 || id == 103;
    }

    bool isOrbObject(GameObject* obj) {
        if (!obj) return false;
        int id = obj->m_objectID;
        return id == 1333 || id == 1594;
    }

    bool isShipPortalObject(GameObject* obj) {
        return obj && obj->m_objectID == 12;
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
        state.holdRemaining = 0.f;
        state.actionCooldown = 0.f;
        state.analysis = LevelAnalysis{};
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
        state.holdRemaining = 0.f;
        state.actionCooldown = 0.f;
        for (auto& mv : state.analysis.moves) {
            mv.executed = false;
        }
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

    void startQuickLevelScan() {
        auto& state = getBotState();
        auto& analysis = state.analysis;
        auto* player = this->m_player1;

        analysis.moves.clear();
        analysis.scannedIndex = 0;
        analysis.progress = 0.f;
        analysis.phase = ScanPhase::Scanning;
        analysis.detectedMode = (player && player->m_isShip) ? BotGamemode::Ship : BotGamemode::Cube;

        analysis.totalObjects = (this->m_objects) ? static_cast<int>(this->m_objects->count()) : 0;
    }

    void stepQuickLevelScan() {
        auto& state = getBotState();
        auto& analysis = state.analysis;
        if (analysis.phase != ScanPhase::Scanning) return;

        auto* player = this->m_player1;
        if (!player || !this->m_objects || analysis.totalObjects <= 0) {
            analysis.progress = 1.f;
            analysis.phase = ScanPhase::Ready;
            return;
        }

        float speedX = std::abs(player->m_playerSpeed);
        if (speedX < 10.f) {
            speedX = 310.f;
        }

        float horizon = std::max(state.lookaheadSeconds, MIN_LOOKAHEAD_SECONDS);
        float maxHorizonDist = speedX * horizon;
        float playerX = player->getPositionX();
        float playerY = player->getPositionY();

        int endIdx = std::min(analysis.totalObjects, analysis.scannedIndex + MAX_OBJECTS_PER_FRAME_SCAN);

        for (int i = analysis.scannedIndex; i < endIdx; ++i) {
            auto* obj = static_cast<GameObject*>(this->m_objects->objectAtIndex(i));
            if (!obj) continue;

            float ox = obj->getPositionX();
            float oy = obj->getPositionY();

            if (isShipPortalObject(obj) && ox >= playerX - 200.f && ox <= playerX + maxHorizonDist) {
                analysis.detectedMode = BotGamemode::Ship;
            }

            if (ox < playerX || ox > playerX + maxHorizonDist) continue;
            if (std::abs(oy - playerY) > 130.f) continue;

            if (isHazardObject(obj)) {
                float leadDist = std::clamp(speedX * 0.28f, 55.f, 135.f);
                PlannedMove mv;
                mv.startX = std::max(playerX, ox - leadDist);
                mv.endX = ox + 25.f;
                mv.holdSeconds = (analysis.detectedMode == BotGamemode::Ship) ? 0.18f : 0.11f;
                mv.requireGround = (analysis.detectedMode == BotGamemode::Cube);
                mv.executed = false;
                mv.kind = (analysis.detectedMode == BotGamemode::Ship) ? "hold" : "tap";
                analysis.moves.push_back(mv);
            } else if (isOrbObject(obj)) {
                float leadDist = std::clamp(speedX * 0.24f, 45.f, 115.f);
                PlannedMove mv;
                mv.startX = std::max(playerX, ox - leadDist);
                mv.endX = ox + 20.f;
                mv.holdSeconds = 0.10f;
                mv.requireGround = false;
                mv.executed = false;
                mv.kind = "orb";
                analysis.moves.push_back(mv);
            }
        }

        analysis.scannedIndex = endIdx;
        analysis.progress = static_cast<float>(analysis.scannedIndex) / static_cast<float>(analysis.totalObjects);

        if (analysis.scannedIndex >= analysis.totalObjects) {
            std::sort(analysis.moves.begin(), analysis.moves.end(), [](const PlannedMove& a, const PlannedMove& b) {
                return a.startX < b.startX;
            });
            analysis.progress = 1.f;
            analysis.phase = ScanPhase::Ready;
        }
    }

    void pushJumpInput(float holdSec) {
        auto& state = getBotState();
        if (!state.aiHoldingInput) {
            this->handleButton(true, 1, true);
            state.aiHoldingInput = true;
        }
        state.holdRemaining = std::max(state.holdRemaining, holdSec);
    }

    void releaseJumpInput() {
        auto& state = getBotState();
        if (state.aiHoldingInput) {
            this->handleButton(false, 1, true);
            state.aiHoldingInput = false;
            state.holdRemaining = 0.f;
        }
    }

    void update(float dt) {
        PlayLayer::update(dt);

        auto& state = getBotState();
        auto& analysis = state.analysis;

        if (!state.aiEnabled || analysis.phase == ScanPhase::CancellingConfirm) {
            releaseJumpInput();
            if (state.attemptInvalidated) {
                blockProgressionSave();
            }
            return;
        }

        state.attemptInvalidated = true;
        blockProgressionSave();

        if (analysis.phase == ScanPhase::Idle) {
            startQuickLevelScan();
        }
        if (analysis.phase == ScanPhase::Scanning) {
            stepQuickLevelScan();
        }

        if (state.actionCooldown > 0.f) {
            state.actionCooldown = std::max(0.f, state.actionCooldown - dt);
        }

        if (state.aiHoldingInput) {
            state.holdRemaining -= dt;
            if (state.holdRemaining <= 0.f) {
                releaseJumpInput();
            }
        }

        auto* player = this->m_player1;
        if (!player) return;

        float px = player->getPositionX();
        for (auto& mv : analysis.moves) {
            if (mv.executed) continue;
            if (px >= mv.startX && px <= mv.endX) {
                bool okGround = !mv.requireGround || player->m_isOnGround;
                if (okGround && state.actionCooldown <= 0.f) {
                    pushJumpInput(mv.holdSeconds);
                    mv.executed = true;
                    state.actionCooldown = 0.12f;
                    break;
                }
            } else if (px > mv.endX) {
                mv.executed = true;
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
        CCMenuItemSpriteExtra* m_cancelBtn = nullptr;
        CCMenuItemSpriteExtra* m_yesCancelBtn = nullptr;
        CCMenuItemSpriteExtra* m_noCancelBtn = nullptr;
        CCLabelBMFont* m_statusLabel = nullptr;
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

        // Statut d'analyse rapide + bouton Annuler + confirmation Oui / Non
        auto label = CCLabelBMFont::create("", "bigFont.fnt");
        label->setScale(0.38f);
        label->setPosition({ winSize.width * 0.5f, winSize.height * 0.82f });
        label->setVisible(false);
        this->addChild(label, 105);
        fields->m_statusLabel = label;

        auto sprCancel = ButtonSprite::create("Annuler", "goldFont.fnt", "GJ_button_01.png", 0.65f);
        auto btnCancel = CCMenuItemSpriteExtra::create(
            sprCancel,
            this,
            menu_selector(IaPauseLayer::onRequestCancel)
        );
        btnCancel->setPosition({ winSize.width * 0.5f, winSize.height * 0.74f });
        btnCancel->setVisible(false);
        menu->addChild(btnCancel);
        fields->m_cancelBtn = btnCancel;

        auto sprYes = ButtonSprite::create("Oui", "goldFont.fnt", "GJ_button_04.png", 0.65f);
        auto btnYes = CCMenuItemSpriteExtra::create(
            sprYes,
            this,
            menu_selector(IaPauseLayer::onConfirmCancelYes)
        );
        btnYes->setPosition({ winSize.width * 0.5f - 45.f, winSize.height * 0.74f });
        btnYes->setVisible(false);
        menu->addChild(btnYes);
        fields->m_yesCancelBtn = btnYes;

        auto sprNo = ButtonSprite::create("Non", "goldFont.fnt", "GJ_button_01.png", 0.65f);
        auto btnNo = CCMenuItemSpriteExtra::create(
            sprNo,
            this,
            menu_selector(IaPauseLayer::onConfirmCancelNo)
        );
        btnNo->setPosition({ winSize.width * 0.5f + 45.f, winSize.height * 0.74f });
        btnNo->setVisible(false);
        menu->addChild(btnNo);
        fields->m_noCancelBtn = btnNo;

        updateControlButtonsPosition();
        refreshScanUi();

        this->schedule(schedule_selector(IaPauseLayer::tickHoldAndDrag), 0.f);
    }

    void refreshScanUi() {
        auto* fields = m_fields.self();
        auto& state = getBotState();
        auto& analysis = state.analysis;

        bool isScanning = state.aiEnabled && analysis.phase == ScanPhase::Scanning;
        bool isConfirming = state.aiEnabled && analysis.phase == ScanPhase::CancellingConfirm;

        if (fields->m_statusLabel) {
            if (isScanning) {
                int pct = static_cast<int>(analysis.progress * 100.f);
                fields->m_statusLabel->setString(fmt::format("Analyse rapide... {}%", pct).c_str());
                fields->m_statusLabel->setVisible(true);
            } else if (isConfirming) {
                fields->m_statusLabel->setString("Es-tu sur de vouloir annuler ?");
                fields->m_statusLabel->setVisible(true);
            } else {
                fields->m_statusLabel->setVisible(false);
            }
        }

        if (fields->m_cancelBtn) {
            fields->m_cancelBtn->setVisible(isScanning);
        }
        if (fields->m_yesCancelBtn) {
            fields->m_yesCancelBtn->setVisible(isConfirming);
        }
        if (fields->m_noCancelBtn) {
            fields->m_noCancelBtn->setVisible(isConfirming);
        }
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

        refreshScanUi();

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
            state.analysis = LevelAnalysis{};
            state.analysis.phase = ScanPhase::Scanning;
        } else {
            state.analysis = LevelAnalysis{};
        }

        applyButtonStyle(static_cast<CCMenuItemSpriteExtra*>(sender), state.aiEnabled);
        refreshScanUi();
    }

    void onRequestCancel(CCObject*) {
        auto& state = getBotState();
        if (state.analysis.phase == ScanPhase::Scanning) {
            state.analysis.phase = ScanPhase::CancellingConfirm;
            refreshScanUi();
        }
    }

    void onConfirmCancelYes(CCObject*) {
        auto& state = getBotState();
        auto* fields = m_fields.self();
        state.aiEnabled = false;
        state.analysis = LevelAnalysis{};
        applyButtonStyle(fields->m_aiBtn, false);
        refreshScanUi();
    }

    void onConfirmCancelNo(CCObject*) {
        auto& state = getBotState();
        if (state.analysis.phase == ScanPhase::CancellingConfirm) {
            state.analysis.phase = ScanPhase::Scanning;
            refreshScanUi();
        }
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
