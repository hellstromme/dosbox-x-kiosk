#include "config.h"

#if defined(C_KIOSK)

#include "input_router.h"
#include "logging.h"
#include "SDL.h"

#include <algorithm>
#include <cstdlib>

// Out-of-line C++14 definitions for static constexpr class members
constexpr int16_t KioskInputRouter::AXIS_DEADZONE;
constexpr int16_t KioskInputRouter::AXIS_RELEASE_ZONE;
constexpr uint32_t KioskInputRouter::REPEAT_INITIAL_DELAY_MS;
constexpr uint32_t KioskInputRouter::REPEAT_INTERVAL_MS;

KioskInputRouter& KioskInputRouter::GetInstance() {
    static KioskInputRouter instance;
    return instance;
}

KioskInputRouter::~KioskInputRouter() {
    ShutdownControllers();
}

void KioskInputRouter::InitializeControllers() {
    if ((SDL_WasInit(SDL_INIT_GAMECONTROLLER) & SDL_INIT_GAMECONTROLLER) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
            LOG_MSG("KIOSK InputRouter: SDL_INIT_GAMECONTROLLER failed: %s", SDL_GetError());
            return;
        }
    }

    int num_joysticks = SDL_NumJoysticks();
    for (int i = 0; i < num_joysticks; ++i) {
        if (SDL_IsGameController(i)) {
            OpenControllerByDeviceIndex(i);
        } else {
            OpenJoystickByDeviceIndex(i);
        }
    }
}

void KioskInputRouter::ShutdownControllers() {
    for (size_t i = 0; i < m_controllers.size(); ++i) {
        if (m_controllers[i] != nullptr) {
            SDL_GameControllerClose(m_controllers[i]);
        }
    }
    m_controllers.clear();
    for (size_t i = 0; i < m_joysticks.size(); ++i) {
        if (m_joysticks[i] != nullptr) {
            SDL_JoystickClose(m_joysticks[i]);
        }
    }
    m_joysticks.clear();
    m_axis_states.clear();
    m_dpad_states.clear();
    m_hat_states.clear();
    m_hat_repeat.clear();
    m_action_queue.clear();
}

void KioskInputRouter::OpenControllerByDeviceIndex(int device_index) {
    if (!SDL_IsGameController(device_index)) {
        return;
    }
    SDL_JoystickID target_id = SDL_JoystickGetDeviceInstanceID(device_index);
    for (size_t i = 0; i < m_controllers.size(); ++i) {
        SDL_Joystick* joy = SDL_GameControllerGetJoystick(m_controllers[i]);
        if (joy && SDL_JoystickInstanceID(joy) == target_id) {
            return; // Already open
        }
    }
    SDL_GameController* ctrl = SDL_GameControllerOpen(device_index);
    if (ctrl != nullptr) {
        m_controllers.push_back(ctrl);
        const char* name = SDL_GameControllerName(ctrl);
        LOG_MSG("KIOSK InputRouter: Opened game controller '%s'", name ? name : "Unknown");
    }
}

void KioskInputRouter::CloseControllerByInstanceId(int32_t instance_id) {
    // Clear only the disconnecting controller's held stick and D-pad; keep other controllers intact
    m_axis_states.erase(instance_id);
    m_dpad_states.erase(instance_id);

    for (std::vector<SDL_GameController*>::iterator it = m_controllers.begin();
         it != m_controllers.end(); ++it) {
        SDL_Joystick* joy = SDL_GameControllerGetJoystick(*it);
        if (joy && SDL_JoystickInstanceID(joy) == static_cast<SDL_JoystickID>(instance_id)) {
            SDL_GameControllerClose(*it);
            m_controllers.erase(it);
            LOG_MSG("KIOSK InputRouter: Closed disconnected game controller (id=%d)", instance_id);
            return;
        }
    }
}

void KioskInputRouter::OpenJoystickByDeviceIndex(int device_index) {
    if (SDL_IsGameController(device_index)) {
        return;
    }
    SDL_JoystickID target_id = SDL_JoystickGetDeviceInstanceID(device_index);
    for (size_t i = 0; i < m_joysticks.size(); ++i) {
        if (m_joysticks[i] && SDL_JoystickInstanceID(m_joysticks[i]) == target_id) {
            return; // Already open
        }
    }
    SDL_Joystick* joy = SDL_JoystickOpen(device_index);
    if (joy != nullptr) {
        m_joysticks.push_back(joy);
        const char* name = SDL_JoystickName(joy);
        LOG_MSG("KIOSK InputRouter: Opened unmanaged joystick '%s'", name ? name : "Unknown");
    }
}

