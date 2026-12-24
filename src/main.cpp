#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/utils/Keyboard.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

// Se agrega como hijo de PauseLayer: al cerrarse la pausa (reanudar,
// reiniciar, salir) onExit deja el nivel como estaba.
class ZoomController : public CCLayer {
    static constexpr float MAX_ZOOM = 10.f;

    Ref<PlayLayer> m_level;
    CCPoint m_basePos;
    float m_baseScale = 1.f;
    float m_zoom = 1.f;
    CCPoint m_offset = {0.f, 0.f};

#ifdef GEODE_IS_DESKTOP
    ListenerHandle m_scroll;
    ListenerHandle m_click;
    ListenerHandle m_key;
    bool m_dragging = false;
    CCPoint m_lastMouse;
#else
    CCTouch* m_fingers[2] = {nullptr, nullptr};
    Ref<CCMenu> m_backMenu;
    bool m_zoomMode = false;
#endif

    CCPoint screenCenter() {
        auto size = CCDirector::get()->getWinSize();
        return ccp(size.width / 2, size.height / 2);
    }

    // Aplica zoom y posicion sin dejar ver fuera de la pantalla.
    void apply() {
        auto half = this->screenCenter();
        float limitX = half.x * (m_zoom - 1.f);
        float limitY = half.y * (m_zoom - 1.f);
        m_offset.x = std::clamp(m_offset.x, -limitX, limitX);
        m_offset.y = std::clamp(m_offset.y, -limitY, limitY);
        m_level->setScale(m_baseScale * m_zoom);
        m_level->setPosition(m_basePos + m_offset);
    }

    // Cambia el zoom manteniendo fijo el punto `focus` de la pantalla.
    void zoomAt(CCPoint focus, float factor) {
        float next = std::clamp(m_zoom * factor, 1.f, MAX_ZOOM);
        auto rel = focus - this->screenCenter();
        m_offset = rel - (rel - m_offset) * (next / m_zoom);
        m_zoom = next;
        this->apply();
    }

    void pan(CCPoint delta) {
        m_offset = m_offset + delta;
        this->apply();
    }

    void setMenuVisible(bool visible) {
        if (auto pause = this->getParent()) pause->setVisible(visible);
    }

    // Hay un popup (opciones, etc.) encima de la pausa?
    bool popupOpen() {
        auto scene = CCDirector::get()->getRunningScene();
        for (auto node : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (node->isVisible() && typeinfo_cast<FLAlertLayer*>(node)) return true;
        }
        return false;
    }

