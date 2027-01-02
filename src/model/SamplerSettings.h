#pragma once

#include <string>

namespace looper::model
{
/** Per-track sampler settings (model::Track::samplerSettings): which recorded
    instrument a Sampler track plays, and how. See engine::SamplerNode. */
struct SamplerSettings
{
    /** An .sfz or .sf2 instrument, or one recording to spread over the keyboard. Empty
        is no instrument, which is silence. */
    std::string file;

    /** Which of the instruments in an .sf2: bank * 128 + program, or -1 for the
        first. */
    int preset = -1;

    float gainDb    = -6.0f; // recordings run close to full level, and chords add up
    float transpose = 0.0f;  // semitones
    float attackMs  = 0.0f;  // on top of the instrument's own, as is the next
    float releaseMs = 0.0f;
    float dynamics  = 1.0f;  // how much velocity changes loudness, 1 = as the instrument says

    bool operator==(const SamplerSettings&) const = default;
};

} // namespace looper::model
