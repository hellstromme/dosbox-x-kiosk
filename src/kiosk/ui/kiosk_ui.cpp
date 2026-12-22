#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_ui.h"
#include "input_router.h"
#include "view_watchdog.h"
#include "view_carousel.h"
#include "view_wizard.h"
#include "runtime_overlay.h"
#include "confirm_modal.h"
#include "onscreen_keyboard.h"
#include "ui_label.h"
#include "font_open_sans.h"
#include "../kiosk_main.h"
#include "../kiosk_context.h"
#include "../kiosk_db.h"
#include "../kiosk_frontend.h"
#include "../kiosk_host.h"
#include "../machine/config_synthesizer.h"
#include "../ingest/usb_bridge.h"
#include "logging.h"
#include "imgui.h"
#include "imgui_internal.h" // ImGui::FindWindowByName: has the toast window been measured?
#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_opengl3.h"
#include "SDL.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif

extern bool Kiosk_IsPreBootFullscreen(void);
extern void Kiosk_TogglePreBootFullscreen(void);

namespace {

// "Restart Kiosk" on the appliance (its service starts it again), "Exit to Desktop" elsewhere
const KioskExitWording& ExitWording() {
    static const KioskExitWording wording = KioskExitWordingFor(KioskHost::DetectHostProfile());
    return wording;
}

// Asks before leaving the kiosk; the footer and Settings both use it
void AskToExitKiosk() {
    const KioskExitWording& w = ExitWording();
    KioskConfirmModal::GetInstance().Open(w.action, w.body, w.action, []() {
        KioskUI::GetInstance().GetManager().RequestApplianceExit();
    });
}

// Whether the innermost open popup is a modal (a kiosk dialog) rather than a combo list or menu.
// A popup opened this frame has no window yet; it counts as not modal, so back is left to ImGui.
bool IsTopPopupModal() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (g.OpenPopupStack.Size == 0) return false;
    const ImGuiWindow* window = g.OpenPopupStack.back().Window;
    return window != nullptr && (window->Flags & ImGuiWindowFlags_Modal) != 0;
}

} // anonymous namespace

KioskUI& KioskUI::GetInstance() {
    static KioskUI instance;
    return instance;
}

KioskUI::KioskUI() {
    ApplyTheme("crt_amber");
}

KioskUI::~KioskUI() {
    Shutdown();
}

void KioskUI::ApplyTheme(const std::string& theme_name) {
    if (theme_name == "crt_green") {
        m_theme.name         = "crt_green";
        m_theme.accent       = ImVec4(0.22f, 0.92f, 0.42f, 1.00f);
        m_theme.accent_dim   = ImVec4(0.10f, 0.30f, 0.16f, 0.92f);
        m_theme.bg_dark      = ImVec4(0.04f, 0.07f, 0.05f, 1.00f);
        m_theme.card_bg      = ImVec4(0.08f, 0.12f, 0.09f, 0.96f);
        m_theme.card_border  = ImVec4(0.18f, 0.42f, 0.24f, 1.00f);
        m_theme.text_primary = ImVec4(0.90f, 0.98f, 0.92f, 1.00f);
        m_theme.text_muted   = ImVec4(0.56f, 0.72f, 0.60f, 1.00f);
    } else if (theme_name == "classic_blue") {
        m_theme.name         = "classic_blue";
        m_theme.accent       = ImVec4(0.32f, 0.68f, 1.00f, 1.00f);
        m_theme.accent_dim   = ImVec4(0.14f, 0.28f, 0.48f, 0.92f);
        m_theme.bg_dark      = ImVec4(0.05f, 0.08f, 0.14f, 1.00f);
        m_theme.card_bg      = ImVec4(0.09f, 0.13f, 0.22f, 0.96f);
        m_theme.card_border  = ImVec4(0.22f, 0.38f, 0.62f, 1.00f);
        m_theme.text_primary = ImVec4(0.92f, 0.96f, 1.00f, 1.00f);
        m_theme.text_muted   = ImVec4(0.60f, 0.70f, 0.84f, 1.00f);
    } else {
        // Default: crt_amber
        m_theme.name         = "crt_amber";
        m_theme.accent       = ImVec4(1.00f, 0.69f, 0.12f, 1.00f);
        m_theme.accent_dim   = ImVec4(0.38f, 0.24f, 0.06f, 0.92f);
        m_theme.bg_dark      = ImVec4(0.06f, 0.05f, 0.04f, 1.00f);
        m_theme.card_bg      = ImVec4(0.11f, 0.10f, 0.09f, 0.96f);
        m_theme.card_border  = ImVec4(0.36f, 0.28f, 0.16f, 1.00f);
        m_theme.text_primary = ImVec4(0.98f, 0.94f, 0.86f, 1.00f);
        m_theme.text_muted   = ImVec4(0.72f, 0.65f, 0.54f, 1.00f);
    }

    if (m_context_initialized) {
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 6.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.TabRounding = 4.0f;
        style.Colors[ImGuiCol_WindowBg]        = m_theme.bg_dark;
        style.Colors[ImGuiCol_ChildBg]         = m_theme.card_bg;
        style.Colors[ImGuiCol_Border]          = m_theme.card_border;
        style.Colors[ImGuiCol_Text]            = m_theme.text_primary;
        style.Colors[ImGuiCol_Button]          = m_theme.accent_dim;
        style.Colors[ImGuiCol_ButtonHovered]   = m_theme.accent;
        style.Colors[ImGuiCol_ButtonActive]    = m_theme.accent;
        style.Colors[ImGuiCol_Header]          = m_theme.accent_dim;
        style.Colors[ImGuiCol_HeaderHovered]   = m_theme.accent;
        style.Colors[ImGuiCol_CheckMark]       = m_theme.accent;
        style.Colors[ImGuiCol_SliderGrab]      = m_theme.accent;
        style.Colors[ImGuiCol_FrameBg]         = ImVec4(0.14f, 0.14f, 0.16f, 0.95f);
        style.Colors[ImGuiCol_FrameBgHovered]  = m_theme.accent_dim;
    }
}

bool KioskUI::InitializeContext() {
    // Keeps the manager already attached (Initialize / InitializeBackend call this)
    return InitializeContext(m_manager ? *m_manager : KioskManager::GetInstance());
}

// Not for static teardown: m_manager may be the process-wide manager, and the fallback would
// re-enter its destroyed singleton. Nothing reaches here then (~KioskManager detaches the
// frontend first, and ~KioskUI -> Shutdown() never asks for the manager).
KioskManager& KioskUI::GetManager() const {
    return m_manager ? *m_manager : KioskManager::GetInstance();
}

const KioskContext& KioskUI::GetCoreContext() const {
    return GetManager().GetContext();
}

KioskManager& KioskUI::Manager() {
    return GetInstance().GetManager();
}

const KioskContext& KioskUI::Core() {
    return GetInstance().GetCoreContext();
}

bool KioskUI::SaveConfig(const KioskConfigRecord& cfg) {
    KioskManager& mgr = GetManager();
    KioskConfigRecord stored = cfg;
    stored.overlay_hotkey = KioskManager::NormalizeOverlayHotkey(cfg.overlay_hotkey);
    if (stored.overlay_hotkey.empty()) {
        if (cfg.overlay_hotkey != m_cached_config.overlay_hotkey) return false;
        stored.overlay_hotkey = cfg.overlay_hotkey; // Unchanged: Settings offers the repair
    }
    if (!mgr.GetContext().db.UpdateConfig(stored)) return false;
    mgr.ReloadConfig();
    InvalidateCatalogCache();
    return true;
}

bool KioskUI::InitializeContext(KioskManager& manager) {
    if (m_manager != &manager) {
        // The staleness checks compare generation sums, which cannot tell two databases apart, so
        // forget what was loaded from the old manager's core: no sum is 0 (the local counters
        // start at 1), and no config generation reaches UINT64_MAX
        m_manager = &manager;
        m_loaded_generation = 0;
        m_loaded_config_generation = UINT64_MAX;
        m_settings_draft_loaded = false;
        InvalidateCatalogCache();
        ViewWatchdog::GetInstance().ForgetPreview();
        // Open modals and the wizard draft hold ids (targets, caddy bindings, OS, installer
        // media) from the old core's database; none may be applied to the new one. (Two managers
        // on one core also reset here: harmless, and only tests build a second manager.)
        ViewCarousel::GetInstance().ResetTransientModals();
        ViewWizard::GetInstance().Reset();
    }
    if (m_context_initialized) return true;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.IniFilename = nullptr; // Do not pollute working directory with imgui.ini

    // Open Sans, embedded (the atlas keeps a pointer to the static array, it does not copy or
    // free it). ImGui sizes it on demand: PushFont(nullptr, size) needs no extra atlas entries.
    ImFontConfig font_cfg;
    font_cfg.FontDataOwnedByAtlas = false;
    std::snprintf(font_cfg.Name, sizeof(font_cfg.Name), "%s", "Open Sans Regular");
    if (!io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kOpenSansRegularTtf),
                                        static_cast<int>(kOpenSansRegularTtfSize), kBaseFontSize, &font_cfg)) {
        LOG_MSG("KIOSK: Could not load the embedded UI font; using ImGui's default font");
    }

    ImGui::StyleColorsDark();
    ImGui::GetStyle().FontSizeBase = kBaseFontSize;
    m_ui_scale = 1.0f;
    m_context_initialized = true;
    ApplyTheme(m_theme.name);

    LOG_MSG("KIOSK: Dear ImGui context initialized successfully (v%s)", IMGUI_VERSION);
    return true;
}

