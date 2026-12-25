#include "platform/events.hpp"

#include <algorithm>
#include <cmath>

namespace playtube::platform {

namespace {

std::optional<Action> fromKey(SDL_Keycode key) {
    switch (key) {
    case SDLK_UP:
        return Action::Up;
    case SDLK_DOWN:
        return Action::Down;
    case SDLK_LEFT:
        return Action::Left;
    case SDLK_RIGHT:
        return Action::Right;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return Action::Confirm;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE:
    case SDLK_AC_BACK:
        return Action::Back;
    case SDLK_t:
        return Action::Options;
    case SDLK_x:
        return Action::Context;
    case SDLK_q:
        return Action::L1;
    case SDLK_e:
        return Action::R1;
    case SDLK_1:
        return Action::L2;
    case SDLK_3:
        return Action::R2;
    case SDLK_m:
        return Action::Menu;
    case SDLK_r:
        return Action::Touchpad;
    default:
        return std::nullopt;
    }
}

std::optional<Action> fromButton(Uint8 button) {
    switch (button) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
        return Action::Up;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        return Action::Down;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
        return Action::Left;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        return Action::Right;
    case SDL_CONTROLLER_BUTTON_A:
        return Action::Confirm;
    case SDL_CONTROLLER_BUTTON_B:
        return Action::Back;
    case SDL_CONTROLLER_BUTTON_Y:
        return Action::Options;
    case SDL_CONTROLLER_BUTTON_X:
        return Action::Context;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
        return Action::L1;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        return Action::R1;
    case SDL_CONTROLLER_BUTTON_START:
        return Action::Menu;
    case SDL_CONTROLLER_BUTTON_TOUCHPAD:
        return Action::Touchpad;
    default:
        return std::nullopt;
    }
}

std::optional<Event> make(Event::Type type, std::optional<Action> action) {
    if (!action) {
        return std::nullopt;
    }
    return actionEvent(type, *action);
}

#ifndef PLAYTUBE_PS4
Event pointerEvent(Event::Type type, const SDL_TouchFingerEvent& finger) {
    Event event;
    event.type = type;
    event.x = finger.x;
    event.y = finger.y;
    return event;
}
#endif

}  // namespace

Event actionEvent(Event::Type type, Action action) {
    Event event;
    event.type = type;
    event.action = action;
    return event;
}

std::optional<Event> EventTranslator::translate(const SDL_Event& event) {
    if (textMode_) {
        if (event.type == SDL_TEXTINPUT) {
            Event text;
            text.type = Event::Type::Text;
            text.text = event.text.text;
            return text;
        }
        if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
            const SDL_Keycode sym = event.key.keysym.sym;
            if (sym == SDLK_BACKSPACE) {
                if (event.type == SDL_KEYDOWN) {
                    Event erase;
                    erase.type = Event::Type::EditDelete;
                    return erase;
                }
                return std::nullopt;
            }
            const bool editingKey = sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_ESCAPE ||
                                    sym == SDLK_LEFT || sym == SDLK_RIGHT || sym == SDLK_UP || sym == SDLK_DOWN;
            if (!editingKey) {
                return std::nullopt;
            }
        }
    }
    switch (event.type) {
    case SDL_QUIT:
        return actionEvent(Event::Type::Quit, Action::Confirm);
#ifdef __ANDROID__
    case SDL_APP_WILLENTERBACKGROUND:
        return actionEvent(Event::Type::Background, Action::Confirm);
    case SDL_APP_DIDENTERFOREGROUND:
        return actionEvent(Event::Type::Foreground, Action::Confirm);
#endif
    case SDL_KEYDOWN:
        if (event.key.repeat != 0) {
            return std::nullopt;
        }
        return make(Event::Type::ActionDown, fromKey(event.key.keysym.sym));
    case SDL_KEYUP:
        return make(Event::Type::ActionUp, fromKey(event.key.keysym.sym));
    case SDL_CONTROLLERBUTTONDOWN:
        return make(Event::Type::ActionDown, fromButton(event.cbutton.button));
    case SDL_CONTROLLERBUTTONUP:
        return make(Event::Type::ActionUp, fromButton(event.cbutton.button));
    case SDL_CONTROLLERAXISMOTION:
        if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
            return trigger(l2Down_, Action::L2, event.caxis.value);
        }
        if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
            return trigger(r2Down_, Action::R2, event.caxis.value);
        }
        if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
            stickX_ = event.caxis.value;
            return stick();
        }
        if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            stickY_ = event.caxis.value;
            return stick();
        }
        return std::nullopt;
