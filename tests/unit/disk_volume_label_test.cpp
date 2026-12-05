// Prospero Disk - Tests for drive labels: exFAT and FAT parsing, aligned reads, volume detection.
// Copyright (C) 2026 Leonardo Lobato
// SPDX-License-Identifier: GPL-3.0-or-later

#include "disk/volume_label.hpp"
#include "disk/volumes.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

using namespace hui::disk;

namespace
{

using Image = std::vector<std::uint8_t>;

void put16(Image &b, std::size_t at, std::uint32_t v)
{
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void put32(Image &b, std::size_t at, std::uint32_t v)
{
    put16(b, at, v & 0xffff);
    put16(b, at + 2, v >> 16);
}

void put_text(Image &b, std::size_t at, const char *text)
{
    std::memcpy(b.data() + at, text, std::strlen(text));
}

ByteReader reader_of(const Image &image, int *reads = nullptr)
{
    return [&image, reads](std::uint64_t offset, std::size_t size, std::vector<std::uint8_t> *out)
    {
        if (reads != nullptr)
            ++*reads;
        if (offset >= image.size())
            return false;
        const std::size_t n = std::min<std::size_t>(size, image.size() - offset);
        out->assign(image.begin() + static_cast<std::ptrdiff_t>(offset),
                    image.begin() + static_cast<std::ptrdiff_t>(offset + n));
        return true;
    };
}

// 512-byte sectors, 8 sectors per cluster, the cluster heap at sector 64 and
// the root folder in cluster 4: the root starts at (64 + 2 * 8) * 512.
constexpr std::size_t kExfatRoot = (64 + 2 * 8) * 512;

Image exfat_image(const std::u16string &label)
{
    Image b(kExfatRoot + 4096, 0);
    b[0] = 0xeb;
    put_text(b, 3, "EXFAT   ");
    put32(b, 80, 24);          // FAT offset, in sectors
    put32(b, 88, 64);          // cluster heap offset, in sectors
    put32(b, 100, 0x5eed1234); // volume serial number
    put32(b, 96, 4);           // first cluster of the root folder
    b[108] = 9;                // 512-byte sectors
    b[109] = 3;                // 8 sectors per cluster
    b[510] = 0x55;
    b[511] = 0xaa;
    // An allocation bitmap entry first, as formatters write it, then the label.
    b[kExfatRoot] = 0x81;
    const std::size_t e = kExfatRoot + 32;
    b[e] = label.empty() ? 0x03 : 0x83;
    b[e + 1] = static_cast<std::uint8_t>(label.size());
    for (std::size_t i = 0; i < label.size(); ++i)
        put16(b, e + 2 + 2 * i, label[i]);
    return b;
}

// FAT32 with 512-byte sectors, 32 reserved sectors, two FATs of 100 sectors
// and 4 sectors per cluster; the root folder is cluster 2, right after the FATs.
constexpr std::size_t kFat32Root = (32 + 2 * 100) * 512;

Image fat32_image(const char *boot_label, const char *root_label)
{
    Image b(kFat32Root + 2048, 0);
    b[0] = 0xeb;
    put16(b, 11, 512);
    b[13] = 4;
    put16(b, 14, 32);
    b[16] = 2;
    put32(b, 36, 100);
    put32(b, 44, 2);
    b[66] = 0x29;
    put32(b, 67, 0xfa7032aa); // volume serial number
    put_text(b, 71, boot_label);
    put_text(b, 82, "FAT32   ");
    b[510] = 0x55;
    b[511] = 0xaa;
    // A deleted entry and a long-name part before the label must be skipped.
    b[kFat32Root] = 0xe5;
    b[kFat32Root + 11] = 0x08;
    b[kFat32Root + 32] = 0x41;
    b[kFat32Root + 32 + 11] = 0x0f;
    if (root_label != nullptr)
    {
        put_text(b, kFat32Root + 64, root_label);
        b[kFat32Root + 64 + 11] = 0x08;
    }
    return b;
}

} // namespace

TEST(DiskVolumeLabel, ReadsExfatLabel)
{
    const Image image = exfat_image(u"Backup T7");
    EXPECT_EQ(read_volume_label(reader_of(image)), "Backup T7");
}

TEST(DiskVolumeLabel, ExfatLabelIsUtf8)
{
    // "Fotos " + e-acute, then a musical G clef (a surrogate pair).
    const Image image = exfat_image(u"Fotos é\U0001D11E");
    EXPECT_EQ(read_volume_label(reader_of(image)), "Fotos \xc3\xa9\xf0\x9d\x84\x9e");
}

TEST(DiskVolumeLabel, ExfatWithoutLabelHasNone)
{
    const Image image = exfat_image(u"");
    EXPECT_EQ(read_volume_label(reader_of(image)), "");
}

TEST(DiskVolumeLabel, ExfatControlCharactersAreDropped)
{
    const Image image = exfat_image(std::u16string(u"A\nB\u0007C"));
    EXPECT_EQ(read_volume_label(reader_of(image)), "ABC");
}

TEST(DiskVolumeLabel, ExfatCharacterCountIsCapped)
{
    Image image = exfat_image(u"ABCDEFGHIJK");
    image[kExfatRoot + 32 + 1] = 200; // more than an entry holds
    EXPECT_EQ(read_volume_label(reader_of(image)), "ABCDEFGHIJK");
}

TEST(DiskVolumeLabel, ExfatBadGeometryIsRefused)
{
    Image image = exfat_image(u"X");
    image[108] = 20;
    EXPECT_EQ(read_volume_label(reader_of(image)), "");
}

TEST(DiskVolumeLabel, Fat32RootLabelWinsOverBootSector)
{
    const Image image = fat32_image("NO NAME    ", "GAMES      ");
    EXPECT_EQ(read_volume_label(reader_of(image)), "GAMES");
}

TEST(DiskVolumeLabel, Fat32FallsBackToBootSector)
{
    const Image image = fat32_image("OLD DRIVE  ", nullptr);
    EXPECT_EQ(read_volume_label(reader_of(image)), "OLD DRIVE");
}

TEST(DiskVolumeLabel, Fat32NoNameIsNoLabel)
{
    const Image image = fat32_image("NO NAME    ", nullptr);
    EXPECT_EQ(read_volume_label(reader_of(image)), "");
}

TEST(DiskVolumeLabel, Fat16RootFolderLabel)
{
    // 512-byte sectors, 1 reserved, two FATs of 20 sectors, 512 root entries.
    constexpr std::size_t root = (1 + 2 * 20) * 512;
    Image b(root + 512 * 32, 0);
    put16(b, 11, 512);
    b[13] = 4;
    put16(b, 14, 1);
    b[16] = 2;
    put16(b, 17, 512);
    put16(b, 22, 20);
    b[38] = 0x29;
    put_text(b, 43, "NO NAME    ");
    put_text(b, 54, "FAT     "); // the plain type string FAT16 may carry
    b[510] = 0x55;
    b[511] = 0xaa;
    put32(b, 39, 0x16161616);
    put_text(b, root, "STICK      ");
    b[root + 11] = 0x08;
    EXPECT_EQ(read_volume_label(reader_of(b)), "STICK");
    EXPECT_EQ(read_volume_id(reader_of(b)).serial, 0x16161616u);
}

TEST(DiskVolumeLabel, SerialsComeFromTheBootSector)
{
    const VolumeId exfat = read_volume_id(reader_of(exfat_image(u"Backup")));
    EXPECT_EQ(exfat.label, "Backup");
    EXPECT_EQ(exfat.serial, 0x5eed1234u);
    // No label still tells the drive apart.
    const VolumeId unnamed = read_volume_id(reader_of(exfat_image(u"")));
    EXPECT_EQ(unnamed.label, "");
    EXPECT_EQ(unnamed.serial, 0x5eed1234u);
    EXPECT_TRUE(unnamed.known());
    const VolumeId fat = read_volume_id(reader_of(fat32_image("NO NAME    ", nullptr)));
    EXPECT_EQ(fat.label, "");
    EXPECT_EQ(fat.serial, 0xfa7032aau);
}

TEST(DiskVolumeLabel, Fat32LabelPastTheFirstCluster)
{
    // The root folder's first cluster (2) is full of files; its chain goes
    // on to cluster 5, which holds the label.
    Image b = fat32_image("NO NAME    ", nullptr);
    constexpr std::size_t kCluster = 2048;
    b.resize(kFat32Root + 4 * kCluster, 0);
    for (std::size_t e = 0; e < kCluster; e += 32)
    {
        put_text(b, kFat32Root + e, "FILE    BIN");
        b[kFat32Root + e + 11] = 0x20;
    }
    constexpr std::size_t kFat = 32 * 512;
    put32(b, kFat + 2 * 4, 5);
    put32(b, kFat + 5 * 4, 0x0fffffff);
    const std::size_t next = kFat32Root + 3 * kCluster;
    put_text(b, next, "LATE LABEL ");
    b[next + 11] = 0x08;
    EXPECT_EQ(read_volume_label(reader_of(b)), "LATE LABEL");
}

TEST(DiskVolumeLabel, ExfatLabelPastTheFirstCluster)
{
    Image b = exfat_image(u"");
    constexpr std::size_t kCluster = 4096;
    b.resize(kExfatRoot + 3 * kCluster, 0);
    for (std::size_t e = 0; e < kCluster; e += 32)
        b[kExfatRoot + e] = 0x85; // file entries
    constexpr std::size_t kFat = 24 * 512;
    put32(b, kFat + 4 * 4, 6);
    put32(b, kFat + 6 * 4, 0xffffffff);
    const std::size_t next = kExfatRoot + 2 * kCluster;
    b[next] = 0x83;
    b[next + 1] = 4;
    for (std::size_t i = 0; i < 4; ++i)
        put16(b, next + 2 + 2 * i, u"Late"[i]);
    EXPECT_EQ(read_volume_label(reader_of(b)), "Late");
}

TEST(DiskVolumeLabel, LoopingChainStops)
{
    Image b = fat32_image("NO NAME    ", nullptr);
    for (std::size_t e = 0; e < 2048; e += 32)
    {
        put_text(b, kFat32Root + e, "FILE    BIN");
        b[kFat32Root + e + 11] = 0x20;
    }
    put32(b, 32 * 512 + 2 * 4, 2); // cluster 2 leads back to itself
    int reads = 0;
    EXPECT_EQ(read_volume_label(reader_of(b, &reads)), "");
    // 64 KiB of 2 KiB clusters, each with its FAT entry, and the boot sector.
    EXPECT_LE(reads, 2 * static_cast<int>(kMaxLabelScan / 2048) + 1);
}

TEST(DiskVolumeLabel, OtherFileSystemsHaveNone)
{
    Image ntfs(4096, 0);
    put_text(ntfs, 3, "NTFS    ");
    ntfs[510] = 0x55;
    ntfs[511] = 0xaa;
    EXPECT_EQ(read_volume_label(reader_of(ntfs)), "");
    Image garbage(4096, 0x5a);
    EXPECT_EQ(read_volume_label(reader_of(garbage)), "");
}

TEST(DiskVolumeLabel, TruncatedImagesHaveNone)
{
    const Image full = exfat_image(u"Backup");
    for (std::size_t size :
         {std::size_t{0}, std::size_t{100}, std::size_t{511}, kExfatRoot, kExfatRoot + 40})
    {
        const Image cut(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(size));
        EXPECT_EQ(read_volume_label(reader_of(cut)), "") << size;
    }
    const Image fat = fat32_image("NO NAME    ", "GAMES      ");
    const Image cut(fat.begin(), fat.begin() + static_cast<std::ptrdiff_t>(kFat32Root + 70));
    EXPECT_EQ(read_volume_label(reader_of(cut)), "");
}

TEST(DiskVolumeLabel, ReadsAreBounded)
{
    // A huge cluster (32 MiB) is read only up to kMaxLabelScan.
    Image image = exfat_image(u"Big");
    image[109] = 16;
    std::size_t largest = 0;
    const ByteReader spy = [&](std::uint64_t, std::size_t size, std::vector<std::uint8_t> *out)
    {
        largest = std::max(largest, size);
        out->clear();
        return false;
    };
    const ByteReader boot =
        [&](std::uint64_t offset, std::size_t size, std::vector<std::uint8_t> *out)
    { return offset == 0 ? reader_of(image)(offset, size, out) : spy(offset, size, out); };
    EXPECT_EQ(read_volume_label(boot), "");
    EXPECT_LE(largest, kMaxLabelScan);
}

TEST(DiskVolumeLabel, AlignedReaderRoundsOut)
{
    Image image(16384);
    for (std::size_t i = 0; i < image.size(); ++i)
        image[i] = static_cast<std::uint8_t>(i * 7);
    std::vector<std::pair<std::uint64_t, std::size_t>> asked;
    const ByteReader raw =
        [&](std::uint64_t offset, std::size_t size, std::vector<std::uint8_t> *out)
    {
        asked.emplace_back(offset, size);
        return reader_of(image)(offset, size, out);
    };
    const ByteReader aligned = aligned_reader(raw, 4096);
    std::vector<std::uint8_t> out;
    ASSERT_TRUE(aligned(5000, 100, &out));
    ASSERT_EQ(out.size(), 100u);
    EXPECT_EQ(out[0], image[5000]);
    EXPECT_EQ(out[99], image[5099]);
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_EQ(asked[0].first, 4096u);
    EXPECT_EQ(asked[0].second, 4096u);
    ASSERT_TRUE(aligned(4000, 200, &out)); // crosses a boundary
    EXPECT_EQ(asked[1].first, 0u);
    EXPECT_EQ(asked[1].second, 8192u);
    EXPECT_EQ(out[0], image[4000]);
    EXPECT_FALSE(aligned(20000, 10, &out)); // past the end
    const std::size_t reads = asked.size();
    EXPECT_FALSE(aligned(5000, 0, &out));              // nothing asked: no read
    EXPECT_FALSE(aligned(UINT64_MAX - 10, 100, &out)); // would wrap
    EXPECT_EQ(asked.size(), reads);
}

TEST(DiskVolumeLabel, ExfatThroughAlignedReader)
{
    const Image image = exfat_image(u"Backup T7");
    EXPECT_EQ(read_volume_label(aligned_reader(reader_of(image), 4096)), "Backup T7");
}

TEST(DiskVolumeLabel, CacheBelongsToTheDriveWithItsSerial)
{
    Volume usb;
    usb.spec = {"usb0", "USB 1", "/mnt/usb0", VolumeKind::usb, ""};
    usb.has_space = true;
    usb.space.total = 1000;
    usb.serial = 0xaaaa;
    CacheInfo info;
    info.space.total = 1000;
    info.volume_serial = 0xaaaa;
    EXPECT_TRUE(cache_matches(usb, info));
    // Another drive of the same capacity in the same port.
    info.volume_serial = 0xbbbb;
    EXPECT_FALSE(cache_matches(usb, info));
    // A cache from before serials were kept: the capacity decides.
    info.volume_serial = 0;
    EXPECT_TRUE(cache_matches(usb, info));
    info.space.total = 999;
    EXPECT_FALSE(cache_matches(usb, info));
    // Internal and M.2 belong to the console: their cache is always theirs.
    Volume internal = usb;
    internal.spec.kind = VolumeKind::internal;
    EXPECT_TRUE(cache_matches(internal, info));
}

TEST(DiskVolumeLabel, FixtureUsbDriveHasLabel)
{
    const auto fs = make_fixture_filesystem();
    const std::vector<Volume> volumes =
        detect_volumes(*fs, {{"internal", "Internal", kFixtureRoot, VolumeKind::internal, ""},
                             {"usb0", "USB 1", kFixtureUsbRoot, VolumeKind::usb, ""}});
    ASSERT_EQ(volumes.size(), 2u);
    EXPECT_EQ(volumes[0].label, "");
    EXPECT_EQ(volumes[1].label, "BACKUP DRIVE");
    EXPECT_NE(volumes[1].serial, 0u);
}

namespace
{

// One USB folder whose device the app's user may not open: the label comes
// only through the privileged call.
class GuardedFileSystem final : public FileSystem
{
  public:
    bool raised = false;
    int label_calls = 0;
    bool list(const std::string &, std::vector<Entry> *out, int *) const override
    {
        out->clear();
        return true;
    }
    bool stat(const std::string &, Entry *) const override
    {
        errno = ENOENT;
        return false; // is_mounted keeps a folder it can't stat
    }
    bool space(const std::string &, SpaceInfo *) const override
    {
        return false;
    }
    bool read_file(const std::string &, std::string *, std::size_t) const override
    {
        return false;
    }
    bool volume_id(const std::string &, VolumeId *out, std::string *note) const override
    {
        ++const_cast<GuardedFileSystem *>(this)->label_calls;
        if (!raised)
        {
            *note = "open errno 13";
            errno = EACCES;
            return false;
        }
        out->label = "MOVIES";
        out->serial = 99;
        return true;
    }
};

} // namespace

TEST(DiskVolumeLabel, RefusedLabelIsReadRaised)
{
    GuardedFileSystem fs;
    int raises = 0;
    const Privileged privileged = [&](const std::function<bool()> &call)
    {
        ++raises;
        fs.raised = true;
        const bool ok = call();
        fs.raised = false;
        return ok;
    };
    const std::vector<VolumeSpec> specs = {
        {"internal", "Internal", "/user", VolumeKind::internal, ""},
        {"usb0", "USB 1", "/mnt/usb0", VolumeKind::usb, ""}};
    const std::vector<Volume> volumes = detect_volumes(fs, specs, privileged);
    ASSERT_EQ(volumes.size(), 2u);
    EXPECT_EQ(volumes[0].label, ""); // Internal is never asked
    EXPECT_EQ(volumes[1].label, "MOVIES");
    EXPECT_EQ(raises, 1);
    EXPECT_EQ(fs.label_calls, 2);

    // Without a way to raise, the refusal stays a note.
    const std::vector<Volume> plain = detect_volumes(fs, specs);
    EXPECT_EQ(plain[1].label, "");
    EXPECT_NE(plain[1].label_note.find("errno 13"), std::string::npos);
}

TEST(DiskVolumeLabel, MountedVolumesFollowThePlug)
{
    const auto fs = make_fixture_filesystem();
    const std::vector<VolumeSpec> specs = {
        {"internal", "Internal", kFixtureRoot, VolumeKind::internal, ""},
        {"usb0", "USB 1", kFixtureUsbRoot, VolumeKind::usb, ""}};
    EXPECT_EQ(mounted_volumes(*fs, specs).size(), 2u);
    set_fixture_usb_connected(false);
    const std::vector<Mounted> unplugged = mounted_volumes(*fs, specs);
    set_fixture_usb_connected(true);
    ASSERT_EQ(unplugged.size(), 1u);
    EXPECT_EQ(unplugged[0].key, "internal");
    EXPECT_EQ(mounted_volumes(*fs, specs).size(), 2u);
}
