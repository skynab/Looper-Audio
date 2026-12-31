#pragma once

#include <vector>

#include "engine/PianoTone.h"
#include "model/Effects.h"
#include "model/PianoSettings.h"

namespace looper::model
{
/** A PianoSettings/effect-chain bundle for one engine::PianoTone. */
struct PianoTonePreset
{
    PianoSettings            piano;
    std::vector<EffectSlot>  effectChain;
};

/**
    A piano sound for @p tone, for PianoPane's one-click tone buttons — built
    the same in-memory way presetForGuitarTone() is.

    Every one ends in a little reverb: a piano is recorded in a room, and the
    soundboard here models the instrument, not the space around it.
*/
inline PianoTonePreset presetForPianoTone(engine::PianoTone tone)
{
    PianoTonePreset p;

    const auto addReverb = [&p](float roomSize, float damping, float mix)
    {
        EffectSlot slot;
        slot.kind            = EffectKind::Reverb;
        slot.enabled         = true;
        slot.reverb.enabled  = true;
        slot.reverb.roomSize = roomSize;
        slot.reverb.damping  = damping;
        slot.reverb.mix      = mix;
        p.effectChain.push_back(slot);
    };

    switch (tone)
    {
        case engine::PianoTone::ConcertGrand:
        {
            // The defaults *are* the grand; what it gains here is a hall.
            addReverb(0.65f, 0.45f, 0.16f);
            break;
        }

        case engine::PianoTone::BrightPop:
        {
            // Hard, compact hammers and less wood: made to be heard through a
            // full mix rather than on its own.
            p.piano.brightness     = 0.88f;
            p.piano.hammerHardness = 0.75f;
            p.piano.decaySeconds   = 14.0f;
            p.piano.soundboard     = 0.45f;
            p.piano.resonance      = 0.25f;
            p.piano.stereoWidth    = 0.5f;
            addReverb(0.35f, 0.5f, 0.1f);
            break;
        }

        case engine::PianoTone::SoftFelt:
        {
            // A strip of felt between hammer and string: almost no attack, and
            // mostly board. Close and quiet, so it stays narrow.
            p.piano.brightness     = 0.45f;
            p.piano.hammerHardness = 0.08f;
            p.piano.decaySeconds   = 12.0f;
            p.piano.soundboard     = 0.85f;
            p.piano.resonance      = 0.55f;
            p.piano.stereoWidth    = 0.25f;
            p.piano.damperStrength = 0.7f;
            addReverb(0.45f, 0.65f, 0.18f);
            break;
        }

        case engine::PianoTone::HonkyTonk:
        {
            // An upright nobody has tuned in years: each note's strings have
            // drifted far enough apart to beat audibly.
            p.piano.detuneCents    = 14.0f;
            p.piano.brightness     = 0.8f;
            p.piano.hammerHardness = 0.8f;
            p.piano.decaySeconds   = 9.0f;
            p.piano.stiffness      = 1.0f;
            p.piano.soundboard     = 0.7f;
            addReverb(0.2f, 0.6f, 0.08f);
            break;
        }
    }

    return p;
}

} // namespace looper::model
