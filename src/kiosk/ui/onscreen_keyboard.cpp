#include "config.h"

#if defined(C_KIOSK)

#include "onscreen_keyboard.h"
#include "kiosk_ui.h"
#include "imgui_internal.h" // ActiveIdSource (was the field activated by the gamepad?), popup stack

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
const char* const kKeyboardPopupId = "###KioskOnScreenKeyboard";
// Owns gamepad X while the keyboard is up: ImGui would otherwise take an X tap as its nav-layer
// toggle and move focus to the title bar's close button, where the next A discards the text
const ImGuiID kKeyboardKeyOwner = ImHashStr("##KioskOnScreenKeyboardKeys");

// Key rows, at most kKeysPerRow each so a 640-pixel screen fits them; letters follow Shift
const int kKeyRowCount = 6;
const int kKeysPerRow = 10;
const char* const kKeyRows[kKeyRowCount] = {
    "1234567890",
    "qwertyuiop",
    "asdfghjkl",
    "zxcvbnm",
    ".,-_/\\:;=",
    "'()&+!?@#~",
};

bool IsUtf8Continuation(unsigned char c) {
    return (c & 0xC0) == 0x80;
}

// The longest prefix of text of at most max_bytes bytes that ends on a character boundary
size_t Utf8PrefixLength(const std::string& text, size_t max_bytes) {
    if (text.size() <= max_bytes) return text.size();
    size_t n = max_bytes;
    while (n > 0 && IsUtf8Continuation(static_cast<unsigned char>(text[n]))) --n;
    return n;
}

bool KioskInputTextImpl(const char* label, const char* hint, char* buf, size_t buf_size,
                        ImGuiInputTextFlags flags) {
    bool changed = hint ? ImGui::InputTextWithHint(label, hint, buf, buf_size, flags)
                        : ImGui::InputText(label, buf, buf_size, flags);
    if (buf_size == 0) return changed;
    const ImGuiID field_id = ImGui::GetItemID();
    ImGuiContext& g = *ImGui::GetCurrentContext();
    KioskOnScreenKeyboard& osk = KioskOnScreenKeyboard::GetInstance();
    if (ImGui::IsItemActivated() && g.ActiveId == field_id && g.ActiveIdSource == ImGuiInputSource_Gamepad &&
        (flags & ImGuiInputTextFlags_ReadOnly) == 0) {
        // Gamepad A on the field: no text editing (nothing could type into it), the keyboard instead
        ImGui::ClearActiveID();
        // ...and withdraw the field's text-input request (the platform would start its IME or a
        // system keyboard): it was the only active item this frame
        g.PlatformImeData.WantVisible = false;
        g.PlatformImeData.WantTextInput = false;
        std::string title = KioskOnScreenKeyboard::VisibleLabel(label);
        if (title.empty() && hint) title = hint;
        if (title.empty()) title = "Enter text";
        osk.Open(field_id, title, std::string(buf), buf_size - 1);
    }
    if (osk.Render(field_id, buf, buf_size)) changed = true;
    return changed;
}
} // anonymous namespace

KioskOnScreenKeyboard& KioskOnScreenKeyboard::GetInstance() {
    static KioskOnScreenKeyboard instance;
    return instance;
}

std::string KioskOnScreenKeyboard::VisibleLabel(const char* label) {
    if (!label) return std::string();
    const char* hashes = std::strstr(label, "##");
    return hashes ? std::string(label, static_cast<size_t>(hashes - label)) : std::string(label);
}

void KioskOnScreenKeyboard::Open(ImGuiID field_id, const std::string& title, const std::string& text,
                                 size_t max_bytes) {
    m_open = true;
    m_shift = false;
    m_needs_open = true;
    m_last_drawn_frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1; // Its field draws it next
    m_focus_first_key = true;
    m_field_id = field_id;
    m_title = title;
    m_max_bytes = max_bytes;
    m_text = text.substr(0, Utf8PrefixLength(text, max_bytes));
}

void KioskOnScreenKeyboard::Cancel() {
    m_open = false;
}

bool KioskOnScreenKeyboard::Type(const std::string& utf8) {
    if (!m_open || utf8.empty() || m_text.size() + utf8.size() > m_max_bytes) return false;
    m_text += utf8;
    return true;
}

void KioskOnScreenKeyboard::Backspace() {
    if (m_text.empty()) return;
    size_t n = m_text.size() - 1;
    while (n > 0 && IsUtf8Continuation(static_cast<unsigned char>(m_text[n]))) --n;
    m_text.erase(n);
}

bool KioskOnScreenKeyboard::Commit(char* buf, size_t buf_size) {
    if (!m_open || !buf || buf_size == 0) return false;
    const size_t n = Utf8PrefixLength(m_text, buf_size - 1);
    std::memcpy(buf, m_text.data(), n);
    buf[n] = '\0';
    m_open = false;
    return true;
}

