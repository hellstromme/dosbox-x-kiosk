#include "config.h"

#if defined(C_KIOSK)

#include "win9x_precopy.h"
#include "fat_volume.h"
#include "../kiosk_host.h"
#include "logging.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace {

const uint32_t kIsoBlock = 2048U;
const uint32_t kSectorBytes = 512U;
const uint32_t kPartitionStartLba = 63U;
const int kMaxIsoDepth = 8;

uint32_t Le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
void PutLe16(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); }
void PutLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24);
}

bool Seek64(std::FILE* f, uint64_t offset) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

std::string UpperAscii(std::string s) {
    for (size_t i = 0; i < s.size(); ++i) {
        s[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    return s;
}

bool EndsWithNoCase(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    return UpperAscii(s.substr(s.size() - n)) == suffix;
}

std::vector<std::string> SplitPath(const std::string& path) {
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i <= path.size(); ++i) {
        const char c = (i < path.size()) ? path[i] : '/';
        if (c == '/' || c == '\\') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    return parts;
}

// CHS for an MBR entry (cylinder > 1023 saturates, as FDISK does)
void PutChs(uint8_t* p, uint64_t lba, uint32_t heads, uint32_t spt) {
    uint64_t cyl = lba / (static_cast<uint64_t>(heads) * spt);
    const uint32_t rem = static_cast<uint32_t>(lba % (static_cast<uint64_t>(heads) * spt));
    uint32_t head = rem / spt;
    uint32_t sec = rem % spt + 1U;
    if (cyl > 1023U) { cyl = 1023U; head = heads - 1U; sec = spt; }
    p[0] = static_cast<uint8_t>(head);
    p[1] = static_cast<uint8_t>((sec & 0x3FU) | ((cyl >> 2) & 0xC0U));
    p[2] = static_cast<uint8_t>(cyl & 0xFFU);
}

// Boot code placed after the BPB: prints a message and waits for a key. The volume holds no
// operating system until Setup writes one, so booting it directly is an error.
size_t WriteStubBootCode(uint8_t* sector, size_t code_offset) {
    static const char kMessage[] = "\r\nThis disk is not bootable.\r\nPress a key to restart.\r\n";
    const uint16_t msg_addr = static_cast<uint16_t>(0x7C00U + code_offset + 34U);
    const uint8_t code[34] = {
        0xFA, 0x31, 0xC0, 0x8E, 0xD0, 0x8E, 0xD8, 0xBC, 0x00, 0x7C, 0xFB,
        0xBE, static_cast<uint8_t>(msg_addr & 0xFF), static_cast<uint8_t>(msg_addr >> 8),
        0xAC, 0x08, 0xC0, 0x74, 0x09, 0xB4, 0x0E, 0xBB, 0x07, 0x00, 0xCD, 0x10, 0xEB, 0xF2,
        0x31, 0xC0, 0xCD, 0x16, 0xCD, 0x19};
    std::memcpy(sector + code_offset, code, sizeof(code));
    std::memcpy(sector + code_offset + sizeof(code), kMessage, sizeof(kMessage)); // keeps the NUL
    return code_offset + sizeof(code) + sizeof(kMessage);
}

void PutLabel(uint8_t* dst, const std::string& label) {
    std::memset(dst, ' ', 11);
    const std::string up = UpperAscii(label);
    for (size_t i = 0; i < up.size() && i < 11; ++i) dst[i] = static_cast<uint8_t>(up[i]);
}

struct FormatLayout {
    bool fat32 = false;
    uint32_t part_sectors = 0;
    uint32_t spc = 0;
    uint32_t reserved = 0;
    uint32_t root_entries = 0;
    uint32_t root_sectors = 0;
    uint32_t fat_sectors = 0;
    uint32_t clusters = 0;
};

// Chooses cluster size and FAT length so the cluster count is valid for the FAT type
bool ComputeLayout(uint32_t part_sectors, bool fat32, FormatLayout& out) {
    FormatLayout l;
    l.fat32 = fat32;
    l.part_sectors = part_sectors;
    l.reserved = fat32 ? 32U : 1U;
    l.root_entries = fat32 ? 0U : 512U;
    l.root_sectors = (l.root_entries * 32U + kSectorBytes - 1U) / kSectorBytes;
    const uint32_t fat_bytes_per_entry = fat32 ? 4U : 2U;
    // FAT32: largest cluster that still leaves 65525+ clusters. FAT16: smallest that fits 65524.
    static const uint32_t kSpcFat32[] = {8, 4, 2, 1};
    static const uint32_t kSpcFat16[] = {1, 2, 4, 8, 16, 32, 64};
    const uint32_t* list = fat32 ? kSpcFat32 : kSpcFat16;
    const size_t count = fat32 ? 4U : 7U;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t spc = list[i];
        uint32_t fat = 1;
        uint32_t clusters = 0;
        for (int iter = 0; iter < 32; ++iter) {
            const uint64_t overhead = static_cast<uint64_t>(l.reserved) + 2ULL * fat + l.root_sectors;
            if (overhead >= part_sectors) { clusters = 0; break; }
            clusters = static_cast<uint32_t>((part_sectors - overhead) / spc);
            const uint32_t need = static_cast<uint32_t>(
                (static_cast<uint64_t>(clusters + 2U) * fat_bytes_per_entry + kSectorBytes - 1U) / kSectorBytes);
            if (need <= fat) break;   // Grow only: the FAT always covers the cluster count
            fat = need;
        }
        if (fat32 ? (clusters >= 65525U) : (clusters >= 4085U && clusters <= 65524U)) {
            l.spc = spc;
            l.fat_sectors = fat;
            l.clusters = clusters;
            out = l;
            return true;
        }
    }
    return false;
}

bool CollectIsoFiles(const KioskIso9660Reader& iso, const std::string& iso_dir, const std::string& rel_dir,
                     int depth, std::vector<std::pair<std::string, KioskIsoEntry> >& files,
                     std::vector<std::string>& dirs) {
    if (depth > kMaxIsoDepth || files.size() + dirs.size() > 4096U) return false;
    std::vector<KioskIsoEntry> entries;
    if (!iso.ListDirectory(iso_dir, entries)) return false;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (files.size() + dirs.size() >= 4096U) return false; // Checked before every append
        const std::string rel = rel_dir.empty() ? entries[i].name : rel_dir + "/" + entries[i].name;
        if (entries[i].is_directory) {
            dirs.push_back(rel);
            if (!CollectIsoFiles(iso, iso_dir + "/" + entries[i].name, rel, depth + 1, files, dirs)) return false;
        } else {
            files.push_back(std::make_pair(rel, entries[i]));
        }
    }
    return true;
}

} // namespace

