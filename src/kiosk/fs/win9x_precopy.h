#ifndef DOSBOX_KIOSK_WIN9X_PRECOPY_H
#define DOSBOX_KIOSK_WIN9X_PRECOPY_H

// Host-side half of the WIN9X_CAB_PRECOPY install strategy: Windows 95/98 Setup run from
// the hard disk (C:\WIN9X) records that folder as its source path, so it never asks for the
// CD during the first boot (when Windows has no CD driver yet).
//
//  * KioskIso9660Reader reads a Windows 9x CD image (a cooked 2048-byte .iso, or raw
//    2352-byte MODE1 sectors) without mounting it in the emulator.
//  * KioskFormatPartitionedFatImage writes an MBR, one active FAT16/FAT32 partition and an
//    empty file system into a blank hard disk image.
//  * KioskWin9xPrecopy copies the CD's setup folder (found by its SETUP.EXE and .CAB files)
//    into C:\WIN9X through the shared FAT layer.
//
// Pure host code: no emulator state, safe to run on the job worker.

#include "../kiosk_types.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#if defined(C_KIOSK)

// ----------------------------------------------------------------------------
// ISO 9660 (primary volume descriptor; ISO level 1/2 names, no Joliet)
// ----------------------------------------------------------------------------
struct KioskIsoEntry {
    std::string name;        // Upper-case, ";1" version suffix and a trailing "." removed
    bool is_directory = false;
    uint32_t lba = 0;        // First logical block (2048 bytes)
    uint32_t size = 0;       // Bytes
};

class KioskIso9660Reader {
public:
    KioskIso9660Reader() = default;
    ~KioskIso9660Reader();
    KioskIso9660Reader(const KioskIso9660Reader&) = delete;
    KioskIso9660Reader& operator=(const KioskIso9660Reader&) = delete;

    bool Open(const std::string& path, std::string* out_error = nullptr);
    void Close();
    bool IsOpen() const { return m_file != nullptr; }

    // Lists a directory by slash-separated path ("" or "/" is the root). "." and ".." are omitted.
    bool ListDirectory(const std::string& path, std::vector<KioskIsoEntry>& out_entries) const;
    bool FindPath(const std::string& path, KioskIsoEntry& out_entry) const;
    // Reads the whole file (refused above max_bytes).
    bool ReadFile(const KioskIsoEntry& entry, std::vector<uint8_t>& out_data,
                  uint32_t max_bytes = 128U * 1024U * 1024U) const;
    // The El Torito default boot image when it is a floppy disk image (Windows 95/98 CDs)
    bool ReadElToritoFloppyImage(std::vector<uint8_t>& out_image, std::string* out_error = nullptr) const;

    // The entries of one directory extent, for a caller that already resolved the entry
    bool ListExtent(uint32_t lba, uint32_t size, std::vector<KioskIsoEntry>& out_entries) const;

private:
    bool ReadBlock(uint32_t lba, uint32_t blocks, uint8_t* out) const;

    std::FILE* m_file = nullptr;
    uint32_t m_sector_bytes = 2048;  // 2048 cooked, 2352 raw MODE1
    uint32_t m_data_offset = 0;      // 0 cooked, 16 raw MODE1
    uint64_t m_file_bytes = 0;
    KioskIsoEntry m_root;
};

// Finds the top-level folder that holds Windows 95/98 Setup: it contains SETUP.EXE and at
// least one .CAB file. WIN98, WIN95 and WIN9X win over any other candidate.
bool KioskFindWin9xSetupFolder(const KioskIso9660Reader& iso, std::string& out_folder_name);

// ----------------------------------------------------------------------------
// Formatting
// ----------------------------------------------------------------------------
// The geometry of the wizard's blank disks (ViewWizard::ComputeHddChsGeometry): 16 heads, 63
// sectors per track. The first partition starts at LBA 63, as FDISK places it.
struct KioskFormatOptions {
    FilesystemType fs_type = FilesystemType::FAT16;  // FAT16 or FAT32
    uint32_t heads = 16;
    uint32_t sectors_per_track = 63;
    std::string volume_label = "WIN9X";              // Up to 11 characters, upper-cased
    uint32_t volume_serial = 0x4B49534B;             // Any value; fixed so images are reproducible
    // Optional: 448 bytes of DOS boot sector code (offsets 62..509 of a FAT12/16 boot sector).
    // Forces FAT16; without it the volume gets a "not bootable" stub.
    std::vector<uint8_t> boot_code;
};

// The geometry DOSBox-X's INT 13h reports for a blank disk of this many sectors, which is what a DOS
// boot sector and Windows' real-mode loader convert a sector number with. The wizard's disks are
// 16 heads x 63 sectors per track (the IDE geometry); above 1024 cylinders (504 MB) the BIOS view
// halves the cylinders and doubles the heads until they fit (a 1 GB disk is 520/64/63 for the BIOS,
// 2080/16/63 for IDE). A BPB with the IDE heads sends the loader to cylinders the BIOS does not have.
void KioskBiosGeometryForImage(uint64_t image_sectors, uint32_t& out_heads, uint32_t& out_sectors_per_track);

// What a FAT type is chosen from. FAT16 at 2 GB or more cannot be built (clusters would
// exceed 32 KB), so FAT16 requests that do not fit are raised to FAT32 when allow_upgrade.
FilesystemType KioskChooseFatTypeForImage(uint64_t image_sectors, FilesystemType requested);