bool KioskOnScreenKeyboard::Render(ImGuiID field_id, char* buf, size_t buf_size) {
    if (field_id == 0 || m_field_id != field_id) return false;
    const int frame = ImGui::GetFrameCount();
    if (m_last_drawn_frame != frame && m_last_drawn_frame != frame - 1) {
        // Frames went by without the field (the shell was not drawn, or another ImGui context):
        // the keyboard was left behind, so it goes rather than coming back with old text
        Drop();
        return false;
    }
    m_last_drawn_frame = frame;

    // The visible title changes per field; the ### id keeps one popup identity
    const std::string popup_name = m_title + kKeyboardPopupId;
    m_popup_id = ImGui::GetID(popup_name.c_str());
    if (m_needs_open) {
        ImGui::OpenPopup(popup_name.c_str());
        m_needs_open = false;
    } else if (!ImGui::IsPopupOpen(popup_name.c_str())) {
        // Closed by Done or Cancel, or by something else (its dialog closed): nothing to write back
        m_open = false;
        m_field_id = 0;
        return false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        // Within the screen down to 640x480; taller content scrolls
        const float mw = (std::min)(600.0f, (std::max)(300.0f, vp->WorkSize.x - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                            ImVec2(mw, (std::max)(200.0f, vp->WorkSize.y - 24.0f)));
    }
    bool committed = false;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(popup_name.c_str(), &m_open, flags)) {
        const KioskThemePalette& pal = KioskUI::GetInstance().GetThemePalette();

        // The text so far, with a cursor at its end, and how much room is left
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_dark);
        if (ImGui::BeginChild("##OskText", ImVec2(-1.0f, ImGui::GetFrameHeight() + 8.0f), true,
                              ImGuiWindowFlags_NoScrollbar)) {
            const std::string shown = m_text + "_";
            ImGui::TextUnformatted(shown.c_str());
            ImGui::SetScrollHereX(1.0f);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::Text("%u / %u", static_cast<unsigned int>(m_text.size()), static_cast<unsigned int>(m_max_bytes));
        ImGui::SameLine();
        ImGui::TextUnformatted("   X: Backspace   Y: Space   Start: Done   B: Cancel");
        ImGui::PopStyleColor();
        ImGui::Spacing();

        // Keys share the row: kKeysPerRow of them fill the width
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float key_w = (std::min)(48.0f, (std::max)(20.0f, (ImGui::GetContentRegionAvail().x -
                                                                   spacing * (kKeysPerRow - 1)) / kKeysPerRow));
        const ImVec2 key_size(key_w, 32.0f);
        for (int row = 0; row < kKeyRowCount; ++row) {
            const char* keys = kKeyRows[row];
            const size_t count = std::strlen(keys);
            for (size_t k = 0; k < count; ++k) {
                char ch = keys[k];
                if (m_shift && ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
                const char label[2] = {ch, '\0'};
                if (k > 0) ImGui::SameLine();
                ImGui::PushID(row * 64 + static_cast<int>(k));
                if (ImGui::Button(label, key_size)) Type(std::string(1, ch));
                ImGui::PopID();
                if (row == 1 && k == 0 && m_focus_first_key) {
                    ImGui::SetItemDefaultFocus(); // Start on Q
                    m_focus_first_key = false;
                }
            }
        }
        ImGui::Spacing();

        // Shift, Space, Backspace, Clear, then Cancel and Done: one row each, sized to fit
        const float row_w = ImGui::GetContentRegionAvail().x - spacing * 3.0f;
        ImGui::PushStyleColor(ImGuiCol_Button, m_shift ? pal.accent : pal.accent_dim);
        if (ImGui::Button("Shift", ImVec2(row_w * 0.2f, 32.0f))) ToggleShift();
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Space", ImVec2(row_w * 0.35f, 32.0f))) Type(" ");
        ImGui::SameLine();
        if (ImGui::Button("Backspace", ImVec2(row_w * 0.25f, 32.0f))) Backspace();
        ImGui::SameLine();
        if (ImGui::Button("Clear", ImVec2(row_w * 0.2f, 32.0f))) Clear();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        bool cancel = ImGui::Button("Cancel", ImVec2(110.0f, 32.0f));
        ImGui::SameLine();
        bool done = ImGui::Button("Done", ImVec2(110.0f, 32.0f));

        // Controller shortcuts while the keyboard is up (only ACTION_BACK reaches the kiosk router).
        // Owning X each frame makes ImGui's windowing code ignore its presses from the next frame.
        ImGui::SetKeyOwner(ImGuiKey_GamepadFaceLeft, kKeyboardKeyOwner);
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, ImGuiInputFlags_None, kKeyboardKeyOwner)) Backspace();
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) Type(" ");
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) done = true;

        if (done) {
            committed = Commit(buf, buf_size);
            ImGui::CloseCurrentPopup();
        } else if (cancel) {
            Cancel();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    return committed;
}

void KioskOnScreenKeyboard::Drop() {
    m_open = false;
    m_needs_open = false;
    m_field_id = 0;
    m_last_drawn_frame = -1;
    if (m_popup_id == 0 || !ImGui::GetCurrentContext()) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    for (int i = 0; i < g.OpenPopupStack.Size; ++i) {
        if (g.OpenPopupStack[i].PopupId == m_popup_id) {
            ImGui::ClosePopupToLevel(i, true);
            break;
        }
    }
    m_popup_id = 0;
}

void KioskOnScreenKeyboard::EndFrame() {
    // The field went away (its dialog closed, the tab changed): drop the keyboard and its popup
    if (m_field_id != 0 && m_last_drawn_frame != ImGui::GetFrameCount()) Drop();
}

void KioskOnScreenKeyboard::Reset() {
    m_open = false;
    m_needs_open = false;
    m_field_id = 0;
    m_popup_id = 0;
    m_last_drawn_frame = -1;
    m_text.clear();
}

bool KioskInputText(const char* label, char* buf, size_t buf_size, ImGuiInputTextFlags flags) {
    return KioskInputTextImpl(label, nullptr, buf, buf_size, flags);
}

bool KioskInputTextWithHint(const char* label, const char* hint, char* buf, size_t buf_size,
                            ImGuiInputTextFlags flags) {
    return KioskInputTextImpl(label, hint, buf, buf_size, flags);
}

#endif // C_KIOSK
