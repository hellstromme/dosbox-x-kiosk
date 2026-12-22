#include "config.h"

#if defined(C_KIOSK)

// In-kiosk Dear ImGui file/folder picker (no OS dialogs).

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
#include "carousel_internal.h"
#include "../onscreen_keyboard.h"
#include "../../kiosk_frontend.h"
#include "../../services/job_worker.h"
#include "../../ingest/usb_bridge.h"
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

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <direct.h>
#else
#include <climits>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using kiosk_carousel::ToLowerCopy;

namespace {

#if defined(_WIN32)
std::wstring PickerUtf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string PickerWideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
#endif

bool PickerIsDirectory(const std::string& path) {
    if (path.empty()) return false;
#if defined(_WIN32)
    DWORD attr = GetFileAttributesW(PickerUtf8ToWide(path).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
    struct stat st;
    return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
}

std::string PickerGetCwd() {
#if defined(_WIN32)
    wchar_t buf[1024];
    DWORD n = GetCurrentDirectoryW(1024, buf);
    if (n > 0 && n < 1024) return PickerWideToUtf8(std::wstring(buf, n));
    return "C:\\";
#else
    char buf[1024];
    if (getcwd(buf, sizeof(buf)) != nullptr) return std::string(buf);
    return "/";
#endif
}

std::string PickerGetHomeDir() {
#if defined(_WIN32)
    const wchar_t* up = _wgetenv(L"USERPROFILE"); // Wide: the narrow value is in the ANSI code page
    if (up && *up) {
        const std::string utf8 = PickerWideToUtf8(up);
        if (!utf8.empty()) return utf8;
    }
    return PickerGetCwd();
#else
    const char* home = std::getenv("HOME");
    if (home && *home) return std::string(home);
    return "/";
#endif
}

std::string PickerNormalizeDir(const std::string& p) {
    if (p.empty()) return "";
    std::string out = p;
#if defined(_WIN32)
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '/') out[i] = '\\';
    }
    while (out.size() > 3 && out.back() == '\\') out.pop_back();
    if (out.size() == 2 && out[1] == ':') out.push_back('\\');
#else
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\\') out[i] = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
#endif
    return out;
}

std::string PickerParentDir(const std::string& p) {
    std::string np = PickerNormalizeDir(p);
    if (np.empty()) return "";
#if defined(_WIN32)
    // At drive root like "C:\", go up to Drive List ("")
    if (np.size() <= 3 && np.size() >= 2 && np[1] == ':') return "";
    size_t pos = np.find_last_of('\\');
    if (pos == std::string::npos) return "";
    if (pos == 2 && np[1] == ':') return np.substr(0, 3);
    return np.substr(0, pos);
#else
    if (np == "/") return "/";
    size_t pos = np.find_last_of('/');
    if (pos == std::string::npos || pos == 0) return "/";
    return np.substr(0, pos);
#endif
}

std::string PickerJoin(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
#if defined(_WIN32)
    if (dir.back() == '\\' || dir.back() == '/') return dir + name;
    return dir + "\\" + name;
#else
    if (dir.back() == '/') return dir + name;
    return dir + "/" + name;
#endif
}


std::string PickerFormatSize(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%u B", static_cast<unsigned int>(bytes));
    }
    return std::string(buf);
}

std::string NormalizePathKey(const std::string& p) {
    std::string out = PickerNormalizeDir(p);
#if defined(_WIN32)
    out = ToLowerCopy(out);
#endif
    return out;
}


} // anonymous namespace

void ViewCarousel::OpenHddImagePicker(const std::string& initial_path,
                                      std::function<void(const std::string&)> on_pick) {
    OpenFilePicker(initial_path, FilePickerTarget::HDD_IMAGE);
    m_picker_on_pick = std::move(on_pick);
}

void ViewCarousel::RenderHddImagePickerIfOpen() {
    if (m_show_file_picker && m_picker_target == FilePickerTarget::HDD_IMAGE) {
        RenderFilePickerModal();
    }
}

