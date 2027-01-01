#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "engine/DrumKitStyle.h"
#include "engine/Pattern.h"
#include "model/DrumKit.h"

namespace looper::engine
{
/**
    Between this app's drum pads and the drum map MIDI files use, General MIDI,
    where each note number is a particular drum.

    The built-in kits nearly follow it. The exception is their clap, on 45: a
    low tom to everything else, and it cannot simply move, because saved clips
    refer to it by number. And it has no half-open hat, which electronic kits
    send as 26.
*/
struct GeneralMidiDrums
{
    static constexpr int kPadClap  = 45;
    static constexpr int kFileClap = 39;
    static constexpr int kHalfHat  = 26;
    static constexpr int kOpenHat  = 46;

    /** The note to write for pad @p note of @p kit. */
    static int toFile(int note, const model::DrumKit& kit)
    {
        const auto padAt = [&kit](int number)
        {
            return std::find_if(kit.pads.begin(), kit.pads.end(),
                                [number](const model::DrumPad& p) { return p.noteNumber == number; });
        };
        const auto pad = padAt(note);
        const bool isBuiltInClap = note == kPadClap && pad != kit.pads.end() && pad->label == "Other"
                                && padAt(kFileClap) == kit.pads.end();
        if (isBuiltInClap)
            return kFileClap;

        // Other programs would play 26 as nothing at all.
        if (note == kHalfHat && pad != kit.pads.end() && pad->label == "Half Hat")
            return kOpenHat;
        return note;
    }

    /** The built-in pad nearest to a file's drum, or -1 if none is close. */
    static int toPad(int note) noexcept
    {
        switch (note)
        {
            case 35: case 36:                   return 36; // kicks
            case 37:                            return 37; // side stick
            // 40 is this app's rimshot, but in most files it is a second snare
            // and often the main one.
            case 38: case 40:                   return 38;
            case 39:                            return kPadClap;
            case 41: case 43:                   return 41; // floor toms
            case 45: case 47:                   return 47; // low and low-mid toms
            case 48: case 50:                   return 50; // high-mid and high toms
            case 42:                            return 42;
            case 44:                            return 44; // pedal hat
            case kHalfHat:                      return kHalfHat;
            case 46:                            return 46;
            case 49: case 52: case 55: case 57: return 49; // crashes, china, splash
            case 51: case 59:                   return 51; // rides
            case 53:                            return 53; // ride bell
            default:                            return -1;
        }
    }

    /** What a drum with no pad of its own is called. */
    static std::string nameOf(int note)
    {
        static constexpr const char* names[] = {
            "Tambourine", "Splash", "Cowbell", "Crash 2", "Vibraslap", "Ride 2", "High Bongo", "Low Bongo",
            "Mute Conga", "Open Conga", "Low Conga", "High Timbale", "Low Timbale", "High Agogo", "Low Agogo",
            "Cabasa", "Maracas", "Short Whistle", "Long Whistle", "Short Guiro", "Long Guiro", "Claves",
            "High Block", "Low Block", "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle"
        };
        constexpr int first = 54, count = (int) (sizeof(names) / sizeof(names[0]));
        if (note >= first && note < first + count)
            return names[note - first];
        return "Note " + std::to_string(note);
    }

    /**
        Moves a file's drum notes onto @p kit's pads.

        A drum the kit has nothing like gets an empty pad with its name on, so
        its part is kept and shown, waiting for a sample. Returns those names.
    */
    static std::vector<std::string> placeOnKit(std::vector<Note>& notes, model::DrumKit& kit)
    {
        std::vector<std::string> added;
        for (auto& note : notes)
        {
            if (const int pad = toPad(note.noteNumber); pad >= 0)
            {
                note.noteNumber = pad;
                continue;
            }
            if (std::any_of(kit.pads.begin(), kit.pads.end(),
                            [&note](const model::DrumPad& p) { return p.noteNumber == note.noteNumber; }))
                continue;

            model::DrumPad pad;
            pad.noteNumber = note.noteNumber;
            pad.label      = nameOf(note.noteNumber);
            added.push_back(pad.label);
            kit.pads.push_back(std::move(pad));
        }

        // Two of the file's drums can share a pad, and then struck together
        // they are one hit: the louder.
        std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b)
        {
            if (a.startBeats < b.startBeats || b.startBeats < a.startBeats)
                return a.startBeats < b.startBeats;
            if (a.noteNumber != b.noteNumber)
                return a.noteNumber < b.noteNumber;
            return a.velocity > b.velocity;
        });
        notes.erase(std::unique(notes.begin(), notes.end(), [](const Note& a, const Note& b)
                    { return a.noteNumber == b.noteNumber && b.startBeats - a.startBeats < 1.0e-6; }),
                    notes.end());
        return added;
    }

    /** The Studio kit. All its sounds are modelled, so it needs no files. */
    static model::DrumKit studioKit()
    {
        model::DrumKit kit;
        for (const auto& spec : padsForDrumKitStyle(DrumKitStyle::Studio))
        {
            model::DrumPad pad;
            pad.noteNumber = spec.noteNumber;
            pad.label      = spec.label;
            pad.sound      = spec.sound;
            pad.gainDb     = spec.gainDb;
            pad.pan        = spec.pan;
            kit.pads.push_back(std::move(pad));
        }
        return kit;
    }
};

} // namespace looper::engine
