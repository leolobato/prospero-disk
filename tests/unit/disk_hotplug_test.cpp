// Prospero Disk - The Volumes screen follows drives being plugged in and pulled out.
// Copyright (C) 2026 Leonardo Lobato
// SPDX-License-Identifier: GPL-3.0-or-later

#include "concept_fixture.hpp"
#include "concepts/concepts.hpp"
#include "disk/filesystem.hpp"

namespace
{

using hui::Direction;
using hui::audio::Cue;
using hui::testing::ConceptFixture;

class DiskHotplug : public ConceptFixture
{
  protected:
    void TearDown() override
    {
        hui::disk::set_fixture_usb_connected(true);
    }

    // Idle frames for `seconds`; true if any of them asked for the cue.
    bool idle_for(hui::app::Concept &design, float seconds, Cue cue)
    {
        bool heard = false;
        for (int frame = 0, frames = static_cast<int>(seconds * 60.0f); frame < frames; ++frame)
        {
            feedback_.clear();
            design.update(idle(), 1.0f / 60.0f, feedback_);
            for (const auto &event : feedback_.cues)
                heard = heard || event.cue == cue;
        }
        return heard;
    }
};

TEST_F(DiskHotplug, VolumeListFollowsTheUsbDrive)
{
    auto design = hui::concepts::make_disk(context_);
    design->enter();
    send(*design, idle(), 0.5f);

    // Two volumes: down reaches the USB drive, and back up again.
    send(*design, nav(Direction::down), 0.2f);
    EXPECT_TRUE(played(Cue::focus));
    send(*design, nav(Direction::up), 0.2f);

    // Pulled out: a notice within a few seconds, and Internal is alone.
    hui::disk::set_fixture_usb_connected(false);
    EXPECT_TRUE(idle_for(*design, 3.0f, Cue::notify));
    send(*design, nav(Direction::down), 0.2f);
    EXPECT_FALSE(played(Cue::focus));
    expect_drawable(*design);

    // Plugged back in: listed again.
    hui::disk::set_fixture_usb_connected(true);
    EXPECT_TRUE(idle_for(*design, 3.0f, Cue::notify));
    send(*design, nav(Direction::down), 0.2f);
    EXPECT_TRUE(played(Cue::focus));
    expect_drawable(*design);
}

TEST_F(DiskHotplug, NothingChangesWhileTheDriveStays)
{
    auto design = hui::concepts::make_disk(context_);
    design->enter();
    send(*design, idle(), 0.5f);
    EXPECT_FALSE(idle_for(*design, 5.0f, Cue::notify));
}

} // namespace