std::vector<std::string> ViewCarousel::FilePickerRootsFor(KioskHostProfile profile, const std::string& data_root) {
    std::vector<std::string> roots;
    if (profile == KioskHostProfile::APPLIANCE_KMSDRM) {
        std::string data = data_root; // A Linux path: only its trailing separators go
        while (data.size() > 1 && (data[data.size() - 1] == '/' || data[data.size() - 1] == '\\')) data.erase(data.size() - 1);
        if (!data.empty()) roots.push_back(data);
        // Where USB sticks are mounted: the same list the USB bridge watches
        const std::vector<std::string> usb = KioskUsbBridge::DefaultLinuxWatchRoots();
        roots.insert(roots.end(), usb.begin(), usb.end());
    }
    return roots;
}

namespace {
// The path the picker would open, with symlinks and ".." resolved; "" when it cannot be
// resolved (it does not exist), which no root contains
std::string PickerCanonicalPath(const std::string& path) {
#if defined(_WIN32)
    std::string norm = PickerNormalizeDir(path);
    wchar_t full[1024];
    const DWORD n = GetFullPathNameW(PickerUtf8ToWide(norm).c_str(), 1024, full, nullptr);
    if (n > 0 && n < 1024) norm = PickerNormalizeDir(PickerWideToUtf8(std::wstring(full, n)));
    return ToLowerCopy(norm);
#else
    // The exact name the listing opens: a backslash is an ordinary character in a POSIX name
    // (rewriting it could resolve a different, nonexistent path and fall back to plain text)
    char resolved[PATH_MAX];
    if (path.empty() || realpath(path.c_str(), resolved) == nullptr) return std::string();
    std::string out(resolved);
    while (out.size() > 1 && out[out.size() - 1] == '/') out.erase(out.size() - 1);
    return out;
#endif
}
} // anonymous namespace

bool ViewCarousel::FilePickerPathWithinRoots(const std::string& path, const std::vector<std::string>& roots) {
    if (roots.empty()) return true;
    if (path.empty()) return false;
    const std::string p = PickerCanonicalPath(path);
    if (p.empty()) return false;
#if defined(_WIN32)
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    for (size_t i = 0; i < roots.size(); ++i) {
        const std::string r = PickerCanonicalPath(roots[i]);
        if (r.empty()) continue;
        if (p == r) return true;
        const std::string prefix = (r[r.size() - 1] == sep) ? r : r + sep;
        if (p.compare(0, prefix.size(), prefix) == 0) return true;
    }
    return false;
}

void ViewCarousel::OpenFilePicker(const std::string& initial_dir, FilePickerTarget target) {
    m_picker_target = target;
    m_picker_on_pick = nullptr; // OpenHddImagePicker sets its own after this
    m_picker_roots = m_picker_roots_overridden
                         ? m_picker_roots_override
                         : FilePickerRootsFor(KioskHost::DetectHostProfile(), KioskHost::GetDataRootDir());
    m_picker_filter_ext = true;
    m_picker_multi_selected.clear();
    m_picker_status_msg.clear();

    std::string start_dir;
    if (!initial_dir.empty()) {
        std::string norm = PickerNormalizeDir(initial_dir);
        if (PickerIsDirectory(norm)) {
            start_dir = norm;
        } else if (norm.find_last_of("\\/") != std::string::npos) {
            std::string parent = PickerParentDir(norm);
            if (!parent.empty() && PickerIsDirectory(parent)) {
                start_dir = parent;
            }
        }
    }
    if (start_dir.empty()) {
        const std::string& remembered = (target == FilePickerTarget::MEDIA_POOL)  ? m_last_media_picker_dir
                                        : (target == FilePickerTarget::HDD_IMAGE) ? m_last_hdd_picker_dir
                                                                                  : m_last_import_picker_dir;
        if (!remembered.empty() && PickerIsDirectory(remembered)) {
            start_dir = remembered;
        }
    }
    if (start_dir.empty()) {
        start_dir = PickerGetCwd();
    }
    m_picker_current_dir = start_dir;
    m_picker_selected_idx = -1;
    RefreshFilePickerEntries();
    m_show_file_picker = true;
}

