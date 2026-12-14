#include "config.h"

#if defined(C_KIOSK)

#include "ui_label.h"
#include "imgui.h"
#include "imgui_internal.h" // ImHashData: hashes bytes with no "###" handling

std::string KioskDisplayText(const std::string& text) {
    static const char kZeroWidthSpace[] = "\xE2\x80\x8B"; // U+200B
    std::string out;
    out.reserve(text.size() + 8);
    for (size_t i = 0; i < text.size(); ++i) {
        out += text[i];
        if (text[i] == '#' && (i + 1 == text.size() || text[i + 1] == '#')) out += kZeroWidthSpace;
    }
    return out;
}

void KioskPushKeyId(const std::string& key) {
    ImGui::PushID(static_cast<int>(ImHashData(key.data(), key.size(), 0)));
}

std::string KioskLabel(const std::string& text, const char* id_scope, size_t index) {
    return KioskDisplayText(text) + "###" + (id_scope ? id_scope : "") + "_" + std::to_string(index);
}

#endif // C_KIOSK