    bool init(PlayLayer* level) {
        if (!CCLayer::init()) return false;
        m_level = level;
        m_basePos = level->getPosition();
        m_baseScale = level->getScale();
        this->setID("zoom-controller"_spr);
        return true;
    }

public:
    static ZoomController* create(PlayLayer* level) {
        auto ret = new ZoomController();
        if (ret->init(level)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

#ifdef GEODE_IS_DESKTOP
    void onEnter() override {
        CCLayer::onEnter();

        m_scroll = ScrollWheelEvent().listen([this](double, double y) {
            if (y == 0.0 || this->popupOpen()) return ListenerResult::Propagate;
            auto keyboard = CCDirector::get()->getKeyboardDispatcher();
            if (Mod::get()->getSettingValue<bool>("alt-disables-zoom") && keyboard->getAltKeyPressed()) {
                return ListenerResult::Propagate;
            }
            auto speed = static_cast<float>(Mod::get()->getSettingValue<double>("zoom-speed"));
            float steps = std::clamp(static_cast<float>(y), -3.f, 3.f);
            this->zoomAt(getMousePos(), std::pow(1.15f, steps * speed));
            if (Mod::get()->getSettingValue<bool>("auto-hide-menu")) {
                this->setMenuVisible(m_zoom <= 1.001f);
            }
            return ListenerResult::Stop;
        });

        m_click = MouseInputEvent().listen([this](MouseInputData& data) {
            if (data.button == MouseInputData::Button::Middle) {
                m_dragging = data.action == MouseInputData::Action::Press;
                m_lastMouse = getMousePos();
            }
            return ListenerResult::Propagate;
        });

        m_key = KeybindSettingPressedEventV3(Mod::get(), "toggle-menu").listen(
            [this](Keybind const&, bool down, bool repeat, double) {
                if (down && !repeat && !this->popupOpen()) {
                    this->setMenuVisible(!this->getParent()->isVisible());
                }
            }
        );

        this->scheduleUpdate();
    }

    void update(float) override {
        if (!m_dragging) return;
        auto mouse = getMousePos();
        this->pan(mouse - m_lastMouse);
        m_lastMouse = mouse;
    }
#else
    void registerWithTouchDispatcher() override {
        CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -1000, true);
    }

    void startZoomMode() {
        m_zoomMode = true;
        this->setMenuVisible(false);

        auto button = CCMenuItemExt::createSpriteExtraWithFrameName(
            "GJ_arrow_01_001.png", 0.8f, [this](auto) { this->stopZoomMode(); }
        );
        m_backMenu = CCMenu::create();
        m_backMenu->setPosition({30.f, CCDirector::get()->getWinSize().height - 30.f});
        m_backMenu->setHandlerPriority(-1001);
        m_backMenu->addChild(button);
        CCDirector::get()->getRunningScene()->addChild(m_backMenu, 1000);

        this->setTouchEnabled(true);
    }

    void stopZoomMode() {
        if (!m_zoomMode) return;
        m_zoomMode = false;
        this->setTouchEnabled(false);
        m_fingers[0] = m_fingers[1] = nullptr;
        if (m_backMenu) m_backMenu->removeFromParent();
        m_backMenu = nullptr;
        this->setMenuVisible(true);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        for (auto& finger : m_fingers) {
            if (!finger) {
                finger = touch;
                return true;
            }
        }
        return false;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        auto a = m_fingers[0];
        auto b = m_fingers[1];
        auto now = touch->getLocation();
        auto before = touch->getPreviousLocation();

        if (a && b) {
            auto other = (touch == a ? b : a)->getLocation();
            float oldDist = ccpDistance(before, other);
            float newDist = ccpDistance(now, other);
            auto oldMid = (before + other) / 2.f;
            auto newMid = (now + other) / 2.f;
            if (oldDist > 1.f) this->zoomAt(oldMid, newDist / oldDist);
            this->pan(newMid - oldMid);
        }
        else {
            this->pan(now - before);
        }
    }

    void ccTouchEnded(CCTouch* touch, CCEvent*) override {
        for (auto& finger : m_fingers) {
            if (finger == touch) finger = nullptr;
        }
    }

    void ccTouchCancelled(CCTouch* touch, CCEvent* event) override {
        this->ccTouchEnded(touch, event);
    }
#endif

    void onExit() override {
#ifdef GEODE_IS_DESKTOP
        m_scroll.destroy();
        m_click.destroy();
        m_key.destroy();
        m_dragging = false;
#else
        this->stopZoomMode();
#endif
        m_zoom = 1.f;
        m_offset = {0.f, 0.f};
        this->apply();
        CCLayer::onExit();
    }
};

class $modify(ZoomPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto level = PlayLayer::get();
        if (!level) return;

        auto controller = ZoomController::create(level);
        this->addChild(controller);

#ifndef GEODE_IS_DESKTOP
        auto button = CCMenuItemExt::createSpriteExtraWithFrameName(
            "gj_findBtn_001.png", 0.8f, [controller](auto) { controller->startZoomMode(); }
        );
        auto menu = CCMenu::create();
        menu->setID("zoom-menu"_spr);
        menu->setPosition({CCDirector::get()->getWinSize().width - 30.f, 30.f});
        menu->addChild(button);
        this->addChild(menu, 10);
#endif
    }
};
