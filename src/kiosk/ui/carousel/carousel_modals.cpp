#include "config.h"

#if defined(C_KIOSK)

// Item/machine context actions, session caddy, delete confirmation and archive import modals.

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
#include "../onscreen_keyboard.h"
#include "../ui_label.h"
#include "../../ingest/usb_bridge.h"
#include "../../services/library_service.h"
#include "../../kiosk_main.h"
#include "../../kiosk_db.h"
#include "../../machine/archetypes.h"
#include "../../ingest/archive_importer.h"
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

void ViewCarousel::RenderContextActionsModal() {
    static const char* kCtxPopupId = "Actions###KioskContextActionsModal";
    if (m_show_context_modal && !ImGui::IsPopupOpen(kCtxPopupId)) {
        ImGui::OpenPopup(kCtxPopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(420.0f, (std::max)(280.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(345.0f, (std::max)(240.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kCtxPopupId, &m_show_context_modal, flags)) {
        if (!m_show_context_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        ImGui::TextUnformatted(m_context_modal_target_name.c_str());
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::Button(m_context_modal_is_item ? "Launch Now" : "Boot Machine", ImVec2(-1.0f, 32.0f))) {
            if (m_context_modal_is_item) {
                KioskUI::Manager().RequestLaunchItem(m_context_modal_target_id);
            } else {
                KioskUI::Manager().RequestLaunchMachine(m_context_modal_target_id);
            }
            m_show_context_modal = false;
            ImGui::CloseCurrentPopup();
        }

        if (m_context_modal_is_item) {
            if (ImGui::Button("Toggle Favorite", ImVec2(-1.0f, 32.0f))) {
                CatalogItemRecord rec;
                if (KioskUI::Core().db.GetItem(m_context_modal_target_id, rec)) {
                    rec.is_favorite = !rec.is_favorite;
                    if (KioskUI::Core().db.UpdateCatalogItem(rec)) {
                        ui.InvalidateCatalogCache();
                        ui.ShowToast(rec.is_favorite ? "Added to Favorites" : "Removed from Favorites");
                    }
                }
                m_show_context_modal = false;
                ImGui::CloseCurrentPopup();
            }

            const std::vector<CatalogItemRecord>& cached_items = ui.GetCachedItems();
            const CatalogItemRecord* cur_item = nullptr;
            for (size_t i = 0; i < cached_items.size(); ++i) {
                if (cached_items[i].id == m_context_modal_target_id) {
                    cur_item = &cached_items[i];
                    break;
                }
            }

            // Correct a scan's Games/Applications guess; a rescan keeps the stored type
            if (cur_item) {
                const bool is_game = (cur_item->item_type == "GAME");
                if (ImGui::Button(is_game ? "Move to Applications" : "Move to Games", ImVec2(-1.0f, 32.0f))) {
                    // Only the type is written, so a scan's newer icon or play count survives
                    const std::string title = cur_item->title;
                    if (KioskUI::Core().db.SetCatalogItemType(m_context_modal_target_id, is_game ? "APPLICATION" : "GAME")) {
                        ui.InvalidateCatalogCache();
                        ui.ShowToast("Moved '" + title + "' to " + (is_game ? "Applications" : "Games"));
                    } else {
                        ui.ShowToast("Could not move '" + title + "'.");
                    }
                    m_show_context_modal = false;
                    ImGui::CloseCurrentPopup();
                }
            }

            // Allow switching Hardware Archetype for INTEGRATED_AUTOEXEC container items
            if (cur_item && cur_item->launch_mechanism == LaunchMechanism::INTEGRATED_AUTOEXEC) {
                static const char* kArchLabels[5] = {
                    "XT 8088 (4.77 MHz, CGA)",
                    "AT 286 (12 MHz, EGA, AdLib)",
                    "386DX (33 MHz, SVGA, SB Pro 2)",
                    "486DX2 (66 MHz, S3, SB16+GUS)",
                    "Pentium MMX + 3dfx Voodoo"
                };
                static const char* kArchIds[5] = {
                    KioskArchetypes::XT_8088,
                    KioskArchetypes::AT_286,
                    KioskArchetypes::DX_386,
                    KioskArchetypes::DX2_486,
                    KioskArchetypes::PENTIUM_3DFX
                };
                int cur_arch_idx = 2;
                const std::vector<MachineRecord>& cached_machs = ui.GetCachedMachines();
                for (size_t m = 0; m < cached_machs.size(); ++m) {
                    if (cached_machs[m].id == cur_item->machine_id) {
                        for (int a = 0; a < 5; ++a) {
                            if (cached_machs[m].archetype_id == kArchIds[a]) cur_arch_idx = a;
                        }
                        break;
                    }
                }
                ImGui::Spacing();
                ImGui::Text("Hardware Configuration:");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##CtxChangeArchetype", &cur_arch_idx, kArchLabels, 5)) {
                    if (MoveItemToArchetype(KioskUI::Core().db, m_context_modal_target_id, kArchIds[cur_arch_idx])) {
                        ui.InvalidateCatalogCache();
                        ui.ShowToast(std::string("Updated hardware to ") + kArchLabels[cur_arch_idx]);
                    } else {
                        ui.ShowToast("Could not change the hardware.");
                    }
                }
            }
        } else {
            const bool scan_busy = KioskUI::Core().library.IsScanInFlight();
            if (scan_busy) ImGui::BeginDisabled();
            if (ImGui::Button(ScanButtonLabel(m_context_modal_target_id, "Scan Disk for Software###ScanDisk").c_str(),
                              ImVec2(-1.0f, 32.0f))) {
                StartMachineScanWithToast(m_context_modal_target_id, m_context_modal_target_name);
                m_show_context_modal = false;
                ImGui::CloseCurrentPopup();
            }
            if (scan_busy) ImGui::EndDisabled();
        }

        if (ImGui::Button("Session Media Caddy", ImVec2(-1.0f, 32.0f))) {
            m_show_context_modal = false;
            ImGui::CloseCurrentPopup();
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = m_context_modal_is_item;
            m_caddy_modal_target_id = m_context_modal_target_id;
            m_caddy_modal_target_name = m_context_modal_target_name;
            m_caddy_modal_bindings = m_context_modal_is_item
                                         ? KioskUI::Core().db.GetCaddyBindingsForItem(m_context_modal_target_id)
                                         : KioskUI::Core().db.GetCaddyBindingsForMachine(m_context_modal_target_id);
        }

        if (ImGui::Button("Set as Default Boot", ImVec2(-1.0f, 32.0f))) {
            KioskConfigRecord cfg = ui.GetCachedConfig();
            cfg.default_boot_action = m_context_modal_is_item ? "SPECIFIC_ITEM" : "SPECIFIC_MACHINE";
            cfg.default_target_uuid = m_context_modal_target_id;
            if (ui.SaveConfig(cfg)) {
                ui.ShowToast("Set '" + m_context_modal_target_name + "' as default auto-boot target");
            } else {
                ui.ShowToast("Could not save the default boot target.");
            }
            m_show_context_modal = false;
            ImGui::CloseCurrentPopup();
        }

        // An import container is deleted only once no imported item is left on it
        bool container_in_use = false;
        if (!m_context_modal_is_item) {
            const std::vector<MachineRecord>& machs = ui.GetCachedMachines();
            const std::vector<CatalogItemRecord>& items = ui.GetCachedItems();
            for (size_t m = 0; m < machs.size(); ++m) {
                if (machs[m].id != m_context_modal_target_id || !machs[m].is_container) continue;
                for (size_t i = 0; i < items.size() && !container_in_use; ++i) {
                    container_in_use = items[i].machine_id == m_context_modal_target_id;
                }
            }
        }
        if (!container_in_use &&
            ImGui::Button(m_context_modal_is_item ? "Remove from Catalog..." : "Delete Machine...", ImVec2(-1.0f, 32.0f))) {
            m_show_context_modal = false;
            ImGui::CloseCurrentPopup();
            OpenDeleteModal(m_context_modal_is_item ? DeleteTarget::CATALOG_ITEM : DeleteTarget::MACHINE,
                            m_context_modal_target_id, m_context_modal_target_name);
        }

        ImGui::Spacing();
        if (ImGui::Button("Cancel [Esc/B]", ImVec2(-1.0f, 30.0f))) {
            m_show_context_modal = false;
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

void ViewCarousel::RenderCaddyManagerModal() {
    static const char* kPopupId = "Session Media Caddy###CaddyManagerModal";
    if (m_show_caddy_modal && !ImGui::IsPopupOpen(kPopupId)) {
        ImGui::OpenPopup(kPopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(580.0f, (std::max)(320.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(390.0f, (std::max)(240.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kPopupId, &m_show_caddy_modal, flags)) {
        if (!m_show_caddy_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        const std::vector<MediaPoolRecord>& pool = KioskUI::GetInstance().GetCachedMedia();

        ImGui::Text("Target: %s   |   Bound Disks (%u):",
                    m_caddy_modal_target_name.c_str(),
                    static_cast<unsigned int>(m_caddy_modal_bindings.size()));
        ImGui::BeginChild("##BoundCaddyList", ImVec2(-1.0f, 170.0f), true);
        for (size_t i = 0; i < m_caddy_modal_bindings.size(); ++i) {
            const CaddyBindingRecord& b = m_caddy_modal_bindings[i];
            std::string display_name = b.resolved_label.empty() ? b.resolved_file_path : b.resolved_label;
            for (size_t p = 0; p < pool.size(); ++p) {
                if (pool[p].id == b.media_id) {
                    display_name = DiskCaddyView::FormatMediaDisplayName(pool[p]);
                    break;
                }
            }
            ImGui::Text("[%s: Slot %d] %s (%s)",
                        b.target_drive.c_str(),
                        b.slot_order,
                        display_name.c_str(),
                        b.resolved_media_type.c_str());
            ImGui::SameLine();
            char rm_btn[32];
            std::snprintf(rm_btn, sizeof(rm_btn), "Remove##cb_%d", b.id);
            if (ImGui::SmallButton(rm_btn)) {
                if (KioskUI::Core().db.DeleteCaddyBinding(b.id)) {
                    m_caddy_modal_bindings = m_caddy_modal_is_item
                                                 ? KioskUI::Core().db.GetCaddyBindingsForItem(m_caddy_modal_target_id)
                                                 : KioskUI::Core().db.GetCaddyBindingsForMachine(m_caddy_modal_target_id);
                    break;
                }
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        static const char* kDrives[4] = {"A", "B", "D", "E"};
        if (m_caddy_modal_selected_drive < 0 || m_caddy_modal_selected_drive >= 4) {
            m_caddy_modal_selected_drive = 0;
        }
        const std::string active_drive = kDrives[m_caddy_modal_selected_drive];

        // Filter Global Media Pool strictly to media compatible with active_drive
        std::vector<const MediaPoolRecord*> compatible;
        for (size_t i = 0; i < pool.size(); ++i) {
            if (IsMediaCompatibleWithDrive(pool[i].media_type, active_drive)) {
                compatible.push_back(&pool[i]);
            }
        }

        ImGui::SetNextItemWidth(70.0f);
        if (ImGui::Combo("Drive", &m_caddy_modal_selected_drive, kDrives, 4)) {
            m_caddy_modal_selected_media = 0;
        }
        ImGui::SameLine();

        if (compatible.empty()) {
            ImGui::TextWrapped((active_drive == "A" || active_drive == "B")
                                   ? "No floppy images in Media Pool for Drive A:/B:."
                                   : "No CD-ROM images in Media Pool for Drive D:/E:.");
        } else {
            if (m_caddy_modal_selected_media < 0 || m_caddy_modal_selected_media >= static_cast<int>(compatible.size())) {
                m_caddy_modal_selected_media = 0;
            }
            const MediaPoolRecord* chosen = compatible[static_cast<size_t>(m_caddy_modal_selected_media)];
            const std::string chosen_display = DiskCaddyView::FormatMediaDisplayName(*chosen);
            // Count compatible disks in the same media_group (for 1-click "Attach Set")
            std::vector<const MediaPoolRecord*> same_group;
            if (!chosen->media_group.empty()) {
                for (size_t i = 0; i < compatible.size(); ++i) {
                    if (compatible[i]->media_group == chosen->media_group) {
                        same_group.push_back(compatible[i]);
                    }
                }
            }
            const float right_btns_w = (same_group.size() > 1) ? 215.0f : 110.0f;
            const float combo_w = (std::min)(300.0f, (std::max)(120.0f, ImGui::GetContentRegionAvail().x - right_btns_w));
            ImGui::SetNextItemWidth(combo_w);
            if (ImGui::BeginCombo("Media", KioskDisplayText(chosen_display).c_str())) {
                for (size_t i = 0; i < compatible.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    const bool is_sel = (static_cast<int>(i) == m_caddy_modal_selected_media);
                    std::string item_lbl = DiskCaddyView::FormatMediaDisplayName(*compatible[i]);
                    if (!compatible[i]->label_subtitle.empty()) {
                        item_lbl += "  (" + compatible[i]->label_subtitle + ")";
                    }
                    if (ImGui::Selectable(KioskDisplayText(item_lbl).c_str(), is_sel)) {
                        m_caddy_modal_selected_media = static_cast<int>(i);
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Attach")) {
                chosen = compatible[static_cast<size_t>(m_caddy_modal_selected_media)];
                if (IsMediaCompatibleWithDrive(chosen->media_type, active_drive)) {
                    CaddyBindingRecord nb;
                    if (m_caddy_modal_is_item) {
                        nb.catalog_item_id = m_caddy_modal_target_id;
                    } else {
                        nb.machine_id = m_caddy_modal_target_id;
                    }
                    nb.media_id = chosen->id;
                    nb.target_drive = active_drive;
                    nb.slot_order = ComputeNextSlotOrder(m_caddy_modal_bindings, active_drive);
                    if (KioskUI::Core().db.AddCaddyBinding(nb)) {
                        m_caddy_modal_bindings = m_caddy_modal_is_item
                                                     ? KioskUI::Core().db.GetCaddyBindingsForItem(m_caddy_modal_target_id)
                                                     : KioskUI::Core().db.GetCaddyBindingsForMachine(m_caddy_modal_target_id);
                        KioskUI::GetInstance().ShowToast("Attached disk to Drive " + nb.target_drive + ":");
                    }
                }
            }
            if (same_group.size() > 1) {
                ImGui::SameLine();
                char set_btn[48];
                std::snprintf(set_btn, sizeof(set_btn), "Attach Set (%u)",
                              static_cast<unsigned int>(same_group.size()));
                if (ImGui::Button(set_btn)) {
                    int attached = 0;
                    for (size_t g = 0; g < same_group.size(); ++g) {
                        bool already_bound = false;
                        for (size_t b = 0; b < m_caddy_modal_bindings.size(); ++b) {
                            if (m_caddy_modal_bindings[b].media_id == same_group[g]->id &&
                                m_caddy_modal_bindings[b].target_drive == active_drive) {
                                already_bound = true;
                                break;
                            }
                        }
                        if (already_bound) continue;
                        CaddyBindingRecord nb;
                        if (m_caddy_modal_is_item) nb.catalog_item_id = m_caddy_modal_target_id;
                        else nb.machine_id = m_caddy_modal_target_id;
                        nb.media_id = same_group[g]->id;
                        nb.target_drive = active_drive;
                        nb.slot_order = ComputeNextSlotOrder(m_caddy_modal_bindings, active_drive);
                        if (KioskUI::Core().db.AddCaddyBinding(nb)) {
                            m_caddy_modal_bindings.push_back(nb);
                            ++attached;
                        }
                    }
                    m_caddy_modal_bindings = m_caddy_modal_is_item
                                                 ? KioskUI::Core().db.GetCaddyBindingsForItem(m_caddy_modal_target_id)
                                                 : KioskUI::Core().db.GetCaddyBindingsForMachine(m_caddy_modal_target_id);
                    if (attached > 0) {
                        char tbuf[128];
                        std::snprintf(tbuf, sizeof(tbuf), "Attached %d disk%s from '%s' to Drive %s:",
                                      attached, attached == 1 ? "" : "s",
                                      chosen->media_group.c_str(), active_drive.c_str());
                        KioskUI::GetInstance().ShowToast(tbuf);
                    } else {
                        KioskUI::GetInstance().ShowToast("All disks in '" + chosen->media_group + "' are already attached.");
                    }
                }
            }
        }

        ImGui::Spacing();
        if (ImGui::Button("Close", ImVec2(110.0f, 30.0f))) {
            m_show_caddy_modal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ViewCarousel::RenderDeleteConfirmModal() {
    static const char* kDeletePopupId = "Confirm Removal###KioskDeleteModal";
    if (m_show_delete_modal && !ImGui::IsPopupOpen(kDeletePopupId)) {
        ImGui::OpenPopup(kDeletePopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(460.0f, (std::max)(280.0f, vp->WorkSize.x - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        // Height 0: fit the message, which grows with the list of what else is removed
        ImGui::SetNextWindowSize(ImVec2(mw, 0.0f), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kDeletePopupId, &m_show_delete_modal, flags)) {
        if (!m_show_delete_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::TextWrapped("%s", GetDeleteModalMessage().c_str());
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const std::string confirm = GetDeleteModalConfirmLabel();
        const float confirm_w = (std::max)(140.0f, ImGui::CalcTextSize(confirm.c_str()).x + 24.0f);
        if (ImGui::Button(confirm.c_str(), ImVec2(confirm_w, 32.0f))) {
            ConfirmDeleteModal(); // Stays open, recounted, if what it removes changed meanwhile
            if (!m_show_delete_modal) ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 32.0f))) {
            m_show_delete_modal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

bool ViewCarousel::MoveItemToArchetype(KioskDatabase& db, const std::string& item_id, const std::string& archetype_id) {
    // One transaction: the item is read fresh (a cached copy could undo a newer play count),
    // and a container made for it is not left behind if the move fails
    KioskDatabase::Transaction tx(db);
    if (!tx.IsActive()) return false;
    CatalogItemRecord item;
    MachineRecord current;
    if (!db.GetItem(item_id, item) || !db.GetMachine(item.machine_id, current)) return false;
    // The game's own settings (its .conf delta) live on its container: carry them over
    const std::string target = ArchiveImporter::GetOrCreateContainerMachine(db, archetype_id, current.custom_conf_overrides);
    if (target.empty()) return false;
    if (target == item.machine_id) return tx.Commit();
    item.machine_id = target;
    return db.UpdateCatalogItem(item) && tx.Commit();
}

void ViewCarousel::OpenDeleteModal(DeleteTarget kind, const std::string& id, const std::string& name) {
    m_show_delete_modal = true;
    m_delete_modal_kind = kind;
    m_delete_modal_target_id = id;
    m_delete_modal_target_name = name;
    m_delete_modal_dependents = 0;
    m_delete_modal_dependent_titles.clear();

    KioskDatabase& db = KioskUI::Core().db;
    if (kind == DeleteTarget::MACHINE) {
        std::vector<CatalogItemRecord> items;
        if (db.GetItemsForMachine(id, items)) {
            m_delete_modal_dependents = static_cast<int>(items.size());
            for (size_t i = 0; i < items.size() && i < 3; ++i) m_delete_modal_dependent_titles.push_back(items[i].title);
        } else {
            m_delete_modal_dependents = -1;
        }
    } else if (kind == DeleteTarget::MEDIA) {
        m_delete_modal_dependents = db.CountCaddiesUsingMedia(id);
    }
}

std::string ViewCarousel::GetDeleteModalMessage() const {
    const std::string& name = m_delete_modal_target_name;
    const int n = m_delete_modal_dependents;
    if (m_delete_modal_kind == DeleteTarget::CATALOG_ITEM) {
        return "Remove '" + name + "' from the Kiosk catalog? Disk image files on host storage will not be deleted.";
    }
    if (m_delete_modal_kind == DeleteTarget::MEDIA) {
        std::string msg = "Remove '" + name + "' from the Media Pool? The image file is not deleted.";
        if (n == 1) {
            msg += " It is attached to 1 game or machine, which will lose this disk.";
        } else if (n > 1) {
            msg += " It is attached to " + std::to_string(n) + " games or machines; they will lose this disk.";
        } else if (n < 0) {
            msg += " Any game or machine it is attached to will lose this disk.";
        }
        return msg;
    }
    std::string msg = "Delete '" + name + "'?";
    if (n > 0) {
        msg += n == 1 ? " This also removes 1 game or application installed on it: "
                      : " This also removes " + std::to_string(n) + " games and applications installed on it: ";
        for (size_t i = 0; i < m_delete_modal_dependent_titles.size(); ++i) {
            if (i > 0) msg += ", ";
            msg += m_delete_modal_dependent_titles[i];
        }
        msg += static_cast<size_t>(n) > m_delete_modal_dependent_titles.size() ? "..." : ".";
    } else if (n < 0) {
        msg += " Any games and applications installed on it are removed too.";
    }
    return msg + " Disk image files are not deleted.";
}

std::string ViewCarousel::GetDeleteModalConfirmLabel() const {
    switch (m_delete_modal_kind) {
        case DeleteTarget::CATALOG_ITEM: return "Confirm Remove";
        case DeleteTarget::MEDIA: return "Remove from Pool";
        case DeleteTarget::MACHINE: break;
    }
    if (m_delete_modal_dependents == 1) return "Delete machine and 1 item";
    if (m_delete_modal_dependents > 1) return "Delete machine and " + std::to_string(m_delete_modal_dependents) + " items";
    return "Delete Machine";
}

bool ViewCarousel::ConfirmDeleteModal() {
    KioskUI& ui = KioskUI::GetInstance();
    KioskDatabase& db = KioskUI::Core().db;
    const std::string name = m_delete_modal_target_name;
    m_show_delete_modal = false;

    // One transaction: the recount, the delete and the auto-boot reset land together
    bool target_reset = false;
    bool changed_meanwhile = false;
    bool container_in_use = false;
    bool lookup_failed = false;
    bool ok = false;
    {
        KioskDatabase::Transaction tx(db);
        if (tx.IsActive()) {
            // A background import or scan may have added to what goes with it since the dialog
            // opened: then it said too little, so refuse and show the dialog again, recounted
            if (m_delete_modal_kind == DeleteTarget::MACHINE) {
                std::vector<CatalogItemRecord> items;
                changed_meanwhile = !db.GetItemsForMachine(m_delete_modal_target_id, items) ||
                                    (m_delete_modal_dependents >= 0 &&
                                     static_cast<int>(items.size()) != m_delete_modal_dependents);
                // An import container goes only once it is empty: an import may have filled it
                // since the dialog opened. With items present, a failed lookup refuses too
                // ("Could not remove") rather than risk taking a container's games with it
                if (!items.empty()) {
                    MachineRecord mach;
                    if (!db.GetMachine(m_delete_modal_target_id, mach)) lookup_failed = true;
                    else container_in_use = mach.is_container;
                }
                if (container_in_use || lookup_failed) changed_meanwhile = false;
            } else if (m_delete_modal_kind == DeleteTarget::MEDIA) {
                const int n = db.CountCaddiesUsingMedia(m_delete_modal_target_id);
                changed_meanwhile = n < 0 || (m_delete_modal_dependents >= 0 && n != m_delete_modal_dependents);
            }
            if (!changed_meanwhile && !container_in_use && !lookup_failed) {
                switch (m_delete_modal_kind) {
                    case DeleteTarget::CATALOG_ITEM: ok = db.DeleteCatalogItem(m_delete_modal_target_id); break;
                    case DeleteTarget::MACHINE: ok = db.DeleteMachine(m_delete_modal_target_id); break;
                    case DeleteTarget::MEDIA: ok = db.DeleteMedia(m_delete_modal_target_id); break;
                }
            }
            // The auto-boot target may have gone with it (the item itself, or an item on a
            // deleted machine): fall back to the default shell rather than leave one that
            // cannot boot
            KioskConfigRecord cfg;
            if (ok && m_delete_modal_kind != DeleteTarget::MEDIA && db.GetConfig(cfg) && !cfg.default_target_uuid.empty()) {
                CatalogItemRecord item;
                MachineRecord mach;
                const bool gone =
                    (cfg.default_boot_action == "SPECIFIC_ITEM" && !db.GetItem(cfg.default_target_uuid, item)) ||
                    (cfg.default_boot_action == "SPECIFIC_MACHINE" && !db.GetMachine(cfg.default_target_uuid, mach));
                if (gone) {
                    cfg.default_boot_action = "DEFAULT_DOSBOX";
                    cfg.default_target_uuid.clear();
                    ok = db.UpdateConfig(cfg);
                    target_reset = ok;
                }
            }
            ok = ok && tx.Commit();
        }
    }

    if (container_in_use) {
        ui.InvalidateCatalogCache();
        ui.ShowToast("'" + name + "' now holds imported items; remove them first.");
        return false;
    }
    if (changed_meanwhile) {
        const DeleteTarget kind = m_delete_modal_kind;
        const std::string id = m_delete_modal_target_id;
        OpenDeleteModal(kind, id, name);
        ui.ShowToast("'" + name + "' changed meanwhile; check what will be removed.");
        return false;
    }
    if (!ok) {
        ui.ShowToast("Could not remove '" + name + "'.");
        return false;
    }
    if (m_delete_modal_kind == DeleteTarget::MEDIA) m_media_pool_selected_ids.erase(m_delete_modal_target_id);
    if (target_reset) KioskUI::Manager().ReloadConfig();
    ui.InvalidateCatalogCache();
    ui.ShowToast("Removed '" + name + "'" + (target_reset ? ". Auto-boot now starts the default DOSBox-X shell." : ""));
    return true;
}

void ViewCarousel::OpenImportModal(const std::string& item_type) {
    m_show_file_picker = false;
    m_import_usb_choices.clear(); // Only "Import USB Archive (N)" lists the sticks' archives
    m_show_import_modal = true;
    m_import_item_type = item_type;
    m_import_status_msg.clear();
}

void ViewCarousel::OpenUsbArchiveImport(const std::vector<UsbArchiveCandidate>& archives) {
    OpenImportModal("GAME");
    int too_long = 0;
    for (size_t i = 0; i < archives.size(); ++i) {
        // The path box holds what Start Import uses: a path that does not fit is left out, not cut
        if (archives[i].file_path.size() >= sizeof(m_import_path_buf)) {
            ++too_long;
            continue;
        }
        ImportUsbChoice c;
        c.path = archives[i].file_path;
        c.label = archives[i].display_name;
        if (c.label.empty()) {
            const size_t slash = c.path.find_last_of("\\/");
            c.label = (slash == std::string::npos) ? c.path : c.path.substr(slash + 1);
        }
        m_import_usb_choices.push_back(c);
    }
    std::snprintf(m_import_path_buf, sizeof(m_import_path_buf), "%s",
                  m_import_usb_choices.empty() ? "" : m_import_usb_choices[0].path.c_str());
    if (too_long > 0) {
        m_import_status_msg = std::to_string(too_long) + (too_long == 1 ? " archive's" : " archives'") +
                              " path on USB is too long to import.";
    }
}

bool ViewCarousel::SelectImportUsbChoice(size_t index) {
    if (index >= m_import_usb_choices.size()) return false;
    if (m_import_usb_choices[index].path.size() >= sizeof(m_import_path_buf)) return false; // Kept out at open
    std::snprintf(m_import_path_buf, sizeof(m_import_path_buf), "%s", m_import_usb_choices[index].path.c_str());
    m_import_status_msg.clear();
    return true;
}

void ViewCarousel::RenderImportArchiveModal() {
    static const char* kImportPopupId = "Import GOG / Steam Archive###KioskImportModal";
    if (m_show_import_modal && !ImGui::IsPopupOpen(kImportPopupId)) {
        ImGui::OpenPopup(kImportPopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(560.0f, (std::max)(340.0f, vp->WorkSize.x - 24.0f));
        const float want_h = ((m_import_usb_choices.size() > 1) ? 410.0f : 370.0f) +
                             (KioskHost::DetectHostProfile() == KioskHostProfile::APPLIANCE_KMSDRM ? 36.0f : 0.0f); // + USB chooser row, mount hint
        const float mh = (std::min)(want_h, (std::max)(280.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kImportPopupId, &m_show_import_modal, flags)) {
        if (!m_show_import_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        const KioskThemePalette& pal = ui.GetThemePalette();

        ImGui::TextWrapped("Import a GOG offline installer (setup_*.exe), a Steam DOS/Win9x .zip archive, or an unpacked game folder.");
        ImGui::Spacing();

        ImGui::Text("Archive / Folder Path:");
        const float browse_w = 115.0f;
        ImGui::SetNextItemWidth((std::max)(140.0f, ImGui::GetContentRegionAvail().x - browse_w - 8.0f));
        KioskInputTextWithHint("##ImportSourcePath", "e.g. setup_game.exe or steam_game.zip", m_import_path_buf, sizeof(m_import_path_buf));
        ImGui::SameLine();
        if (ImGui::Button("Browse...##ImportBrowse", ImVec2(browse_w, 0.0f))) {
            OpenFilePicker(m_import_path_buf, FilePickerTarget::IMPORT_ARCHIVE);
        }
        if (KioskHost::DetectHostProfile() == KioskHostProfile::APPLIANCE_KMSDRM) {
            // The appliance has no file manager: say where a stick's files are
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::TextWrapped("USB sticks are mounted under /run/media/kiosk/<label>. Browse... lists them under Locations.");
            ImGui::PopStyleColor();
        }
        if (m_import_usb_choices.size() > 1) {
            // Opened from "Import USB Archive (N)": any of the archives found on the sticks
            const std::string cur(m_import_path_buf);
            std::string preview = "Choose an archive...";
            for (size_t i = 0; i < m_import_usb_choices.size(); ++i) {
                if (m_import_usb_choices[i].path == cur) preview = m_import_usb_choices[i].label;
            }
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("On USB:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##ImportUsbChoice", KioskDisplayText(preview).c_str())) {
                for (size_t i = 0; i < m_import_usb_choices.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(KioskDisplayText(m_import_usb_choices[i].label).c_str(),
                                          m_import_usb_choices[i].path == cur)) {
                        SelectImportUsbChoice(i);
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        ImGui::Spacing();

        ImGui::Text("Deployment Mode:");
        ImGui::RadioButton("Mode A: Appliance Container (Instant Integrated DOS)", &m_import_deploy_mode, 0);
        ImGui::RadioButton("Mode B: Inject into Machine HDD (REAL_HDD_BOOT)", &m_import_deploy_mode, 1);

        static const char* kImportArchLabels[6] = {
            "Auto-Detect (from .conf / binaries)",
            "XT 8088 (4.77 MHz, CGA, 640KB)",
            "AT 286 (12 MHz, EGA, AdLib, 2MB)",
            "386DX (33 MHz, SVGA, SB Pro 2, 8MB)",
            "486DX2 (66 MHz, S3 Trio64, SB16+GUS, 16MB)",
            "Pentium MMX + 3dfx Voodoo (64MB)"
        };
        static const char* kImportArchIds[6] = {
            "",
            KioskArchetypes::XT_8088,
            KioskArchetypes::AT_286,
            KioskArchetypes::DX_386,
            KioskArchetypes::DX2_486,
            KioskArchetypes::PENTIUM_3DFX
        };
        if (m_import_deploy_mode == 0) {
            ImGui::Spacing();
            ImGui::Text("Hardware Configuration:");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##ImportArchetype", &m_import_archetype_idx, kImportArchLabels, 6);
        }

        std::vector<MachineRecord> hdd_machines;
        const std::vector<MachineRecord>& all_machines = ui.GetCachedMachines();
        for (size_t i = 0; i < all_machines.size(); ++i) {
            if (all_machines[i].boot_mode == BootMode::REAL_HDD_BOOT && !all_machines[i].primary_hdd_path.empty()) {
                hdd_machines.push_back(all_machines[i]);
            }
        }

        if (m_import_deploy_mode == 1) {
            if (hdd_machines.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
                ImGui::TextWrapped("No REAL_HDD_BOOT machines available. Create one in + New Machine first.");
                ImGui::PopStyleColor();
            } else {
                if (m_import_target_machine_idx < 0 || m_import_target_machine_idx >= static_cast<int>(hdd_machines.size())) {
                    m_import_target_machine_idx = 0;
                }
                ImGui::SetNextItemWidth(300.0f);
                if (ImGui::BeginCombo("Target Machine",
                                      KioskDisplayText(hdd_machines[static_cast<size_t>(m_import_target_machine_idx)].display_name).c_str())) {
                    for (size_t i = 0; i < hdd_machines.size(); ++i) {
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(KioskDisplayText(hdd_machines[i].display_name).c_str(),
                                              static_cast<int>(i) == m_import_target_machine_idx)) {
                            m_import_target_machine_idx = static_cast<int>(i);
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
            }
        }

        // KioskUI::NewFrame() took any finished import before this frame's UI ran (the only
        // place results are taken, so no completion message can be lost to a second poll)
        if (!m_show_import_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        const bool importing_now = KioskUI::Core().library.IsImportInFlight(); // Until its result is taken

        if (importing_now) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::TextUnformatted("Importing archive in background... please wait.");
            ImGui::PopStyleColor();
        } else if (!m_import_status_msg.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::TextWrapped("%s", m_import_status_msg.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const bool can_import = !importing_now &&
                                (m_import_path_buf[0] != '\0') &&
                                (m_import_deploy_mode == 0 || !hdd_machines.empty());
        if (!can_import) ImGui::BeginDisabled();
        if (ImGui::Button("Start Import", ImVec2(140.0f, 32.0f))) {
            IngestOptions opts;
            opts.source_path = m_import_path_buf;
            opts.item_type = m_import_item_type.empty() ? "GAME" : m_import_item_type;
            opts.deploy_mode = (m_import_deploy_mode == 1)
                                   ? IngestDeployMode::HDD_INJECT
                                   : IngestDeployMode::APPLIANCE_CONTAINER;
            if (m_import_deploy_mode == 0 && m_import_archetype_idx > 0 && m_import_archetype_idx < 6) {
                opts.archetype_override = kImportArchIds[m_import_archetype_idx];
            }
            if (m_import_deploy_mode == 1 && !hdd_machines.empty()) {
                opts.target_machine_id = hdd_machines[static_cast<size_t>(m_import_target_machine_idx)].id;
            }
            m_import_status_msg.clear();
            if (!KioskUI::Core().library.StartImport(opts)) {
                m_import_status_msg = "Could not start the import (the background worker is unavailable).";
            }
        }
        if (!can_import) ImGui::EndDisabled();

        ImGui::SameLine();
        if (importing_now) ImGui::BeginDisabled();
        if (ImGui::Button("Cancel", ImVec2(100.0f, 32.0f))) {
            m_show_import_modal = false;
            m_show_file_picker = false;
            ImGui::CloseCurrentPopup();
        }
        if (importing_now) ImGui::EndDisabled();

        if (m_picker_target == FilePickerTarget::IMPORT_ARCHIVE) {
            RenderFilePickerModal();
        }
        ImGui::EndPopup();
    }
}

#endif // defined(C_KIOSK)
