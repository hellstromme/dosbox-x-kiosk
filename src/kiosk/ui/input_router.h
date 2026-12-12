#ifndef DOSBOX_KIOSK_INPUT_ROUTER_H
#define DOSBOX_KIOSK_INPUT_ROUTER_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <utility>
#include <vector>

typedef union SDL_Event SDL_Event;
struct _SDL_GameController;
typedef struct _SDL_GameController SDL_GameController;
struct _SDL_Joystick;
typedef struct _SDL_Joystick SDL_Joystick;

enum class KioskInputAction {
    NONE = 0,
    NAV_LEFT,
    NAV_RIGHT,
    NAV_UP,
    NAV_DOWN,
    NAV_TAB_PREV,
    NAV_TAB_NEXT,
    ACTION_CONFIRM,
    ACTION_BACK,
    ACTION_CADDY_QUEUE,
    ACTION_VIEW_TOGGLE,
    ACTION_FAVORITE,
    ACTION_CONTEXT_MENU
};

class KioskInputRouter {
public:
    static KioskInputRouter& GetInstance();

    // Opens/closes SDL2 game controllers for pre-boot navigation
    void InitializeControllers();
    void ShutdownControllers();
    size_t GetConnectedControllerCount() const { return m_controllers.size(); }

    // Translates an SDL_Event into zero or more KioskInputActions.
    // Physical state (hotplug, analog stick releases, hat state) is always tracked even when
    // suppress_actions is true; suppress_confirm blocks ACTION_CONFIRM when an ImGui widget has focus.
    // Back (Esc, controller B, unmapped joystick button 1) passes suppress_actions, so it can
    // close a kiosk modal; suppress_back blocks Esc and B too (a text field or a combo list is
    // open, and they belong to ImGui). Joystick button 1 ignores suppress_back: ImGui cannot read
    // an unmapped joystick, so KioskUI closes the combo list for it.
    bool ProcessSDLEvent(
        const SDL_Event& event,
        bool want_text_input = false,
        uint32_t now_ms = 0,
        bool suppress_actions = false,
        bool suppress_confirm = false,
        bool suppress_back = false
    );

    // Generates repeat navigation actions for held sticks, D-pads and hats. A direction held
    // while actions were suppressed first repeats REPEAT_INITIAL_DELAY_MS after they resume.
    void UpdateRepeat(uint32_t now_ms, bool suppress_actions = false);

    // Queue inspection
    bool PollAction(KioskInputAction& out_action);
    size_t GetPendingActionCount() const { return m_action_queue.size(); }
    void ClearPendingActions();

    static const char* ActionToString(KioskInputAction action);

private:
    KioskInputRouter() = default;
    ~KioskInputRouter();
    KioskInputRouter(const KioskInputRouter&) = delete;
    KioskInputRouter& operator=(const KioskInputRouter&) = delete;

    // Per-source held direction with repeat timers (sticks, D-pads, hats)
    struct ControllerAxisState {
        int dir_x = 0; // -1, 0, +1
        int dir_y = 0; // -1, 0, +1
        uint32_t next_repeat_x_ms = 0;
        uint32_t next_repeat_y_ms = 0;
    };

    void PushAction(KioskInputAction action);
    void HandleAnalogAxis(int32_t instance_id, int axis_index, int16_t value, uint32_t now_ms, bool suppress_actions);
    // Moves st to (new_x, new_y); a newly held direction queues one action now (unless
    // suppressed) and arms its repeat
    void UpdateHeldDirection(ControllerAxisState& st, int new_x, int new_y, uint32_t now_ms, bool suppress_actions);
    void OpenControllerByDeviceIndex(int device_index);
    void CloseControllerByInstanceId(int32_t instance_id);
    void OpenJoystickByDeviceIndex(int device_index);
    void CloseJoystickByInstanceId(int32_t instance_id);

    std::deque<KioskInputAction> m_action_queue;
    std::vector<SDL_GameController*> m_controllers;
    std::vector<SDL_Joystick*> m_joysticks;

    // Per-controller (or unmapped joystick) analog stick debounce/repeat state (keyed by SDL_JoystickID)
    std::map<int32_t, ControllerAxisState> m_axis_states;
    // Per-controller held D-pad directions (keyed by SDL_JoystickID)
    std::map<int32_t, ControllerAxisState> m_dpad_states;
    // Per-(joystick instance ID, hat index) raw hat state and its held-direction repeat
    std::map<std::pair<int32_t, uint8_t>, uint8_t> m_hat_states;
    std::map<std::pair<int32_t, uint8_t>, ControllerAxisState> m_hat_repeat;
    bool m_repeat_suppressed = false; // UpdateRepeat's last suppress_actions

    static constexpr int16_t AXIS_DEADZONE = 16000;
    static constexpr int16_t AXIS_RELEASE_ZONE = 8000;
    static constexpr uint32_t REPEAT_INITIAL_DELAY_MS = 350;
    static constexpr uint32_t REPEAT_INTERVAL_MS = 120;
};

#endif // DOSBOX_KIOSK_INPUT_ROUTER_H
