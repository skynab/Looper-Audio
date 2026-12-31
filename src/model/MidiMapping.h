#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "model/Track.h"

namespace looper::model
{
/** A knob or fader on a MIDI controller, and what it moves. */
struct MidiMapping
{
    /** For the master volume, which belongs to no track. */
    static constexpr int kMaster = -1;

    int channel    = 1; // 1..16
    int controller = 0; // 0..127

    int         trackId = kMaster;
    TrackParam  param   = TrackParam::Gain; // unless there is a slot:
    int         slot    = -1;               // an effect in the track's chain
    std::string key;                        // and which of its settings

    bool sameControl(const MidiMapping& other) const
    {
        return channel == other.channel && controller == other.controller;
    }

    bool sameTarget(const MidiMapping& other) const
    {
        return trackId == other.trackId && slot == other.slot
            && (slot >= 0 ? key == other.key : param == other.param);
    }

    bool operator==(const MidiMapping&) const = default;
};

/** Adds @p mapping in place of any for the same knob or the same target, so that
    learning again always means what was done last. */
inline void learnMapping(std::vector<MidiMapping>& mappings, const MidiMapping& mapping)
{
    mappings.erase(std::remove_if(mappings.begin(), mappings.end(), [&mapping](const MidiMapping& m)
    {
        return m.sameControl(mapping) || m.sameTarget(mapping);
    }), mappings.end());
    mappings.push_back(mapping);
}

/** Keeps mappings on the effects they were made for when a chain changes shape.
    @p moved gives an effect's new slot for its old one, or -1 if it is gone. */
template <typename Moved>
void followEffectSlots(std::vector<MidiMapping>& mappings, int trackId, Moved&& moved)
{
    for (auto it = mappings.begin(); it != mappings.end();)
    {
        if (it->trackId == trackId && it->slot >= 0)
        {
            it->slot = moved(it->slot);
            if (it->slot < 0)
            {
                it = mappings.erase(it);
                continue;
            }
        }
        ++it;
    }
}

} // namespace looper::model