void KioskInputRouter::CloseJoystickByInstanceId(int32_t instance_id) {
    // Clear all tracked hat and stick states for this disconnecting joystick instance
    for (std::map<std::pair<int32_t, uint8_t>, uint8_t>::iterator it = m_hat_states.begin();
         it != m_hat_states.end(); ) {
        if (it->first.first == instance_id) {
            it = m_hat_states.erase(it);
        } else {
            ++it;
        }
    }
    for (std::map<std::pair<int32_t, uint8_t>, ControllerAxisState>::iterator it = m_hat_repeat.begin();
         it != m_hat_repeat.end(); ) {
        if (it->first.first == instance_id) {
            it = m_hat_repeat.erase(it);
        } else {
            ++it;
        }
    }
    m_axis_states.erase(instance_id);

    for (std::vector<SDL_Joystick*>::iterator it = m_joysticks.begin();
         it != m_joysticks.end(); ++it) {
        if (*it && SDL_JoystickInstanceID(*it) == static_cast<SDL_JoystickID>(instance_id)) {
            SDL_JoystickClose(*it);
            m_joysticks.erase(it);
            LOG_MSG("KIOSK InputRouter: Closed disconnected joystick (id=%d)", instance_id);
            return;
        }
    }
}

void KioskInputRouter::PushAction(KioskInputAction action) {
    if (action == KioskInputAction::NONE) return;
    if (m_action_queue.size() >= 64) {
        m_action_queue.pop_front();
    }
    m_action_queue.push_back(action);
}

void KioskInputRouter::UpdateHeldDirection(
    ControllerAxisState& st,
    int new_x,
    int new_y,
    uint32_t now_ms,
    bool suppress_actions
) {
    if (suppress_actions && (new_x != 0 || new_y != 0)) {
        // Held through a suppressed press: UpdateRepeat re-arms the repeat once actions resume,
        // even if it never saw the suppression itself (a one-frame active item)
        m_repeat_suppressed = true;
    }
    if (new_x != st.dir_x) {
        st.dir_x = new_x;
        if (new_x != 0) {
            if (!suppress_actions) {
                PushAction(new_x < 0 ? KioskInputAction::NAV_LEFT : KioskInputAction::NAV_RIGHT);
            }
            st.next_repeat_x_ms = now_ms + REPEAT_INITIAL_DELAY_MS;
        }
    }
    if (new_y != st.dir_y) {
        st.dir_y = new_y;
        if (new_y != 0) {
            if (!suppress_actions) {
                PushAction(new_y < 0 ? KioskInputAction::NAV_UP : KioskInputAction::NAV_DOWN);
            }
            st.next_repeat_y_ms = now_ms + REPEAT_INITIAL_DELAY_MS;
        }
    }
}

namespace {

// Stick direction with hysteresis: past the deadzone it is held, inside the release zone it is
// released, in between it keeps its previous direction
int StickDirection(int current, int16_t value, int16_t deadzone, int16_t release_zone) {
    if (value <= -deadzone) return -1;
    if (value >= deadzone) return 1;
    if (std::abs(static_cast<int>(value)) < release_zone) return 0;
    return current;
}

} // anonymous namespace

void KioskInputRouter::HandleAnalogAxis(
    int32_t instance_id,
    int axis_index,
    int16_t value,
    uint32_t now_ms,
    bool suppress_actions
) {
    ControllerAxisState& st = m_axis_states[instance_id];

    if (axis_index == SDL_CONTROLLER_AXIS_LEFTX) {
        UpdateHeldDirection(st, StickDirection(st.dir_x, value, AXIS_DEADZONE, AXIS_RELEASE_ZONE),
                            st.dir_y, now_ms, suppress_actions);
    } else if (axis_index == SDL_CONTROLLER_AXIS_LEFTY) {
        UpdateHeldDirection(st, st.dir_x, StickDirection(st.dir_y, value, AXIS_DEADZONE, AXIS_RELEASE_ZONE),
                            now_ms, suppress_actions);
    }

    if (st.dir_x == 0 && st.dir_y == 0) {
        m_axis_states.erase(instance_id); // st is not used after this
    }
}

namespace {

template <typename Map>
void RearmRepeats(Map& states, uint32_t at_ms) {
    for (typename Map::iterator it = states.begin(); it != states.end(); ++it) {
        it->second.next_repeat_x_ms = at_ms;
        it->second.next_repeat_y_ms = at_ms;
    }
}

// Calls fire(st) for each held state in states
template <typename Map, typename Fire>
void ForEachHeld(Map& states, Fire fire) {
    for (typename Map::iterator it = states.begin(); it != states.end(); ++it) {
        fire(it->second);
    }
}

} // anonymous namespace

