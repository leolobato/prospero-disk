// Prospero Disk - The name a drive was given when it was formatted.
// Copyright (C) 2026 Leonardo Lobato
// SPDX-License-Identifier: GPL-3.0-or-later

#include "disk/volume_label.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace hui::disk
{

namespace
{

constexpr std::size_t kSector = 512;
constexpr std::size_t kEntry = 32; // a directory entry, in exFAT and in FAT

std::uint32_t u16(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8;
}

std::uint32_t u32(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return u16(b, at) | u16(b, at + 2) << 16;
}

bool starts(const std::vector<std::uint8_t> &b, std::size_t at, const char *text)
{
    const std::size_t n = std::strlen(text);
    return b.size() >= at + n && std::memcmp(b.data() + at, text, n) == 0;
}

void append_utf8(std::string &out, std::uint32_t c)
{
    if (c < 0x80)
        out += static_cast<char>(c);
    else if (c < 0x800)
    {
        out += static_cast<char>(0xc0 | c >> 6);
        out += static_cast<char>(0x80 | (c & 0x3f));
    }
    else if (c < 0x10000)
    {
        out += static_cast<char>(0xe0 | c >> 12);
        out += static_cast<char>(0x80 | (c >> 6 & 0x3f));
        out += static_cast<char>(0x80 | (c & 0x3f));
    }
    else
    {
        out += static_cast<char>(0xf0 | c >> 18);
        out += static_cast<char>(0x80 | (c >> 12 & 0x3f));
        out += static_cast<char>(0x80 | (c >> 6 & 0x3f));
        out += static_cast<char>(0x80 | (c & 0x3f));
    }
}

std::string trimmed(std::string s)
{
    const std::size_t first = s.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    const std::size_t last = s.find_last_not_of(' ');
    return s.substr(first, last - first + 1);
}

// exFAT stores the label as up to 11 UTF-16 code units. Control characters
// and broken surrogates are dropped: the text goes straight to the screen.
std::string utf16_label(const std::vector<std::uint8_t> &b, std::size_t at, std::size_t units)
{
    std::string out;
    for (std::size_t i = 0; i < units; ++i)
    {
        std::uint32_t c = u16(b, at + 2 * i);
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < units)
        {
            const std::uint32_t low = u16(b, at + 2 * (i + 1));
            if (low >= 0xdc00 && low < 0xe000)
            {
                append_utf8(out, 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00));
                ++i;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7f || (c >= 0xd800 && c < 0xe000))
            continue;
        append_utf8(out, c);
    }
    return trimmed(out);
}

// FAT labels are 11 bytes in the OEM code page, which the app can't know:
// only printable ASCII is kept.
std::string fat_label(const std::vector<std::uint8_t> &b, std::size_t at)
{
    std::string out;
    for (std::size_t i = 0; i < 11; ++i)
        if (b[at + i] >= 0x20 && b[at + i] < 0x7f)
            out += static_cast<char>(b[at + i]);
    out = trimmed(out);
    return out == "NO NAME" ? std::string() : out;
}

// Where a FAT or exFAT file system keeps its clusters and their chains.
struct Chains
{
    std::uint64_t fat = 0;     // byte offset of the first FAT
    std::uint64_t heap = 0;    // byte offset of cluster 2
    std::uint64_t cluster = 0; // bytes per cluster
    std::uint32_t mask = 0;    // FAT32 keeps 28 bits of each entry
    std::uint32_t last = 0;    // entries from here up are bad or end the chain
};

bool ends_folder(const std::vector<std::uint8_t> &dir, std::size_t from)
{
    for (std::size_t e = from - from % kEntry; e + kEntry <= dir.size(); e += kEntry)
        if (dir[e] == 0x00)
            return true;
    return false;
}

// The root folder from its first cluster on, following the chain in the FAT
// until the folder ends or kMaxLabelScan bytes are read. The size cap also
// stops a chain that loops.
std::vector<std::uint8_t> read_folder(const ByteReader &read, const Chains &at, std::uint32_t first)
{
    std::vector<std::uint8_t> dir;
    for (std::uint32_t c = first; c >= 2 && c < at.last && dir.size() < kMaxLabelScan;)
    {
        const std::size_t want = static_cast<std::size_t>(
            std::min<std::uint64_t>(at.cluster, kMaxLabelScan - dir.size()));
        std::vector<std::uint8_t> part;
        if (!read(at.heap + (std::uint64_t{c} - 2) * at.cluster, want, &part))
            break;
        const std::size_t from = dir.size();
        dir.insert(dir.end(), part.begin(), part.end());
        if (part.size() < want || ends_folder(dir, from))
            break;
        std::vector<std::uint8_t> next;
        if (!read(at.fat + std::uint64_t{c} * 4, 4, &next) || next.size() < 4)
            break;
        c = u32(next, 0) & at.mask;
    }
    return dir;
}

std::string exfat_label(const ByteReader &read, const std::vector<std::uint8_t> &boot)
{
    const std::uint32_t sector_shift = boot[108];
    const std::uint32_t cluster_shift = boot[109];
    if (sector_shift < 9 || sector_shift > 12 || sector_shift + cluster_shift > 25)
        return {};
    const std::uint64_t sector = std::uint64_t{1} << sector_shift;
    Chains chains;
    chains.fat = u32(boot, 80) * sector;
    chains.heap = u32(boot, 88) * sector;
    chains.cluster = sector << cluster_shift;
    chains.mask = 0xffffffff;
    chains.last = 0xfffffff7;
    const std::uint32_t root = u32(boot, 96);
    if (root < 2 || chains.heap == 0 || chains.fat == 0)
        return {};
    const std::vector<std::uint8_t> dir = read_folder(read, chains, root);
    for (std::size_t e = 0; e + kEntry <= dir.size(); e += kEntry)
    {
        const std::uint8_t type = dir[e];
        if (type == 0x00) // end of the folder
            break;
        if (type == 0x83)
            return utf16_label(dir, e + 2, std::min<std::size_t>(dir[e + 1], 11));
    }
    return {};
}

// The root folder's label entry wins over the boot sector's copy, which
// formatting tools write once and renaming tools often leave behind.
std::string fat_root_label(const ByteReader &read, const std::vector<std::uint8_t> &boot)
{
    const std::uint32_t bytes = u16(boot, 11);
    const std::uint32_t per_cluster = boot[13];
    const std::uint32_t reserved = u16(boot, 14);
    const std::uint32_t fats = boot[16];
    const std::uint32_t root_entries = u16(boot, 17);
    const std::uint32_t fat16_size = u16(boot, 22);
    if ((bytes != 512 && bytes != 1024 && bytes != 2048 && bytes != 4096) || per_cluster == 0 ||
        (per_cluster & (per_cluster - 1)) != 0 || reserved == 0 || fats == 0)
        return {};
    const bool fat32 = fat16_size == 0;
    const std::uint64_t fat_size = fat32 ? u32(boot, 36) : fat16_size;
    const std::uint64_t fat_end = (reserved + fats * fat_size) * bytes;
    std::vector<std::uint8_t> dir;
    if (fat32)
    {
        Chains chains;
        chains.fat = std::uint64_t{reserved} * bytes;
        chains.heap = fat_end;
        chains.cluster = std::uint64_t{per_cluster} * bytes;
        chains.mask = 0x0fffffff;
        chains.last = 0x0ffffff7;
        dir = read_folder(read, chains, u32(boot, 44) & chains.mask);
    }
    else
    {
        // FAT16 keeps its root folder in a fixed region after the FATs.
        const std::uint64_t size = static_cast<std::uint64_t>(root_entries) * kEntry;
        if (size == 0 ||
            !read(fat_end, static_cast<std::size_t>(std::min<std::uint64_t>(size, kMaxLabelScan)),
                  &dir))
            return {};
    }
    for (std::size_t e = 0; e + kEntry <= dir.size(); e += kEntry)
    {
        const std::uint8_t first = dir[e];
        const std::uint8_t attributes = dir[e + 11];
        if (first == 0x00)
            break;
        if (first == 0xe5 || attributes == 0x0f) // deleted, or a long-name part
            continue;
        if ((attributes & 0x08) != 0 && (attributes & 0x10) == 0)
            return fat_label(dir, e);
    }
    return {};
}

} // namespace

