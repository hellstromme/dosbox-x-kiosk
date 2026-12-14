#ifndef DOSBOX_KIOSK_VIEW_CAROUSEL_H
#define DOSBOX_KIOSK_VIEW_CAROUSEL_H

#include "../kiosk_types.h"
#include "../kiosk_host.h"
#include "../ingest/archive_importer.h"
#include "input_router.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

class KioskDatabase;
class KioskUsbBridge;
struct UsbArchiveCandidate;

struct ImDrawList;

enum class KioskHubTab {
    GAMES = 0,
    APPLICATIONS,
    MACHINES,
    MEDIA_POOL,
    NEW_MACHINE,
    SETTINGS
};

class ViewCarousel {
public:
    static ViewCarousel& GetInstance();

    // Renders the active Big-Picture tab (GAMES, APPLICATIONS, MACHINES, MEDIA_POOL)
    void RenderGamesTab();
    void RenderApplicationsTab();
    void RenderMachinesTab();
    void RenderMediaPoolTab();

    // Unified input action handler for the currently active tab
    bool HandleAction(KioskHubTab active_tab, KioskInputAction action);

    // Search filter & selection helpers (also used by unit tests)
    void SetSearchFilter(const std::string& filter);
    std::string GetSearchFilter() const { return m_search_filter; }

    // The selection is kept by id, so it follows its item when Favorite, a launch or a scan
    // re-sorts the list. These give its current position (for tests); Machines slot 0 is the
    // Quick Start shell.
    int GetSelectedGameIndex() const;
    int GetSelectedAppIndex() const;
    int GetSelectedMachineIndex() const;
    // Resolves the three selections against the cached lists; KioskUI calls it after each reload
    void SyncSelections();

    // Pure data helpers (also used by unit tests)
    enum class FilePickerTarget {
        IMPORT_ARCHIVE = 0,
        MEDIA_POOL = 1,
        HDD_IMAGE = 2 // The wizard's existing hard disk image (.img, .vhd, .ima)
    };

    enum class MediaAddStatus {
        ADDED = 0,
        ALREADY_EXISTS,     // The path is already in the pool
        INVALID_OR_MISSING, // Not a readable floppy or CD image
        NOT_SAVED           // Inspected, but the database refused the row (not a duplicate)
    };

    static std::vector<CatalogItemRecord> FilterAndSortCatalogItems(
        const std::vector<CatalogItemRecord>& all_items,
        const std::string& item_type,
        const std::string& search_filter
    );
    static bool IsMediaCompatibleWithDrive(const std::string& media_type, const std::string& target_drive);
    static int ComputeNextSlotOrder(const std::vector<CaddyBindingRecord>& bindings, const std::string& target_drive);
    static bool MatchesFilePickerFilter(const std::string& filename, FilePickerTarget target);
    // Moves an imported item to the container for archetype_id that has the same settings
    // overrides as its current machine (creating it if needed), in one transaction
    static bool MoveItemToArchetype(KioskDatabase& db, const std::string& item_id, const std::string& archetype_id);
    static MediaAddStatus AddMediaFileToPool(const std::string& file_path, std::string& out_label, const std::string& media_group = "");
    static int AddMultipleMediaFilesToPool(const std::vector<std::string>& paths, int& out_already_exists, int& out_failed, const std::string& media_group = "");
    // The same against a given database and USB bridge (the job worker's batch add takes them at
    // submit time instead of reaching KioskUI from its thread)
    static MediaAddStatus AddMediaFileToPool(KioskDatabase& db, const KioskUsbBridge& usb, const std::string& file_path,
                                             std::string& out_label, const std::string& media_group);
    static int AddMultipleMediaFilesToPool(KioskDatabase& db, const KioskUsbBridge& usb, const std::vector<std::string>& paths,
                                           int& out_already_exists, int& out_failed, const std::string& media_group);
    // The picker's toast after a batch add; not_saved counts files the database refused
    static std::string DescribeMediaBatchAdd(int added, int already_in_pool, int failed, size_t requested,
                                             int not_saved = 0);
    // The carousel's scroll glide toward target: time-based (dt in seconds), so it moves the same
    // at any frame rate; snaps once within half a pixel
    static float EaseScrollToward(float current, float target, float dt);