const char* const kWin9xSetupTargetFolder = "WIN9X";

// ----------------------------------------------------------------------------
// ISO 9660
// ----------------------------------------------------------------------------
KioskIso9660Reader::~KioskIso9660Reader() { Close(); }

void KioskIso9660Reader::Close() {
    if (m_file) std::fclose(m_file);
    m_file = nullptr;
    m_file_bytes = 0;
}

bool KioskIso9660Reader::ReadBlock(uint32_t lba, uint32_t blocks, uint8_t* out) const {
    if (!m_file) return false;
    for (uint32_t i = 0; i < blocks; ++i) {
        const uint64_t off = (static_cast<uint64_t>(lba) + i) * m_sector_bytes + m_data_offset;
        if (off + kIsoBlock > m_file_bytes) return false;
        if (!Seek64(m_file, off)) return false;
        if (std::fread(out + static_cast<size_t>(i) * kIsoBlock, 1, kIsoBlock, m_file) != kIsoBlock) return false;
    }
    return true;
}

bool KioskIso9660Reader::Open(const std::string& path, std::string* out_error) {
    Close();
    m_file = KioskHost::OpenFile(path, "rb");
    if (!m_file) {
        if (out_error) *out_error = "Cannot open the CD image: " + path;
        return false;
    }
#if defined(_WIN32)
    const bool sought = _fseeki64(m_file, 0, SEEK_END) == 0;
    const long long end = sought ? static_cast<long long>(_ftelli64(m_file)) : -1;
#else
    const bool sought = fseeko(m_file, 0, SEEK_END) == 0;
    const long long end = sought ? static_cast<long long>(ftello(m_file)) : -1;
#endif
    m_file_bytes = end > 0 ? static_cast<uint64_t>(end) : 0;
    // Cooked 2048-byte sectors, else raw MODE1 (sync + 4-byte header, then 2048 bytes of data)
    static const struct { uint32_t sector; uint32_t offset; } kForms[2] = {{2048U, 0U}, {2352U, 16U}};
    uint8_t pvd[kIsoBlock];
    bool found = false;
    for (int f = 0; f < 2 && !found; ++f) {
        m_sector_bytes = kForms[f].sector;
        m_data_offset = kForms[f].offset;
        if (ReadBlock(16, 1, pvd) && pvd[0] == 1 && std::memcmp(pvd + 1, "CD001", 5) == 0) found = true;
    }
    if (!found) {
        Close();
        if (out_error) *out_error = "Not an ISO 9660 CD image: " + path;
        return false;
    }
    const uint8_t* root = pvd + 156;
    m_root = KioskIsoEntry();
    m_root.is_directory = true;
    m_root.lba = Le32(root + 2);
    m_root.size = Le32(root + 10);
    if (m_root.size == 0 || m_root.size > 16U * 1024U * 1024U) {
        Close();
        if (out_error) *out_error = "The CD image has no usable root directory: " + path;
        return false;
    }
    return true;
}

bool KioskIso9660Reader::ListExtent(uint32_t lba, uint32_t size, std::vector<KioskIsoEntry>& out) const {
    out.clear();
    if (size == 0 || size > 16U * 1024U * 1024U) return false;
    const uint32_t blocks = (size + kIsoBlock - 1U) / kIsoBlock;
    std::vector<uint8_t> data(static_cast<size_t>(blocks) * kIsoBlock);
    if (!ReadBlock(lba, blocks, data.data())) return false;
    size_t pos = 0;
    while (pos < size) {
        const uint8_t len = data[pos];
        if (len == 0) { // Records never straddle a block: skip to the next one
            pos = (pos / kIsoBlock + 1U) * kIsoBlock;
            continue;
        }
        if (len < 34U || pos + len > data.size()) return false;
        const uint8_t* rec = &data[pos];
        const uint8_t name_len = rec[32];
        if (33U + name_len > len) return false;
        if (!(name_len == 1 && (rec[33] == 0 || rec[33] == 1))) { // not "." or ".."
            KioskIsoEntry e;
            e.name.assign(reinterpret_cast<const char*>(rec + 33), name_len);
            const size_t semi = e.name.find(';');
            if (semi != std::string::npos) e.name.erase(semi);
            if (!e.name.empty() && e.name[e.name.size() - 1] == '.') e.name.erase(e.name.size() - 1);
            e.name = UpperAscii(e.name);
            e.is_directory = (rec[25] & 0x02U) != 0;
            e.lba = Le32(rec + 2);
            e.size = Le32(rec + 10);
            if (!e.name.empty()) out.push_back(e);
        }
        pos += len;
    }
    return true;
}