void KioskInputRouter::UpdateRepeat(uint32_t now_ms, bool suppress_actions) {
    if (suppress_actions) {
        m_repeat_suppressed = true;
        return;
    }
    if (m_repeat_suppressed) {
        // A direction held through a modal or a text field must not fire the moment it closes
        m_repeat_suppressed = false;
        const uint32_t at_ms = now_ms + REPEAT_INITIAL_DELAY_MS;
        RearmRepeats(m_axis_states, at_ms);
        RearmRepeats(m_dpad_states, at_ms);
        RearmRepeats(m_hat_repeat, at_ms);
        return;
    }
    const auto fire = [this, now_ms](ControllerAxisState& st) {
        if (st.dir_x != 0 && SDL_TICKS_PASSED(now_ms, st.next_repeat_x_ms)) {
            PushAction(st.dir_x < 0 ? KioskInputAction::NAV_LEFT : KioskInputAction::NAV_RIGHT);
            st.next_repeat_x_ms = now_ms + REPEAT_INTERVAL_MS;
        }
        if (st.dir_y != 0 && SDL_TICKS_PASSED(now_ms, st.next_repeat_y_ms)) {
            PushAction(st.dir_y < 0 ? KioskInputAction::NAV_UP : KioskInputAction::NAV_DOWN);
            st.next_repeat_y_ms = now_ms + REPEAT_INTERVAL_MS;
        }
    };
    ForEachHeld(m_axis_states, fire);
    ForEachHeld(m_dpad_states, fire);
    ForEachHeld(m_hat_repeat, fire);
}