    // The "Import GOG / Steam" buttons (Games / Applications / Media Pool): the dialog with no
    // USB chooser
    void OpenImportModal(const std::string& item_type);
    // "Import USB Archive (N)": opens the import dialog on the first archive; with several, the
    // dialog lists them all and SelectImportUsbChoice() picks another
    void OpenUsbArchiveImport(const std::vector<UsbArchiveCandidate>& archives);
    bool SelectImportUsbChoice(size_t index);
    size_t GetImportUsbChoiceCount() const { return m_import_usb_choices.size(); }
    std::string GetImportPath() const { return m_import_path_buf; }

    // Batch "Add Selected" / "Add All in Folder": one MUST_FINISH job on the job worker inspects
    // and inserts the files, then posts DescribeMediaBatchAdd() as a notice. False (nothing
    // queued) for an empty list, while another batch runs, or when the worker refuses the job.
    bool StartMediaBatchAdd(const std::vector<std::string>& paths, const std::string& media_group);
    bool IsMediaBatchAddInFlight() const { return m_media_batch_remaining->load() > 0; }

    // The picker's listing. Directories, and files the target's filter passes (all files when
    // filter_on is false), at most max_entries of them (truncated then says more were left out).
    // On Linux readdir's d_type gives the entry type; only symlinks, unknown types and listed
    // files (for their size) are stat()ed. Not sorted.
    struct FilePickerEntry {
        std::string name;
        std::string full_path;
        bool is_dir = false;
        uint64_t size_bytes = 0;
    };
    static const size_t kMaxPickerEntries = 5000;
    static void ListFilePickerDirectory(const std::string& dir, FilePickerTarget target, bool filter_on,
                                        size_t max_entries, std::vector<FilePickerEntry>& out, bool& truncated);
    // Where the picker may go. Empty: anywhere. On the appliance: the data root and the USB
    // mount root, listed as "Locations" in place of / and Home (F20).
    static std::vector<std::string> FilePickerRootsFor(KioskHostProfile profile, const std::string& data_root);
    // path is a root or inside one (after resolving symlinks and "..", where the path exists).
    // Always true for no roots.
    static bool FilePickerPathWithinRoots(const std::string& path, const std::vector<std::string>& roots);

    void SetLastMediaPickerDir(const std::string& dir) { m_last_media_picker_dir = dir; }
    std::string GetLastMediaPickerDir() const { return m_last_media_picker_dir; }
    std::string GetCurrentPickerDir() const { return m_picker_current_dir; }
    void OpenFilePickerForTest(const std::string& initial_dir, FilePickerTarget target) {
        OpenFilePicker(initial_dir, target);
    }
    // Tests: the picker's roots instead of the host's (until cleared), and moving the picker
    void SetFilePickerRootsForTest(const std::vector<std::string>& roots) {
        m_picker_roots_override = roots;
        m_picker_roots_overridden = true;
    }
    void ClearFilePickerRootsForTest() { m_picker_roots_overridden = false; m_picker_roots_override.clear(); }
    void NavigateFilePickerForTest(const std::string& dir) {
        m_picker_current_dir = dir;
        RefreshFilePickerEntries();
    }
    const std::vector<FilePickerEntry>& GetFilePickerEntries() const { return m_picker_entries; }
    bool IsFilePickerListingTruncated() const { return m_picker_truncated; }
    // The wizard's "Browse..." for an existing hard disk image: the picker lists .img / .vhd / .ima
    // files and on_pick gets the chosen file's path (it is not called on Cancel)
    void OpenHddImagePicker(const std::string& initial_path, std::function<void(const std::string&)> on_pick);
    // Draws the picker while OpenHddImagePicker's is open; the wizard calls it every frame
    void RenderHddImagePickerIfOpen();
    FilePickerTarget GetFilePickerTarget() const { return m_picker_target; }
    bool HasPendingHddImagePick() const { return static_cast<bool>(m_picker_on_pick); }

