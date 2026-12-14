# Kiosk UI Remediation Plan

**Project:** DOSBox-X Kiosk Edition
**Document Status:** Complete: Parts A–I merged (PR #41–#49) by December 14, 2026
**Created:** December 12, 2026, from a static review of `src/kiosk/ui/**` at `5ee0e534a`
**Feature Branches:** one `fix/kiosk-ui-<part>` backlog-fix branch per part, each cut from `master` (decision D2; see [§5](#5-branching-and-verification))
**Reference Documents:**
- [`DOSBox-X_Kiosk_Implementation_Plan.md` – Phase 5](./DOSBox-X_Kiosk_Implementation_Plan.md#phase-5-pre-boot-shell--big-picture-ui) (the shell this plan fixes)
- [`Phase9_Hardening_Plan.md`](./Phase9_Hardening_Plan.md) (current phase; this plan must not stack on it)
- [ADR 0002: core, services and UI in one direction, with one job worker](./adr/0002-layering-core-services-ui-and-one-job-worker.md)
- [`upstream-landmarks.md`](./upstream-landmarks.md) (before touching `sdlmain.cpp`)

---

## 1. Why this plan exists

A review of the kiosk UI found that the architecture is sound: the core never calls the UI, the UI polls generation counters, no SQLite query runs per frame, and the toast queue is careful. The defects sit at the edges:

- **Input ownership.** The shell's carousel tabs have one input owner (`KioskInputRouter`), but modals and the runtime overlay do not. Modals cannot be dismissed with Esc or gamepad B, and the overlay handles Enter/A twice.
- **Data safety.** Some one-click actions delete more than the user is told: deleting a machine cascades to its games, and removing a pool image cascades to caddy bindings.
- **Appliance fit.** The UI is drawn at 13 px with fixed pixel sizes, needs a physical keyboard for several fields, and shows developer enum values in Settings.

All findings were found by reading the code; none was reproduced at runtime. Each part below starts by writing a failing test (or a reproduction for the ones that cannot be unit-tested) before changing code.

## 2. Findings

Severity: **H** = bug or data loss, **M** = usability on a controller-driven appliance, **L** = polish. "Confirmed" means the code path was traced end to end.

| # | Sev | Finding | Location | Part |
|---|---|---|---|---|
| F1 | H | Modals cannot be dismissed with Esc or gamepad B (confirmed). The router drops both while a popup is open, and ImGui never closes modals on cancel. The "Cancel [Esc/B]" label is wrong. | `input_router.cpp:277-288`, `:373-376`; `kiosk_ui.cpp:236-253`, `:561-568`; `view_carousel.cpp:51-69`; `imgui.cpp:15339` | A |
| F2 | H | Runtime overlay double-dispatch: each event reaches both `RuntimeOverlay::HandleInputEvent` and ImGui nav. Selection and focus drift apart; Enter/A can hot-swap one disk and also press the focused button (Quit to Hub, Ctrl+Alt+Del). | `sdlmain.cpp:5999-6000`; `runtime_overlay.cpp:488-538`; `kiosk_ui.cpp:504-524`; `view_disk_caddy.cpp:456-458` | A |
| F3 | H | "Delete Machine" cascades to every catalog item on that machine, but the dialog says only "remove from catalog". Container machines are shared across imports and also match user-made Integrated DOS machines. | `kiosk_db.cpp:1261`; `carousel_modals.cpp:412`; `archive_importer.cpp:811-818` | B |
| F4 | H | Changing an item's hardware type drops its per-game `.conf` overrides. | `carousel_modals.cpp:134` vs `archive_importer.cpp:680` | B |
| F5 | H | Carousel selection is an index into a list sorted by favourite and last-played, so the highlight jumps after Favorite, a launch, or a scan; a second F toggles a different game. | `carousel_data.cpp:88-97`; `view_carousel.cpp:75-107`; `kiosk_ui.cpp:557-559` | C |
| F6 | H | The countdown screen's buttons can never be clicked: during the countdown, events go only to `HandlePreBootInputEvent` (confirmed). | `view_watchdog.cpp:197-208`; `sdlmain.cpp:6154-6155` | A |
| F7 | M | Removing a pool image has no confirmation and cascades its caddy bindings (an imported game can lose its CD). | `carousel_media_tab.cpp:334-340`, `:431-438`; `kiosk_db.cpp:1287` | B |
| F8 | M | "Exit Kiosk", "Quit to Kiosk Hub" and "Send Ctrl+Alt+Del" act on one click. On the appliance (`Restart=always`) "Exit Kiosk to Host OS" only restarts the kiosk. | `kiosk_ui.cpp:740`, `:878`; `runtime_overlay.cpp:937-943` | D |
| F9 | M | With a search filter that matches nothing, Enter/A boots Quick DOS. | `view_carousel.cpp:76-81` | C |
| F10 | M | No font is loaded or scaled; the default 13 px bitmap font is stretched with `SetWindowFontScale`; all sizes are fixed pixels; the em dash renders as `?`. | `kiosk_ui.cpp`, `carousel_grid.cpp`, `view_watchdog.cpp`; `carousel_media_tab.cpp:136`; `runtime_overlay.cpp:896` | E |
| F11 | M | No on-screen keyboard; the existing-HDD path has no file picker. Controller-only users cannot fill text fields. | `view_wizard.cpp:793`; all `InputText*` call sites | G |
| F12 | M | Settings shows raw enum values; the overlay hotkey is unvalidated free text that falls back silently; the footer always says F12+D; a theme preview stays after leaving without saving. | `kiosk_ui.cpp:591-743`, `:868`; `kiosk_main.cpp:523-559` | F |
| F13 | M | Main-thread I/O: the file picker stats every directory entry; opening the overlay inspects every pool image; batch "Add" inspects files one by one on the UI thread. | `carousel_file_picker.cpp:267-291`; `runtime_overlay.cpp:203-206`; `carousel_data.cpp:155-180` | H |
| F14 | M | Ctrl+click on sliders accepts out-of-range values (negative boot timeout, HDD > 4096 MB, review page disagrees with the created file). | `kiosk_ui.cpp:603`; `view_wizard.cpp:770` | F |
| F15 | L | Popup and header IDs are built from user strings: a group called "Ungrouped" clashes with the synthetic one; `##` in names truncates labels. | `carousel_media_tab.cpp:203`; `runtime_overlay.cpp:877`; `kiosk_ui.cpp:648`, `:668`; `carousel_modals.cpp:524` | I |
| F16 | L | "Import USB Archive (N)" only pre-fills the first archive. | `carousel_media_tab.cpp:125-126` | I |
| F17 | L | Wizard: B/Backspace keeps a stale error; an Integrated DOS host folder carries over as the HDD image path; the config preview omits installer bindings. | `view_wizard.cpp:546-550`, `:660-662`, `:781`, `:882-883` | I |
| F18 | L | D-pad and hat do not auto-repeat; axes of joysticks without a controller mapping are ignored; carousel easing is frame-rate dependent. | `input_router.cpp:253-275`, `:378-389`; `carousel_grid.cpp:333`, `:515` | A, I |
| F19 | L | `AddMediaFileToPool` reports any insert failure as "already exists". | `carousel_data.cpp:147` | I |
| F20 | L | The file picker can browse the whole filesystem from `/` on the appliance. | `carousel_file_picker.cpp:386-391` | H |
| F21 | L | Deleting the item or machine that is the default boot target leaves `default_target_uuid` dangling. | `carousel_modals.cpp:418-428` | B |

## 3. Decisions

Both decisions were taken on December 12, 2026: **D1 uses explicit container machines** and **D2 uses `fix/kiosk-ui-*` backlog branches**, the recommended options below.

**D1. Container machines (decided: explicit containers).** Imports attach games to shared "container" machines found by archetype and override delta. Today any Integrated DOS machine with the same archetype and no overrides qualifies, including ones the user made in the wizard, and the Machines tab lets the user delete them.

- **Recommended:** make containers explicit. Add `machines.is_container` (schema version bump). `GetOrCreateContainerMachine` matches only containers. The Machines tab lists containers in a separate, collapsed "Import containers" group that cannot be deleted while any item references it. Migration: mark as containers the Integrated DOS machines whose name ends in `" (Container)"` (the importer's naming, `archive_importer.cpp:823`) **and** that only items with `launch_mechanism = INTEGRATED_AUTOEXEC` reference. Leave user machines that already host imported items alone; the delete warning (Part B) covers them.
- **Alternative:** keep the shared lookup and only make deletion safe (warning with counts, refuse while referenced). Smaller, but imports keep landing on user machines.

**D2. Branching (decided: backlog fix branches).** [AGENTS.md §5](../../AGENTS.md) forbids stacking phases, and Phase 9.5 is still open.

- **Recommended:** treat Parts A–I as backlog fixes on `fix/kiosk-ui-*` branches off `master`, the way `fix/kiosk-scan-classification` (PR #35) was handled, one PR per part.
- **Alternative:** close Phase 9, then run this plan as Phase 10 with `feat/kiosk-phase-10-partN` branches.

## 4. Progress tracker

| Part | Scope | Findings | Status | Commits / PR |
|---|---|---|---|---|
| **A** | Input ownership: modals, overlay, countdown, D-pad repeat | F1, F2, F6, F18 (input) | ✅ Merged: Esc/B close modals, overlay nav has one owner (disk cards made navigable), Enter/A boots from the countdown, D-pad/hat/unmapped-axis repeat; 263 kiosk tests (+7) | `bbbf0a63d`, PR #41 |
| **B** | Data safety: delete/remove warnings, container machines, overrides, default target | F3, F4, F7, F21 | ✅ Merged: schema v4 `machines.is_container` (migrated by the D1 rule, plus no hard disk and at least one imported item), imports reuse containers only, one delete dialog that names dependents (machines, items, pool images) and refuses a container that filled meanwhile, hardware change keeps overrides in one transaction, auto-boot resets when its target goes; 267 kiosk tests (+4) | `eb0d2650f`, `2fa0ab55b`, `2792c4e2b`, PR #42 |
| **C** | Carousel selection by id; empty-search Enter | F5, F9 | ✅ Merged: Games, Applications and Machines keep the selection by id (re-found after every catalog reload; a gone item hands over to the neighbour at its position), Enter on a filter that matches nothing does nothing and the carousel says no titles match; Clear and typing re-filter in the same frame; 268 kiosk tests (+1) | `242148a51`, `d3524a94e`, PR #43 |
| **D** | Confirmations and exit wording | F8 | ✅ Merged: `KioskConfirmModal` (Esc/B cancels, Cancel has default focus) asks before leaving the kiosk from the footer and Settings; the action reads "Restart Kiosk" on the appliance and "Exit to Desktop" elsewhere; the overlay's Ctrl+Alt+Del and Quit arm on the first press and act on a second within 3 s, keep focus while armed (`###` ids), and any other overlay control disarms them; 271 kiosk tests (+3) | `ba261071e`, `2af62aa4b`, PR #44 |
| **E** | 10-foot readability: font, scale, sizes | F10 | ✅ Merged: embedded Open Sans (OFL) at 16 logical px; the whole UI scales with the window height (1 up to 720 px, then in proportion, max 3) by laying out in logical pixels and rendering at that framebuffer scale, so fonts rasterize at full resolution; `SetWindowFontScale` replaced by `PushFont(nullptr, size)`; a test checks UI string literals against the font; the pointer is re-sent when the scale changes; 274 kiosk tests (+3) | `ac7cec764`, `6901ea6b8`, `b2e179671`, PR #45 |
| **F** | Settings: labels, hotkey, theme preview, slider clamps | F12, F14 | ✅ Merged: Settings shows labels over stored codes; the overlay hotkey is two combos (held key + letter, or F1–F10 alone) checked by `KioskManager::ParseOverlayHotkey`, and a spec it rejects cannot be saved; the footer shows the configured key; the theme previews only on Settings, with "Unsaved changes" by Save; the timeout and HDD sliders clamp typed values, and `UpdateConfig` clamps the timeout to 0..120; 277 kiosk tests (+3) | `68499f0c1`, `8eac01129`, PR #46 |
| **G** | Controller text entry: on-screen keyboard, HDD picker | F11 | ✅ Merged: every shell text field goes through `KioskInputText` / `KioskInputTextWithHint`; gamepad A on a field opens `KioskOnScreenKeyboard` (a copy of the text, the field's byte limit, UTF-8 safe), Done writes back, Cancel / Esc / B do not; the keyboard nests in the field's dialog and closes if the field goes away; the wizard's existing-HDD path has **Browse...** (`FilePickerTarget::HDD_IMAGE`: `.img`, `.vhd`, `.ima`); gamepad X is reserved so it cannot reach the title bar; 280 kiosk tests (+3) | `830f4b1fa`, `d8b796baf`, `ab900f199`, PR #47 |
| **H** | Main-thread I/O and picker scope | F13, F20 | ✅ Merged: batch "Add Selected" / "Add All in Folder" is one `MUST_FINISH` job (the picker shows "Adding N images..." and the result comes as a notice); the listing uses `d_type` on Linux, stats only symlinks, unknown types and listed files, and stops at 5,000 entries; opening the overlay completes pool rows from what they store and inspects only images with no pool row; on the appliance the picker stays under the data root and the USB bridge's mount roots (`KioskUsbBridge::DefaultLinuxWatchRoots()`; "Locations" replaces /, Home and App Dir); subfolders are kept ahead of the cap; the batch job always clears its in-flight state and stops between files at shutdown; the job worker is joined before the USB bridge shuts down; 284 kiosk tests (+4) | `0b4c0695a`, `22e6560d4`, `32744796b`, PR #48 |
| **I** | Polish | F15–F19 (rest) | ✅ Merged: user text in labels and combo previews goes through `KioskDisplayText` / `KioskLabel` (shown in full, IDs from keys or indices); group headers take their ID from the stored group key; "Import USB Archive (N)" lists every archive; wizard Back clears the error, the Integrated DOS host folder and the hard disk image path are kept apart, and the config preview includes the installer media; carousel easing is time-based; `InsertMedia` tells a duplicate from other failures, which get their own toast; 289 kiosk tests (+5); group headers hash their key as bytes (`KioskPushKeyId`); the wizard preview caches its autoexec inputs | `918bbe2c7`, `a0df7c3fc`, `82fe1be8b`, PR #49 |

Order: A first (D and G depend on it, and it fixes the most visible defects); then B; C, H and I can run in any order; E before F and G because they lay out new widgets.

## 5. Branching and verification

Every part follows [AGENTS.md §5](../../AGENTS.md):

1. Branch from `master` as `fix/kiosk-ui-<part>` (D2), for example `fix/kiosk-ui-input-ownership` for Part A. One part per branch and PR; start the next part's branch only after the previous PR merges.
2. Write the failing test first. UI tests run headless: `KioskUI::InitializeContext()` on a private `:memory:` core, then `NewFrame()` / `RenderInteractiveShell()` / `RenderFrame()`, feeding input through `KioskUI::ProcessEvent()` (SDL events) or `ImGui::GetIO().AddKeyEvent()` (nav keys).
3. Build `Debug SDL2|x64` and the non-SDL2 `Debug|x64` with `.agents/skills/msbuild-runner/scripts/build.ps1`; run `test-kiosk.ps1` and `test-kiosk.ps1 -Tests -TestFilter "Kiosk*"`.
4. If a part touches `sdlmain.cpp` or another upstream file, keep the change inside `#if defined(C_KIOSK)`, read `upstream-landmarks.md` first, and run the baseline-vs-HEAD harness. Only Part A is expected to need this, and only if the overlay loop changes.
5. For Part B (schema change), also run the Linux build through `buildroot-runner`.
6. Stage, run `code-reviewer` on `git diff master`, fix critical findings, re-run build and tests, commit (`fix(kiosk): ...`), open the PR, and handle CodeRabbit.
7. Live-check the changed screens on the desktop build with a gamepad and keyboard only (no mouse), using a seeded catalog (see the memory note on kiosk live testing).

---

## 6. Parts

### Part A — Input ownership (F1, F2, F6, F18 input)

**Goal:** every screen has exactly one owner for directional, confirm and back input, and Esc/B always means "back".

**A1. Modal dismissal (F1).**
- In `KioskInputRouter::ProcessSDLEvent`, let Escape and controller B (and unmapped joystick button 1, as today) through `suppress_actions` and push `ACTION_BACK`. All other keys stay suppressed.
- `KioskUI::ProcessEvent` decides whether a back press may close a modal. It sends `ACTION_BACK` only when:
  - no item is active (an active text field gets Esc to cancel the edit, which ImGui already handles), and
  - the topmost open popup is a modal (`ImGuiWindowFlags_Modal` on `g.OpenPopupStack.back()`, read through `imgui_internal.h`, which `kiosk_ui.cpp` already includes). A combo or other non-modal popup on top is closed by ImGui's own cancel, so the router must not close the modal under it.
- Add a `CloseTopModal()` path that closes only the innermost kiosk modal (the file picker before the import modal behind it), replacing the "clear every flag" block in `ViewCarousel::HandleAction`.
- Keep the "Cancel [Esc/B]" label; it becomes true.

Tests: open each carousel modal headlessly (set the flag, render a frame), send `SDLK_ESCAPE` and a controller-B event through `KioskUI::ProcessEvent`, render two frames, assert the modal flag is false and `ImGui::IsPopupOpen` is false. Nested case: file picker over import modal; first Esc closes only the picker. Negative cases: Esc while the import path field is active leaves the modal open; Esc with the archetype combo open closes only the combo.

**A2. Runtime overlay single owner (F2).**
- Make ImGui nav the only owner of directional and confirm input in the overlay. Remove the Left/Right/Enter/A/D-pad handling from `RuntimeOverlay::HandleInputEvent`; keep only the view toggle (V/F2/Y) and B → resume, which ImGui does not use.
- Derive `m_selected_caddy_index` from ImGui focus: in the shelf and list loops, when `ImGui::IsItemFocused()` on a card or row, set the index. Drop the `|| params.is_selected_focused` highlight so only one card looks selected.
- On `OnEnterOverlay`, set nav focus to the first card (`SetItemDefaultFocus` already runs; make sure it runs on the first frame after entering, not only while the index matches).
- The Escape handling in the overlay loop (`sdlmain.cpp:5990-5995`) stays as is.
- Found while implementing: in ImGui 1.93 `InvisibleButton` is left out of navigation unless it is given `ImGuiButtonFlags_EnableNav`, so the disk cards were never reachable by keyboard or gamepad navigation. The arrows moved ImGui focus between the overlay's buttons while the overlay's own selection moved between cards, and Enter both swapped the selected disk and pressed the focused button. `RenderMediaCard` now passes the flag, which also makes the Media Pool cards reachable.

Tests: headless overlay with two caddy entries and a stub media bridge (add a seam if the existing 43 overlay tests do not have one). Inject `ImGuiKey_RightArrow` then `ImGuiKey_Enter` via `io.AddKeyEvent`; assert exactly one hot-swap, of the second entry, and that no footer button fired.

**A3. Countdown screen (F6).**
- Replace the three dead buttons with a key legend: "Enter / A: boot now · any other key, click or button: open the Kiosk menu". Remove "Exit Kiosk" from this screen (it is reachable from the shell).
- In `KioskManager::HandlePreBootInputEvent`, treat `SDLK_RETURN`, `SDLK_KP_ENTER` and controller A as "boot now" (`TriggerDefaultBootAction()`); every other intentional input keeps cancelling to the shell.

Tests: feed each event type to `HandlePreBootInputEvent` in `STATE_COUNTDOWN_IDLE` and assert the resulting state (launch vs `STATE_SHELL_INTERACTIVE`).

**A4. Repeat and unmapped joysticks (F18, input half).**
- Give the D-pad (controller buttons, tracked on BUTTONDOWN/BUTTONUP) and joystick hats the same initial-delay/interval repeat the left stick has, through the existing `ControllerAxisState`-style map.
- Handle `SDL_JOYAXISMOTION` axes 0 and 1 for joysticks that are not game controllers, through `HandleAnalogAxis`.
- When an axis changes direction while actions are suppressed, schedule its first repeat `REPEAT_INITIAL_DELAY_MS` after suppression ends instead of firing at once.

Tests: extend the router tests with held D-pad and hat sequences and timestamps.

**Done when:** every modal closes with Esc and B; the overlay swaps the focused disk once per press; the countdown boots on Enter/A; held D-pad scrolls.

### Part B — Data safety (F3, F4, F7, F21)

**B1. Explicit container machines (decision D1).**
- Schema: add `machines.is_container INTEGER NOT NULL DEFAULT 0`, bump `kSchemaVersion`, and migrate with the rule in D1 inside the existing migration transaction.
- `MachineRecord.is_container`; `GetOrCreateContainerMachine` matches `is_container = 1` only and creates containers with it set.
- Machines tab: list containers in a collapsed "Import containers" section after user machines; no Delete button while `CountCatalogItemsForMachine(id) > 0`.
- *As built:* the Machines tab is a single carousel, so containers sort after user machines (`GetAllMachines`) with an "Import container: N imported items" note instead of a collapsed section. The migration also requires no hard disk image, which the importer never sets, and at least one imported item: an empty machine with the importer's name is left a user machine (PR #42 review). The delete refuses an import container that an import filled after its dialog opened. The pool-image count is `CountCaddiesUsingMedia` (distinct games and machines, not bindings).

**B2. Honest delete dialog (F3).**
- When the delete modal opens (not per frame), load the number and first few titles of catalog items on the machine (`KioskDatabase::GetCatalogItemsForMachine` or a count query).
- Text: "Delete 'X'? This also removes N games and applications installed on it: A, B, C… Disk image files are not deleted." The confirm button reads "Delete machine and N items".
- For catalog items, keep the current text.

**B3. Keep overrides when changing hardware (F4).**
- In the context modal's hardware combo, look up the item's current machine and pass its `custom_conf_overrides` to `GetOrCreateContainerMachine`. Wrap the lookup, create and item update in one `KioskDatabase` transaction.

**B4. Confirm pool removal (F7).**
- Both "Remove" buttons open a confirm modal. On open, count caddy bindings that use the image (`CountCaddyBindingsForMedia`). If any exist, say so: "It is attached to N games or machines; they will lose this disk."

**B5. Default boot target (F21).**
- After a successful delete of the item or machine that `default_target_uuid` names, reset the config to `DEFAULT_DOSBOX` through `KioskUI::SaveConfig` and show a toast saying so.

Tests: migration test (a v(N-1) file with a container, a user machine, and a user machine with an imported item → only the first marked); `GetOrCreateContainerMachine` ignores a matching user machine; hardware change preserves overrides; delete-modal text includes the count; deleting the default target resets the config. Linux build via `buildroot-runner` for the schema change.

**Done when:** no single confirmation hides a cascade, imports never attach to user machines, and per-game overrides survive a hardware change.

### Part C — Carousel selection (F5, F9)

- Replace `m_selected_game_idx` / `m_selected_app_idx` with the selected item **id** per tab (keep the index getters for tests, computed from the id).
- Each frame and in `HandleAction`, resolve the id in the filtered, sorted list. If it is gone (deleted, moved to the other tab, filtered out), select the neighbour at the old index, clamped, and store that item's id.
- Machines tab: same, with `"default"` as the id of the Quick Start slot.
- F9: on Games/Applications, `ACTION_CONFIRM` with no visible items launches Quick DOS only when no search filter is active (the empty-library state offers that button). With an active filter it does nothing.
- Update the comment at `kiosk_ui.cpp:557-559` to match.

- *As built:* `KioskUI::EnsureCatalogCacheLoaded` calls `ViewCarousel::SyncSelections()` after each reload, so the "neighbour at the old index" is the item's latest position even when no frame renders between two changes. A filter that matches nothing shows "No games match ..." instead of the empty-library card and its Boot Default button.

Tests: favourite the 5th of 6 items → the same item stays selected and moves to index 0; a second F unfavourites the same item; a catalog change that inserts an item before the selection keeps the selection; Enter with a non-matching filter does not change state.

### Part D — Confirmations and exit wording (F8)

**Requires Part A** (so Esc/B dismisses the new dialogs).

- Add one reusable confirm modal to the shell (`ui/confirm_modal.{h,cpp}`, registered with `add-source.ps1`): title, body, confirm label, callback. Use it for "Exit Kiosk" in the footer and in Settings.
- Label by host profile: on `KioskHostProfile::APPLIANCE_KMSDRM` the action reads "Restart Kiosk" (the service restarts it); on the desktop "Exit to Desktop".
- In the runtime overlay, Esc is taken by the overlay loop to resume, so use arm-then-confirm buttons instead of a modal: the first press of "Quit to Kiosk Hub" or "Send Ctrl+Alt+Del" turns the button into "Press again to quit (unsaved progress is lost)" for 3 seconds; a second press within that time acts.

Tests: confirm modal calls the callback only on confirm; Esc/B cancels it; overlay arm timer expires without acting.

### Part E — 10-foot readability (F10)

- Load a scalable font once in `InitializeContext`. Recommended: Open Sans Regular from `contrib/fonts/` (check its licence file), compiled into the binary with ImGui's `binary_to_compressed_c` so the appliance does not depend on an install path.
- ImGui 1.93 has dynamic font sizes. Set `style.FontSizeBase` from a UI scale and replace every `SetWindowFontScale(x)` with `PushFont(nullptr, style.FontSizeBase * x)` / `PopFont()`.
- UI scale: `clamp(display_height / 720, 1.0, 3.0)`, recomputed when `io.DisplaySize` changes. Apply it to the style through `ScaleAllSizes` on a fresh copy of the base style (not cumulatively), and introduce a `KioskUI::Px(float)` helper for the hard-coded pixel sizes (card sizes, button sizes, child heights, modal sizes).
  - **As built:** instead of `ScaleAllSizes` and `Px()` at the ~430 hard-coded sizes, `KioskUI::NewFrame` lays the UI out in logical pixels (`io.DisplaySize = window / scale`) and renders it at `io.DisplayFramebufferScale * scale`, ImGui's Retina path. Every size, padding and font grows together with no call-site changes, and ImGui 1.92+ rasterizes fonts at the framebuffer density, so text stays sharp. Only the mouse position needs converting: motion events (`KioskUI::ScaleMouseEventForUi`) and the SDL backend's global-mouse fallback before the window has mouse focus (re-queued in logical pixels in `NewFrame`). New UI code keeps writing sizes for a 720-pixel-tall screen.
- Replace non-ASCII punctuation in UI strings with ASCII if the chosen font lacks it; add a pre-commit-style test that scans `src/kiosk/ui` string literals for characters the embedded font does not cover.

Tests: headless frames at 640×480, 1280×720, 1920×1080 and 3840×2160 render without asserts, and the font size grows with the display. Live-check on a TV-sized window.

### Part F — Settings (F12, F14)

**After Part E** (new layout).

- Show labels and store codes: "Default DOSBox-X", "Last played", "A specific machine", "A specific game or application"; "Disk shelf" / "List"; "Amber CRT" / "Green CRT" / "Classic blue". Keep the code arrays as the source of truth beside the label arrays.
- Overlay hotkey: replace the text field with a combo of supported specs (F1–F12 alone, or F10/F11/F12/Ctrl/Alt + a letter). Expose the parser from `kiosk_main.cpp` as a static `KioskManager::ParseOverlayHotkey(spec, out_mod, out_key) -> bool` and reject anything it does not accept. The shell footer hint reads the configured hotkey.
  - **As built:** two combos, the held key ("Hold F12 +" … "A function key alone") and the key (A–Z, or F1–F10). F11 and F12 alone are refused: each is the first key of a built-in chord (F11+O, F12+D), so the overlay would open on it and close again on the chord's second key. The old parser allowed them. Specs are stored in display form (`Ctrl+X`). `NormalizeOverlayHotkey` gives that form, or `""` for a spec the parser rejects. A stored spec the parser rejects runs as F12+D, as before; Settings says so and saving replaces it.
- Theme preview: keep the preview while on Settings; when leaving the tab without saving, re-apply the saved theme. Show "Unsaved changes" next to Save while the draft differs from the cached config.
- Add `ImGuiSliderFlags_AlwaysClamp` to the boot-timeout and HDD-size sliders. Also clamp `boot_timeout_sec` to 0..120 in `KioskDatabase::UpdateConfig` so other writers cannot store a bad value.

Tests: parser accepts and rejects the documented specs; saving an invalid hotkey is impossible; leaving Settings restores the saved theme; out-of-range values are clamped on save.

### Part G — Controller text entry (F11)

**After Parts A and E.**

- Existing HDD image: add a "Browse..." button using the in-kiosk file picker with a new `FilePickerTarget::HDD_IMAGE` (`.img`, `.vhd`, `.ima` filter).
- On-screen keyboard: a kiosk modal (`ui/onscreen_keyboard.{h,cpp}`) that opens when a text field is activated with gamepad navigation (`ImGui::GetIO().NavInputSource` / last input was a gamepad). QWERTY grid plus Space, Backspace, Shift, Done, Cancel; edits a copy of the buffer and writes it back on Done. Esc/B cancels (works because of Part A).
- Apply it to every `InputText*` in the shell through one wrapper (`KioskInputText`) so new fields get it automatically.
  - **As built:** the wrapper draws the keyboard right after its field, so the keyboard's popup nests in whatever dialog holds the field (opened at the top level, ImGui would close that dialog). A keyboard whose field is not drawn in a frame is cancelled (`EndFrame`). Gamepad activation is `ActiveIdSource == Gamepad` on the frame the field activates; the wrapper clears the active id and the field's IME request, so no system keyboard starts. On the keyboard, X is Backspace, Y Space and Start Done.

Tests: wrapper opens the keyboard only for gamepad activation; Done writes the buffer, Cancel leaves it unchanged; buffer-size limits are respected.

### Part H — Main-thread I/O and picker scope (F13, F20)

ADR 0002 puts background **writes** on the one job worker. Work here is split accordingly:

- **Batch media add:** "Add Selected" and "Add All in Folder" submit one `MUST_FINISH` job to the job worker that inspects and inserts the files; the result comes back as a notice and the picker shows "Adding N images...". Single "Inspect & Add" can stay synchronous.
- **Directory listing:** stays on the UI thread but becomes cheap: on Linux use `dirent::d_type` and `stat` only entries whose type is unknown or whose name passes the filter (for the size column); cap a listing at 5,000 entries with a "(more entries not shown)" row.
- **Overlay open:** stop re-inspecting every pool image in `OnEnterOverlay`. Pool rows already store the inspected type, labels and style from when they were added; inspect only synthesized entries that have no pool row.
- **Picker scope (F20):** on `APPLIANCE_KMSDRM`, root the picker at the data root and the USB mount root (`/run/media/kiosk`), with a "Locations" list instead of `/` and Home.
  - **As built:** every refresh clamps the folder: a path outside the roots, after `realpath` resolves symlinks and `..`, shows Locations instead. This covers Up from a root, a remembered folder and a symlink pointing out. Locations lists the roots that exist. The appliance creates `/run/media/kiosk` at startup, so it is always listed; sticks mount in folders beneath it, so **Up** from a stick goes to `/run/media/kiosk` and **Up** again to Locations. On Linux the check resolves the exact name the picker opens (a backslash is part of a name); a path that does not resolve is outside. The batch job takes the database and USB bridge from `KioskUI::Core()` when it is submitted, so it never reaches into `KioskUI` from the worker thread. Pool rows are completed without opening the image (`CompletePoolMediaRecord`); a row with no stored type is still inspected.

Tests: listing with `d_type` matches the old listing on a fixture directory; batch add runs on the worker and reports counts; overlay open performs no inspection for pool-backed entries (count calls through a seam); appliance picker cannot navigate above its roots.

### Part I — Polish (F15–F19 rest)

- **IDs (F15):** build ImGui IDs from record ids or indices, never from user text (`"###mp_grp_" + index`); render user text with `TextUnformatted` or escape `#` in labels passed to `Selectable` / `BeginCombo` (a small `ImGuiSafeLabel()` helper that appends `###id`).
- **USB import (F16):** when there are several archives, the button opens a small chooser listing them.
- **Wizard (F17):** `HandleAction(ACTION_BACK)` clears `m_last_error`; keep separate buffers for the Integrated DOS host folder and the HDD image path; pass the installer bindings to the config preview.
- **Easing (F18 rest):** make the carousel scroll easing time-based (`1 - exp(-k * dt)` with `io.DeltaTime`).
- **Insert errors (F19):** have `InsertMedia` report "already exists" (constraint violation) separately from other failures, and show a different toast for each.
  - **As built:** `KioskDisplayText()` (`ui/ui_label.h`) puts a zero-width space (U+200B, in the embedded Open Sans) after each `#` that another `#` or the end of the text follows, so ImGui shows the name in full and finds no ID marker in it; `KioskLabel(text, scope, index)` adds `###scope_index`. Settings, the caddy, import and wizard combos show names through it. The Media Pool and overlay group headers push the stored group key as an ID hashed as plain bytes (`KioskPushKeyId`: `PushID(const char*)` would read `###` in a key, so `A###B` and `B` would share a scope; the synthetic "Ungrouped" uses its own scope) instead of building an ID from the shown name. With several USB archives the import dialog shows an **On USB** chooser (an archive whose path does not fit the 1,024-byte path box is left out, with a message, rather than cut short); the plain **Import GOG / Steam** buttons (Games, Applications, Media Pool, all through `OpenImportModal`) show none, and closing the dialogs clears the list. The wizard keeps `m_host_dir_buf` (Integrated DOS) apart from `m_hdd_path_buf`, and `SetBootMode` puts the matching one in the draft. `ViewWizard::BuildConfigPreview()` resolves the installer bindings from the pool cache and, for a new blank hard disk machine, previews the installer boot; an existing image counts as installed, as `CommitMachine` records it, so its preview boots C:. The flag comes from the image mode, not the draft, and the autoexec inputs (database and media reads) are rebuilt only when the bindings, the USB mounts or the USB DOCUMENTS auto-mount setting change, not every frame. The easing rate is 15/s (the old 0.22 per 60 Hz frame), with `dt` capped at 0.25 s. `InsertMedia(media, &already_exists)` sets the flag only for `SQLITE_CONSTRAINT_UNIQUE` / `_PRIMARYKEY`; `MediaAddStatus::NOT_SAVED` gets its own toast and its own count in the batch notice.

Tests: a group named "Ungrouped" and one named `a##b` render as separate headers with full names; wizard back clears the error; easing reaches the target in the same wall time at 30 and 144 fps.
  - **As built:** the label test checks what ImGui renders and hashes for such names (`FindRenderedTextEnd`, `ImHashStr`) and draws the Media Pool tab with them; the header scopes are compared for `A###B`, `B` and `C###B`.

---

## 7. Out of scope

- Adding a mouse-free path to every detail-panel button on the carousel tabs: the context menu (M / Start) already exposes them, and Part A makes it dismissable.
- Box art and screenshots (the carousel's procedural covers stay).
- Localisation.
