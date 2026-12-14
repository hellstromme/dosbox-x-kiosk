#include "config.h"

#if defined(C_KIOSK)

#include "view_carousel.h"
#include "kiosk_ui.h"
#include "view_disk_caddy.h"
#include "../kiosk_main.h"
#include "../kiosk_db.h"
#include "logging.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

ViewCarousel& ViewCarousel::GetInstance() {
    static ViewCarousel instance;
    return instance;
}

ViewCarousel::~ViewCarousel() {
    // Background imports/scans belong to KioskJobWorker, which KioskManager::Shutdown() drains
}


void ViewCarousel::SetSearchFilter(const std::string& filter) {
    m_search_filter = filter;
    std::snprintf(m_search_buf, sizeof(m_search_buf), "%s", filter.c_str());
    // A new filter starts at its first match
    m_selected_game_idx = 0;
    m_selected_app_idx = 0;
    m_selected_game_id.clear();
    m_selected_app_id.clear();
}

int ViewCarousel::ResolveSelection(const std::vector<std::string>& ids, std::string& sel_id, int& sel_idx) {
    if (ids.empty()) {
        sel_idx = 0;
        return -1;
    }
    if (!sel_id.empty()) {
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == sel_id) {
                sel_idx = static_cast<int>(i);
                return sel_idx;
            }
        }
    }
    const int count = static_cast<int>(ids.size());
    if (sel_idx >= count) sel_idx = count - 1;
    if (sel_idx < 0) sel_idx = 0;
    sel_id = ids[static_cast<size_t>(sel_idx)];
    return sel_idx;
}

void ViewCarousel::SetSelection(const std::vector<std::string>& ids, int idx, std::string& sel_id, int& sel_idx) {
    if (idx < 0 || idx >= static_cast<int>(ids.size())) return;
    sel_idx = idx;
    sel_id = ids[static_cast<size_t>(idx)];
}

std::vector<std::string> ViewCarousel::ItemIds(const std::vector<CatalogItemRecord>& items) {
    std::vector<std::string> ids;
    ids.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) ids.push_back(items[i].id);
    return ids;
}

std::vector<std::string> ViewCarousel::MachineSlotIds(const std::vector<MachineRecord>& machines) {
    std::vector<std::string> ids;
    ids.reserve(machines.size() + 1);
    ids.push_back("default"); // The Quick Start shell
    for (size_t i = 0; i < machines.size(); ++i) ids.push_back(machines[i].id);
    return ids;
}

int ViewCarousel::SelectedCatalogIndex(const std::string& item_type, const std::string& sel_id, int sel_idx) const {
    std::string id = sel_id;
    int idx = sel_idx;
    ResolveSelection(ItemIds(FilterAndSortCatalogItems(KioskUI::GetInstance().GetCachedItems(), item_type,
                                                       m_search_filter)),
                     id, idx);
    return idx;
}

void ViewCarousel::SyncSelections() {
    const KioskUI& ui = KioskUI::GetInstance();
    ResolveSelection(ItemIds(FilterAndSortCatalogItems(ui.GetCachedItems(), "GAME", m_search_filter)),
                     m_selected_game_id, m_selected_game_idx);
    ResolveSelection(ItemIds(FilterAndSortCatalogItems(ui.GetCachedItems(), "APPLICATION", m_search_filter)),
                     m_selected_app_id, m_selected_app_idx);
    ResolveSelection(MachineSlotIds(ui.GetCachedMachines()), m_selected_machine_id, m_selected_machine_idx);
}

int ViewCarousel::GetSelectedGameIndex() const {
    return SelectedCatalogIndex("GAME", m_selected_game_id, m_selected_game_idx);
}

int ViewCarousel::GetSelectedAppIndex() const {
    return SelectedCatalogIndex("APPLICATION", m_selected_app_id, m_selected_app_idx);
}

int ViewCarousel::GetSelectedMachineIndex() const {
    std::string id = m_selected_machine_id;
    int idx = m_selected_machine_idx;
    ResolveSelection(MachineSlotIds(KioskUI::GetInstance().GetCachedMachines()), id, idx);
    return idx;
}

void ViewCarousel::ResetTransientModals() {
    m_show_context_modal = false;
    m_show_caddy_modal = false;
    m_show_delete_modal = false;
    m_show_import_modal = false;
    m_import_usb_choices.clear();
    m_show_file_picker = false;
    m_picker_on_pick = nullptr; // The wizard's Browse... target
    m_show_edit_media_modal = false;
    m_show_rename_group_modal = false;
}


