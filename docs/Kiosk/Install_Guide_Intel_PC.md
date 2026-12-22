# Installing DOSBox-X Kiosk on an Intel-based PC

A step-by-step guide to turning an Intel x86_64 PC or laptop into a dedicated DOSBox-X Kiosk appliance: you press the power button and the kiosk appears, with no desktop underneath.

> [!WARNING]
> **Lightly tested on real hardware.** The appliance image has been built and boot-tested in QEMU (UEFI), and booted once on a Lenovo U330 laptop (findings in section 6). Further hardware testing is still an open item in the [Phase 9 hardening plan](Phase9_Hardening_Plan.md) (9.5). Every step marked **(untested on hardware)** below is derived from the image's design and the QEMU tests, not from a real machine. Expect to hit problems, and use a spare PC and a spare drive.

> [!CAUTION]
> Flashing the image **erases the whole target drive**. Double-check the device before you write to it.

There is no prebuilt image to download. You build it yourself (step 3), which takes a few hours the first time.

---

## 1. Choose an install route

| Route | Result | Use it when |
|---|---|---|
| **A. Appliance image** (this guide, steps 2 to 9) | The PC boots straight into the kiosk. A read-only root and a crash-safe data partition make it safe to power off at the wall. | You have a PC you can dedicate to the kiosk. |
| **B. Debian / Ubuntu / Arch + systemd** | A normal Linux install that starts the kiosk at boot. | You want a general-purpose OS underneath. See [Route B](#route-b-systemd-on-debian-ubuntu-or-arch). |
| **C. Desktop mode** | You run `dosbox-x -kiosk-mode` from an existing Windows or Linux desktop. Nothing is installed to a drive. | You want to try the kiosk first. See [Route C](#route-c-desktop-mode-no-install). |

---

## 2. Prerequisites

### Target PC

| Item | Requirement |
|---|---|
| CPU | Intel or AMD 64-bit (x86_64). The image targets `core2` or newer. 32-bit-only CPUs cannot run it. |
| Firmware | **UEFI.** The image has a GRUB x86_64 EFI bootloader and no legacy BIOS (MBR) boot path. Most PCs from about 2012 onward have UEFI. Some can run it in "CSM" or "Legacy" mode: do not choose that. |
| Graphics | **Intel integrated graphics.** The image's kernel drives Intel (`i915`), virtio-gpu and QEMU's Bochs adapter, and falls back to the firmware framebuffer (`simpledrm`). AMD and NVIDIA GPUs have no kernel driver in the image yet. With one of those the kiosk may still show up through the firmware framebuffer, but that is untested. |
| RAM | 2 GB or more is a sensible minimum. This is a guess: the appliance has not been measured on real hardware. |
| Storage | Internal SSD or HDD, or a USB stick or USB SSD, of **at least 4 GB** (the image is about 2.8 GB). On first boot the data partition grows to fill the rest of the drive, so a bigger drive means more room for games. |
| Input | USB or built-in keyboard. A mouse or a game controller also works. |
| Audio | A sound device ALSA can drive (HDA on most Intel boards). Untested on hardware. |

### Build machine

You build on **Linux**, or on **Windows through WSL2** (Ubuntu).

- About **60 GB of free disk space** and **16 GB of RAM** (the guide's build settings are sized for a machine with 15 GB). The Mesa graphics stack pulls in LLVM, which is the longest and most memory-hungry part. Expect roughly **1.5 hours** for a build from scratch.
- Packages (Ubuntu / Debian names): `build-essential git wget cpio unzip rsync bc libncurses-dev file libelf-dev libssl-dev python3 perl`. Buildroot's [manual](https://buildroot.org/downloads/manual/manual.html#requirement-mandatory) lists the full set.
- **WSL2 only:** keep everything on the Linux filesystem (under `~`, not `/mnt/c`), and build with a `PATH` that has no Windows entries. Buildroot refuses a `PATH` with spaces in it. See [WSL2 notes](#wsl2-notes).

### A USB stick for games (optional)

A separate USB stick formatted FAT32, exFAT or ext4 to carry disk images and installers onto the kiosk. See [step 7](#7-add-games-and-software).

---

## 3. Build the appliance image

On the build machine (Linux, or the WSL2 Ubuntu shell):

```bash
# 1. Get the kiosk source
git clone https://github.com/hellstromme/dosbox-x-kiosk.git
KIOSK=$PWD/dosbox-x-kiosk

# 2. Get Buildroot 2025.02 LTS (tested with 2025.02.20)
git clone --branch 2025.02.20 --depth 1 https://gitlab.com/buildroot.org/buildroot.git
cd buildroot

# 2b. WSL2 only: Buildroot refuses a PATH containing spaces (Windows entries such as
#     "Program Files" are appended to it). Use a clean PATH for this shell
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

# 3. Configure with the kiosk's BR2_EXTERNAL tree
make O=$HOME/br-out BR2_EXTERNAL=$KIOSK/contrib/kiosk/buildroot dosbox_x_kiosk_x86_64_defconfig

# 4. Build. BR2_JLEVEL=4 keeps LLVM within about 15 GB of RAM; raise it on a bigger machine
make O=$HOME/br-out BR2_JLEVEL=4
```

The image is written to:

```
$HOME/br-out/images/dosbox-x-kiosk-appliance.img
```

It is a raw disk image with a GPT partition table and three partitions:

| Partition | Size | Contents |
|---|---|---|
| `KIOSK_ESP` | 256 MB | FAT32 EFI System Partition: GRUB, kernel, small initramfs |
| `KIOSK_ROOT` | 1.5 GB | Read-only SquashFS root |
| `KIOSK_DATA` | 1 GB (grows) | ext4: your catalog, games, disk images, logs |

**After you change or update the kiosk's source** (a `git pull`, a different branch), a plain `make` does not notice: the kiosk package is built from your local checkout and Buildroot treats it as up to date, so the old binary ends up in the new image. Force it, from the `buildroot` folder (the `O=` is needed because the build is out of tree):

```bash
make O=$HOME/br-out dosbox-x-kiosk-rebuild all BR2_JLEVEL=4
```

If the build is killed part-way (usually out of memory), lower `BR2_JLEVEL` and run the same `make` again: it carries on from where it stopped.

### Check it in QEMU first (recommended)

This catches a broken build before you touch real hardware. On Linux or WSL2 you need `qemu-system-x86_64`, OVMF, `mtools`, `e2fsprogs`, `squashfs-tools` and `python3`:

```bash
$KIOSK/contrib/kiosk/buildroot/qemu-boot-test.sh $HOME/br-out/images $HOME/qemu-boot-test 300
```

It prints PASS or FAIL for each check, and leaves `screen.png` and logs in the output folder. If this fails, do not flash the image.

### WSL2 notes

- Install Ubuntu with `wsl --install -d Ubuntu`, then do the whole build inside it.
- **Clean `PATH`:** WSL appends your Windows `PATH` to the Linux one, and entries like `C:\Program Files` contain spaces, so `make` stops with *"Your PATH contains spaces, TABs, and/or newline (\n) characters"*. Either run the `export PATH=...` line from step 2b in every new shell, or stop WSL appending Windows entries for good: put this in `/etc/wsl.conf` inside Ubuntu, then run `wsl --shutdown` from Windows and reopen Ubuntu:
  ```ini
  [interop]
  appendWindowsPath = false
  ```
  (With that setting, Windows programs such as `explorer.exe` are no longer on the Linux `PATH`. Copying files out through `/mnt/c/...` still works.)
- WSL2 may cap its memory at half your RAM. If the build is killed, raise the limit in `%UserProfile%\.wslconfig` (`[wsl2]` then `memory=14GB`), run `wsl --shutdown` and start again.
- Copy the finished image out to Windows for flashing, for example:
  ```bash
  cp $HOME/br-out/images/dosbox-x-kiosk-appliance.img /mnt/c/Users/<you>/Downloads/
  ```
- If you work on the kiosk's own code from Windows, the repository's [`buildroot-runner` skill](../../.agents/skills/buildroot-runner/SKILL.md) drives this same build and the QEMU test from PowerShell.

---

## 4. Write the image to the drive

The image is a whole-disk image: it must be written to the **drive itself** (such as `/dev/sdX` or `\\.\PhysicalDriveN`), never to a partition or a file on the drive. Everything on the target drive is lost.

### From Linux (or WSL2 with the drive passed through)

```bash
# Find the drive. Check the size and model, and that it is NOT your system disk
lsblk -o NAME,SIZE,MODEL,TRAN,MOUNTPOINTS

# Unmount anything on it, then write
sudo umount /dev/sdX* 2>/dev/null
sudo dd if=$HOME/br-out/images/dosbox-x-kiosk-appliance.img of=/dev/sdX bs=4M status=progress conv=fsync
sync
```

### From Windows

Use a tool that writes a raw image to a whole disk:

- **Rufus** (rufus.ie): choose the `.img` file under *Boot selection*, pick the target USB drive, and when it asks, choose **Write in DD Image mode**. Click START.
- **balenaEtcher** (etcher.balena.io): *Flash from file*, pick the `.img`, pick the drive, *Flash*.

Both only list removable drives. To install onto an **internal** SSD, fit it to the target PC through a USB-to-SATA or USB-to-NVMe adapter, or temporarily into any PC you can run Linux on, and flash it there. Alternatively, flash a USB stick, boot the target PC from a Linux live USB and `dd` the image across from a second stick.

### Verify the write (optional)

On Linux, compare the start of the drive with the image:

```bash
sudo cmp -n $(stat -c %s $HOME/br-out/images/dosbox-x-kiosk-appliance.img) \
  $HOME/br-out/images/dosbox-x-kiosk-appliance.img /dev/sdX && echo "Write verified"
```

Windows may offer to "format" the drive afterwards, because it cannot read the ext4 and SquashFS partitions. **Do not format it.**

---

## 5. Set up the PC's firmware (BIOS / UEFI) **(untested on hardware)**

Enter the firmware setup at power-on (usually `F2`, `Del`, `F1` or `F10`, depending on the maker), then:

1. **Secure Boot: turn it off.** The image's GRUB is not signed for Secure Boot, so a PC with it enabled will refuse to start the image. (On some PCs: *Security → Secure Boot → Disabled*, and you may first have to set a supervisor password.)
2. **Boot mode: UEFI**, not Legacy or CSM. If the PC has *Legacy / CSM support* enabled, disable it.
3. **Boot order:** put the drive you flashed first. When it is a USB stick or USB SSD, look for an entry like "UEFI: <vendor> USB". Most firmwares also have a one-time boot menu (`F12`, `F8` or `Esc`) for choosing the drive without changing the order.
4. **SATA mode:** leave it on **AHCI**. The image uses the kernel's default driver set, which supports AHCI and NVMe. A SATA controller set to *RAID / Intel RST* mode hides the drive from Linux and is not supported.
5. **Fast Boot:** if the PC does not see a USB keyboard or the USB stick at start-up, turn Fast Boot or "Fast Startup" off.
6. **Power-on behaviour:** for a true appliance, look for *AC Power Recovery / Restore on AC loss* and set it to **Power On**, so the kiosk starts when the wall switch is turned on.

---

## 6. First boot **(untested on hardware)**

1. Plug the drive into the PC (when it is a USB drive, use a rear or direct port rather than a hub) and power on.
2. What you should see, in order:
   1. GRUB starts without a menu (its timeout is zero).
   2. A brief, almost silent Linux boot. The kernel is quiet, so the screen may be black for several seconds.
   3. On **first boot only**, the data partition is checked and **grown to fill the drive**. This can add a few seconds. Do not power off during it.
   4. The kiosk's **auto-boot countdown**. Press any key, click, or press `A` on a controller to open the hub. With nothing touched it boots the default action, which on a new install is plain DOSBox-X's shell.
3. You are in the **hub**. See the [User Guide](Kiosk_User_Guide.md#2-controls) for the controls.

The kiosk uses the screen's native resolution (`fullresolution = desktop`) and the `crt-aperture` shader.

**What the first real-hardware boot (a Lenovo U330 laptop) showed:**
- **Fullscreen cannot be left.** The hub's **Fullscreen / Windowed** button and `F11` / `Alt+Enter` used to switch the panel to a small, unusable video mode with no way back. On the appliance the kiosk always owns the display, so the button is gone and those keys do nothing. If you boot an older image, avoid them (a reboot is the only way back).
- **`F12+D` does nothing in the hub.** It opens the disk overlay of a *running game*, and the hub footer now says "In a game". The hub keys are the arrows, `Enter`, `Q`/`E`, `M` and `C`. On a laptop the function row often needs `Fn` (or Fn Lock) before `F11` / `F12` reach the kiosk, so `Fn+F12` then `D` may be needed in a game. **Settings > Runtime Overlay Hotkey** can pick a key that needs no `Fn` (`Ctrl+<letter>`).
- **USB sticks** are mounted at `/run/media/kiosk/<label>` and the toast appears once the mount works. There is no file manager: in the hub use **Games > Import from USB** (shown when the stick holds a GOG or Steam archive), or **Import GOG / Steam > Browse...**, whose **Locations** list shows the stick.
- **Small picture.** The appliance's base configuration was only read when a game launched, so the hub started in DOSBox-X's default windowed mode (a small video mode under KMSDRM), and `output = openglpp` scales by whole numbers only. The kiosk now reads `kiosk_base.conf` at start-up, forces fullscreen at the panel's own mode, and defaults to `output = openglnb` (fills the screen at the right shape). **Settings > Display** changes the scaling (fill / whole-number / smoothed), the look (CRT, sharp, none) and the picture shape (4:3 or square pixels). It edits `/var/lib/dosbox-kiosk/config/kiosk_base.conf`, which is seeded once, so an existing install keeps its old `output` until you change it there.
- **No sound.** Three suspects, all addressed: HDA codecs start muted (nothing unmuted them), `/etc/asound.conf` used `hw:0,0` although a laptop's HDMI audio often takes card 0, and the kernel's sound drivers were only the architecture default. `kiosk-audio-init.sh` now picks the first non-HDMI card, unmutes every card's outputs, and logs to `/run/kiosk-audio.log`; the kernel fragment lists the HDA drivers explicitly. If a game is still silent, send that log.
- **USB stick location.** Browse... now lists each stick by name (`USB: <label>`) under Locations.
- Still untested: the touchpad, suspend behaviour, and the sound fix above (needs a rebuilt image).

---

## 7. Add games and software

The appliance has no network and no desktop, so everything comes in on **USB media**. The kiosk finds a plugged-in stick on its own: a toast announces it and **Media Pool** lists it under *Removable USB / Optical Drives*.

**Disk images**
1. Put `.img`, `.ima`, `.vfd`, `.iso` or `.cue` files on a USB stick (up to 3 folders deep).
2. Plug it in. The images appear in the **Media Pool** with a **USB** badge.
3. Use **Add Selected** or **Add All in Folder** to copy them into the pool, or bind them straight from the stick to a game's **Session Caddy** (`C`).
4. Press **Safe Eject** before you unplug the stick.

**GOG and Steam games**
1. Put the GOG offline installer (`setup_*.exe`), a Steam DOS or Win9x `.zip`, or an unpacked game folder on the stick.
2. In the hub, **Games → Import GOG / Steam**, then pick the source.
3. **Mode A (Appliance Container)** is the normal choice. **Start Import** runs in the background and the game shows up under **Games** with its icon. The image already contains `innoextract` for the GOG installers.

**Installing an old OS or software into a new machine**
Use **+ New Machine** to create a machine with a blank hard disk image and boot an installer from the Media Pool. The User Guide's [Phase 5 walkthrough](Kiosk_User_Guide.md#phase-5-the-hub-and-the-new-machine-wizard) covers MS-DOS, Windows 95 and 98.

Everything you import lives on the data partition at `/var/lib/dosbox-kiosk`, so it survives reboots and power cuts.

### Fixed USB SSDs

A USB SSD or hard disk with a **fixed**-disk flag is not picked up as removable media on Windows desktop builds. The same opt-in for the appliance is part of the open 9.5 work. If a USB drive is not detected, use a USB stick instead.

---

## 8. Day-to-day use, updates and backups

- **Switching off:** the root filesystem is read-only and the data partition is a journaled ext4 filesystem checked on every boot, so pulling the power is expected to be survivable. The next boot replays the journal. Data a game was still writing can be lost. Prefer **Exit to Desktop** (labelled **Restart Kiosk** on the appliance) to restart the app, and shut down from a console or a game where you can.
- **Updating the kiosk:** there is no in-place updater. To upgrade, rebuild the image from newer source and write it again (step 4). **Writing the image replaces the whole drive, including your library.** To keep your catalog and games, first copy everything in `/var/lib/dosbox-kiosk` somewhere safe (see below) and put it back afterwards. This is the least-tested path in this guide.
- **Backing up your library:** shut the kiosk down, then connect the drive to another Linux machine and copy the files off the `KIOSK_DATA` partition (label `KIOSK_DATA`, ext4):
  ```bash
  sudo mount -o ro /dev/sdX3 /mnt && sudo cp -a /mnt ~/kiosk-backup && sudo umount /mnt
  ```
  The kiosk also keeps `catalog.db.bak`, refreshed after each clean start, and restores it itself when the catalog is damaged.
- **Logs:** `/var/lib/dosbox-kiosk/logs/current` (rotated at 4 MB, three old files kept).

---

## 9. Troubleshooting

| Symptom | Likely cause and what to try |
|---|---|
| PC does not list the drive as a boot option | Secure Boot is on, or the PC is in Legacy/CSM mode. Set UEFI-only with Secure Boot **off** (step 5). Confirm the image was written to the whole drive and not to a partition. |
| "No bootable device", or it falls back to another OS | Wrong boot order. Use the one-time boot menu. Re-flash if the drive was written through a partition or the write was interrupted, and use the verify step. |
| Black screen for a long time, then nothing | The boot is quiet (`quiet loglevel=0`). Wait about 30 seconds first. With a non-Intel GPU the kernel may have no driver for it. Try an Intel-graphics PC, or a PC whose firmware offers a framebuffer. |
| Kiosk starts then restarts in a loop | Read `/var/lib/dosbox-kiosk/logs/current`: if the hub opens, **Settings > Save Logs to USB Stick** copies it to a stick. If the kiosk never reaches the hub, mount the data partition (`KIOSK_DATA`) on another PC and copy `logs/current` from it. (The `Ctrl+Alt+F2` console on `tty2` did not respond on the first real-hardware boot: SDL owns the keyboard.) If OpenGL fails to start, the GPU is the likely cause. |
| No keyboard or mouse in the hub | Try a different USB port, avoid hubs, and turn off *Fast Boot* in the firmware. |
| No sound | **Settings > Save Logs to USB Stick** includes `kiosk-audio.log` (which card was chosen and the card list). |
| Toast: *"Data partition unavailable (...); nothing will be saved"* | The data partition could not be mounted. The kiosk is running from memory: everything you add is lost at power-off. Re-flash, or check the drive for errors. |
| Toast: *"Data partition repaired after damage; some files may be lost"* | A power cut left damage the automatic check had to repair. Anything unsalvageable is in `lost+found`. |
| Toast: *"Library restored from the last backup; recent changes may be lost."* | The catalog was damaged and has been replaced by `catalog.db.bak`. |
| USB stick not detected | The stick needs a filesystem the kernel reads (FAT32, exFAT, ext4 are the likely candidates; confirm exFAT on your build). Use **Rescan Drives** in **Media Pool**. |
| Build fails or is killed | Almost always memory: lower `BR2_JLEVEL` (the default here is 4), and on WSL2 raise the memory in `.wslconfig`. Re-run the same `make` to resume. |
| `Your PATH contains spaces, TABs, and/or newline (\n) characters` (`make: *** [support/dependencies/dependencies.mk:27: dependencies] Error 1`) | WSL2 has appended your Windows `PATH`. Run `export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin` and re-run `make`, or set `appendWindowsPath = false` under `[interop]` in `/etc/wsl.conf` and run `wsl --shutdown` (see [WSL2 notes](#wsl2-notes)). |

If something fails on real hardware, please note the PC model, its GPU, and the serial/console output, and add it to the Phase 9 hardening plan (9.5): it is exactly the information that is missing.

---

## Route B: systemd on Debian, Ubuntu or Arch

1. Install Debian, Ubuntu or Arch on the PC, then log in on a console.
2. Install the build tools and libraries (`build-essential autoconf automake libtool pkg-config libsdl2-dev libasound2-dev libfluidsynth-dev libpng-dev zlib1g-dev libncurses-dev`, and optionally `libsystemd-dev`), plus `innoextract` for GOG imports.
3. Build with SDL2 and the kiosk enabled:
   ```bash
   git clone https://github.com/hellstromme/dosbox-x-kiosk.git && cd dosbox-x-kiosk
   ./autogen.sh
   ./configure --enable-sdl2 --enable-kiosk
   make -j"$(nproc)" && sudo make install
   ```
4. Follow section 3 of [`contrib/kiosk/README.md`](../../contrib/kiosk/README.md#3-optional-systemd-profile-arch--debian--ubuntu-appliance) to create the `kiosk` account, install the service, udev automount rules and eject helper, and enable the unit.
5. Make sure the `kiosk` user can use the display and sound (groups `video`, `audio`, `input`) and that the service runs on a text console with SDL's KMSDRM video driver, with no desktop session running.

This route has had less checking than the appliance route, and it too is untested on real hardware. The build commands above follow the repository's usual Autotools flow: if one fails, see [`BUILD.md`](../../BUILD.md).

## Route C: desktop mode (no install)

On a PC that already has Windows or desktop Linux, run the kiosk as an ordinary program:

```sh
dosbox-x -kiosk-mode           # Linux (build with --enable-sdl2 --enable-kiosk)
dosbox-x.exe -kiosk-mode       # Windows (build "Release SDL2 | x64" in Visual Studio)
```

Data lives in `%LOCALAPPDATA%\DOSBox-Kiosk` on Windows and `~/.local/share/dosbox-kiosk` on Linux. **Exit to Desktop** in the footer quits. See [`contrib/kiosk/README.md`](../../contrib/kiosk/README.md#1-desktop-big-picture-mode-windows-1011--desktop-linux) and the [User Guide](Kiosk_User_Guide.md#1-launching).

---

## What has and hasn't been verified

| Item | Status |
|---|---|
| Buildroot image builds | Verified (Buildroot 2025.02.20, WSL2) |
| Boots in QEMU under UEFI, kiosk reaches the hub, data partition is checked and grown, power-cut and first-run tests | Verified in QEMU only |
| Boot on a physical Intel PC (UEFI, Secure Boot off) | **Not yet verified** |
| Intel `i915` graphics, audio and input on real hardware | **Not yet verified** |
| USB SSD detected as a fixed drive | **Not implemented** (open 9.5 item) |
| In-place update that keeps the library | **Not provided** |
| Route B (systemd) end to end on a real machine | **Not yet verified** |