bool KioskIso9660Reader::FindPath(const std::string& path, KioskIsoEntry& out) const {
    if (!m_file) return false;
    KioskIsoEntry cur = m_root;
    const std::vector<std::string> parts = SplitPath(path);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!cur.is_directory) return false;
        std::vector<KioskIsoEntry> entries;
        if (!ListExtent(cur.lba, cur.size, entries)) return false;
        const std::string want = UpperAscii(parts[i]);
        bool hit = false;
        for (size_t j = 0; j < entries.size(); ++j) {
            if (entries[j].name == want) { cur = entries[j]; hit = true; break; }
        }
        if (!hit) return false;
    }
    out = cur;
    return true;
}

bool KioskIso9660Reader::ListDirectory(const std::string& path, std::vector<KioskIsoEntry>& out) const {
    KioskIsoEntry dir;
    if (!FindPath(path, dir) || !dir.is_directory) return false;
    return ListExtent(dir.lba, dir.size, out);
}

bool KioskIso9660Reader::ReadFile(const KioskIsoEntry& entry, std::vector<uint8_t>& out, uint32_t max_bytes) const {
    out.clear();
    if (entry.is_directory || entry.size > max_bytes) return false;
    if (entry.size == 0) return true;
    const uint32_t blocks = (entry.size + kIsoBlock - 1U) / kIsoBlock;
    out.resize(static_cast<size_t>(blocks) * kIsoBlock);
    if (!ReadBlock(entry.lba, blocks, out.data())) { out.clear(); return false; }
    out.resize(entry.size);
    return true;
}

bool KioskFindWin9xSetupFolder(const KioskIso9660Reader& iso, std::string& out_folder_name) {
    std::vector<KioskIsoEntry> root;
    if (!iso.ListDirectory("", root)) return false;
    std::string best;
    int best_rank = 0;
    for (size_t i = 0; i < root.size(); ++i) {
        if (!root[i].is_directory) continue;
        std::vector<KioskIsoEntry> inner;
        if (!iso.ListExtent(root[i].lba, root[i].size, inner)) continue; // The resolved extent: no root re-parse
        bool has_setup = false, has_cab = false;
        for (size_t j = 0; j < inner.size(); ++j) {
            if (inner[j].is_directory) continue;
            if (inner[j].name == "SETUP.EXE") has_setup = true;
            if (EndsWithNoCase(inner[j].name, ".CAB")) has_cab = true;
        }
        if (!has_setup || !has_cab) continue;
        const int rank = (root[i].name == "WIN98") ? 4 : (root[i].name == "WIN95") ? 3
                       : (root[i].name == "WIN9X") ? 2 : 1;
        if (rank > best_rank) { best_rank = rank; best = root[i].name; }
    }
    if (best.empty()) return false;
    out_folder_name = best;
    return true;
}

// ----------------------------------------------------------------------------
// Formatting
// ----------------------------------------------------------------------------
void KioskBiosGeometryForImage(uint64_t image_sectors, uint32_t& out_heads, uint32_t& out_sectors_per_track) {
    const uint64_t track = 16ULL * 63ULL;
    const uint64_t total = (image_sectors / track) * track; // The IDE geometry's whole cylinders
    out_heads = 16;
    out_sectors_per_track = 63;
    if (total / track <= 1024ULL) return; // The geometry fits INT 13h as it is
    while (total / (static_cast<uint64_t>(out_heads) * 63ULL) > 1024ULL) {
        out_heads <<= 1;
        if (out_heads > 255U) { out_heads = 255U; break; }
    }
}

FilesystemType KioskChooseFatTypeForImage(uint64_t image_sectors, FilesystemType requested) {
    const uint64_t part = image_sectors > kPartitionStartLba ? image_sectors - kPartitionStartLba : 0;
    // FAT16 tops out at 65524 clusters of 32 KB
    if (requested == FilesystemType::FAT16 && part > 65524ULL * 64ULL) return FilesystemType::FAT32;
    return requested == FilesystemType::FAT32 ? FilesystemType::FAT32 : FilesystemType::FAT16;
}