bool KioskInputRouter::ProcessSDLEvent(
    const SDL_Event& event,
    bool want_text_input,
    uint32_t now_ms,
    bool suppress_actions,
    bool suppress_confirm,
    bool suppress_back
) {
    if (now_ms == 0) {
        now_ms = SDL_GetTicks();
    }

    switch (event.type) {
        case SDL_CONTROLLERDEVICEADDED:
            OpenControllerByDeviceIndex(event.cdevice.which);
            return true;

        case SDL_CONTROLLERDEVICEREMOVED:
            CloseControllerByInstanceId(event.cdevice.which);
            return true;

        case SDL_JOYDEVICEADDED:
            OpenJoystickByDeviceIndex(event.jdevice.which);
            return true;

        case SDL_JOYDEVICEREMOVED:
            CloseJoystickByInstanceId(event.jdevice.which);
            return true;

        case SDL_CONTROLLERAXISMOTION:
            // Always update physical stick deflection/release state even when actions are suppressed
            HandleAnalogAxis(event.caxis.which, event.caxis.axis, event.caxis.value, now_ms, suppress_actions);
            return false;

        case SDL_JOYAXISMOTION:
            // A joystick with no game controller mapping: its first two axes act as the left stick
            if (SDL_GameControllerFromInstanceID(event.jaxis.which) != nullptr) {
                return false;
            }
            if (event.jaxis.axis == 0) {
                HandleAnalogAxis(event.jaxis.which, SDL_CONTROLLER_AXIS_LEFTX, event.jaxis.value, now_ms, suppress_actions);
            } else if (event.jaxis.axis == 1) {
                HandleAnalogAxis(event.jaxis.which, SDL_CONTROLLER_AXIS_LEFTY, event.jaxis.value, now_ms, suppress_actions);
            }
            return false;

        case SDL_JOYHATMOTION: {
            // Skip raw hat events if this instance is already managed by an open SDL_GameController
            if (SDL_GameControllerFromInstanceID(event.jhat.which) != nullptr) {
                return false;
            }
            const std::pair<int32_t, uint8_t> key(static_cast<int32_t>(event.jhat.which), event.jhat.hat);
            const uint8_t prev = m_hat_states[key];
            const uint8_t val = event.jhat.value;
            const uint8_t newly_pressed = static_cast<uint8_t>(val & (~prev));
            const int new_x = (val & SDL_HAT_LEFT) ? -1 : ((val & SDL_HAT_RIGHT) ? 1 : 0);
            const int new_y = (val & SDL_HAT_UP) ? -1 : ((val & SDL_HAT_DOWN) ? 1 : 0);
            UpdateHeldDirection(m_hat_repeat[key], new_x, new_y, now_ms, suppress_actions);
            if (val == SDL_HAT_CENTERED) {
                m_hat_states.erase(key);
                m_hat_repeat.erase(key);
            } else {
                m_hat_states[key] = val;
            }
            return !suppress_actions && newly_pressed != 0;
        }

        case SDL_KEYDOWN: {
            const SDL_Keycode sym = event.key.keysym.sym;
            const uint16_t mod = event.key.keysym.mod;

            // Escape maps to ACTION_BACK even while other actions are suppressed (a modal is open),
            // unless the caller leaves it to ImGui (suppress_back: a text field or a combo list)
            if (sym == SDLK_ESCAPE) {
                if (suppress_back) {
                    return false;
                }
                PushAction(KioskInputAction::ACTION_BACK);
                return true;
            }
            if (suppress_actions) {
                return false;
            }

            if (want_text_input) {
                return false;
            }

            switch (sym) {
                case SDLK_LEFT:
                case SDLK_a:
                    PushAction(KioskInputAction::NAV_LEFT);
                    return true;
                case SDLK_RIGHT:
                case SDLK_d:
                    PushAction(KioskInputAction::NAV_RIGHT);
                    return true;
                case SDLK_UP:
                case SDLK_w:
                    PushAction(KioskInputAction::NAV_UP);
                    return true;
                case SDLK_DOWN:
                case SDLK_s:
                    PushAction(KioskInputAction::NAV_DOWN);
                    return true;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                case SDLK_SPACE:
                    if (suppress_confirm) {
                        return false;
                    }
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_CONFIRM);
                    }
                    return true;
                case SDLK_BACKSPACE:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_BACK);
                    }
                    return true;
                case SDLK_c:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_CADDY_QUEUE);
                    }
                    return true;
                case SDLK_v:
                case SDLK_F2:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_VIEW_TOGGLE);
                    }
                    return true;
                case SDLK_f:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_FAVORITE);
                    }
                    return true;
                case SDLK_m:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::ACTION_CONTEXT_MENU);
                    }
                    return true;
                case SDLK_q:
                case SDLK_PAGEUP:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::NAV_TAB_PREV);
                    }
                    return true;
                case SDLK_e:
                case SDLK_PAGEDOWN:
                    if (event.key.repeat == 0) {
                        PushAction(KioskInputAction::NAV_TAB_NEXT);
                    }
                    return true;
                case SDLK_TAB:
                    if (event.key.repeat == 0) {
                        if ((mod & KMOD_SHIFT) != 0) {
                            PushAction(KioskInputAction::NAV_TAB_PREV);
                        } else {
                            PushAction(KioskInputAction::NAV_TAB_NEXT);
                        }
                    }
                    return true;
                default:
                    return false;
            }
        }

        case SDL_CONTROLLERBUTTONDOWN: {
            // D-pad: held state is tracked even while actions are suppressed, for repeat
            const uint8_t button = event.cbutton.button;
            if (button == SDL_CONTROLLER_BUTTON_DPAD_LEFT || button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ||
                button == SDL_CONTROLLER_BUTTON_DPAD_UP || button == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                ControllerAxisState& st = m_dpad_states[event.cbutton.which];
                int new_x = st.dir_x;
                int new_y = st.dir_y;
                if (button == SDL_CONTROLLER_BUTTON_DPAD_LEFT) new_x = -1;
                else if (button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) new_x = 1;
                else if (button == SDL_CONTROLLER_BUTTON_DPAD_UP) new_y = -1;
                else new_y = 1;
                // A press of the direction already held (another D-pad half released late) still moves once
                if (new_x == st.dir_x && new_y == st.dir_y) {
                    if (button == SDL_CONTROLLER_BUTTON_DPAD_LEFT || button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) st.dir_x = 0;
                    else st.dir_y = 0;
                }
                UpdateHeldDirection(st, new_x, new_y, now_ms, suppress_actions);
                return !suppress_actions;
            }
            // B passes suppress_actions so it can close a kiosk modal (see SDLK_ESCAPE)
            if (button == SDL_CONTROLLER_BUTTON_B) {
                if (suppress_back) {
                    return false;
                }
                PushAction(KioskInputAction::ACTION_BACK);
                return true;
            }
            if (suppress_actions) {
                return false;
            }
            switch (button) {
                case SDL_CONTROLLER_BUTTON_A:
                    if (suppress_confirm) {
                        return false;
                    }
                    PushAction(KioskInputAction::ACTION_CONFIRM);
                    return true;
                case SDL_CONTROLLER_BUTTON_X:
                    PushAction(KioskInputAction::ACTION_CADDY_QUEUE);
                    return true;
                case SDL_CONTROLLER_BUTTON_Y:
                    PushAction(KioskInputAction::ACTION_VIEW_TOGGLE);
                    return true;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
                    PushAction(KioskInputAction::NAV_TAB_PREV);
                    return true;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
                    PushAction(KioskInputAction::NAV_TAB_NEXT);
                    return true;
                case SDL_CONTROLLER_BUTTON_BACK:
                    PushAction(KioskInputAction::ACTION_FAVORITE);
                    return true;
                case SDL_CONTROLLER_BUTTON_START:
                    PushAction(KioskInputAction::ACTION_CONTEXT_MENU);
                    return true;
                default:
                    return false;
            }
        }

        case SDL_CONTROLLERBUTTONUP: {
            const uint8_t button = event.cbutton.button;
            std::map<int32_t, ControllerAxisState>::iterator it = m_dpad_states.find(event.cbutton.which);
            if (it == m_dpad_states.end()) {
                return false;
            }
            ControllerAxisState& st = it->second;
            if ((button == SDL_CONTROLLER_BUTTON_DPAD_LEFT && st.dir_x < 0) ||
                (button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT && st.dir_x > 0)) {
                st.dir_x = 0;
            } else if ((button == SDL_CONTROLLER_BUTTON_DPAD_UP && st.dir_y < 0) ||
                       (button == SDL_CONTROLLER_BUTTON_DPAD_DOWN && st.dir_y > 0)) {
                st.dir_y = 0;
            }
            if (st.dir_x == 0 && st.dir_y == 0) {
                m_dpad_states.erase(it);
            }
            return false;
        }

        case SDL_JOYBUTTONDOWN: {
            // Only translate raw joystick buttons when no SDL_GameController is managing this instance
            if (SDL_GameControllerFromInstanceID(event.jbutton.which) != nullptr) {
                return false;
            }
            // Allow button 1 (ACTION_BACK) even when suppress_actions is true so unmanaged joysticks
            // (which ImGui's SDL_GameController backend does not read) can dismiss open modals.
            // Button 1 (ACTION_BACK) ignores suppress_back: ImGui cannot read an unmapped joystick,
            // so KioskUI closes a combo list or menu for it (ProcessPendingInputActions)
            if (suppress_actions && event.jbutton.button != 1) {
                return false;
            }
            switch (event.jbutton.button) {
                case 0:
                    // Raw unmanaged joysticks are not handled by ImGui's SDL_GameController backend,
                    // so do not apply suppress_confirm here.
                    PushAction(KioskInputAction::ACTION_CONFIRM);
                    return true;
                case 1: PushAction(KioskInputAction::ACTION_BACK); return true;
                case 2: PushAction(KioskInputAction::ACTION_CADDY_QUEUE); return true;
                case 3: PushAction(KioskInputAction::ACTION_VIEW_TOGGLE); return true;
                default: return false;
            }
        }

        default:
            return false;
    }
}