// Writes the MBR, boot sector(s) and empty FATs into a blank image file. Refuses an image whose
// first sector already has a boot signature (an existing disk is never re-formatted).
bool KioskFormatPartitionedFatImage(const std::string& image_path, const KioskFormatOptions& options,
                                    std::string& out_error);

// Folder on C: that receives the setup files
extern const char* const kWin9xSetupTargetFolder;   // "WIN9X"

// ----------------------------------------------------------------------------
// DOS boot files taken from the CD's own boot floppy
// ----------------------------------------------------------------------------
struct KioskWin9xBootFiles {
    std::vector<uint8_t> boot_code;                                   // 448 bytes, see KioskFormatOptions
    std::vector<std::pair<std::string, std::vector<uint8_t> > > files; // IO.SYS first, then MSDOS.SYS, ...
};
bool KioskExtractWin9xBootFiles(const KioskIso9660Reader& iso, KioskWin9xBootFiles& out, std::string& out_error);
// C:\AUTOEXEC.BAT of the prepared disk: runs C:\WIN9X\SETUP.EXE /is /nm
std::string KioskBuildWin9xSetupAutoexec(const std::string& folder = kWin9xSetupTargetFolder);

// C:\SYSTEM.1ST (read-only, hidden, system): Win95 OSR2 Setup writes it at the end of its file copy,
// just before its first restart. Until then Setup runs only from DOS, from this disk's AUTOEXEC. After
// it, Setup's own restarts follow, so the tag must stay. A Setup stopped after that point is not
// retried here; a stop in phase 2 is untested (see Phase9_Hardening_Plan.md).
extern const char* const kWin9xSetupCopiedMarker;

enum class KioskSetupRetry {
    NOT_APPLICABLE, // No SETUPRAN.TAG (not a pre-copy disk, or Setup never started), or not a Windows 95 disk
    FINISHED,       // The tag is there and Setup got past its file copy: Windows continues it itself
    RETRY_ARMED,    // Setup never got past its file copy: the tag has been removed
    FAILED          // The disk could not be read or written; if a write was attempted its outcome is only known
                    // after the next open (the journal is settled then), so the tag may or may not be gone
};
// Called when the kiosk starts a session on a hard disk (never for a restart inside a running
// session, which is how Setup itself restarts the PC). The tag that stops Setup from looping on
// its own restarts is removed when Setup stopped before the end of its file copy, so the prepared
// disk runs Setup again. Setup's own restarts all come after that point.
KioskSetupRetry KioskWin9xRetryInterruptedSetup(const std::string& hdd_image_path);

// ----------------------------------------------------------------------------
// Pre-copy
// ----------------------------------------------------------------------------
struct KioskPrecopyProgress {
    uint32_t files_done = 0;
    uint32_t files_total = 0;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;
    std::string current_file;
};

struct KioskPrecopyResult {
    bool ok = false;
    std::string error;
    std::string source_folder;   // The CD folder that was copied, e.g. "WIN98"
    uint32_t files_copied = 0;
    uint64_t bytes_copied = 0;
};

// Returns false from the callback to cancel; the copy is then discarded and nothing is written.
typedef std::function<bool(const KioskPrecopyProgress&)> KioskPrecopyProgressFn;

// Largest disk (MB) the DOS-bootable FAT16 layout can hold: 64 sectors of 512 bytes per cluster
const int kWin9xPrecopyMaxDiskMb = 2040;


// Copies the setup folder of the CD image into <target_folder> of the formatted hard disk
// image, preserving the folder tree, and commits it as one atomic change.
KioskPrecopyResult KioskWin9xPrecopy(const std::string& iso_path, const std::string& hdd_image_path,
                                     const std::string& target_folder = kWin9xSetupTargetFolder,
                                     const KioskPrecopyProgressFn& progress = KioskPrecopyProgressFn(),
                                     const KioskWin9xBootFiles* boot_files = nullptr);

// Makes the blank image a DOS-bootable FAT16 disk that starts Windows Setup from C:\\WIN9X:
// MBR, the CD's boot sector code, IO.SYS/MSDOS.SYS/COMMAND.COM from the CD's boot floppy, an
// AUTOEXEC.BAT that runs Setup, and the setup folder. Everything is read and validated before the
// image is touched; if the copy then fails or is cancelled the caller recreates the blank image.
// The DOS boot code needs FAT16, so disks are limited to about 2 GB (kWin9xPrecopyMaxDiskMb).
KioskPrecopyResult KioskPrepareWin9xDisk(const std::string& iso_path, const std::string& hdd_image_path,
                                         const KioskPrecopyProgressFn& progress = KioskPrecopyProgressFn());

// True when the CD can be pre-copied: an ISO 9660 image with a setup folder and a bootable floppy
// image holding IO.SYS and COMMAND.COM (Windows 95 OSR2 retail CDs often are not bootable).
// out_reason says why not.
bool KioskProbeWin9xPrecopy(const std::string& iso_path, std::string& out_reason);

// ----------------------------------------------------------------------------
// Strategy
// ----------------------------------------------------------------------------
enum class KioskInstallPath {
    BOOT_INSTALLER_MEDIA,   // Boot the installer floppy / CD as before
    WIN9X_PRECOPY           // Prepare the disk on the host and run Setup from C:\WIN9X
};

// The install path an OS distribution asks for. The pre-copy path needs a CD in drive D:
// (the source of the setup files); without one the machine falls back to booting its media.
KioskInstallPath KioskChooseInstallPath(const std::string& install_strategy, bool has_installer_cd);

#endif // defined(C_KIOSK)

#endif // DOSBOX_KIOSK_WIN9X_PRECOPY_H