bool KioskFormatPartitionedFatImage(const std::string& image_path, const KioskFormatOptions& options,
                                    std::string& out_error) {
    KioskFileSectorDevice dev;
    if (!dev.Open(image_path, true, &out_error)) return false;
    const uint64_t total = dev.GetSectorCount();
    if (total <= kPartitionStartLba + 1024U || total > 0xFFFFFFFFULL) {
        out_error = "The disk image is too small or too large to format";
        return false;
    }
    uint8_t first[kSectorBytes];
    if (!dev.ReadSectors(0, 1, first)) { out_error = "Cannot read the disk image"; return false; }
    if (first[510] == 0x55 && first[511] == 0xAA) {
        out_error = "The disk image already has a partition table; refusing to format it";
        return false;
    }
    if (options.heads < 1 || options.heads > 255 || options.sectors_per_track < 1 || options.sectors_per_track > 63) {
        out_error = "Invalid disk geometry (heads 1-255, sectors per track 1-63)";
        return false;
    }
    FilesystemType fs = KioskChooseFatTypeForImage(total, options.fs_type);
    if (!options.boot_code.empty()) {
        // The FAT12/16 boot code cannot boot a FAT32 volume
        if (options.boot_code.size() != 448U || fs == FilesystemType::FAT32) {
            out_error = "The DOS boot sector code needs a FAT16 volume (the disk image is too large)";
            return false;
        }
        fs = FilesystemType::FAT16;
    }
    const bool fat32 = (fs == FilesystemType::FAT32);
    FormatLayout l;
    const uint32_t part_sectors = static_cast<uint32_t>(total - kPartitionStartLba);
    if (!ComputeLayout(part_sectors, fat32, l)) {
        out_error = std::string("The disk image size does not suit ") + (fat32 ? "FAT32" : "FAT16");
        return false;
    }

    // MBR: no boot code beyond a stub, one active partition at LBA 63
    uint8_t mbr[kSectorBytes];
    std::memset(mbr, 0, sizeof(mbr));
    {
        // Standard MBR loader (82 bytes of 16-bit code): relocates itself to 0000:0600, finds the active entry, reads its boot
        // sector with INT 13h CHS (DL kept from the BIOS), checks the 55AA signature and jumps
        // to it with DS:SI at the entry.
        static const uint8_t kMbrCode[] = {
            0xFA, 0x31, 0xC0, 0x8E, 0xD0, 0xBC, 0x00, 0x7C, 0x8E, 0xC0, 0x8E, 0xD8, 0xFB, 0xFC,
            0xBE, 0x00, 0x7C, 0xBF, 0x00, 0x06, 0xB9, 0x00, 0x01, 0xF3, 0xA5, 0xEA, 0x1E, 0x06,
            0x00, 0x00, 0xBD, 0xBE, 0x07, 0xB9, 0x04, 0x00, 0x80, 0x7E, 0x00, 0x80, 0x74, 0x07,
            0x83, 0xC5, 0x10, 0xE2, 0xF5, 0xCD, 0x18, 0x8A, 0x76, 0x01, 0x8B, 0x4E, 0x02, 0xBB,
            0x00, 0x7C, 0xB8, 0x01, 0x02, 0xCD, 0x13, 0x72, 0x0F, 0x81, 0x3E, 0xFE, 0x7D, 0x55,
            0xAA, 0x75, 0x07, 0x89, 0xEE, 0xEA, 0x00, 0x7C, 0x00, 0x00, 0xCD, 0x18};
        std::memcpy(mbr, kMbrCode, sizeof(kMbrCode));
    }
    PutLe32(mbr + 440, options.volume_serial);
    uint8_t* pe = mbr + 446;
    pe[0] = 0x80;
    PutChs(pe + 1, kPartitionStartLba, options.heads, options.sectors_per_track);
    pe[4] = fat32 ? 0x0B : (part_sectors < 65536U ? 0x04 : 0x06);
    PutChs(pe + 5, static_cast<uint64_t>(kPartitionStartLba) + part_sectors - 1U, options.heads,
           options.sectors_per_track);
    PutLe32(pe + 8, kPartitionStartLba);
    PutLe32(pe + 12, part_sectors);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    // Volume boot sector
    uint8_t vbr[kSectorBytes];
    std::memset(vbr, 0, sizeof(vbr));
    vbr[0] = 0xEB; vbr[1] = fat32 ? 0x58 : 0x3C; vbr[2] = 0x90;
    std::memcpy(vbr + 3, "MSWIN4.1", 8);
    PutLe16(vbr + 11, kSectorBytes);
    vbr[13] = static_cast<uint8_t>(l.spc);
    PutLe16(vbr + 14, l.reserved);
    vbr[16] = 2;
    PutLe16(vbr + 17, l.root_entries);
    if (!fat32 && part_sectors < 65536U) PutLe16(vbr + 19, part_sectors);
    vbr[21] = 0xF8;
    PutLe16(vbr + 22, fat32 ? 0U : l.fat_sectors);
    PutLe16(vbr + 24, options.sectors_per_track);
    PutLe16(vbr + 26, options.heads);
    PutLe32(vbr + 28, kPartitionStartLba);
    if (fat32 || part_sectors >= 65536U) PutLe32(vbr + 32, part_sectors);
    size_t ext = 36;
    if (fat32) {
        PutLe32(vbr + 36, l.fat_sectors);
        PutLe16(vbr + 40, 0);          // both FATs mirrored
        PutLe16(vbr + 42, 0);          // version 0.0
        PutLe32(vbr + 44, 2);          // root directory cluster
        PutLe16(vbr + 48, 1);          // FSInfo
        PutLe16(vbr + 50, 6);          // backup boot sector
        ext = 64;
    }
    vbr[ext] = 0x80;
    vbr[ext + 2] = 0x29;
    PutLe32(vbr + ext + 3, options.volume_serial);
    PutLabel(vbr + ext + 7, options.volume_label);
    std::memcpy(vbr + ext + 18, fat32 ? "FAT32   " : "FAT16   ", 8);
    if (!options.boot_code.empty()) {
        // The CD's own DOS boot sector code (it loads IO.SYS); it sits after the 62-byte BPB
        std::memcpy(vbr + 62, options.boot_code.data(), options.boot_code.size());
    } else {
        WriteStubBootCode(vbr, fat32 ? 90U : 62U);
    }
    vbr[510] = 0x55;
    vbr[511] = 0xAA;

    KioskSectorDevice::SectorMap sectors;
    sectors[0] = std::vector<uint8_t>(mbr, mbr + kSectorBytes);
    const uint64_t base = kPartitionStartLba;
    sectors[base] = std::vector<uint8_t>(vbr, vbr + kSectorBytes);

    // FATs: media descriptor and end-of-chain markers (FAT32 also marks its root cluster)
    std::vector<uint8_t> fat_first(kSectorBytes, 0);
    if (fat32) {
        PutLe32(&fat_first[0], 0x0FFFFFF8U);
        PutLe32(&fat_first[4], 0x0FFFFFFFU);
        PutLe32(&fat_first[8], 0x0FFFFFFFU);
    } else {
        PutLe16(&fat_first[0], 0xFFF8U);
        PutLe16(&fat_first[2], 0xFFFFU);
    }
    for (uint32_t copy = 0; copy < 2; ++copy) {
        const uint64_t fat_start = base + l.reserved + static_cast<uint64_t>(copy) * l.fat_sectors;
        sectors[fat_start] = fat_first;
        // A reused file may hold old data: clear the rest of the FAT too
        for (uint32_t i = 1; i < l.fat_sectors; ++i) sectors[fat_start + i] = std::vector<uint8_t>(kSectorBytes, 0);
    }
    if (fat32) {
        uint8_t fsinfo[kSectorBytes];
        std::memset(fsinfo, 0, sizeof(fsinfo));
        PutLe32(fsinfo, 0x41615252U);
        PutLe32(fsinfo + 484, 0x61417272U);
        PutLe32(fsinfo + 488, l.clusters - 1U);  // The root directory takes cluster 2
        PutLe32(fsinfo + 492, 3U);
        PutLe32(fsinfo + 508, 0xAA550000U);
        sectors[base + 1] = std::vector<uint8_t>(fsinfo, fsinfo + kSectorBytes);
        sectors[base + 6] = std::vector<uint8_t>(vbr, vbr + kSectorBytes);
        sectors[base + 7] = std::vector<uint8_t>(fsinfo, fsinfo + kSectorBytes);
    }
    // Zeroed regions (root directory) are already zero in a freshly created sparse image,
    // but a reused file may not be: write them explicitly.
    const uint64_t root_start = base + l.reserved + 2ULL * l.fat_sectors;
    const uint32_t root_len = fat32 ? l.spc : l.root_sectors;
    for (uint32_t i = 0; i < root_len; ++i) {
        sectors[root_start + i] = std::vector<uint8_t>(kSectorBytes, 0);
    }
    if (!dev.CommitSectorsAtomically(sectors)) {
        out_error = "Writing the file system to the disk image failed";
        return false;
    }
    return true;
}