bool KioskInputRouter::PollAction(KioskInputAction& out_action) {
    if (m_action_queue.empty()) {
        out_action = KioskInputAction::NONE;
        return false;
    }
    out_action = m_action_queue.front();
    m_action_queue.pop_front();
    return true;
}

void KioskInputRouter::ClearPendingActions() {
    m_action_queue.clear();
}

const char* KioskInputRouter::ActionToString(KioskInputAction action) {
    switch (action) {
        case KioskInputAction::NAV_LEFT:            return "NAV_LEFT";
        case KioskInputAction::NAV_RIGHT:           return "NAV_RIGHT";
        case KioskInputAction::NAV_UP:              return "NAV_UP";
        case KioskInputAction::NAV_DOWN:            return "NAV_DOWN";
        case KioskInputAction::NAV_TAB_PREV:        return "NAV_TAB_PREV";
        case KioskInputAction::NAV_TAB_NEXT:        return "NAV_TAB_NEXT";
        case KioskInputAction::ACTION_CONFIRM:      return "ACTION_CONFIRM";
        case KioskInputAction::ACTION_BACK:         return "ACTION_BACK";
        case KioskInputAction::ACTION_CADDY_QUEUE:  return "ACTION_CADDY_QUEUE";
        case KioskInputAction::ACTION_VIEW_TOGGLE:  return "ACTION_VIEW_TOGGLE";
        case KioskInputAction::ACTION_FAVORITE:     return "ACTION_FAVORITE";
        case KioskInputAction::ACTION_CONTEXT_MENU: return "ACTION_CONTEXT_MENU";
        default:                                    return "NONE";
    }
}

#endif // defined(C_KIOSK)