void ViewCarousel::RefreshFilePickerEntries() {
    m_picker_entries.clear();
    if (m_picker_status_msg.compare(0, 18, "No USB stick is mo") == 0) m_picker_status_msg.clear(); // Stale once the listing changes
    m_picker_selected_idx = -1;
    m_picker_multi_selected.clear();
    m_picker_truncated = false;

    // A limited picker never leaves its roots: anywhere else (Up from a root, a remembered or
    // typed folder, App Dir) shows the Locations list
    if (!m_picker_roots.empty() && !FilePickerPathWithinRoots(m_picker_current_dir, m_picker_roots)) {
        m_picker_current_dir.clear();
    }
    if (!m_picker_roots.empty() && m_picker_current_dir.empty()) {
        if (m_picker_target == FilePickerTarget::MEDIA_POOL) m_picker_group_buf[0] = '\0';
        for (size_t i = 0; i < m_picker_roots.size(); ++i) {
            if (!PickerIsDirectory(m_picker_roots[i])) continue; // No USB stick mounted yet
#if !defined(_WIN32)
            // The USB folder lists each mounted stick by name, so nobody has to know that sticks
            // live under /run/media/kiosk
            const std::vector<std::string> usb_roots = KioskUsbBridge::DefaultLinuxWatchRoots();
            if (std::find(usb_roots.begin(), usb_roots.end(), m_picker_roots[i]) != usb_roots.end()) {
                DIR* dir = opendir(m_picker_roots[i].c_str());
                if (dir != nullptr) {
                    std::vector<std::string> sticks;
                    while (const struct dirent* de = readdir(dir)) {
                        const std::string nm = de->d_name;
                        if (nm.empty() || nm[0] == '.') continue; // ".", "..", the helper's ".mounts"
                        const std::string full = PickerJoin(m_picker_roots[i], nm);
                        if (PickerIsDirectory(full)) sticks.push_back(nm);
                    }
                    closedir(dir);
                    std::sort(sticks.begin(), sticks.end());
                    for (size_t s = 0; s < sticks.size(); ++s) {
                        FilePickerEntry e;
                        e.name = "USB: " + sticks[s];
                        e.full_path = PickerJoin(m_picker_roots[i], sticks[s]);
                        e.is_dir = true;
                        m_picker_entries.push_back(e);
                    }
                }
                continue;
            }
#endif
            FilePickerEntry e;
            e.name = m_picker_roots[i];
            e.full_path = m_picker_roots[i];
            e.is_dir = true;
            m_picker_entries.push_back(e);
        }
#if !defined(_WIN32)
        static const char* const kNoUsbNotice =
            "No USB stick is mounted. Plug one in, wait for the toast, then reopen Browse.";
        if (m_picker_status_msg == kNoUsbNotice) m_picker_status_msg.clear(); // Re-derived from this listing
        if (m_picker_entries.size() <= 1 && m_picker_status_msg.empty()) {
            m_picker_status_msg = kNoUsbNotice;
        }
#endif
        return;
    }

    if (!m_picker_current_dir.empty()) {
        if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
            m_last_media_picker_dir = m_picker_current_dir;
            std::string derived = DiskCaddyView::DeriveDefaultMediaGroup(PickerJoin(m_picker_current_dir, "disk.img"));
            std::snprintf(m_picker_group_buf, sizeof(m_picker_group_buf), "%s", derived.c_str());
        } else if (m_picker_target == FilePickerTarget::HDD_IMAGE) {
            m_last_hdd_picker_dir = m_picker_current_dir;
        } else {
            m_last_import_picker_dir = m_picker_current_dir;
        }
    } else if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
        m_picker_group_buf[0] = '\0';
    }

#if defined(_WIN32)
    if (m_picker_current_dir.empty()) {
        // Drive root listing (C:\, D:\, ...)
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (mask & (1U << i)) {
                std::string drv;
                drv.push_back(static_cast<char>('A' + i));
                drv += ":\\";
                FilePickerEntry e;
                e.name = drv;
                e.full_path = drv;
                e.is_dir = true;
                m_picker_entries.push_back(e);
            }
        }
        return;
    }

#else
    if (m_picker_current_dir.empty()) {
        m_picker_current_dir = "/";
    }
#endif
    ListFilePickerDirectory(m_picker_current_dir, m_picker_target,
                            m_picker_filter_ext || m_picker_target == FilePickerTarget::HDD_IMAGE,
                            kMaxPickerEntries, m_picker_entries, m_picker_truncated);

    std::sort(m_picker_entries.begin(), m_picker_entries.end(),
              [](const FilePickerEntry& a, const FilePickerEntry& b) {
                  if (a.is_dir != b.is_dir) return a.is_dir;
                  return ToLowerCopy(a.name) < ToLowerCopy(b.name);
              });
}

