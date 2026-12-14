#ifndef DOSBOX_KIOSK_RUNTIME_OVERLAY_H
#define DOSBOX_KIOSK_RUNTIME_OVERLAY_H

#include "../kiosk_types.h"
#include "view_disk_caddy.h"
#include <string>
#include <vector>

typedef union SDL_Event SDL_Event;

struct RuntimeDriveSlotStatus {
    std::string drive_letter;          // "A", "B", "D", "E"
    int drive_index = 0;               // 0=A, 1=B, 3=D, 4=E
    bool is_optical = false;           // false=Floppy, true=ATAPI CD-ROM
    bool is_mounted = false;
    bool is_write_protected = false;
    bool is_dispatch_reserved = false; // True for B: during REAL_HDD_BOOT item launch
    std::string active_file_path;
    std::string active_label;
    std::string media_type_badge;
    int current_slot_index = 0;
    int total_slots = 0;
};

struct RuntimeCaddyEntry {
    CaddyBindingRecord binding;
    MediaPoolRecord media;
    bool is_from_global_pool = false;
    // media.file_path as DOSBox-X reports it once mounted (KioskHost::GetEmulatorPath: the 8.3
    // form of a non-ASCII Windows path), worked out once so render frames compare strings only
    std::string emulator_path;
};

class RuntimeOverlay {
public:
    static RuntimeOverlay& GetInstance();

    // Called once when entering STATE_RUNTIME_OVERLAY to snapshot DB caddy,
    // global media pool, and active drive states (Zero per-frame SQLite queries). Pool rows are
    // used as stored (they were inspected when added); only images with no pool row behind them
    // (a binding to a file outside the pool, a disk DriveManager has mounted) are inspected.
    void OnEnterOverlay();
    // Media inspector calls made by the overlay so far (tests)
    static unsigned int GetInspectionCountForTest();
    void RefreshDriveStatuses();

    // Renders the dimmed background and full Runtime Media Caddy modal window
    void Render();

    // Handles the overlay shortcuts ImGui does not use: V / F2 / gamepad Y (view toggle) and
    // gamepad B (resume). Arrows, D-pad, Enter and A belong to ImGui navigation alone, so one
    // press never both swaps a disk and presses another button.
    bool HandleInputEvent(const SDL_Event& event);

    // Height of the caddy shelf/list while the Global Media drawer is open, given the content
    // height left above the footer row. Large windows keep the 215 px shelf; small ones (a
    // 720x400 guest mode in a window) split the space so the drawer is never squeezed to nothing.
    static float ShelfHeightWithPoolDrawer(float avail_y);
    static constexpr float kFooterReserve = 76.0f;
    // Columns for the drive status cards. They wrap to fit avail_w, except while the drawer is
    // open: then they stay in one row that scrolls sideways, so a second row of cards does not
    // take the drawer's height in a small window. Never zero.
    static size_t DriveCardColumns(size_t count, float avail_w, bool pool_drawer_open);
    // Vertical scroll that shows the card at card_top (content coordinates) in a view of
    // view_h: a card that fits is shown whole with the least movement; a taller one is
    // centred, which brings its label (mid-card) into view.
    static float ScrollToShowCard(float card_top, float card_h, float view_h, float scroll_y);
    // What the shelf last scrolled to: the selection, the shelf height and the selected card's
    // top in shelf coordinates (it moves when the window width reflows the rows, never when the
    // user scrolls). The shelf scrolls to the card again only when one of them changes.
    struct CaddyScrollKey {
        int index = -1;
        float shelf_height = 0.0f;
        float card_top = -1.0f;
    };
    static bool CaddyScrollKeyChanged(const CaddyScrollKey& last, const CaddyScrollKey& now);

    // View mode (SKEUOMORPHIC vs LIST)
    CaddyViewMode GetViewMode() const { return m_view_mode; }
    void SetViewMode(CaddyViewMode mode) { m_view_mode = mode; }
    void ToggleViewMode();

    // Programmatic hot-swap, eject, write-protect & audio controls (also used by unit tests)
    bool PerformHotSwap(const std::string& target_drive, const std::string& host_path, bool write_protected = false);
    bool PerformHotSwapCaddySlot(size_t caddy_index);
    bool EjectDrive(const std::string& target_drive);
    bool ToggleDriveWriteProtect(const std::string& target_drive);
    void SendCtrlAltDelToGuest();

    float GetCdAudioVolumePercent() const { return m_cd_volume_percent; }
    void SetCdAudioVolumePercent(float percent);

    const std::vector<RuntimeDriveSlotStatus>& GetDriveStatuses() const { return m_drive_statuses; }
    const std::vector<RuntimeCaddyEntry>& GetSessionCaddy() const { return m_session_caddy; }
    const std::string& GetLastStatusMessage() const { return m_status_message; }
    // The caddy entry that has (or last had) navigation focus
    int GetSelectedCaddyIndex() const { return m_selected_caddy_index; }

    // Quit to Kiosk Hub and Ctrl+Alt+Del lose the guest's unsaved work, and Esc belongs to
    // resume here, so they take two presses: the first arms the button for kArmWindowMs and
    // changes its label, a second press within that acts. Arming one disarms the other.
    enum class ArmedAction { NONE, REBOOT, QUIT };
    static const uint32_t kArmWindowMs = 3000;
    static const uint32_t kArmMinGapMs = 250; // A second press sooner than this (a double-click) does not act
    // True when this press should act (the button was armed and still is); otherwise arms it
    bool PressArmable(ArmedAction which, uint32_t now_ms);
    bool IsArmed(ArmedAction which, uint32_t now_ms) const;
    void Disarm() { m_armed = ArmedAction::NONE; }
    // An ImGui item activated this frame: anything but the Reboot or Quit button disarms
    void NoteActivatedItem(unsigned int imgui_id);
    // The footer buttons' ImGui ids as last drawn; fixed whatever the label says
    unsigned int GetRebootButtonId() const { return m_reboot_button_id; }
    unsigned int GetQuitButtonId() const { return m_quit_button_id; }

private:
    RuntimeOverlay() = default;

    void RenderHeaderBar();
    void RenderActiveDriveSlots();
    void RenderSkeuomorphicShelf();
    void RenderCompactListView();
    void RenderGlobalMediaPoolDrawer();
    void RenderFooterBar();

    CaddyViewMode m_view_mode = CaddyViewMode::SKEUOMORPHIC;
    std::vector<RuntimeDriveSlotStatus> m_drive_statuses;
    std::vector<RuntimeCaddyEntry> m_session_caddy;
    std::vector<MediaPoolRecord> m_global_pool_cache;
    uint64_t m_usb_change_revision = 0;
    uint64_t m_drive_status_usb_revision = 0; // USB bridge revision m_drive_statuses reflects
    bool m_show_global_pool_drawer = false;
    int m_selected_caddy_index = 0;   // Follows ImGui nav focus on the caddy cards / rows
    bool m_focus_selected_card = false; // Give the selected card nav focus when it is next drawn
    CaddyScrollKey m_caddy_scroll_key;   // What the shelf last scrolled to
    float m_cd_volume_percent = 100.0f;
    std::string m_active_machine_name;
    std::string m_active_item_title;
    std::string m_status_message;
    ArmedAction m_armed = ArmedAction::NONE;
    uint32_t m_armed_at_ms = 0;
    unsigned int m_reboot_button_id = 0;
    unsigned int m_quit_button_id = 0;
};

#endif // DOSBOX_KIOSK_RUNTIME_OVERLAY_H
