#pragma once

namespace looper::engine
{
/** A small, fixed set of one-click starting tones for a Piano track — the
    piano counterpart to GuitarTone and SynthTone. */
enum class PianoTone
{
    ConcertGrand,
    BrightPop,
    SoftFelt,
    HonkyTonk
};

constexpr int kNumPianoTones = 4;

/** Display name for @p tone, as shown on the piano pane's tone buttons. */
inline const char* pianoToneName(PianoTone tone)
{
    switch (tone)
    {
        case PianoTone::ConcertGrand: return "Concert Grand";
        case PianoTone::BrightPop:    return "Bright Pop";
        case PianoTone::SoftFelt:     return "Soft Felt";
        case PianoTone::HonkyTonk:    return "Honky-Tonk";
    }
    return "Concert Grand";
}

} // namespace looper::engine