void ViewCarousel::ListFilePickerDirectory(const std::string& dir, FilePickerTarget target, bool filter_on,
                                           size_t max_entries, std::vector<FilePickerEntry>& out, bool& truncated) {
    out.clear();
    truncated = false;
    if (dir.empty()) return;
    // Folders come first under the cap, so a crowded folder never hides the way into a subfolder
    std::vector<FilePickerEntry> dirs;
    std::vector<FilePickerEntry> files;
    auto keep = [&](const FilePickerEntry& e) {
        std::vector<FilePickerEntry>& bucket = e.is_dir ? dirs : files;
        if (bucket.size() < max_entries) {
            bucket.push_back(e);
        } else {
            truncated = true;
        }
    };
    // Folders fill the listing first: once they reach the cap, nothing read later can show, so the
    // scan stops at the next eligible entry, which is the one left out (an exact fit is not truncated)
    auto full = [&]() { return dirs.size() >= max_entries; };
    auto finish = [&]() {
        out.swap(dirs);
        for (size_t i = 0; i < files.size(); ++i) {
            if (out.size() >= max_entries) {
                truncated = true;
                break;
            }
            out.push_back(files[i]);
        }
    };
#if defined(_WIN32)
    std::wstring pattern = PickerUtf8ToWide(PickerJoin(dir, "*"));
    WIN32_FIND_DATAW ffd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &ffd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string name = PickerWideToUtf8(ffd.cFileName);
        if (name == "." || name == "..") continue;
        const bool is_dir = ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
        if (!is_dir && filter_on && !MatchesFilePickerFilter(name, target)) continue;
        if (full()) {
            truncated = true;
            break;
        }
        FilePickerEntry e;
        e.name = name;
        e.full_path = PickerJoin(dir, name);
        e.is_dir = is_dir;
        ULARGE_INTEGER sz;
        sz.LowPart = ffd.nFileSizeLow;
        sz.HighPart = ffd.nFileSizeHigh;
        e.size_bytes = is_dir ? 0ULL : sz.QuadPart; // The find data has it: no extra call
        keep(e);
    } while (FindNextFileW(h, &ffd));
    FindClose(h);
    finish();
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        const std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        const std::string full_path = PickerJoin(dir, name);
        bool is_dir = false;
        bool type_known = false;
#if defined(_DIRENT_HAVE_D_TYPE) || defined(DT_DIR)
        if (ent->d_type == DT_DIR) {
            is_dir = true;
            type_known = true;
        } else if (ent->d_type == DT_REG) {
            type_known = true;
        } else if (ent->d_type != DT_LNK && ent->d_type != DT_UNKNOWN) {
            continue; // Sockets, devices, FIFOs: nothing to pick
        }
#endif
        struct stat st;
        bool have_stat = false;
        if (!type_known) {
            // A symlink (to a folder or a file) or a file system without d_type
            if (stat(full_path.c_str(), &st) != 0) continue;
            have_stat = true;
            is_dir = S_ISDIR(st.st_mode);
            if (!is_dir && !S_ISREG(st.st_mode)) continue;
        }
        if (!is_dir && filter_on && !MatchesFilePickerFilter(name, target)) continue;
        if ((is_dir ? dirs : files).size() >= max_entries || full()) {
            truncated = true; // That bucket is full: no stat for an entry that is not listed
            if (full()) break;
            continue;
        }
        FilePickerEntry e;
        e.name = name;
        e.full_path = full_path;
        e.is_dir = is_dir;
        if (!is_dir) {
            // Only listed files are stat()ed, for the size column
            if (have_stat || stat(full_path.c_str(), &st) == 0) e.size_bytes = static_cast<uint64_t>(st.st_size);
        }
        keep(e);
    }
    closedir(d);
    finish();
#endif
}

