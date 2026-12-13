#ifndef DOSBOX_KIOSK_CONFIRM_MODAL_H
#define DOSBOX_KIOSK_CONFIRM_MODAL_H

#include <functional>
#include <string>

#include "../kiosk_host.h"

// One reusable "are you sure?" dialog for the hub shell. Open() asks; the action runs only when
// the confirm button is pressed. Esc / gamepad B, or Cancel, close it without acting (KioskUI
// routes ACTION_BACK here while it is open).
class KioskConfirmModal {
public:
    static KioskConfirmModal& GetInstance();

    void Open(const std::string& title, const std::string& body, const std::string& confirm_label,
              std::function<void()> on_confirm);
    bool IsOpen() const { return m_open; }
    // Closes without acting
    void Cancel();
    // Closes and runs the action; false if nothing was open
    bool Confirm();

    const std::string& GetTitle() const { return m_title; }
    const std::string& GetBody() const { return m_body; }
    const std::string& GetConfirmLabel() const { return m_confirm_label; }

    // Draws the dialog while it is open; call once per shell frame
    void Render();

private:
    KioskConfirmModal() = default;

    bool m_open = false;
    std::string m_title;
    std::string m_body;
    std::string m_confirm_label;
    std::function<void()> m_on_confirm;
};

// What leaving the kiosk does depends on where it runs: the appliance's service restarts it,
// the desktop build closes. These name the action for each host.
struct KioskExitWording {
    const char* action;  // Button and dialog title: "Restart Kiosk" / "Exit to Desktop"
    const char* body;    // What happens
};
KioskExitWording KioskExitWordingFor(KioskHostProfile profile);

#endif // DOSBOX_KIOSK_CONFIRM_MODAL_H
