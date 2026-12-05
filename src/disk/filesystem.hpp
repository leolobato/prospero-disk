// Prospero Disk - What the scanner needs from a file system, with a POSIX and a synthetic one.
// Copyright (C) 2026 Leonardo Lobato
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "disk/volume_label.hpp"

#include <cerrno>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hui::disk
{

enum class EntryType : std::uint8_t
{
    file,
    directory,
    symlink, // counted as a file of its own size; never followed (PRD F2)
    other,   // sockets, pipes, devices
};

// One directory entry as lstat sees it.
struct Entry
{
    std::string name;
    EntryType type = EntryType::file;
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::uint32_t links = 1;
    std::uint64_t disk = 0;     // st_blocks x 512
    std::uint64_t apparent = 0; // st_size
    std::int64_t mtime = 0;
};

struct SpaceInfo
{
    std::uint64_t total = 0;
    std::uint64_t used = 0;
    std::uint64_t free = 0;
};

// Every call may come from several scanner threads at once.
class FileSystem
{
  public:
    virtual ~FileSystem() = default;
    // Fills out with the entries of a directory, without "." and "..".
    // Returns false with an errno value when it cannot be read.
    virtual bool list(const std::string &path, std::vector<Entry> *out, int *error) const = 0;
    // Whether a directory can be listed, without reading its entries: a USB
    // drive with thousands of files at its root would hold up the frame.
    virtual bool can_open(const std::string &path, int *error) const
    {
        std::vector<Entry> entries;
        return list(path, &entries, error);
    }
    // lstat of one path. On failure errno says why (EACCES when a folder on
    // the way may not be searched).
    virtual bool stat(const std::string &path, Entry *out) const = 0;
    virtual bool space(const std::string &path, SpaceInfo *out) const = 0;
    virtual bool read_file(const std::string &path, std::string *out,
                           std::size_t max_bytes) const = 0;
    // Removes one entry that is not a folder, without following it (unlink),
    // and one empty folder (rmdir). Both refuse unless the file system allows
    // removal; false with an errno value.
    virtual bool remove_file(const std::string &path, int *error) const
    {
        (void)path;
        *error = EROFS;
        return false;
    }
    virtual bool remove_folder(const std::string &path, int *error) const
    {
        (void)path;
        *error = EROFS;
        return false;
    }
    // Where the file system that holds a folder is mounted (statfs's
    // f_mntonname). On the console several file systems report st_dev 0, so
    // the device alone cannot tell a mount point; false when unknown.
    virtual bool mount_point(const std::string &path, std::string *out) const
    {
        (void)path;
        (void)out;
        return false;
    }
    // The label and serial of the drive mounted at path
    // (disk/volume_label.hpp), read from its raw device. False with a reason
    // in note when neither can be read; errno is then the reason open or read
    // failed (EACCES: try raised).
    virtual bool volume_id(const std::string &path, VolumeId *out, std::string *note) const
    {
        (void)path;
        (void)out;
        *note = "not supported here";
        return false;
    }
    // Moves an entry within one file system (rename), never over another.
    virtual bool move(const std::string &from, const std::string &to, int *error) const
    {
        (void)from;
        (void)to;
        *error = EROFS;
        return false;
    }
    // Makes one folder (mkdir, open to everyone: root has no DAC bypass on
    // the console). Refused unless the file system allows removal, as move is.
    virtual bool make_folder(const std::string &path, int *error) const
    {
        (void)path;
        *error = EROFS;
        return false;
    }
    // The screen's clock moved on: a paced fixture lets more folders through.
    virtual void advance(double seconds) const
    {
        (void)seconds;
    }
    // A scan starts: a paced fixture forgets the time that passed before it.
    virtual void begin() const
    {
    }
    // A scan was cancelled: stop holding back calls that wait for advance().
    virtual void release() const
    {
    }
};

// The real file system through opendir, lstat and statvfs (on the console,
// _fstatfs resolved through sceKernelDlsym: the plain statfs import ends the
// process). With allow_space false, space() always fails; the console asks
// for sizes only once elevated. With allow_remove false, removal refuses
// (EROFS): on a PC only PD_ALLOW_DELETE=1 lets the app delete real files.
std::unique_ptr<FileSystem> make_posix_filesystem(bool allow_space = true,
                                                  bool allow_remove = false);

// A made-up volume for the PC preview, the tour and the tests: the same tree
// every time, with invented titles under user/app and the appmeta files that
// name them. With folders_per_second > 0 it lists that many folders per second
// of advance(): a tour runs on simulated time, so a scan "in progress" is the
// same picture on every run however fast the PC is. It can remove entries:
// they leave its tree, and the space they used is free again.
std::unique_ptr<FileSystem> make_fixture_filesystem(double folders_per_second = 0.0);

// Plugs the fixture's USB drive in or pulls it out, for every fixture at
// once: tests of drives coming and going. It starts plugged in.
void set_fixture_usb_connected(bool connected);

// The fixture's two volumes: an internal drive and a USB drive.
inline constexpr const char *kFixtureRoot = "/fixture/user";
inline constexpr const char *kFixtureUsbRoot = "/fixture/usb0";
inline constexpr std::uint64_t kFixtureTotal = 825ull * 1000 * 1000 * 1000;

} // namespace hui::disk