bool ViewCarousel::StartMediaBatchAdd(const std::vector<std::string>& paths, const std::string& media_group) {
    if (paths.empty() || IsMediaBatchAddInFlight()) return false;
    const KioskContext& core = KioskUI::Core();
    KioskDatabase& db = core.db;
    const KioskUsbBridge& usb = core.usb;
    std::shared_ptr<std::atomic<int>> remaining = m_media_batch_remaining;
    remaining->store(static_cast<int>(paths.size()));
    // The core owns the worker and joins it before the database and USB bridge go, so the
    // references outlive the job (ADR 0002)
    KioskJobWorker& jobs = core.jobs;
    const bool queued = jobs.Submit("media-pool-batch-add", [&db, &usb, &jobs, paths, media_group, remaining]() {
        // Whatever happens (the worker swallows exceptions), the picker leaves "Adding..."
        struct ClearOnExit {
            std::shared_ptr<std::atomic<int>> r;
            ~ClearOnExit() { r->store(0); }
        } clear_on_exit{remaining};
        try {
            int added = 0, already = 0, failed = 0, not_saved = 0;
            for (size_t i = 0; i < paths.size(); ++i) {
                if (jobs.IsStopping()) return; // Shutting down: what is added stays, the rest waits
                remaining->store(static_cast<int>(paths.size() - i));
                std::string label;
                const MediaAddStatus st = AddMediaFileToPool(db, usb, paths[i], label, media_group);
                if (st == MediaAddStatus::ADDED) ++added;
                else if (st == MediaAddStatus::ALREADY_EXISTS) ++already;
                else if (st == MediaAddStatus::NOT_SAVED) ++not_saved;
                else ++failed;
            }
            KioskNotices::Post(DescribeMediaBatchAdd(added, already, failed, paths.size(), not_saved));
        } catch (...) {
            KioskNotices::Post("Adding the disk images stopped with an error.");
        }
    }, KioskJobWorker::JobKind::MUST_FINISH);
    if (!queued) remaining->store(0);
    return queued;
}