    void ResetTransientModals();
    // Picks up finished background imports/scans (KioskLibraryService) and reports them in one
    // toast. Called once per frame by KioskUI::NewFrame() (main thread), so results surface on
    // any screen.
    void PollBackgroundJobs();
    bool IsContextModalOpen() const { return m_show_context_modal; }
    bool IsFilePickerOpen() const { return m_show_file_picker; }

    // What the delete confirmation removes. Opening it loads, once, what else would go with the
    // target (the items on a machine, the caddies that use a pool image), so the dialog says so.
    enum class DeleteTarget { CATALOG_ITEM, MACHINE, MEDIA };
    void OpenDeleteModal(DeleteTarget kind, const std::string& id, const std::string& name);
    bool IsDeleteModalOpen() const { return m_show_delete_modal; }
    std::string GetDeleteModalMessage() const;
    std::string GetDeleteModalConfirmLabel() const;
    // Removes the target, then clears the default boot target if it is gone; the dialog's
    // confirm button calls this. False if the database refused the delete.
    bool ConfirmDeleteModal();

private:
    ViewCarousel() = default;
    ~ViewCarousel();

    void RenderCatalogCarousel(const std::string& item_type, int& selected_idx, std::string& selected_id,
                               float& scroll_offset);
    // Selection by id. Resolve finds sel_id in ids and sets sel_idx to it; if it is gone
    // (deleted, moved to the other tab, filtered out) it keeps the old position, clamped, and
    // takes that item's id. Returns sel_idx, or -1 for an empty list (sel_id is kept).
    static int ResolveSelection(const std::vector<std::string>& ids, std::string& sel_id, int& sel_idx);
    static void SetSelection(const std::vector<std::string>& ids, int idx, std::string& sel_id, int& sel_idx);
    static std::vector<std::string> ItemIds(const std::vector<CatalogItemRecord>& items);
    static std::vector<std::string> MachineSlotIds(const std::vector<MachineRecord>& machines); // "default" first
    int SelectedCatalogIndex(const std::string& item_type, const std::string& sel_id, int sel_idx) const;
    void DrawProceduralBoxArtCard(
        ImDrawList* draw_list,
        float x, float y, float w, float h,
        const CatalogItemRecord& item,
        const std::string& archetype_id,
        bool is_focused
    );
    void DrawProceduralMachineCase(
        ImDrawList* draw_list,
        float x, float y, float w, float h,
        const MachineRecord& machine,
        bool is_focused
    );
    void RenderContextActionsModal();
    void RenderCaddyManagerModal();
    void RenderDeleteConfirmModal();
    void RenderImportArchiveModal();
    std::string ScanButtonLabel(const std::string& machine_id, const std::string& idle_label) const;
    void StartMachineScanWithToast(const std::string& machine_id, const std::string& machine_name);
    void RenderFilePickerModal();
    void RenderEditMediaModal();
    void OpenEditMediaModal(const MediaPoolRecord& rec);
    void RenderRenameGroupModal();
    void RenderGroupPickerCombo(const char* combo_id, char* target_buf, size_t buf_size, const std::string& folder_suggestion);
    void OpenFilePicker(const std::string& initial_dir = "",
                        FilePickerTarget target = FilePickerTarget::IMPORT_ARCHIVE);
    void RefreshFilePickerEntries();

    int m_selected_game_idx = 0;
    int m_selected_app_idx = 0;
    int m_selected_machine_idx = 0;
    std::string m_selected_game_id;
    std::string m_selected_app_id;
    std::string m_selected_machine_id;
    float m_game_scroll_offset = 0.0f;
    float m_app_scroll_offset = 0.0f;
    float m_machine_scroll_offset = 0.0f;

    std::string m_search_filter;
    char m_search_buf[128] = {0};

