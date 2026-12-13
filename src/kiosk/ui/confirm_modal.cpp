#include "config.h"

#if defined(C_KIOSK)

#include "confirm_modal.h"
#include "imgui.h"

#include <algorithm>
#include <utility>

namespace {
const char* const kConfirmPopupId = "###KioskConfirmModal";
} // anonymous namespace

KioskConfirmModal& KioskConfirmModal::GetInstance() {
    static KioskConfirmModal instance;
    return instance;
}

void KioskConfirmModal::Open(const std::string& title, const std::string& body, const std::string& confirm_label,
                             std::function<void()> on_confirm) {
    m_title = title;
    m_body = body;
    m_confirm_label = confirm_label;
    m_on_confirm = std::move(on_confirm);
    m_open = true;
}

void KioskConfirmModal::Cancel() {
    m_open = false;
    m_on_confirm = nullptr;
}

bool KioskConfirmModal::Confirm() {
    if (!m_open) return false;
    // Close first: the action may open another dialog or leave the shell
    std::function<void()> action = std::move(m_on_confirm);
    m_on_confirm = nullptr;
    m_open = false;
    if (action) action();
    return true;
}

void KioskConfirmModal::Render() {
    // The visible title changes per use; the ### id keeps one popup identity
    const std::string popup_id = m_title + kConfirmPopupId;
    if (m_open && !ImGui::IsPopupOpen(popup_id.c_str())) {
        ImGui::OpenPopup(popup_id.c_str());
    }
    if (!m_open && !ImGui::IsPopupOpen(popup_id.c_str())) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(440.0f, (std::max)(280.0f, vp->WorkSize.x - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, 0.0f), ImGuiCond_Always);
    }
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(popup_id.c_str(), &m_open, flags)) {
        ImGui::TextWrapped("%s", m_body.c_str());
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Cancel comes first and has the focus, so a stray Enter / A does not act
        if (ImGui::Button("Cancel", ImVec2(110.0f, 32.0f))) {
            Cancel();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        const float confirm_w = (std::max)(140.0f, ImGui::CalcTextSize(m_confirm_label.c_str()).x + 24.0f);
        if (ImGui::Button(m_confirm_label.c_str(), ImVec2(confirm_w, 32.0f))) {
            ImGui::CloseCurrentPopup();
            Confirm();
        }
        ImGui::EndPopup();
    }
    // Closed by its title-bar X or by Cancel(): ImGui closes the popup itself (m_open is its
    // p_open); drop the action too
    if (!m_open) m_on_confirm = nullptr;
}

KioskExitWording KioskExitWordingFor(KioskHostProfile profile) {
    KioskExitWording w;
    if (profile == KioskHostProfile::APPLIANCE_KMSDRM) {
        w.action = "Restart Kiosk";
        w.body = "Restart the kiosk? It closes and the appliance starts it again, as it does at power-on.";
    } else {
        w.action = "Exit to Desktop";
        w.body = "Close DOSBox-X Kiosk and return to the desktop?";
    }
    return w;
}

#endif // C_KIOSK