// ----------------------------------------------------------------------------
// Boot files from the CD's El Torito floppy image
// ----------------------------------------------------------------------------
bool KioskIso9660Reader::ReadElToritoFloppyImage(std::vector<uint8_t>& out_image, std::string* out_error) const {
    out_image.clear();
    uint8_t br[kIsoBlock];
    if (!ReadBlock(17, 1, br) || br[0] != 0 || std::memcmp(br + 1, "CD001", 5) != 0 ||
        std::memcmp(br + 7, "EL TORITO SPECIFICATION", 23) != 0) {
        if (out_error) *out_error = "The CD is not bootable (no El Torito boot record)";
        return false;
    }
    uint8_t cat[kIsoBlock];
    if (!ReadBlock(Le32(br + 71), 1, cat) || cat[0] != 1 || cat[30] != 0x55 || cat[31] != 0xAA ||
        cat[32] != 0x88) {
        if (out_error) *out_error = "The CD's boot catalog has no bootable default entry";
        return false;
    }
    const uint8_t media = cat[33] & 0x0FU;
    const uint32_t bytes = media == 1 ? 1228800U : media == 2 ? 1474560U : media == 3 ? 2949120U : 0U;
    if (bytes == 0) {
        if (out_error) *out_error = "The CD's boot image is not a floppy disk image";
        return false;
    }
    const uint32_t lba = Le32(cat + 32 + 8);
    // The image is stored in 2048-byte blocks; the 512-byte virtual sectors follow each other
    const uint32_t blocks = (bytes + kIsoBlock - 1U) / kIsoBlock;
    out_image.resize(static_cast<size_t>(blocks) * kIsoBlock);
    if (!ReadBlock(lba, blocks, out_image.data())) {
        out_image.clear();
        if (out_error) *out_error = "Cannot read the CD's boot floppy image";
        return false;
    }
    out_image.resize(bytes);
    return true;
}

