#ifndef DOSBOX_KIOSK_ONSCREEN_KEYBOARD_H
#define DOSBOX_KIOSK_ONSCREEN_KEYBOARD_H

#include <cstddef>
#include <string>

#include "imgui.h"

// Text entry for controller-only users. KioskInputText / KioskInputTextWithHint draw an ordinary
// ImGui text field; when gamepad navigation activates it (A on the focused field), the field does
// not start editing and this keyboard opens instead. It edits a copy of the text: Done writes it
// back (the wrapper then returns true, as a typed edit would), Cancel and Esc / gamepad B (KioskUI
// routes ACTION_BACK here while it is open) leave the field unchanged. Keyboard and mouse users
// type into the field as before.
//
// The keyboard is drawn by the wrapper of the field that opened it, right after the field, so it
// nests inside whatever popup holds the field (opening it at the top level would close that
// popup). A keyboard whose field stops being drawn (its dialog closed) is cancelled by EndFrame().
class KioskOnScreenKeyboard {
public:
    static KioskOnScreenKeyboard& GetInstance();

    // Opens for the field with ImGui id field_id, editing a copy of text; at most max_bytes bytes
    // (the field's buffer size less its terminator)
    void Open(ImGuiID field_id, const std::string& title, const std::string& text, size_t max_bytes);
    bool IsOpen() const { return m_open; }
    bool IsOpenFor(ImGuiID field_id) const { return m_open && m_field_id == field_id; }
    // Closes without writing anything back
    void Cancel();

    // Editing, as the keys do it
    // Appends utf8 if the result still fits in max_bytes; false (and no change) if it does not
    bool Type(const std::string& utf8);
    // Removes the last character (a whole UTF-8 sequence)
    void Backspace();
    void Clear() { m_text.clear(); }
    void ToggleShift() { m_shift = !m_shift; }
    bool IsShifted() const { return m_shift; }
    const std::string& GetText() const { return m_text; }
    size_t GetMaxBytes() const { return m_max_bytes; }

    // Done: copies the text into buf (NUL-terminated, at most buf_size - 1 bytes, cut at a
    // character boundary) and closes. False if nothing is open or buf is empty.
    bool Commit(char* buf, size_t buf_size);

    // Draws the keyboard if it belongs to field_id; call in the field's popup scope, once per
    // frame. True when Done wrote the text into buf this frame.
    bool Render(ImGuiID field_id, char* buf, size_t buf_size);
    // Once per shell frame after the UI is drawn: a keyboard whose field was not drawn this frame
    // is cancelled and its popup closed. A frame without EndFrame (the shell was not drawn: a game
    // ran, the countdown showed) has the same effect when the field is next drawn.
    void EndFrame();
    // Forgets everything (KioskUI::Shutdown: the ImGui context and its popups are going)
    void Reset();

    // The visible part of an ImGui label ("Name##id" -> "Name"; "##id" -> "")
    static std::string VisibleLabel(const char* label);

private:
    KioskOnScreenKeyboard() = default;

    // Cancels and closes the keyboard's popup wherever it sits in the popup stack
    void Drop();

    bool m_open = false;
    bool m_shift = false;
    bool m_needs_open = false;     // Open() was called: open the popup on the next draw (only then)
    int m_last_drawn_frame = -1;   // ImGui frame count of the last draw by the field (or Open)
    bool m_focus_first_key = false;
    ImGuiID m_field_id = 0;
    ImGuiID m_popup_id = 0; // The popup's ImGui id where the field drew it, to close it if orphaned
    std::string m_title;
    std::string m_text;
    size_t m_max_bytes = 0;
};

// Drop-in replacements for ImGui::InputText / InputTextWithHint in the kiosk shell: every text
// field gets the on-screen keyboard on gamepad activation
bool KioskInputText(const char* label, char* buf, size_t buf_size, ImGuiInputTextFlags flags = 0);
bool KioskInputTextWithHint(const char* label, const char* hint, char* buf, size_t buf_size,
                            ImGuiInputTextFlags flags = 0);

#endif // DOSBOX_KIOSK_ONSCREEN_KEYBOARD_H