bool KioskUI::InitializeBackend(SDL_Window* window, void* gl_context) {
    if (!m_context_initialized) {
        if (!InitializeContext()) return false;
    }
    if (m_backend_initialized) return true;

    if (!window || !gl_context) {
        LOG_MSG("KIOSK: Cannot initialize UI backends without window and GL context");
        return false;
    }

    if (!ImGui_ImplSDL2_InitForOpenGL(window, gl_context)) {
        LOG_MSG("KIOSK: ImGui_ImplSDL2_InitForOpenGL failed");
        return false;
    }

    // Pass nullptr to allow auto-detection of GLSL version across desktop GL and GLES
    if (!ImGui_ImplOpenGL3_Init(nullptr)) {
        LOG_MSG("KIOSK: ImGui_ImplOpenGL3_Init failed");
        ImGui_ImplSDL2_Shutdown();
        return false;
    }

    m_window = window;
    m_backend_initialized = true;
    // Mirrors imgui_impl_sdl2.cpp's capture_and_global_state_whitelist: only these drivers report
    // the global mouse position (Wayland and rpi do not), so only on them does the backend's
    // unfocused-mouse fallback run and need converting to logical pixels
    m_backend_uses_global_mouse = false;
    const char* const video_driver = SDL_GetCurrentVideoDriver();
    static const char* const kGlobalMouseDrivers[] = {"windows", "cocoa", "x11", "DIVE", "VMAN"};
    for (size_t i = 0; video_driver && i < sizeof(kGlobalMouseDrivers) / sizeof(kGlobalMouseDrivers[0]); ++i) {
        if (strncmp(video_driver, kGlobalMouseDrivers[i], strlen(kGlobalMouseDrivers[i])) == 0) {
            m_backend_uses_global_mouse = true;
        }
    }
    LOG_MSG("KIOSK: Dear ImGui SDL2/OpenGL backends initialized successfully");
    return true;
}

bool KioskUI::Initialize(SDL_Window* window, void* gl_context) {
    if (!InitializeContext()) return false;
    if (window && gl_context) {
        return InitializeBackend(window, gl_context);
    }
    return true;
}

void KioskUI::ShutdownBackend() {
    if (m_backend_initialized) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        m_backend_initialized = false;
        m_backend_uses_global_mouse = false;
        m_window = nullptr;
    }
}

void KioskUI::Shutdown() {
    ShutdownBackend();
    KioskOnScreenKeyboard::GetInstance().Reset(); // Its popup goes with the context
    m_manager = nullptr; // The manager may go away now; the next attach resets the views
    if (m_context_initialized) {
        ImGui::DestroyContext();
        m_context_initialized = false;
        m_loaded_generation = 0;
        m_cache_generation.fetch_add(1, std::memory_order_acq_rel);
        m_settings_draft_loaded = false;
        m_ui_scale = 1.0f;
        m_headless_window_size = ImVec2(0.0f, 0.0f);
        m_cached_items.clear();
        m_cached_machines.clear();
        m_cached_os_dists.clear();
        m_cached_media.clear();
        LOG_MSG("KIOSK: Dear ImGui shutdown completed.");
    }
}

constexpr float KioskUI::kDesignHeight;
constexpr float KioskUI::kMaxUiScale;
constexpr float KioskUI::kBaseFontSize;

void KioskUI::ApplyUiScale(const ImVec2& window_size, const ImVec2& framebuffer_scale) {
    // Lay out at window_size / scale and render that at framebuffer_scale * scale: every size,
    // padding and font grows together, and fonts are rasterized at the final pixel density
    ImGuiIO& io = ImGui::GetIO();
    m_ui_scale = UiScaleForHeight(window_size.y);
    io.DisplaySize = ImVec2(window_size.x / m_ui_scale, window_size.y / m_ui_scale);
    io.DisplayFramebufferScale = ImVec2(framebuffer_scale.x * m_ui_scale, framebuffer_scale.y * m_ui_scale);
}

float KioskUI::UiScaleForHeight(float window_height) {
    if (!(window_height > kDesignHeight)) return 1.0f; // Also NaN / unset
    return std::min(window_height / kDesignHeight, kMaxUiScale);
}

void KioskUI::ScaleMouseEventForUi(SDL_Event& event, float scale) {
    if (event.type != SDL_MOUSEMOTION || !(scale > 0.0f) || scale == 1.0f) return;
    event.motion.x = static_cast<Sint32>(std::floor(static_cast<float>(event.motion.x) / scale));
    event.motion.y = static_cast<Sint32>(std::floor(static_cast<float>(event.motion.y) / scale));
    event.motion.xrel = static_cast<Sint32>(std::floor(static_cast<float>(event.motion.xrel) / scale));
    event.motion.yrel = static_cast<Sint32>(std::floor(static_cast<float>(event.motion.yrel) / scale));
}

bool KioskUI::ProcessEvent(const SDL_Event* event) {
    if (!event) return false;
    bool handled = false;
    if (m_backend_initialized && m_window) {
        if (event->type == SDL_MOUSEMOTION && m_ui_scale != 1.0f) {
            SDL_Event scaled = *event;
            ScaleMouseEventForUi(scaled, m_ui_scale);
            handled = ImGui_ImplSDL2_ProcessEvent(&scaled);
        } else {
            handled = ImGui_ImplSDL2_ProcessEvent(event);
        }
    }

    if (GetManager().GetState() == KioskState::STATE_SHELL_INTERACTIVE) {
        const bool want_text = m_context_initialized ? ImGui::GetIO().WantTextInput : false;
        const bool item_active = m_context_initialized && ImGui::IsAnyItemActive();
        const bool popup_open = m_context_initialized && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        const bool popup_or_active = item_active || popup_open;
        const bool is_carousel_tab =
            (m_active_tab == KioskHubTab::GAMES ||
             m_active_tab == KioskHubTab::APPLICATIONS ||
             m_active_tab == KioskHubTab::MACHINES);
        // Single-owner navigation rule:
        // - On carousel tabs without an active widget/popup/text input, KioskInputRouter is the
        //   sole owner of directional & confirm input (ImGui keyboard/gamepad nav is disabled).
        // - On form/modal views (Wizard, Settings, Media Pool, or open modals), ImGui nav owns
        //   focused widget activation and KioskInputRouter suppresses confirm while focused.
        const bool router_owns_nav = is_carousel_tab && !want_text && !popup_or_active;
        const bool suppress_confirm =
            !router_owns_nav && m_context_initialized &&
            (ImGui::IsAnyItemFocused() || ImGui::GetIO().NavVisible);
        // Back (Esc / B) closes the file picker, else the open kiosk modal. It is ImGui's while a widget is active
        // (Esc cancels a text edit) or a combo list or menu is the innermost popup (ImGui closes it).
        const bool suppress_back = item_active || (popup_open && !IsTopPopupModal());
        if (KioskInputRouter::GetInstance().ProcessSDLEvent(
                *event, want_text, 0, popup_or_active, suppress_confirm, suppress_back)) {
            handled = true;
        }
    }
    return handled;
}