const char* const kWin9xBootFileNames[] = {"IO.SYS", "MSDOS.SYS", "COMMAND.COM", "HIMEM.SYS"};

bool KioskExtractWin9xBootFiles(const KioskIso9660Reader& iso, KioskWin9xBootFiles& out, std::string& out_error) {
    out = KioskWin9xBootFiles();
    std::vector<uint8_t> image;
    if (!iso.ReadElToritoFloppyImage(image, &out_error)) return false;
    KioskMemorySectorDevice device(image);
    KioskFatVolume vol;
    if (!vol.Mount(&device, &out_error)) {
        out_error = "The CD's boot floppy has no readable FAT file system";
        return false;
    }
    // Boot sector code after the BPB (jump EB 3C 90: code at offset 62). A floppy boot sector of
    // another layout cannot be transplanted.
    if (image.size() < 512U || image[0] != 0xEB || image[1] != 0x3C || image[2] != 0x90) {
        out_error = "The CD's boot floppy has an unsupported boot sector";
        return false;
    }
    out.boot_code.assign(image.begin() + 62, image.begin() + 510);
    if (std::all_of(out.boot_code.begin(), out.boot_code.end(), [](uint8_t b) { return b == 0; })) {
        out_error = "The CD's boot floppy has an empty boot sector loader";
        return false;
    }
    for (size_t i = 0; i < sizeof(kWin9xBootFileNames) / sizeof(kWin9xBootFileNames[0]); ++i) {
        FatDirEntry e;
        std::vector<uint8_t> data;
        if (!vol.FindPath(kWin9xBootFileNames[i], e) || e.is_directory) continue;
        if (!vol.ReadFile(e, data, 4U * 1024U * 1024U)) {
            out_error = std::string("Cannot read ") + kWin9xBootFileNames[i] + " from the CD's boot floppy";
            return false;
        }
        out.files.push_back(std::make_pair(std::string(kWin9xBootFileNames[i]), data));
    }
    bool io = false, cmd = false;
    for (size_t i = 0; i < out.files.size(); ++i) {
        if (out.files[i].first == "IO.SYS") io = true;
        if (out.files[i].first == "COMMAND.COM") cmd = true;
    }
    if (!io || !cmd) {
        out_error = "The CD's boot floppy does not hold IO.SYS and COMMAND.COM";
        return false;
    }
    // IO.SYS must come first: the boot sector looks for it at the start of the root directory
    // and the data area
    for (size_t i = 0; i < out.files.size(); ++i) {
        if (out.files[i].first == "IO.SYS") { std::swap(out.files[0], out.files[i]); break; }
    }
    return true;
}

std::string KioskBuildWin9xSetupAutoexec(const std::string& folder) {
    // Setup records the folder it was started from as its source path (SourcePath), so the files
    // are found on C: and the CD is only a fallback. Lines use CR LF as DOS expects.
    // Setup restores this file (as AUTOEXEC.DOS) once Windows is installed, so it must not start
    // Setup again: the marker is written before Setup runs and every later boot skips it.
    return "@ECHO OFF\r\n"
           "IF EXIST C:\\SETUPRAN.TAG GOTO DONE\r\n"
           "ECHO Setup started > C:\\SETUPRAN.TAG\r\n"
           "PATH C:\\;C:\\" + folder + "\r\n"
           "CD \\" + folder + "\r\n"
           "SETUP.EXE /is /nm\r\n"
           ":DONE\r\n";
}

const char* const kWin9xSetupCopiedMarker = "\\SYSTEM.1ST";