VolumeId read_volume_id(const ByteReader &read)
{
    VolumeId id;
    std::vector<std::uint8_t> boot;
    if (!read(0, kSector, &boot) || boot.size() < kSector || boot[510] != 0x55 || boot[511] != 0xaa)
        return id;
    if (starts(boot, 3, "EXFAT   "))
    {
        id.label = exfat_label(read, boot);
        id.serial = u32(boot, 100);
        return id;
    }
    const bool fat32 = starts(boot, 82, "FAT32   ");
    // "FAT     " is also allowed for FAT12/16; the layout check below decides.
    const bool fat16 = starts(boot, 54, "FAT");
    if (!fat32 && !fat16)
        return id;
    if ((u16(boot, 22) == 0) != fat32)
        return id; // the type string and the layout disagree
    id.label = fat_root_label(read, boot);
    const std::size_t extended = fat32 ? 66 : 38; // the extended boot signature
    if (boot[extended] == 0x29)
    {
        id.serial = u32(boot, extended + 1);
        if (id.label.empty())
            id.label = fat_label(boot, extended + 5);
    }
    return id;
}

ByteReader aligned_reader(ByteReader raw, std::size_t align)
{
    return [raw = std::move(raw), align](std::uint64_t offset, std::size_t size,
                                         std::vector<std::uint8_t> *out)
    {
        if (size == 0 || offset > UINT64_MAX - size - align)
            return false;
        if (align == 0)
            return raw(offset, size, out);
        const std::uint64_t start = offset / align * align;
        const std::uint64_t end = (offset + size + align - 1) / align * align;
        std::vector<std::uint8_t> block;
        if (!raw(start, static_cast<std::size_t>(end - start), &block))
            return false;
        const std::size_t skip = static_cast<std::size_t>(offset - start);
        if (block.size() <= skip)
            return false;
        const std::size_t n = std::min(size, block.size() - skip);
        out->assign(block.begin() + static_cast<std::ptrdiff_t>(skip),
                    block.begin() + static_cast<std::ptrdiff_t>(skip + n));
        return true;
    };
}

} // namespace hui::disk