    // Media Pool tab state
    CaddyViewMode m_media_view_mode = CaddyViewMode::SKEUOMORPHIC;
    char m_add_media_path_buf[1024] = {0};
    char m_media_search_buf[128] = {0};
    std::set<std::string> m_media_pool_selected_ids;
    char m_bulk_group_buf[128] = {0};

    // Rename / Merge Group modal state
    bool m_show_rename_group_modal = false;
    std::string m_rename_group_old_name;
    char m_rename_group_new_buf[128] = {0};

    // Edit Media Details modal state
    bool m_show_edit_media_modal = false;
    MediaPoolRecord m_edit_media_rec;
    char m_edit_media_group_buf[128] = {0};
    char m_edit_media_title_buf[128] = {0};
    char m_edit_media_subtitle_buf[256] = {0};
    bool m_edit_media_wp = false;

    // Session Caddy modal state
    bool m_show_caddy_modal = false;
    bool m_caddy_modal_is_item = false;
    std::string m_caddy_modal_target_id;
    std::string m_caddy_modal_target_name;
    std::vector<CaddyBindingRecord> m_caddy_modal_bindings;
    int m_caddy_modal_selected_drive = 0; // 0=A, 1=B, 2=D, 3=E
    int m_caddy_modal_selected_media = 0;

    // Context Actions modal state (M / Gamepad Start — controller-reachable Set Default / Remove / etc.)
    bool m_show_context_modal = false;
    bool m_context_modal_is_item = false;
    std::string m_context_modal_target_id;
    std::string m_context_modal_target_name;

    // Delete confirmation modal state
    bool m_show_delete_modal = false;
    DeleteTarget m_delete_modal_kind = DeleteTarget::CATALOG_ITEM;
    std::string m_delete_modal_target_id;
    std::string m_delete_modal_target_name;
    int m_delete_modal_dependents = 0;                  // Items on the machine / caddies using the image; -1 unknown
    std::vector<std::string> m_delete_modal_dependent_titles; // The first few item titles (machines only)

    // GOG / Steam archive import modal state
    bool m_show_import_modal = false;
    char m_import_path_buf[1024] = {0};
    int m_import_deploy_mode = 0; // 0 = Mode A (Appliance Container), 1 = Mode B (HDD Inject)
    int m_import_archetype_idx = 0; // 0 = Auto-Detect, 1..5 = XT_8088 .. PENTIUM_3DFX
    int m_import_target_machine_idx = 0;
    std::string m_import_item_type = "GAME";
    std::string m_import_status_msg;
    struct ImportUsbChoice {
        std::string path;
        std::string label;
    };
    std::vector<ImportUsbChoice> m_import_usb_choices; // Set by OpenUsbArchiveImport()

    // In-Kiosk Dear ImGui file/folder picker state (no OS dialogs, stays fullscreen)
    bool m_show_file_picker = false;
    bool m_picker_filter_ext = true;
    FilePickerTarget m_picker_target = FilePickerTarget::IMPORT_ARCHIVE;
    std::string m_picker_current_dir;
    std::string m_last_media_picker_dir;
    std::string m_last_import_picker_dir;
    std::string m_last_hdd_picker_dir;
    std::function<void(const std::string&)> m_picker_on_pick; // HDD_IMAGE: where the chosen path goes
    int m_picker_selected_idx = -1;
    std::set<std::string> m_picker_multi_selected;
    std::string m_picker_status_msg;
    char m_picker_group_buf[128] = {0};
    std::vector<FilePickerEntry> m_picker_entries;
    bool m_picker_truncated = false;              // The listing hit kMaxPickerEntries
    std::vector<std::string> m_picker_roots;      // Where this picker may go (empty: anywhere)
    std::vector<std::string> m_picker_roots_override;
    bool m_picker_roots_overridden = false;
    // Files of the batch add in flight (0: none). Shared with the job, which zeroes it when done.
    std::shared_ptr<std::atomic<int>> m_media_batch_remaining = std::make_shared<std::atomic<int>>(0);
};

#endif // DOSBOX_KIOSK_VIEW_CAROUSEL_H