KioskSetupRetry KioskWin9xRetryInterruptedSetup(const std::string& hdd_image_path) {
    if (hdd_image_path.empty()) return KioskSetupRetry::NOT_APPLICABLE;
    std::string ext = hdd_image_path.size() >= 4 ? hdd_image_path.substr(hdd_image_path.size() - 4) : "";
    for (size_t i = 0; i < ext.size(); ++i) ext[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(ext[i])));
    if (ext == ".VHD") return KioskSetupRetry::NOT_APPLICABLE; // The kiosk FAT writer never modifies VHDs
    KioskFatVolume volume;
    std::string err;
    if (!volume.OpenImageFile(hdd_image_path, /*writable=*/true, &err)) {
        LOG_MSG("KIOSK: Win9x Setup check skipped: %s", err.c_str());
        return KioskSetupRetry::FAILED;
    }
    // Every lookup below lists its directory and fails on a read error: a missing name must mean
    // the name is absent, never that the directory could not be read (a wrong "absent" for the
    // marker would take the tag off a finished install).
    std::vector<FatDirEntry> root;
    if (!volume.ListDirectoryCluster(KioskFatVolume::kRootDir, root)) {
        LOG_MSG("KIOSK: Win9x Setup check: cannot read the root directory of '%s'", hdd_image_path.c_str());
        return KioskSetupRetry::FAILED;
    }
    const FatDirEntry* tag = nullptr;
    const FatDirEntry* marker = nullptr;
    const FatDirEntry* autoexec = nullptr;
    const FatDirEntry* setup_dir = nullptr;
    for (size_t i = 0; i < root.size(); ++i) {
        const std::string& n = root[i].short_name;
        if (root[i].is_directory) {
            if (n == kWin9xSetupTargetFolder) setup_dir = &root[i];
        } else if (n == "SETUPRAN.TAG") {
            tag = &root[i];
        } else if (n == "SYSTEM.1ST") {
            marker = &root[i];
        } else if (n == "AUTOEXEC.BAT") {
            autoexec = &root[i];
        }
    }
    if (tag == nullptr) return KioskSetupRetry::NOT_APPLICABLE;
    // Only a disk the kiosk prepared: its AUTOEXEC.BAT still carries the guard that reads the tag
    // (Setup rewrites the PATH line of that file but keeps the rest). Otherwise the tag is not ours.
    if (autoexec == nullptr) return KioskSetupRetry::NOT_APPLICABLE;
    std::vector<uint8_t> autoexec_bytes;
    if (!volume.ReadFile(*autoexec, autoexec_bytes, 4096U)) return KioskSetupRetry::FAILED;
    const std::string autoexec_text(autoexec_bytes.begin(), autoexec_bytes.end());
    if (autoexec_text.find("SETUPRAN.TAG") == std::string::npos || autoexec_text.find("SETUP.EXE") == std::string::npos) {
        return KioskSetupRetry::NOT_APPLICABLE;
    }
    // The marker is proven on Windows 95 only (Win98 SE has not been checked): a Windows 98 disk is
    // left as it is, since reading a missing marker wrongly would run Setup over a working Windows.
    // The copied setup tree tells them apart: Win95 media carries WIN95_*.CAB, Win98 WIN98_*.CAB.
    if (setup_dir == nullptr) return KioskSetupRetry::NOT_APPLICABLE;
    std::vector<FatDirEntry> setup_files;
    if (!volume.ListDirectory(setup_dir, setup_files)) {
        LOG_MSG("KIOSK: Win9x Setup check: cannot read C:\\%s on '%s'", kWin9xSetupTargetFolder, hdd_image_path.c_str());
        return KioskSetupRetry::FAILED;
    }
    bool is_win95 = false;
    for (size_t i = 0; i < setup_files.size(); ++i) {
        const std::string& n = setup_files[i].short_name;
        if (!setup_files[i].is_directory && n.size() > 4 && n.compare(0, 6, "WIN95_") == 0 &&
            n.compare(n.size() - 4, 4, ".CAB") == 0) {
            is_win95 = true;
            break;
        }
    }
    if (!is_win95) return KioskSetupRetry::NOT_APPLICABLE;
    if (marker != nullptr) return KioskSetupRetry::FINISHED;
    if (!volume.RemoveFile(KioskFatVolume::kRootDir, "SETUPRAN.TAG", err) || !volume.Commit(&err)) {
        volume.DiscardChanges();
        LOG_MSG("KIOSK: Could not re-arm an interrupted Windows Setup: %s", err.c_str());
        return KioskSetupRetry::FAILED;
    }
    LOG_MSG("KIOSK: Windows Setup did not finish on '%s'; it will run again.", hdd_image_path.c_str());
    return KioskSetupRetry::RETRY_ARMED;
}