void ViewCarousel::RenderFilePickerModal() {
    const bool is_media_mode = (m_picker_target == FilePickerTarget::MEDIA_POOL);
    const bool is_hdd_mode = (m_picker_target == FilePickerTarget::HDD_IMAGE);
    const char* popup_id = is_media_mode ? "Add Disk Images to Media Pool###KioskFilePickerModal"
                           : is_hdd_mode ? "Select Hard Disk Image###KioskFilePickerModal"
                                         : "Select Archive or Folder###KioskFilePickerModal";
    if (m_show_file_picker && !ImGui::IsPopupOpen(popup_id)) {
        ImGui::OpenPopup(popup_id);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(680.0f, (std::max)(380.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(470.0f, (std::max)(310.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    auto apply_picked_path = [&](const std::string& picked, bool is_folder) {
        if (is_hdd_mode) {
            if (is_folder || !MatchesFilePickerFilter(picked, FilePickerTarget::HDD_IMAGE)) {
                m_picker_status_msg = "Choose a .img, .vhd or .ima hard disk image.";
                return; // The picker stays open
            }
            // Hand the file to the wizard; the callback is spent once used
            std::function<void(const std::string&)> on_pick = std::move(m_picker_on_pick);
            m_picker_on_pick = nullptr;
            if (on_pick) on_pick(picked);
            return;
        }
        if (picked.size() >= sizeof(m_import_path_buf)) {
            m_import_status_msg = is_folder
                                      ? "Selected folder path exceeds maximum supported length."
                                      : "Selected path exceeds maximum supported length.";
        } else {
            std::snprintf(m_import_path_buf, sizeof(m_import_path_buf), "%s", picked.c_str());
            m_import_status_msg.clear();
        }
    };

    // Inspecting and inserting runs on the job worker; its toast arrives as a notice
    auto add_media_batch = [&](const std::vector<std::string>& paths) {
        if (paths.empty() || IsMediaBatchAddInFlight()) return;
        if (StartMediaBatchAdd(paths, std::string(m_picker_group_buf))) {
            m_picker_status_msg.clear();
            m_picker_multi_selected.clear();
        } else {
            m_picker_status_msg = "Could not start adding the images.";
        }
    };
    const bool batch_running = IsMediaBatchAddInFlight();
    std::string status_line = m_picker_status_msg;
    if (batch_running) {
        const int n = m_media_batch_remaining->load();
        char adding[64];
        std::snprintf(adding, sizeof(adding), "Adding %d image%s...", n, n == 1 ? "" : "s");
        status_line = adding;
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(popup_id, &m_show_file_picker, flags)) {
        if (!m_show_file_picker) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        const KioskThemePalette& pal = ui.GetThemePalette();

        // Build lookup set of paths already in Global Media Pool (zero SQLite queries — uses cache)
        std::set<std::string> existing_pool_paths;
        if (is_media_mode) {
            const std::vector<MediaPoolRecord>& pool = ui.GetCachedMedia();
            for (size_t i = 0; i < pool.size(); ++i) {
                existing_pool_paths.insert(NormalizePathKey(pool[i].file_path));
            }
        }

        // Top navigation bar
        const bool limited = !m_picker_roots.empty();
        if (ImGui::Button("Up (..)")) {
            m_picker_current_dir = PickerParentDir(m_picker_current_dir); // A limited picker stops at Locations
            RefreshFilePickerEntries();
        }
        ImGui::SameLine();
        if (limited) {
            // The appliance: its data folder and USB sticks only (F20)
            if (ImGui::Button("Locations")) {
                m_picker_current_dir.clear();
                RefreshFilePickerEntries();
            }
        } else {
#if defined(_WIN32)
            if (ImGui::Button("Drives")) {
                m_picker_current_dir.clear();
                RefreshFilePickerEntries();
            }
#else
            if (ImGui::Button("/")) {
                m_picker_current_dir = "/";
                RefreshFilePickerEntries();
            }
#endif
            ImGui::SameLine();
            if (ImGui::Button("Home")) {
                m_picker_current_dir = PickerGetHomeDir();
                RefreshFilePickerEntries();
            }
            ImGui::SameLine();
            if (ImGui::Button("App Dir")) {
                m_picker_current_dir = PickerGetCwd();
                RefreshFilePickerEntries();
            }
        }
        ImGui::SameLine();
        if (!is_hdd_mode) { // A hard disk image must be one: its filter cannot be turned off
            const char* filter_label = is_media_mode ? "Disk images only" : ".exe / .zip only";
            if (ImGui::Checkbox(filter_label, &m_picker_filter_ext)) {
                RefreshFilePickerEntries();
            }
        }

        ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
        ImGui::TextWrapped("Location: %s", !m_picker_current_dir.empty() ? m_picker_current_dir.c_str()
                                           : limited                     ? "(Locations)"
                                                                         : "(Drives)");
        ImGui::PopStyleColor();
        if (is_media_mode) {
            const std::string cur_folder_hint =
                m_picker_current_dir.empty()
                    ? ""
                    : DiskCaddyView::DeriveDefaultMediaGroup(PickerJoin(m_picker_current_dir, "disk.img"));
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Set / Group:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f);
            KioskInputTextWithHint("##PickerMediaGroup", "e.g. MS-DOS 6.22, WordPerfect51...", m_picker_group_buf, sizeof(m_picker_group_buf));
            ImGui::SameLine();
            RenderGroupPickerCombo("##PickerGroupPick", m_picker_group_buf, sizeof(m_picker_group_buf), cur_folder_hint);
        }
        ImGui::Separator();

        // Count addable (not-yet-in-pool) files in the current directory for media mode
        std::vector<std::string> addable_files_in_dir;
        if (is_media_mode) {
            for (size_t i = 0; i < m_picker_entries.size(); ++i) {
                if (!m_picker_entries[i].is_dir &&
                    existing_pool_paths.find(NormalizePathKey(m_picker_entries[i].full_path)) == existing_pool_paths.end()) {
                    addable_files_in_dir.push_back(m_picker_entries[i].full_path);
                }
            }
        }

        // Scrollable directory / file listing
        const float footer_reserve = status_line.empty() ? 48.0f : 72.0f;
        const float list_h = (std::max)(120.0f, ImGui::GetContentRegionAvail().y - footer_reserve);
        const int col_count = is_media_mode ? 4 : 3;
        if (ImGui::BeginTable("##KioskFilePickerTable", col_count,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                              ImVec2(-1.0f, list_h))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            if (is_media_mode) {
                ImGui::TableSetupColumn("Sel", ImGuiTableColumnFlags_WidthFixed, 34.0f);
            }
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 84.0f);
            ImGui::TableHeadersRow();

            int navigate_idx = -1;
            int pick_file_idx = -1;

            for (size_t i = 0; i < m_picker_entries.size(); ++i) {
                const FilePickerEntry& entry = m_picker_entries[i];
                const bool in_pool = is_media_mode && !entry.is_dir &&
                                     (existing_pool_paths.find(NormalizePathKey(entry.full_path)) != existing_pool_paths.end());
                ImGui::TableNextRow();
                int col = 0;

                if (is_media_mode) {
                    ImGui::TableSetColumnIndex(col++);
                    if (!entry.is_dir) {
                        const bool checked = (m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end());
                        ImGui::PushStyleColor(ImGuiCol_Text, checked ? pal.accent : pal.text_muted);
                        ImGui::TextUnformatted(checked ? "[x]" : "[ ]");
                        ImGui::PopStyleColor();
                    }
                }

                ImGui::TableSetColumnIndex(col++);

                const char* badge = "[FILE]";
                if (entry.is_dir) {
                    badge = "[DIR]";
                } else {
                    std::string low = ToLowerCopy(entry.name);
                    if (low.size() >= 4) {
                        std::string ext = low.substr(low.size() - 4);
                        if (ext == ".zip")      badge = "[ZIP]";
                        else if (ext == ".exe") badge = "[EXE]";
                        else if (ext == ".iso") badge = "[ISO]";
                        else if (ext == ".cue") badge = "[CUE]";
                        else if (ext == ".bin") badge = "[BIN]";
                        else if (ext == ".img") badge = "[IMG]";
                        else if (ext == ".ima") badge = "[IMA]";
                        else if (ext == ".vfd") badge = "[VFD]";
                        else if (ext == ".flp") badge = "[FLP]";
                    }
                }

                const bool is_sel = is_media_mode
                                        ? ((!entry.is_dir && m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end()) ||
                                           (entry.is_dir && static_cast<int>(i) == m_picker_selected_idx))
                                        : (static_cast<int>(i) == m_picker_selected_idx);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(badge, is_sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    m_picker_selected_idx = static_cast<int>(i);
                    if (ImGui::IsMouseDoubleClicked(0)) {
                        if (entry.is_dir) {
                            navigate_idx = static_cast<int>(i);
                        } else {
                            pick_file_idx = static_cast<int>(i);
                        }
                    } else if (is_media_mode && !entry.is_dir) {
                        if (m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end()) {
                            m_picker_multi_selected.erase(entry.full_path);
                        } else {
                            m_picker_multi_selected.insert(entry.full_path);
                        }
                    }
                }
                ImGui::PopID();

                ImGui::TableSetColumnIndex(col++);
                if (in_pool) {
                    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
                    ImGui::Text("%s  [IN POOL]", entry.name.c_str());
                    ImGui::PopStyleColor();
                } else {
                    ImGui::TextUnformatted(entry.name.c_str());
                }

                ImGui::TableSetColumnIndex(col++);
                if (!entry.is_dir) {
                    std::string sz_str = PickerFormatSize(entry.size_bytes);
                    ImGui::TextUnformatted(sz_str.c_str());
                } else {
                    ImGui::TextUnformatted("--");
                }
            }
            if (m_picker_truncated) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(is_media_mode ? 2 : 1);
                ImGui::TextDisabled("(more entries not shown)");
            }
            ImGui::EndTable();

            if (navigate_idx >= 0) {
                m_picker_current_dir = m_picker_entries[static_cast<size_t>(navigate_idx)].full_path;
                RefreshFilePickerEntries();
            } else if (pick_file_idx >= 0) {
                const std::string picked = m_picker_entries[static_cast<size_t>(pick_file_idx)].full_path;
                if (is_media_mode) {
                    std::vector<std::string> single(1, picked);
                    add_media_batch(single);
                } else {
                    apply_picked_path(picked, false);
                    if (!is_hdd_mode || !m_picker_on_pick) { // A refused HDD pick keeps the picker open
                        m_show_file_picker = false;
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
        }

        if (!status_line.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::TextUnformatted(status_line.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Separator();
        ImGui::Spacing();

        const bool has_sel = (m_picker_selected_idx >= 0 &&
                              m_picker_selected_idx < static_cast<int>(m_picker_entries.size()));
        const bool sel_is_dir = has_sel && m_picker_entries[static_cast<size_t>(m_picker_selected_idx)].is_dir;

        if (is_media_mode) {
            if (sel_is_dir && m_picker_multi_selected.empty()) {
                if (ImGui::Button("Open Folder", ImVec2(120.0f, 30.0f))) {
                    m_picker_current_dir = m_picker_entries[static_cast<size_t>(m_picker_selected_idx)].full_path;
                    RefreshFilePickerEntries();
                }
            } else {
                const int sel_count = static_cast<int>(m_picker_multi_selected.size());
                char add_btn[48];
                if (sel_count > 0) {
                    std::snprintf(add_btn, sizeof(add_btn), "Add Selected (%d)", sel_count);
                } else {
                    std::snprintf(add_btn, sizeof(add_btn), "Add Selected");
                }
                const bool add_disabled = sel_count == 0 || batch_running; // One batch at a time
                if (add_disabled) ImGui::BeginDisabled();
                if (ImGui::Button(add_btn, ImVec2(145.0f, 30.0f))) {
                    std::vector<std::string> batch(m_picker_multi_selected.begin(), m_picker_multi_selected.end());
                    add_media_batch(batch);
                }
                if (add_disabled) ImGui::EndDisabled();
            }

            ImGui::SameLine();
            const bool can_select_all = !addable_files_in_dir.empty();
            if (!can_select_all && m_picker_multi_selected.empty()) ImGui::BeginDisabled();
            if (m_picker_multi_selected.size() == addable_files_in_dir.size() && !m_picker_multi_selected.empty()) {
                if (ImGui::Button("Clear Sel", ImVec2(95.0f, 30.0f))) {
                    m_picker_multi_selected.clear();
                }
            } else {
                if (ImGui::Button("Select All", ImVec2(95.0f, 30.0f))) {
                    m_picker_multi_selected.clear();
                    for (size_t i = 0; i < addable_files_in_dir.size(); ++i) {
                        m_picker_multi_selected.insert(addable_files_in_dir[i]);
                    }
                }
            }
            if (!can_select_all && m_picker_multi_selected.empty()) ImGui::EndDisabled();

            ImGui::SameLine();
            char add_all_btn[64];
            std::snprintf(add_all_btn, sizeof(add_all_btn), "Add All in Folder (%u)",
                          static_cast<unsigned int>(addable_files_in_dir.size()));
            const bool add_all_disabled = addable_files_in_dir.empty() || batch_running;
            if (add_all_disabled) ImGui::BeginDisabled();
            if (ImGui::Button(add_all_btn, ImVec2(180.0f, 30.0f))) {
                add_media_batch(addable_files_in_dir);
            }
            if (add_all_disabled) ImGui::EndDisabled();

            ImGui::SameLine();
            if (ImGui::Button("Done", ImVec2(85.0f, 30.0f))) {
                m_show_file_picker = false;
                ImGui::CloseCurrentPopup();
            }
        } else {
            if (!has_sel) ImGui::BeginDisabled();
            if (ImGui::Button(sel_is_dir ? "Open Folder" : "Select File", ImVec2(120.0f, 30.0f))) {
                const FilePickerEntry& chosen = m_picker_entries[static_cast<size_t>(m_picker_selected_idx)];
                if (chosen.is_dir) {
                    m_picker_current_dir = chosen.full_path;
                    RefreshFilePickerEntries();
                } else {
                    apply_picked_path(chosen.full_path, false);
                    if (!is_hdd_mode || !m_picker_on_pick) { // A refused HDD pick keeps the picker open
                        m_show_file_picker = false;
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
            if (!has_sel) ImGui::EndDisabled();

            if (!is_hdd_mode) { // A hard disk image is a file
                ImGui::SameLine();
                const bool can_use_folder = !m_picker_current_dir.empty();
                if (!can_use_folder) ImGui::BeginDisabled();
                if (ImGui::Button("Use This Folder", ImVec2(135.0f, 30.0f))) {
                    apply_picked_path(m_picker_current_dir, true);
                    m_show_file_picker = false;
                    ImGui::CloseCurrentPopup();
                }
                if (!can_use_folder) ImGui::EndDisabled();
            }

            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(95.0f, 30.0f))) {
                m_show_file_picker = false;
                ImGui::CloseCurrentPopup();
            }
        }

        ImGui::EndPopup();
    }
}

#endif // defined(C_KIOSK)