bool ViewCarousel::HandleAction(KioskHubTab active_tab, KioskInputAction action) {
    if (m_show_file_picker) {
        if (action == KioskInputAction::ACTION_BACK) {
            m_show_file_picker = false;
            return true;
        }
        return false;
    }
    if (m_show_context_modal || m_show_caddy_modal || m_show_delete_modal || m_show_import_modal || m_show_edit_media_modal || m_show_rename_group_modal) {
        if (action == KioskInputAction::ACTION_BACK) {
            m_show_context_modal = false;
            m_show_caddy_modal = false;
            m_show_delete_modal = false;
            m_show_import_modal = false;
            m_show_edit_media_modal = false;
            m_show_rename_group_modal = false;
            return true;
        }
        return false;
    }

    KioskUI& ui = KioskUI::GetInstance();
    if (active_tab == KioskHubTab::GAMES || active_tab == KioskHubTab::APPLICATIONS) {
        const std::string type = (active_tab == KioskHubTab::GAMES) ? "GAME" : "APPLICATION";
        std::vector<CatalogItemRecord> items = FilterAndSortCatalogItems(ui.GetCachedItems(), type, m_search_filter);
        int& sel = (active_tab == KioskHubTab::GAMES) ? m_selected_game_idx : m_selected_app_idx;
        std::string& sel_id = (active_tab == KioskHubTab::GAMES) ? m_selected_game_id : m_selected_app_id;
        if (items.empty()) {
            // The empty library offers Quick DOS; a search that matches nothing does nothing
            if (action == KioskInputAction::ACTION_CONFIRM && m_search_filter.empty()) {
                KioskUI::Manager().RequestDefaultDosboxLaunch();
                return true;
            }
            return false;
        }
        const std::vector<std::string> ids = ItemIds(items);
        const int count = static_cast<int>(items.size());
        ResolveSelection(ids, sel_id, sel);

        if (action == KioskInputAction::NAV_LEFT) {
            SetSelection(ids, (sel - 1 + count) % count, sel_id, sel);
            return true;
        }
        if (action == KioskInputAction::NAV_RIGHT) {
            SetSelection(ids, (sel + 1) % count, sel_id, sel);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONFIRM) {
            KioskUI::Manager().RequestLaunchItem(items[static_cast<size_t>(sel)].id);
            return true;
        }
        if (action == KioskInputAction::ACTION_FAVORITE) {
            CatalogItemRecord updated = items[static_cast<size_t>(sel)];
            updated.is_favorite = !updated.is_favorite;
            if (KioskUI::Core().db.UpdateCatalogItem(updated)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast(updated.is_favorite ? ("Added '" + updated.title + "' to Favorites")
                                                 : ("Removed '" + updated.title + "' from Favorites"));
            }
            return true;
        }
        if (action == KioskInputAction::ACTION_CADDY_QUEUE) {
            const CatalogItemRecord& focused = items[static_cast<size_t>(sel)];
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = true;
            m_caddy_modal_target_id = focused.id;
            m_caddy_modal_target_name = focused.title;
            m_caddy_modal_bindings = KioskUI::Core().db.GetCaddyBindingsForItem(focused.id);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONTEXT_MENU) {
            const CatalogItemRecord& focused = items[static_cast<size_t>(sel)];
            m_show_context_modal = true;
            m_context_modal_is_item = true;
            m_context_modal_target_id = focused.id;
            m_context_modal_target_name = focused.title;
            return true;
        }
    } else if (active_tab == KioskHubTab::MACHINES) {
        const std::vector<MachineRecord>& machines = ui.GetCachedMachines();
        // Virtual slot 0 = Quick Start Default DOSBox-X; 1..N = custom machines
        const std::vector<std::string> ids = MachineSlotIds(machines);
        const int total = static_cast<int>(ids.size());
        ResolveSelection(ids, m_selected_machine_id, m_selected_machine_idx);

        if (action == KioskInputAction::NAV_LEFT) {
            SetSelection(ids, (m_selected_machine_idx - 1 + total) % total, m_selected_machine_id, m_selected_machine_idx);
            return true;
        }
        if (action == KioskInputAction::NAV_RIGHT) {
            SetSelection(ids, (m_selected_machine_idx + 1) % total, m_selected_machine_id, m_selected_machine_idx);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONFIRM) {
            if (m_selected_machine_idx == 0) {
                KioskUI::Manager().RequestDefaultDosboxLaunch();
            } else {
                const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
                KioskUI::Manager().RequestLaunchMachine(mach.id);
            }
            return true;
        }
        if (action == KioskInputAction::ACTION_CADDY_QUEUE && m_selected_machine_idx > 0) {
            const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = false;
            m_caddy_modal_target_id = mach.id;
            m_caddy_modal_target_name = mach.display_name;
            m_caddy_modal_bindings = KioskUI::Core().db.GetCaddyBindingsForMachine(mach.id);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONTEXT_MENU && m_selected_machine_idx > 0) {
            const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
            m_show_context_modal = true;
            m_context_modal_is_item = false;
            m_context_modal_target_id = mach.id;
            m_context_modal_target_name = mach.display_name;
            return true;
        }
    } else if (active_tab == KioskHubTab::MEDIA_POOL) {
        if (action == KioskInputAction::ACTION_VIEW_TOGGLE) {
            m_media_view_mode = (m_media_view_mode == CaddyViewMode::SKEUOMORPHIC)
                                    ? CaddyViewMode::LIST
                                    : CaddyViewMode::SKEUOMORPHIC;
            return true;
        }
    }

    return false;
}

#endif // defined(C_KIOSK)