// ----------------------------------------------------------------------------
// Pre-copy
// ----------------------------------------------------------------------------
KioskPrecopyResult KioskWin9xPrecopy(const std::string& iso_path, const std::string& hdd_image_path,
                                     const std::string& target_folder, const KioskPrecopyProgressFn& progress,
                                     const KioskWin9xBootFiles* boot_files) {
    KioskPrecopyResult result;
    KioskIso9660Reader iso;
    if (!iso.Open(iso_path, &result.error)) return result;
    std::string folder;
    if (!KioskFindWin9xSetupFolder(iso, folder)) {
        result.error = "The CD has no Windows 95/98 setup folder (a folder with SETUP.EXE and .CAB files)";
        return result;
    }
    result.source_folder = folder;

    std::vector<std::pair<std::string, KioskIsoEntry> > files;
    std::vector<std::string> dirs;
    if (!CollectIsoFiles(iso, folder, "", 0, files, dirs)) {
        result.error = "Cannot read the setup folder of the CD";
        return result;
    }
    KioskPrecopyProgress prog;
    prog.files_total = static_cast<uint32_t>(files.size());
    for (size_t i = 0; i < files.size(); ++i) prog.bytes_total += files[i].second.size;

    KioskFatVolume vol;
    if (!vol.OpenImageFile(hdd_image_path, true, &result.error)) return result;
    // Whole clusters per file, plus the directory entries: leave a little slack
    const uint64_t cluster_bytes = static_cast<uint64_t>(vol.GetSectorsPerCluster()) * vol.GetBytesPerSector();
    uint64_t needed = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        needed += (files[i].second.size + cluster_bytes - 1U) / cluster_bytes * cluster_bytes;
    }
    if (boot_files) {
        for (size_t i = 0; i < boot_files->files.size(); ++i) {
            needed += (boot_files->files[i].second.size() + cluster_bytes - 1U) / cluster_bytes * cluster_bytes;
        }
        needed += cluster_bytes; // AUTOEXEC.BAT
    }
    needed += (dirs.size() + files.size() / 8U + 4U) * cluster_bytes;
    if (needed > vol.ComputeFreeBytes()) {
        result.error = "The hard disk is too small for the Windows setup files";
        return result;
    }

    std::string err;
    if (boot_files) {
        // First, so IO.SYS takes the first root entry and the first data clusters
        for (size_t i = 0; i < boot_files->files.size(); ++i) {
            if (!vol.AddFile(KioskFatVolume::kRootDir, boot_files->files[i].first, boot_files->files[i].second,
                             false, err)) {
                result.error = "Cannot write " + boot_files->files[i].first + " to the hard disk: " + err;
                return result;
            }
        }
        const std::string autoexec = KioskBuildWin9xSetupAutoexec(target_folder);
        if (!vol.AddFile(KioskFatVolume::kRootDir, "AUTOEXEC.BAT",
                         std::vector<uint8_t>(autoexec.begin(), autoexec.end()), false, err)) {
            result.error = "Cannot write AUTOEXEC.BAT to the hard disk: " + err;
            return result;
        }
    }
    uint32_t target_dir = 0;
    if (!vol.EnsureDirectoryPath(target_folder, true, target_dir, err)) {
        result.error = "Cannot create C:\\" + target_folder + ": " + err;
        return result;
    }
    for (size_t i = 0; i < dirs.size(); ++i) {
        uint32_t ignored = 0;
        if (!vol.EnsureDirectoryPath(target_folder + "/" + dirs[i], true, ignored, err)) {
            result.error = "Cannot create C:\\" + target_folder + "\\" + dirs[i] + ": " + err;
            return result;
        }
    }
    for (size_t i = 0; i < files.size(); ++i) {
        const std::string& rel = files[i].first;
        prog.current_file = rel;
        if (progress && !progress(prog)) {
            result.error = "Cancelled";
            return result;  // The volume's uncommitted changes are discarded on destruction
        }
        std::vector<uint8_t> data;
        if (!iso.ReadFile(files[i].second, data)) {
            result.error = "Cannot read " + rel + " from the CD";
            return result;
        }
        std::string parent_path = target_folder;
        std::string leaf = rel;
        const size_t slash = rel.rfind('/');
        if (slash != std::string::npos) {
            parent_path += "/" + rel.substr(0, slash);
            leaf = rel.substr(slash + 1);
        }
        uint32_t parent = 0;
        if (!vol.EnsureDirectoryPath(parent_path, true, parent, err) ||
            !vol.AddFile(parent, leaf, data, true, err)) {
            result.error = "Cannot copy " + rel + " to the hard disk: " + err;
            return result;
        }
        ++prog.files_done;
        prog.bytes_done += files[i].second.size;
    }
    if (progress) {
        prog.current_file.clear();
        if (!progress(prog)) { result.error = "Cancelled"; return result; }
    }
    if (!vol.Commit(&result.error)) return result;
    result.ok = true;
    result.files_copied = prog.files_done;
    result.bytes_copied = prog.bytes_done;
    return result;
}

KioskPrecopyResult KioskPrepareWin9xDisk(const std::string& iso_path, const std::string& hdd_image_path,
                                         const KioskPrecopyProgressFn& progress) {
    KioskPrecopyResult result;
    KioskWin9xBootFiles boot;
    // Check the CD first: a CD without setup files must not leave a formatted disk behind
    {
        KioskIso9660Reader probe;
        std::string folder;
        if (!probe.Open(iso_path, &result.error)) return result;
        if (!KioskFindWin9xSetupFolder(probe, folder)) {
            result.error = "The CD has no Windows 95/98 setup folder (a folder with SETUP.EXE and .CAB files)";
            return result;
        }
        if (!KioskExtractWin9xBootFiles(probe, boot, result.error)) return result;
    }
    KioskFormatOptions options;
    options.fs_type = FilesystemType::FAT16; // DOS boot code: FAT16 only (Windows can convert later)
    options.boot_code = boot.boot_code;
    {
        // The loader reads IO.SYS by CHS through INT 13h: the BPB must carry the BIOS geometry
        KioskFileSectorDevice dev;
        if (!dev.Open(hdd_image_path, false, &result.error)) return result;
        KioskBiosGeometryForImage(dev.GetSectorCount(), options.heads, options.sectors_per_track);
    }
    if (!KioskFormatPartitionedFatImage(hdd_image_path, options, result.error)) return result;
    result = KioskWin9xPrecopy(iso_path, hdd_image_path, kWin9xSetupTargetFolder, progress, &boot);
    return result;
}

bool KioskProbeWin9xPrecopy(const std::string& iso_path, std::string& out_reason) {
    KioskIso9660Reader iso;
    std::string folder;
    KioskWin9xBootFiles boot;
    if (!iso.Open(iso_path, &out_reason)) return false;
    if (!KioskFindWin9xSetupFolder(iso, folder)) {
        out_reason = "the CD has no Windows 95/98 setup folder";
        return false;
    }
    return KioskExtractWin9xBootFiles(iso, boot, out_reason);
}

KioskInstallPath KioskChooseInstallPath(const std::string& install_strategy, bool has_installer_cd) {
    if (install_strategy == "WIN9X_CAB_PRECOPY" && has_installer_cd) return KioskInstallPath::WIN9X_PRECOPY;
    return KioskInstallPath::BOOT_INSTALLER_MEDIA;
}

#endif // defined(C_KIOSK)