#ifndef PLAYTUBE_PS4
    case SDL_FINGERDOWN:
        if (pinching_) {
            return std::nullopt;
        }
        if (fingerDown_) {
            pinching_ = true;
            second_ = event.tfinger.fingerId;
            secondX_ = event.tfinger.x;
            secondY_ = event.tfinger.y;
            spread_ = spread();
            return pointerEvent(Event::Type::PinchStart, event.tfinger);
        }
        fingerDown_ = true;
        finger_ = event.tfinger.fingerId;
        firstX_ = event.tfinger.x;
        firstY_ = event.tfinger.y;
        return pointerEvent(Event::Type::PointerDown, event.tfinger);
    case SDL_FINGERMOTION:
        if (!fingerDown_) {
            return std::nullopt;
        }
        if (event.tfinger.fingerId == finger_) {
            firstX_ = event.tfinger.x;
            firstY_ = event.tfinger.y;
        } else if (pinching_ && event.tfinger.fingerId == second_) {
            secondX_ = event.tfinger.x;
            secondY_ = event.tfinger.y;
        } else {
            return std::nullopt;
        }
        if (pinching_) {
            Event pinch = pointerEvent(Event::Type::PinchMove, event.tfinger);
            pinch.ratio = spread() / spread_;
            return pinch;
        }
        return pointerEvent(Event::Type::PointerMove, event.tfinger);
    case SDL_FINGERUP:
        if (pinching_ && (event.tfinger.fingerId == finger_ || event.tfinger.fingerId == second_)) {
            pinching_ = false;
            fingerDown_ = false;
            return pointerEvent(Event::Type::PinchEnd, event.tfinger);
        }
        if (!fingerDown_ || event.tfinger.fingerId != finger_) {
            return std::nullopt;
        }
        fingerDown_ = false;
        return pointerEvent(Event::Type::PointerUp, event.tfinger);
#endif
    default:
        return std::nullopt;
    }
}

float EventTranslator::spread() const {
    const double dx = static_cast<double>(firstX_ - secondX_);
    const double dy = static_cast<double>(firstY_ - secondY_);
    return std::max(0.02f, static_cast<float>(std::sqrt(dx * dx + dy * dy)));
}

std::optional<Event> EventTranslator::pending() {
    std::optional<Event> out;
    out.swap(pending_);
    return out;
}

std::optional<Event> EventTranslator::stick() {
    constexpr int kPress = 16384;    // half the range
    constexpr int kRelease = 10923;  // a third
    constexpr int kSwitch = 8192;    // how much stronger the other axis must be to take over: a quarter
    const int ax = stickX_ < 0 ? -stickX_ : stickX_;
    const int ay = stickY_ < 0 ? -stickY_ : stickY_;
    const bool horizontal = ax >= ay;
    const int strength = horizontal ? ax : ay;
    const Action towards = horizontal ? (stickX_ < 0 ? Action::Left : Action::Right)
                                      : (stickY_ < 0 ? Action::Up : Action::Down);
    std::optional<Action> wanted = stickHeld_;
    if (stickHeld_) {
        const bool heldHorizontal = *stickHeld_ == Action::Left || *stickHeld_ == Action::Right;
        const int own = *stickHeld_ == Action::Left    ? -stickX_
                        : *stickHeld_ == Action::Right ? stickX_
                        : *stickHeld_ == Action::Up    ? -stickY_
                                                       : stickY_;
        const int other = heldHorizontal ? ay : ax;
        if (own < kRelease) {
            // let go. The two axes of a stick springing back do not arrive together: the one still out must not
            // press on its way home, so nothing is pressed again before the stick has been near the centre
            wanted.reset();
            stickArmed_ = false;
        } else if (other > own + kSwitch) {
            wanted = towards;  // turned to another direction while pushed: that one takes over
        }
        // else: held for as long as its own axis stays pushed, so a stick near a diagonal does not flicker
    }
    if (strength < kPress) {
        stickArmed_ = true;
    }
    if (!wanted && stickArmed_ && strength > kPress) {
        wanted = towards;
    }
    if (wanted == stickHeld_) {
        return std::nullopt;
    }
    std::optional<Event> first;
    if (stickHeld_) {
        first = actionEvent(Event::Type::ActionUp, *stickHeld_);
    }
    if (wanted) {
        const Event press = actionEvent(Event::Type::ActionDown, *wanted);
        if (first) {
            pending_ = press;
        } else {
            first = press;
        }
    }
    stickHeld_ = wanted;
    return first;
}

std::optional<Event> EventTranslator::trigger(bool& down, Action action, int value) {
    if (!down && value > 16000) {
        down = true;
        return actionEvent(Event::Type::ActionDown, action);
    }
    if (down && value < 8000) {
        down = false;
        return actionEvent(Event::Type::ActionUp, action);
    }
    return std::nullopt;
}

}  // namespace playtube::platform