void KioskUI::NewFrame() {
    if (!m_context_initialized) return;
    // Notices posted by core services / worker threads, drained before this frame's UI code runs.
    // Post()ed ones queue rather than replace each other, so a startup warning (the library fell
    // back to memory) is not lost to a notice posted just after it, such as the first USB scan's.
    // PostNow()ed ones (a refused launch) show at once and the interrupted toast resumes after.
    std::vector<KioskNotice> notices;
    if (KioskNotices::TakeAll(notices)) {
        for (size_t i = 0; i < notices.size(); ++i) {
            if (notices[i].interrupt) {
                InterruptToast(notices[i].message, notices[i].duration_sec);
            } else {
                QueueToast(notices[i].message, notices[i].duration_sec, notices[i].claim);
            }
        }
    }
    ViewCarousel::GetInstance().PollBackgroundJobs(); // Finished background imports / scans
    ImGuiIO& io = ImGui::GetIO();
    if (m_backend_initialized && m_window) {
        ImGui_ImplOpenGL3_NewFrame();
        const float previous_scale = m_ui_scale;
        ImGui_ImplSDL2_NewFrame(); // Sets DisplaySize (window pixels) and the framebuffer scale
        ApplyUiScale(io.DisplaySize, io.DisplayFramebufferScale);
        if (KioskHost::IsFullscreenToggleDisabled()) {
            // KMSDRM has no reliable hardware cursor under OpenGL (the pointer was invisible on the
            // U330): draw our own in the UI and hide SDL's so there is never a second, offset one.
            io.MouseDrawCursor = true;
            SDL_ShowCursor(SDL_DISABLE);
        }
        if (!SDL_GetRelativeMouseMode()) {
            SDL_Window* const mouse_focus = SDL_GetMouseFocus();
            int mouse_x = 0, mouse_y = 0;
            if (mouse_focus == nullptr && m_ui_scale != 1.0f && m_backend_uses_global_mouse &&
                SDL_GetKeyboardFocus() == m_window && SDL_GetMouseState(nullptr, nullptr) == 0) {
                // Without mouse focus (just after a window or fullscreen change, before the first
                // motion event) the backend queues the global mouse position in window pixels;
                // queue it again in logical pixels so it wins. The conditions are the backend's:
                // elsewhere it leaves the position invalid, and so must this.
                int win_x = 0, win_y = 0;
                SDL_GetGlobalMouseState(&mouse_x, &mouse_y);
                SDL_GetWindowPosition(m_window, &win_x, &win_y);
                io.AddMousePosEvent(static_cast<float>(mouse_x - win_x) / m_ui_scale,
                                    static_cast<float>(mouse_y - win_y) / m_ui_scale);
            } else if (mouse_focus == m_window && m_ui_scale != previous_scale) {
                // The scale changed under a still pointer (the window was resized): its stored
                // position, and any motion queued before this frame, used the old scale. Queued
                // last, so a click queued earlier still lands where it was made.
                SDL_GetMouseState(&mouse_x, &mouse_y);
                io.AddMousePosEvent(static_cast<float>(mouse_x) / m_ui_scale,
                                    static_cast<float>(mouse_y) / m_ui_scale);
            }
        }
    } else {
        // Headless fallback (unit tests without SDL2/OpenGL backend)
        if (m_headless_window_size.x > 0.0f && m_headless_window_size.y > 0.0f) {
            ApplyUiScale(m_headless_window_size, ImVec2(1.0f, 1.0f));
        } else {
            if (m_ui_scale != 1.0f) {
                // A headless size was set and then cleared: back to an unscaled 1280x720
                m_ui_scale = 1.0f;
                io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
                io.DisplaySize = ImVec2(1280.0f, 720.0f);
            }
            if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) {
                io.DisplaySize = ImVec2(1280.0f, 720.0f);
            }
        }
        if (io.DeltaTime <= 0.0f) {
            io.DeltaTime = 1.0f / 60.0f;
        }
        unsigned char* pixels = nullptr;
        int w = 0, h = 0;
        if (io.Fonts && !io.Fonts->IsBuilt()) {
            io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        }
    }
    ImGui::NewFrame();
}

