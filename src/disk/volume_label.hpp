// Prospero Disk - The name a drive was given when it was formatted.
// Copyright (C) 2026 Leonardo Lobato
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hui::disk
{

// Reads size bytes at offset from the start of a file system into out
// (resized to what was read). False when nothing could be read.
using ByteReader =
    std::function<bool(std::uint64_t offset, std::size_t size, std::vector<std::uint8_t> *out)>;

// The volume label of an exFAT, FAT32 or FAT16 file system, as UTF-8 with
// surrounding spaces trimmed: "" when the file system is none of these, has
// no label, or its sectors can't be read. statfs has no label, so it is read
// from the file system itself: exFAT keeps it only in the root folder, FAT in
// the root folder and (often stale, "NO NAME") the boot sector. Reads the
// boot sector and at most kMaxLabelScan bytes of the root folder.
std::string read_volume_label(const ByteReader &read);

inline constexpr std::size_t kMaxLabelScan = 64 * 1024;

// A reader over a block device that accepts only reads aligned to its
// sector size: rounds each request out to `align` bytes and hands back the
// bytes asked for.
ByteReader aligned_reader(ByteReader raw, std::size_t align);

} // namespace hui::disk