void KioskUI::RenderFrame() {
    if (!m_context_initialized) return;
    ImGui::Render();
    if (m_backend_initialized && m_window) {
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
}

void KioskUI::InvalidateCatalogCache() {
    m_cache_generation.fetch_add(1, std::memory_order_acq_rel);
    ViewWatchdog::GetInstance().InvalidatePreview();
}

void KioskUI::InvalidateSettingsDraft() {
    m_settings_draft_loaded = false;
}

void KioskUI::EnsureCatalogCacheLoaded() {
    KioskDatabase& db = GetCoreContext().db;
    // Both counters only grow, so their sum moves whenever either does: UI-local
    // invalidations and data-layer mutations (which no longer call into the UI).
    const uint64_t target_gen = m_cache_generation.load(std::memory_order_acquire) + db.GetChangeGeneration();
    const uint64_t config_gen = db.GetConfigGeneration();
    if (config_gen != m_loaded_config_generation) {
        m_settings_draft_loaded = false; // Persisted settings changed underneath the draft
        m_loaded_config_generation = config_gen;
    }
    if (m_loaded_generation == target_gen) {
        SyncThemeWithSettings();
        return;
    }

    if (db.IsOpen()) {
        if (!db.GetConfig(m_cached_config)) {
            m_cached_config = GetManager().GetConfig();
        }
        m_cached_items = db.GetAllCatalogItems();
        m_cached_machines = db.GetAllMachines();
        m_cached_os_dists = db.GetAllOSDistributions();
        m_cached_media = db.GetAllMedia();
    } else {
        m_cached_config = GetManager().GetConfig();
        m_cached_items.clear();
        m_cached_machines.clear();
        m_cached_os_dists.clear();
        m_cached_media.clear();
    }

    SyncThemeWithSettings();

    m_loaded_generation = target_gen;
    // Re-find each carousel selection in the new lists now, so a selection whose item is gone
    // falls to the neighbour at its latest position (not one from before an earlier re-sort)
    ViewCarousel::GetInstance().SyncSelections();
}

void KioskUI::SetActiveTab(KioskHubTab tab) {
    m_active_tab = tab;
    ViewCarousel::GetInstance().ResetTransientModals();
    // The theme follows at the next frame's start (EnsureCatalogCacheLoaded): applied here, inside
    // the tab bar's PushStyleColor scope, the pop would restore the old theme's colours
}

void KioskUI::ShowToast(const std::string& message, float duration_sec) {
    // Direct feedback supersedes whatever an interruption was holding back as well
    m_suspended_toast = std::make_pair(std::string(), 0.0f);
    m_suspended_claim = std::function<bool()>();
    ShowToastInternal(message, duration_sec);
}

// A toast replaced before it was ever drawn takes its unrun claim with it: it stays unclaimed
void KioskUI::ShowToastInternal(const std::string& message, float duration_sec, std::function<bool()> claim) {
    m_toast_message = message;
    m_toast_timer = (duration_sec > 0.0f) ? duration_sec : 2.5f;
    m_toast_is_interrupt = false;
    m_toast_claim = std::move(claim);
}

bool KioskUI::QueueToast(const std::string& message, float duration_sec, std::function<bool()> claim) {
    if (message.empty()) return false;
    if (m_toast_timer <= 0.0f || m_toast_message.empty()) {
        ShowToast(message, duration_sec);
        m_toast_claim = std::move(claim); // Claimed when RenderToastOverlay first draws it
        return true;
    }
    // A repeat of what is showing or already next in line adds nothing
    if (message == m_toast_message || message == m_suspended_toast.first ||
        (!m_toast_queue.empty() && m_toast_queue.back().message == message)) {
        return false;
    }
    QueuedToast entry;
    entry.message = message;
    entry.duration_sec = duration_sec;
    entry.claim = std::move(claim); // Travels with its toast: dropped with it, never reused
    m_toast_queue.push_back(std::move(entry));
    while (m_toast_queue.size() > static_cast<size_t>(kMaxQueuedToasts)) {
        // The oldest waiting toast without a claim (a once-per-boot notice dropped unseen would
        // not come back). If every older one has a claim, the one just queued goes, unless it
        // has one too: then the oldest goes.
        std::deque<QueuedToast>::iterator victim = m_toast_queue.begin();
        while (victim + 1 != m_toast_queue.end() && victim->claim) ++victim;
        if (victim + 1 == m_toast_queue.end()) {
            if (!victim->claim) {
                m_toast_queue.erase(victim);
                return false; // Dropped
            }
            victim = m_toast_queue.begin();
        }
        m_toast_queue.erase(victim);
    }
    return true;
}

void KioskUI::InterruptToast(const std::string& message, float duration_sec) {
    if (message.empty()) return;
    // The toast this replaces resumes afterwards with the time it had left. It is held in its own
    // slot, outside the queue and its trimming. Only an ordinary toast is held: a refusal
    // replacing another refusal drops it (the newer answer supersedes it), and while one toast
    // is held, later interruptions keep it rather than replacing it.
    if (m_toast_timer > 0.0f && !m_toast_message.empty() && !m_toast_is_interrupt &&
        m_toast_message != message && m_suspended_toast.first.empty()) {
        m_suspended_toast = std::make_pair(m_toast_message, m_toast_timer);
        m_suspended_claim = std::move(m_toast_claim); // Still unclaimed if it was never drawn
    }
    // A copy already waiting would show again, stale, after this one
    for (std::deque<QueuedToast>::iterator it = m_toast_queue.begin(); it != m_toast_queue.end();) {
        it = (it->message == message) ? m_toast_queue.erase(it) : it + 1;
    }
    if (m_suspended_toast.first == message) {
        m_suspended_toast = std::make_pair(std::string(), 0.0f);
        m_suspended_claim = std::function<bool()>();
    }
    ShowToastInternal(message, duration_sec);
    m_toast_is_interrupt = true;
}

void KioskUI::TickToasts(float delta_sec) {
    if (m_toast_timer > 0.0f && !m_toast_message.empty()) {
        m_toast_timer -= delta_sec;
        if (m_toast_timer > 0.0f) return;
    }
    m_toast_timer = 0.0f;
    m_toast_message.clear();
    m_toast_is_interrupt = false;
    m_toast_claim = std::function<bool()>();
    if (!m_suspended_toast.first.empty()) {
        // An interrupted toast resumes before anything that queued after it
        ShowToastInternal(m_suspended_toast.first, m_suspended_toast.second, std::move(m_suspended_claim));
        m_suspended_toast = std::make_pair(std::string(), 0.0f);
        m_suspended_claim = std::function<bool()>();
    } else if (!m_toast_queue.empty()) {
        // Its claim, if any, goes with it and runs when it is first drawn
        QueuedToast next = std::move(m_toast_queue.front());
        m_toast_queue.pop_front();
        ShowToastInternal(next.message, next.duration_sec, std::move(next.claim));
    }
}

// A toast with a claim (e.g. "announce once per boot") is claimed as it is first drawn, not when
// it is posted or queued: one the process never draws (replaced first, or a re-exec into a game)
// stays unclaimed. A failed claim (already announced elsewhere) drops it unseen.
void KioskUI::ClaimActiveToast() {
    while (m_toast_timer > 0.0f && !m_toast_message.empty() && m_toast_claim) {
        const std::function<bool()> claim = std::move(m_toast_claim);
        m_toast_claim = std::function<bool()>();
        if (claim()) return;
        m_toast_timer = 0.0f; // Dropped: the next toast, if any, takes its place
        TickToasts(0.0f);
    }
}

void KioskUI::RenderCrtBackdrop() {
    if (!m_context_initialized) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 pos = vp ? vp->Pos : ImVec2(0.0f, 0.0f);
    const ImVec2 sz = vp ? vp->Size : ImVec2(1280.0f, 720.0f);
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    if (!bg) return;

    // Deep tinted CRT base fill
    const ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(m_theme.bg_dark);
    bg->AddRectFilled(pos, ImVec2(pos.x + sz.x, pos.y + sz.y), bg_col);

    // Subtle retro grid lines
    const ImU32 grid_col = IM_COL32(255, 255, 255, 10);
    for (float gx = pos.x; gx < pos.x + sz.x; gx += 64.0f) {
        bg->AddLine(ImVec2(gx, pos.y), ImVec2(gx, pos.y + sz.y), grid_col, 1.0f);
    }
    for (float gy = pos.y; gy < pos.y + sz.y; gy += 64.0f) {
        bg->AddLine(ImVec2(pos.x, gy), ImVec2(pos.x + sz.x, gy), grid_col, 1.0f);
    }

    // Subtle horizontal CRT scanlines
    const ImU32 scan_col = IM_COL32(0, 0, 0, 32);
    for (float sy = pos.y; sy < pos.y + sz.y; sy += 4.0f) {
        bg->AddLine(ImVec2(pos.x, sy), ImVec2(pos.x + sz.x, sy), scan_col, 1.0f);
    }

    // Corner vignette framing
    const ImU32 vig_edge = IM_COL32(0, 0, 0, 120);
    const ImU32 vig_clear = IM_COL32(0, 0, 0, 0);
    bg->AddRectFilledMultiColor(
        pos, ImVec2(pos.x + sz.x, pos.y + 42.0f),
        vig_edge, vig_edge, vig_clear, vig_clear
    );
    bg->AddRectFilledMultiColor(
        ImVec2(pos.x, pos.y + sz.y - 42.0f), ImVec2(pos.x + sz.x, pos.y + sz.y),
        vig_clear, vig_clear, vig_edge, vig_edge
    );
}

void KioskUI::UpdateImGuiNavFlagsForState(KioskState state) {
    if (!m_context_initialized) return;
    ImGuiIO& io = ImGui::GetIO();

    bool allow_imgui_nav = true;
    if (state == KioskState::STATE_SHELL_INTERACTIVE) {
        const bool is_carousel_tab =
            (m_active_tab == KioskHubTab::GAMES ||
             m_active_tab == KioskHubTab::APPLICATIONS ||
             m_active_tab == KioskHubTab::MACHINES);
        allow_imgui_nav =
            !is_carousel_tab || io.WantTextInput ||
            ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    }

    if (allow_imgui_nav) {
        io.ConfigFlags |= (ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
    } else {
        io.ConfigFlags &= ~(ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
    }
}

void KioskUI::RenderCountdownBanner(float remaining_sec) {
    if (!m_context_initialized) return;
    UpdateImGuiNavFlagsForState(KioskState::STATE_COUNTDOWN_IDLE);
    EnsureCatalogCacheLoaded();
    RenderCrtBackdrop();
    ViewWatchdog::GetInstance().Render(remaining_sec);
    // An unattended start shows only this screen before it boots, so notices must show here too
    RenderToastOverlay(AdvanceFrameClock());
}

float KioskUI::AdvanceFrameClock() {
    const uint32_t now_ticks = SDL_GetTicks();
    const float delta_sec = (m_last_frame_ticks > 0 && now_ticks >= m_last_frame_ticks)
                                ? static_cast<float>(now_ticks - m_last_frame_ticks) / 1000.0f
                                : 0.016f;
    m_last_frame_ticks = now_ticks;
    // Capped so the first frame after a gap (a game ran) does not expire a toast posted during
    // that gap; above 4 fps toasts keep their stated duration.
    return (std::min)(delta_sec, 0.25f);
}

void KioskUI::ProcessPendingInputActions() {
    KioskInputRouter& router = KioskInputRouter::GetInstance();
    const bool popup_open = m_context_initialized && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool suppress_repeat =
        m_context_initialized &&
        (ImGui::IsAnyItemActive() || popup_open);
    router.UpdateRepeat(SDL_GetTicks(), suppress_repeat);

    KioskInputAction action = KioskInputAction::NONE;
    while (router.PollAction(action)) {
        // Reload cache before each queued action so consecutive mutations (e.g., double favorite)
        // observe the latest persisted state instead of stale cached records. The carousel keeps
        // its selection by id, so the second F acts on the same item after the first re-sorts.
        EnsureCatalogCacheLoaded();

        // While a popup is open, only ACTION_BACK is routed, without switching hub tabs or
        // dispatching actions to the underlying carousel. A kiosk modal on top: the carousel
        // closes the file picker if it is open, else its open modal. A combo list or menu on top
        // (only an unmapped joystick's button 1 gets here; ImGui handles Esc / B for it): close it.
        if (popup_open) {
            if (action == KioskInputAction::ACTION_BACK) {
                if (KioskOnScreenKeyboard::GetInstance().IsOpen()) {
                    KioskOnScreenKeyboard::GetInstance().Cancel(); // Over any dialog that holds its field
                } else if (KioskConfirmModal::GetInstance().IsOpen()) {
                    KioskConfirmModal::GetInstance().Cancel();
                } else if (IsTopPopupModal()) {
                    ViewCarousel::GetInstance().HandleAction(m_active_tab, action);
                } else {
                    ImGuiContext& g = *ImGui::GetCurrentContext();
                    if (g.OpenPopupStack.Size > 0) {
                        ImGui::ClosePopupToLevel(g.OpenPopupStack.Size - 1, true);
                    }
                }
            }
            continue;
        }

        if (action == KioskInputAction::NAV_TAB_PREV) {
            int idx = static_cast<int>(m_active_tab);
            idx = (idx - 1 + 6) % 6;
            SetActiveTab(static_cast<KioskHubTab>(idx));
            continue;
        }
        if (action == KioskInputAction::NAV_TAB_NEXT) {
            int idx = static_cast<int>(m_active_tab);
            idx = (idx + 1) % 6;
            SetActiveTab(static_cast<KioskHubTab>(idx));
            continue;
        }

        if (m_active_tab == KioskHubTab::NEW_MACHINE) {
            ViewWizard::GetInstance().HandleAction(action);
        } else if (m_active_tab != KioskHubTab::SETTINGS) {
            ViewCarousel::GetInstance().HandleAction(m_active_tab, action);
        }
    }
}

void KioskUI::LoadSettingsDraft() {
    m_settings_draft = m_cached_config;
    m_settings_draft.boot_timeout_sec =
        (std::max)(0, (std::min)(m_settings_draft.boot_timeout_sec, KioskDatabase::kMaxBootTimeoutSec));
    // A stored spec the parser rejects is running as F12+D: show that (as an unsaved change)
    const std::string hotkey = KioskManager::NormalizeOverlayHotkey(m_settings_draft.overlay_hotkey);
    m_settings_draft.overlay_hotkey = hotkey.empty() ? KioskManager::kDefaultOverlayHotkey : hotkey;
    m_settings_draft_loaded = true;
}

bool KioskUI::HasUnsavedSettings() const {
    if (!m_settings_draft_loaded) return false;
    const KioskConfigRecord& d = m_settings_draft;
    const KioskConfigRecord& c = m_cached_config;
    return d.boot_timeout_sec != c.boot_timeout_sec || d.default_boot_action != c.default_boot_action ||
           d.default_target_uuid != c.default_target_uuid ||
           d.overlay_hotkey != KioskManager::NormalizeOverlayHotkey(c.overlay_hotkey) ||
           d.default_caddy_view != c.default_caddy_view || d.auto_mount_usb_docs != c.auto_mount_usb_docs ||
           d.theme_name != c.theme_name;
}

void KioskUI::SyncThemeWithSettings() {
    // Only while the hub shows Settings: the countdown and the runtime overlay show the saved theme
    const bool previewing = m_active_tab == KioskHubTab::SETTINGS && m_settings_draft_loaded &&
                            GetManager().GetState() == KioskState::STATE_SHELL_INTERACTIVE;
    std::string wanted = previewing ? m_settings_draft.theme_name : m_cached_config.theme_name;
    if (wanted.empty()) return;
    // ApplyTheme shows an unknown name as amber and records it so; compare like with like
    if (wanted != "crt_green" && wanted != "classic_blue") wanted = "crt_amber";
    if (wanted != m_theme.name) ApplyTheme(wanted);
}

namespace {
// Settings choices: the stored codes are the source of truth; the labels sit beside them
const char* const kSettingsBootActionCodes[4] = {"DEFAULT_DOSBOX", "LAST_PLAYED", "SPECIFIC_MACHINE", "SPECIFIC_ITEM"};
const char* const kSettingsBootActionLabels[4] = {"Default DOSBox-X", "Last played",
                                                   "A specific machine", "A specific game or application"};
const char* const kSettingsCaddyViewCodes[2] = {"SKEUOMORPHIC", "LIST"};
const char* const kSettingsCaddyViewLabels[2] = {"Disk shelf", "List"};
const char* const kSettingsThemeCodes[3] = {"crt_amber", "crt_green", "classic_blue"};
const char* const kSettingsThemeLabels[3] = {"Amber CRT", "Green CRT", "Classic blue"};
// The overlay hotkey: a held key and a letter, or a function key alone ("" hold)
const char* const kSettingsHotkeyHoldCodes[6] = {"F12", "F11", "F10", "Ctrl", "Alt", ""};
const char* const kSettingsHotkeyHoldLabels[6] = {"Hold F12 +", "Hold F11 +", "Hold F10 +",
                                                   "Hold Ctrl +", "Hold Alt +", "A function key alone"};

int KioskSettingsIndexOf(const char* const* codes, int count, const std::string& value) {
    for (int i = 0; i < count; ++i) {
        if (value == codes[i]) return i;
    }
    return 0;
}
} // namespace

bool KioskUI::SaveSettingsDraft() {
    if (KioskManager::NormalizeOverlayHotkey(m_settings_draft.overlay_hotkey).empty()) {
        ShowToast("Choose a supported overlay hotkey before saving.");
        return false;
    }
    if (m_settings_draft.default_boot_action == "SPECIFIC_MACHINE") {
        bool target_valid = false;
        for (size_t i = 0; i < m_cached_machines.size(); ++i) {
            if (m_cached_machines[i].id == m_settings_draft.default_target_uuid) target_valid = true;
        }
        if (!target_valid) {
            ShowToast("Please select a valid Target Machine before saving.");
            return false;
        }
    } else if (m_settings_draft.default_boot_action == "SPECIFIC_ITEM") {
        bool target_valid = false;
        for (size_t i = 0; i < m_cached_items.size(); ++i) {
            if (m_cached_items[i].id == m_settings_draft.default_target_uuid) target_valid = true;
        }
        if (!target_valid) {
            ShowToast("Please select a valid Target Catalog Item before saving.");
            return false;
        }
    }
    if (!SaveConfig(m_settings_draft)) {
        ShowToast("Failed to save Kiosk settings.");
        return false;
    }
    ShowToast("Kiosk settings saved.");
    return true;
}

void KioskUI::RenderSettingsTab() {
    if (!m_settings_draft_loaded) LoadSettingsDraft(); // Its theme shows from the next frame

    ImGui::Text("Global Kiosk Appliance Settings");
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::SetNextItemWidth(200.0f);
    // AlwaysClamp: a Ctrl+click typed value stays in range too
    ImGui::SliderInt("Auto-Boot Watchdog Timeout (seconds)", &m_settings_draft.boot_timeout_sec, 0,
                     KioskDatabase::kMaxBootTimeoutSec, "%d s", ImGuiSliderFlags_AlwaysClamp);

    int boot_idx = KioskSettingsIndexOf(kSettingsBootActionCodes, 4, m_settings_draft.default_boot_action);
    ImGui::SetNextItemWidth(280.0f);
    if (ImGui::Combo("Default Auto-Boot Action", &boot_idx, kSettingsBootActionLabels, 4)) {
        m_settings_draft.default_boot_action = kSettingsBootActionCodes[boot_idx];
        if (m_settings_draft.default_boot_action == "SPECIFIC_MACHINE") {
            bool valid = false;
            for (size_t i = 0; i < m_cached_machines.size(); ++i) {
                if (m_cached_machines[i].id == m_settings_draft.default_target_uuid) valid = true;
            }
            if (!valid) {
                m_settings_draft.default_target_uuid = m_cached_machines.empty() ? "" : m_cached_machines[0].id;
            }
        } else if (m_settings_draft.default_boot_action == "SPECIFIC_ITEM") {
            bool valid = false;
            for (size_t i = 0; i < m_cached_items.size(); ++i) {
                if (m_cached_items[i].id == m_settings_draft.default_target_uuid) valid = true;
            }
            if (!valid) {
                m_settings_draft.default_target_uuid = m_cached_items.empty() ? "" : m_cached_items[0].id;
            }
        } else {
            m_settings_draft.default_target_uuid.clear();
        }
    }

    if (m_settings_draft.default_boot_action == "SPECIFIC_MACHINE") {
        std::string cur_mach = "(None Available)";
        for (size_t i = 0; i < m_cached_machines.size(); ++i) {
            if (m_cached_machines[i].id == m_settings_draft.default_target_uuid) {
                cur_mach = m_cached_machines[i].display_name;
                break;
            }
        }
        ImGui::SetNextItemWidth(280.0f);
        if (ImGui::BeginCombo("Target Machine", KioskDisplayText(cur_mach).c_str())) {
            for (size_t i = 0; i < m_cached_machines.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(KioskDisplayText(m_cached_machines[i].display_name).c_str(),
                                      m_cached_machines[i].id == m_settings_draft.default_target_uuid)) {
                    m_settings_draft.default_target_uuid = m_cached_machines[i].id;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    } else if (m_settings_draft.default_boot_action == "SPECIFIC_ITEM") {
        std::string cur_item = "(None Available)";
        for (size_t i = 0; i < m_cached_items.size(); ++i) {
            if (m_cached_items[i].id == m_settings_draft.default_target_uuid) {
                cur_item = m_cached_items[i].title;
                break;
            }
        }
        ImGui::SetNextItemWidth(280.0f);
        if (ImGui::BeginCombo("Target Catalog Item", KioskDisplayText(cur_item).c_str())) {
            for (size_t i = 0; i < m_cached_items.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(KioskDisplayText(m_cached_items[i].title).c_str(),
                                      m_cached_items[i].id == m_settings_draft.default_target_uuid)) {
                    m_settings_draft.default_target_uuid = m_cached_items[i].id;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }

    int caddy_idx = KioskSettingsIndexOf(kSettingsCaddyViewCodes, 2, m_settings_draft.default_caddy_view);
    ImGui::SetNextItemWidth(240.0f);
    if (ImGui::Combo("Default Disk Caddy View", &caddy_idx, kSettingsCaddyViewLabels, 2)) {
        m_settings_draft.default_caddy_view = kSettingsCaddyViewCodes[caddy_idx];
    }

    int theme_idx = KioskSettingsIndexOf(kSettingsThemeCodes, 3, m_settings_draft.theme_name);
    ImGui::SetNextItemWidth(240.0f);
    if (ImGui::Combo("CRT Interface Theme", &theme_idx, kSettingsThemeLabels, 3)) {
        m_settings_draft.theme_name = kSettingsThemeCodes[theme_idx]; // Previewed from the next frame
    }

    // Runtime overlay hotkey: a held key and a letter, or a function key alone. The draft always
    // holds a spec KioskManager::ParseOverlayHotkey accepts (LoadSettingsDraft normalizes it).
    {
        const std::string& spec = m_settings_draft.overlay_hotkey;
        const size_t plus = spec.find('+');
        const std::string hold = plus == std::string::npos ? std::string() : spec.substr(0, plus);
        const std::string key = plus == std::string::npos ? spec : spec.substr(plus + 1);
        int hold_idx = 5;
        for (int i = 0; i < 5; ++i) {
            if (hold == kSettingsHotkeyHoldCodes[i]) hold_idx = i;
        }
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::Combo("##OverlayHotkeyHold", &hold_idx, kSettingsHotkeyHoldLabels, 6)) {
            if (hold_idx == 5) {
                m_settings_draft.overlay_hotkey = plus == std::string::npos ? spec : std::string("F10");
            } else {
                const std::string letter = plus == std::string::npos ? std::string("D") : key;
                m_settings_draft.overlay_hotkey = std::string(kSettingsHotkeyHoldCodes[hold_idx]) + "+" + letter;
            }
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80.0f);
        const std::string cur_key = m_settings_draft.overlay_hotkey.find('+') == std::string::npos
            ? m_settings_draft.overlay_hotkey
            : m_settings_draft.overlay_hotkey.substr(m_settings_draft.overlay_hotkey.find('+') + 1);
        if (ImGui::BeginCombo("Runtime Overlay Hotkey", cur_key.c_str())) {
            const bool function_key_alone = hold_idx == 5;
            const int count = function_key_alone ? 10 : 26; // F1..F10: F11, F12 start built-in chords
            for (int i = 0; i < count; ++i) {
                char name[4] = {0};
                if (function_key_alone) {
                    std::snprintf(name, sizeof(name), "F%d", i + 1);
                } else {
                    name[0] = static_cast<char>('A' + i);
                }
                if (ImGui::Selectable(name, cur_key == name)) {
                    m_settings_draft.overlay_hotkey =
                        function_key_alone ? std::string(name)
                                           : std::string(kSettingsHotkeyHoldCodes[hold_idx]) + "+" + name;
                }
            }
            ImGui::EndCombo();
        }
        if (KioskManager::NormalizeOverlayHotkey(m_cached_config.overlay_hotkey).empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
            ImGui::TextWrapped("The saved hotkey \"%s\" is not supported, so %s opens the overlay. Save to replace it.",
                               m_cached_config.overlay_hotkey.c_str(), KioskManager::kDefaultOverlayHotkey);
            ImGui::PopStyleColor();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
        ImGui::TextWrapped("F12+D, F11+O and the controller's Guide button always open it too. "
                           "The key press that opens it does not reach the game.");
        ImGui::PopStyleColor();
    }

    ImGui::Checkbox("Auto-mount removable USB DOCUMENTS folder as Drive E:", &m_settings_draft.auto_mount_usb_docs);

    RenderDisplaySettings();
    RenderDiagnosticsSettings();

    ImGui::Spacing();
    static const KioskHostProfile host_profile = KioskHost::DetectHostProfile();
    static const std::string cached_data_root = KioskHost::GetDataRootDir();
    ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
    ImGui::Text("Host Profile: %s", KioskHost::GetHostProfileDisplayName(host_profile));
    ImGui::Text("Data Root:    %s", cached_data_root.c_str());
    ImGui::Text("Build:        %s %s", __DATE__, __TIME__); // Tells a stale image from a current one
    ImGui::PopStyleColor();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("Save Settings", ImVec2(150.0f, 36.0f))) {
        SaveSettingsDraft();
    }
    ImGui::SameLine();
    if (ImGui::Button(ExitWording().action, ImVec2(190.0f, 36.0f))) {
        AskToExitKiosk();
    }
    if (HasUnsavedSettings()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, m_theme.accent);
        ImGui::TextUnformatted("Unsaved changes");
        ImGui::PopStyleColor();
    }
}

// Settings > Display: scaling, shader and aspect, kept in the kiosk base configuration file
// (-kiosk-conf), which is read when the kiosk starts and again for every game. Shown only when
// there is such a file.
void KioskUI::RenderDisplaySettings() {
    static const char* const kScalingLabels[3] = {
        "Fill the screen (keeps the picture's shape)", "Whole-number scaling only (sharpest, can be small)",
        "Fill the screen, smoothed"};
    static const char* const kScalingValues[3] = {"openglnb", "openglpp", "opengl"};
    static const char* const kShaderLabels[3] = {"CRT scanlines", "Sharp pixels", "None"};
    static const char* const kShaderValues[3] = {"crt-aperture.glsl", "sharp", "none"};
    static const char* const kAspectLabels[2] = {"Correct to 4:3 (as on a CRT)", "Square pixels (wider picture)"};
    static const char* const kAspectValues[2] = {"true", "false"};

    // The file the kiosk reads: -kiosk-conf, else the data folder's own. Without either the
    // section stays hidden (nowhere to save to).
    std::string conf_path = GetManager().GetBaseConfPath();
    if (conf_path.empty()) conf_path = KioskHost::GetDefaultBaseConfPath();
    if (conf_path.empty()) return;

    // Cached: loaded again only when the file's path changes or the user applies
    static std::string loaded_path;
    static bool conf_readable = false;
    static int scaling_idx = 0, shader_idx = 0, aspect_idx = 0;
    if (loaded_path != conf_path) {
        loaded_path = conf_path;
        conf_readable = false;
        std::string text;
        if (std::FILE* f = KioskHost::OpenFile(conf_path, "r")) {
            char buf[4096];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            std::fclose(f);
            conf_readable = true;
        }
        if (!conf_readable) text = ConfigSynthesizer::GetInstance().GetDefaultBaseConfig(); // Created on Apply
        const std::string out = ConfigSynthesizer::GetConfValue(text, "sdl", "output");
        const std::string shader = ConfigSynthesizer::GetConfValue(text, "render", "glshader");
        const std::string aspect = ConfigSynthesizer::GetConfValue(text, "render", "aspect");
        scaling_idx = shader_idx = aspect_idx = 0;
        for (int i = 0; i < 3; ++i) if (out == kScalingValues[i]) scaling_idx = i;
        for (int i = 0; i < 3; ++i) if (shader == kShaderValues[i]) shader_idx = i;
        if (aspect == "false") aspect_idx = 1;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextUnformatted("Display");
    ImGui::Combo("Scaling##DispScaling", &scaling_idx, kScalingLabels, 3);
    ImGui::Combo("Look##DispShader", &shader_idx, kShaderLabels, 3);
    ImGui::Combo("Picture shape##DispAspect", &aspect_idx, kAspectLabels, 2);
    if (ImGui::Button("Apply Display Settings", ImVec2(230.0f, 32.0f))) {
        std::string text;
        bool read_ok = true;
        bool missing = false;
        if (std::FILE* f = KioskHost::OpenFile(conf_path, "r")) {
            char buf[4096];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            read_ok = (std::ferror(f) == 0);
            std::fclose(f);
        } else {
            missing = true;
#ifndef _WIN32
            struct stat cst;
            // Only a confirmed absence (not a link or a path we cannot see into) means "no file yet"
            if (lstat(conf_path.c_str(), &cst) == 0 || errno != ENOENT) { missing = false; read_ok = false; }
#else
            if (KioskHost::FileExists(conf_path)) { missing = false; read_ok = false; }
#endif
        }
        if (!read_ok) {
            ShowToast("Could not read the existing display settings; nothing was changed.", 5.0f);
        } else {
        if (missing) text = ConfigSynthesizer::GetInstance().GetDefaultBaseConfig(); // No file yet
        text = ConfigSynthesizer::SetConfValue(text, "sdl", "output", kScalingValues[scaling_idx]);
        text = ConfigSynthesizer::SetConfValue(text, "render", "glshader", kShaderValues[shader_idx]);
        text = ConfigSynthesizer::SetConfValue(text, "render", "aspect", kAspectValues[aspect_idx]);
        const std::string tmp_path = conf_path + ".tmp";
        std::FILE* out = KioskHost::OpenFile(tmp_path, "w");
        bool saved = false;
        if (out != nullptr) {
            const bool wrote = std::fwrite(text.data(), 1, text.size(), out) == text.size();
            const bool closed = (std::fclose(out) == 0);
            saved = wrote && closed && KioskHost::MoveFileReplacing(tmp_path, conf_path);
            if (!saved) KioskHost::RemoveFile(tmp_path);
        }
        if (saved) conf_readable = true;
        ShowToast(saved ? "Display settings saved. Scaling applies after " + std::string(ExitWording().action) +
                              "; the rest from the next game."
                        : "Could not save the display settings (is the data partition read-only?).",
                  5.0f);
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
    ImGui::TextWrapped("%s %s. Whole-number scaling keeps every pixel square but leaves borders on "
                       "screens that are not a multiple of the game's size.",
                       conf_readable ? "Saved in" : "No file yet; Apply creates", conf_path.c_str());
    ImGui::PopStyleColor();
}

namespace {
// The export folder on the stick. On POSIX it is held open as a descriptor (opened without following
// links) and every file is created relative to it, so the folder cannot be swapped for a link mid-export.
struct ExportDir {
    std::string path; // Windows (and for display)
#ifndef _WIN32
    int fd = -1;
    ~ExportDir() { if (fd >= 0) ::close(fd); }
#endif
};

// Creates/opens <mount>/kiosk-diagnostics; false when that is not possible
bool OpenExportDir(const std::string& mount, ExportDir& out) {
    out.path = KioskHost::JoinPath(mount, "kiosk-diagnostics");
#ifndef _WIN32
    const int root = ::open(mount.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0) return false;
    if (mkdirat(root, "kiosk-diagnostics", 0755) != 0 && errno != EEXIST) { ::close(root); return false; }
    out.fd = openat(root, "kiosk-diagnostics", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    ::close(root);
    return out.fd >= 0;
#else
    KioskHost::EnsureDirectoryRecursive(out.path);
    return true;
#endif
}

// Copies a host file into the export folder as leaf; false when it cannot be read or written (a missing
// source is not an error worth a toast)
bool CopyHostFile(const std::string& from, const ExportDir& dir, const std::string& leaf) {
    std::FILE* in = KioskHost::OpenFile(from, "rb");
    if (in == nullptr) return false;
    std::FILE* out = nullptr;
#ifndef _WIN32
    {   // Never write through a link on the stick (it could point at the kiosk's own files), and never
        // block on a FIFO: open relative to the folder without following links, check the opened file,
        // only then truncate.
        const int fd = openat(dir.fd, leaf.c_str(), O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644);
        if (fd < 0) { std::fclose(in); return false; }
        struct stat st;
        if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || ftruncate(fd, 0) != 0) {
            ::close(fd);
            std::fclose(in);
            return false;
        }
        out = fdopen(fd, "wb");
        if (out == nullptr) ::close(fd);
    }
#else
    const std::string to = KioskHost::JoinPath(dir.path, leaf);
    out = KioskHost::OpenFile(to, "wb");
#endif
    if (out == nullptr) { std::fclose(in); return false; }
    char buf[8192];
    size_t n = 0;
    bool ok = true;
    while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0) {
        if (std::fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    if (std::ferror(in) != 0) ok = false;
    std::fclose(in);
    const bool closed = (std::fclose(out) == 0);
    if (!ok || !closed) {
#ifndef _WIN32
        unlinkat(dir.fd, leaf.c_str(), 0);
#else
        KioskHost::RemoveFile(KioskHost::JoinPath(dir.path, leaf));
#endif
        return false;
    }
    return true;
}
} // anonymous namespace

// Settings > Diagnostics: the appliance has no reachable console (SDL owns the keyboard, so
// Ctrl+Alt+F2 does nothing), so the logs go to a USB stick to be read on another PC.
void KioskUI::RenderDiagnosticsSettings() {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextUnformatted("Diagnostics");
    // Which stick: the user's choice, else the first that is not part of the kiosk's own drive
    // (the boot stick's partitions are labelled KIOSK_*, and its FAT partition shows up as a volume)
    const std::vector<UsbVolumeInfo> volumes = Core().usb.GetActiveVolumes();
    static std::string chosen_mount;
    size_t sel = volumes.size();
    for (size_t i = 0; i < volumes.size(); ++i) {
        if (volumes[i].mount_path == chosen_mount) sel = i;
    }
    if (sel == volumes.size()) {
        for (size_t i = 0; i < volumes.size() && sel == volumes.size(); ++i) {
            if (volumes[i].mount_path.find("/KIOSK_") == std::string::npos && volumes[i].volume_label.find("KIOSK_") == std::string::npos) sel = i;
        }
        if (sel == volumes.size() && !volumes.empty()) sel = 0;
    }
    if (!volumes.empty()) {
        const std::string preview = volumes[sel].volume_label + " (" + volumes[sel].mount_path + ")";
        ImGui::SetNextItemWidth(420.0f);
        if (ImGui::BeginCombo("Save to##DiagVolume", KioskDisplayText(preview).c_str())) {
            for (size_t i = 0; i < volumes.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const std::string item = volumes[i].volume_label + " (" + volumes[i].mount_path + ")";
                if (ImGui::Selectable(KioskDisplayText(item).c_str(), i == sel)) {
                    chosen_mount = volumes[i].mount_path;
                    sel = i;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (ImGui::Button("Save Logs to USB Stick", ImVec2(230.0f, 32.0f))) {
        if (volumes.empty()) {
            ShowToast("Plug in a USB stick first.", 4.0f);
        } else {
            ExportDir dir;
            if (!OpenExportDir(volumes[sel].mount_path, dir)) {
                ShowToast("Could not create the kiosk-diagnostics folder on that stick.", 5.0f);
                return;
            }
            const std::string data = KioskHost::GetDataRootDir();
            int copied = 0;
            copied += CopyHostFile(KioskHost::JoinPath(KioskHost::JoinPath(data, "logs"), "current"), dir,
                                   "dosbox-kiosk-log.txt") ? 1 : 0;
            copied += CopyHostFile("/run/dosbox-kiosk-logs/current", dir, "dosbox-kiosk-log-run.txt") ? 1 : 0;
            copied += CopyHostFile("/run/kiosk-audio.log", dir, "kiosk-audio.log") ? 1 : 0;
            copied += CopyHostFile("/run/kiosk-usb-mount.log", dir, "kiosk-usb-mount.log") ? 1 : 0;
            {
                const std::string effective_conf = KioskManager::GetInstance().GetBaseConfPath();
                copied += CopyHostFile(effective_conf.empty() ? KioskHost::GetDefaultBaseConfPath() : effective_conf,
                                       dir, "kiosk_base.conf") ? 1 : 0;
            }
            ShowToast(copied > 0 ? "Saved " + std::to_string(copied) + " file(s) to kiosk-diagnostics on '" +
                                       volumes[sel].volume_label + "'. Press Safe Eject before removing it."
                                 : "Could not write to the USB stick (is it read-only?).",
                      6.0f);
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
    ImGui::TextWrapped("Copies the kiosk log, the sound log and the base configuration to a kiosk-diagnostics folder "
                       "on the stick chosen above (a FAT32 stick reads best on Windows). For a display problem, start the game, press F12+D once, resume, "
                       "then save the logs.");
    ImGui::PopStyleColor();
}

void KioskUI::RenderToastOverlay(float delta_sec) {
    TickToasts(delta_sec);
    // The one place a toast is drawn: claim it now, or drop it. But ImGui hides a window it
    // creates for its first frame while it measures it, so the frame that creates the toast
    // window shows nothing and claims nothing (a failed claim's text stays unseen there too).
    if (ImGui::FindWindowByName("##KioskToast") != nullptr) ClaimActiveToast();
    if (m_toast_timer <= 0.0f || m_toast_message.empty()) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 pos = vp ? ImVec2(vp->WorkPos.x + vp->WorkSize.x - 24.0f, vp->WorkPos.y + vp->WorkSize.y - 54.0f)
                          : ImVec2(1240.0f, 660.0f);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.92f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoInputs;
    ImGui::PushStyleColor(ImGuiCol_Border, m_theme.accent);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
    if (ImGui::Begin("##KioskToast", nullptr, flags)) {
        // Wrap inside the viewport (the 24 px anchor margin on both sides): a long notice or machine
        // name would otherwise be one centred line wider than a 640 px window, cut at both ends
        const float vp_w = vp ? vp->WorkSize.x : 1280.0f;
        const float wrap_x = (std::max)(120.0f, vp_w - 48.0f - ImGui::GetStyle().WindowPadding.x);
        ImGui::PushTextWrapPos(wrap_x);
        ImGui::PushStyleColor(ImGuiCol_Text, m_theme.accent);
        ImGui::TextUnformatted(m_toast_message.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void KioskUI::RenderInteractiveShell() {
    if (!m_context_initialized) return;

    UpdateImGuiNavFlagsForState(KioskState::STATE_SHELL_INTERACTIVE);
    EnsureCatalogCacheLoaded();
    ProcessPendingInputActions();
    RenderCrtBackdrop();
    const float delta_sec = AdvanceFrameClock();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 vp_pos = vp ? vp->WorkPos : ImVec2(0.0f, 0.0f);
    const ImVec2 vp_size = vp ? vp->WorkSize : ImVec2(1280.0f, 720.0f);

    ImGui::SetNextWindowPos(vp_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(vp_size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.76f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 16.0f));
    if (ImGui::Begin("##KioskBigPictureHub", nullptr, flags)) {
        // --- 1. Top Navigation Header Bar (wraps cleanly on 640x480 viewports) ---
        const float win_right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        ImGui::PushStyleColor(ImGuiCol_Text, m_theme.accent);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
        ImGui::Text("DOSBOX-X KIOSK");
        ImGui::PopFont();
        ImGui::PopStyleColor();

        static const char* kTabNames[6] = {
            "Games", "Applications", "Machines", "Media Pool", "+ New Machine", "Settings"
        };
        const float pad_x = ImGui::GetStyle().FramePadding.x * 2.0f;
        for (int i = 0; i < 6; ++i) {
            const float btn_w = ImGui::CalcTextSize(kTabNames[i]).x + pad_x + 4.0f;
            const float gap = (i == 0) ? 18.0f : 6.0f;
            if (ImGui::GetItemRectMax().x + gap + btn_w <= win_right) {
                ImGui::SameLine(0.0f, gap);
            }
            const bool active = (static_cast<int>(m_active_tab) == i);
            ImGui::PushStyleColor(ImGuiCol_Button, active ? m_theme.accent : m_theme.card_bg);
            ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(0.08f, 0.08f, 0.08f, 1.0f) : m_theme.text_primary);
            if (ImGui::Button(kTabNames[i], ImVec2(0.0f, 30.0f))) {
                SetActiveTab(static_cast<KioskHubTab>(i));
            }
            ImGui::PopStyleColor(2);
        }

        if (ImGui::GetItemRectMax().x + 12.0f + 95.0f <= win_right) {
            ImGui::SameLine(0.0f, 12.0f);
        }
        if (ImGui::Button("Quick DOS", ImVec2(95.0f, 30.0f))) {
            GetManager().RequestDefaultDosboxLaunch();
        }

        // Not on the appliance, where the kiosk always owns the whole display
        if (!KioskHost::IsFullscreenToggleDisabled()) {
            const bool is_fs = Kiosk_IsPreBootFullscreen();
            const char* fs_label = is_fs ? "Windowed" : "Fullscreen";
            const float fs_btn_w = ImGui::CalcTextSize(fs_label).x + pad_x + 8.0f;
            if (ImGui::GetItemRectMax().x + 8.0f + fs_btn_w <= win_right) {
                ImGui::SameLine(0.0f, 8.0f);
            }
            if (ImGui::Button(fs_label, ImVec2(fs_btn_w, 30.0f))) {
                Kiosk_TogglePreBootFullscreen();
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- 2. Central Hub Content Region ---
        const float footer_reserve = 38.0f;
        const float body_h = (std::max)(120.0f, ImGui::GetContentRegionAvail().y - footer_reserve);
        if (ImGui::BeginChild("##KioskHubBody", ImVec2(-1.0f, body_h), false)) {
            switch (m_active_tab) {
                case KioskHubTab::GAMES:        ViewCarousel::GetInstance().RenderGamesTab(); break;
                case KioskHubTab::APPLICATIONS: ViewCarousel::GetInstance().RenderApplicationsTab(); break;
                case KioskHubTab::MACHINES:     ViewCarousel::GetInstance().RenderMachinesTab(); break;
                case KioskHubTab::MEDIA_POOL:   ViewCarousel::GetInstance().RenderMediaPoolTab(); break;
                case KioskHubTab::NEW_MACHINE:  ViewWizard::GetInstance().Render(); break;
                case KioskHubTab::SETTINGS:     RenderSettingsTab(); break;
            }
        }
        ImGui::EndChild();

        // --- 3. Bottom Control Hint Footer (adapts to narrow 640x480 viewports) ---
        ImGui::Separator();
        // The disk overlay's hotkey as configured (a spec the parser rejects runs as F12+D)
        std::string overlay_key = KioskManager::NormalizeOverlayHotkey(m_cached_config.overlay_hotkey);
        if (overlay_key.empty()) overlay_key = KioskManager::kDefaultOverlayHotkey;
        const std::string hint_text = (vp_size.x >= 960.0f)
            ? "Arrows/D-Pad: Browse  |  Q/E or LB/RB: Tabs  |  Enter/A: Launch  |  M/Start: Actions  |  C/X: Caddy  |  In a game, " +
                  overlay_key + ": Disks"
            : std::string("Arrows/D-Pad: Browse | Enter/A: Launch | M/Start: Actions | In a game, ") + overlay_key + ": Disks";
        ImGui::PushStyleColor(ImGuiCol_Text, m_theme.text_muted);
        ImGui::TextUnformatted(hint_text.c_str());
        ImGui::PopStyleColor();
        const float exit_btn_w = ImGui::CalcTextSize(ExitWording().action).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + 12.0f + exit_btn_w <= win_right) {
            ImGui::SameLine((std::max)(ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + 12.0f,
                                       ImGui::GetWindowContentRegionMax().x - exit_btn_w));
        }
        if (ImGui::SmallButton(ExitWording().action)) {
            AskToExitKiosk();
        }
        KioskConfirmModal::GetInstance().Render();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    KioskOnScreenKeyboard::GetInstance().EndFrame(); // Its field was not drawn: drop it

    RenderToastOverlay(delta_sec);
}

void KioskUI::RenderInteractiveShellPlaceholder() {
    RenderInteractiveShell();
}

void KioskUI::RenderRuntimeOverlayPlaceholder() {
    if (!m_context_initialized) return;
    UpdateImGuiNavFlagsForState(KioskState::STATE_RUNTIME_OVERLAY);
    RuntimeOverlay::GetInstance().Render();
}

void KioskUI::CompositeActiveState() {
    if (!m_context_initialized || !m_backend_initialized || !m_window) return;

    KioskState state = GetManager().GetState();
    if (state != KioskState::STATE_COUNTDOWN_IDLE &&
        state != KioskState::STATE_SHELL_INTERACTIVE &&
        state != KioskState::STATE_RUNTIME_OVERLAY) {
        return;
    }

    UpdateImGuiNavFlagsForState(state);
    NewFrame();
    if (state == KioskState::STATE_COUNTDOWN_IDLE) {
        RenderCountdownBanner(GetManager().GetWatchdogRemainingSec());
    } else if (state == KioskState::STATE_SHELL_INTERACTIVE) {
        RenderInteractiveShell();
    } else if (state == KioskState::STATE_RUNTIME_OVERLAY) {
        RenderRuntimeOverlayPlaceholder();
    }
    RenderFrame();
}

std::string KioskUI::GetImGuiVersion() const {
    return IMGUI_VERSION;
}

namespace {

// The UI side of the core's KioskFrontend port (installed by sdlmain)
class KioskUiFrontend : public KioskFrontend {
public:
    bool InitializeHeadless(KioskManager& manager) override {
        // Creates the ImGui context once; (re)attaches the manager every time
        return KioskUI::GetInstance().InitializeContext(manager);
    }
    void Shutdown() override { KioskUI::GetInstance().Shutdown(); }
    bool HasDisplay() const override { return KioskUI::GetInstance().IsBackendInitialized(); }
    std::string GetToolkitVersion() const override { return "ImGui " + KioskUI::GetInstance().GetImGuiVersion(); }
    void OnCatalogChanged() override { KioskUI::GetInstance().InvalidateCatalogCache(); }
    void OnPreBootLoopBegin() override { KioskInputRouter::GetInstance().InitializeControllers(); }
    void OnPreBootLoopEnd() override { KioskInputRouter::GetInstance().ShutdownControllers(); }
    void OnInputDeviceEvent(const SDL_Event& event) override {
        KioskInputRouter::GetInstance().ProcessSDLEvent(event, false);
    }
    void OnEnterRuntimeOverlay() override { RuntimeOverlay::GetInstance().OnEnterOverlay(); }
};

} // anonymous namespace

KioskFrontend& KioskUI::GetFrontend() {
    // Construct the UI singletons the adapter forwards to first, so they outlive it
    (void)KioskUI::GetInstance();
    (void)KioskInputRouter::GetInstance();
    (void)ViewCarousel::GetInstance();
    (void)RuntimeOverlay::GetInstance();
    static KioskUiFrontend frontend;
    return frontend;
}

#endif // defined(C_KIOSK)
