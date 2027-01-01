#pragma once

namespace looper::model
{
/**
    Per-track synth timbre for an Instrument track (model::Track::synthSettings)
    — the model-side counterpart to engine::SynthInstrumentNode's per-voice
    oscillator/filter/envelope, the same way FilterSettings/DelaySettings are
    the model-side counterpart to the master FilterEffect/DelayEffect.

    waveform: 0 = sine, 1 = saw, 2 = square, 3 = triangle (a plain int, not a
    shared enum with the engine, matching how FilterSettings::mode already
    documents its meaning by comment rather than a shared type).

    The filter here shapes this track's own voices before they're mixed in —
    distinct from FilterSettings, which shapes the whole master bus.
*/
struct SynthSettings
{
    int   waveform = 0;

    float attackMs  = 5.0f;
    float decayMs   = 120.0f;
    float sustain   = 0.7f;  // 0..1
    float releaseMs = 250.0f;

    bool  filterEnabled = false;
    int   filterMode    = 0; // 0 = low-pass, 1 = high-pass, 2 = band-pass
    float filterCutoff    = 1000.0f; // Hz
    float filterResonance = 0.707f;

    float gainDb = 0.0f; // additional per-track output trim, on top of the track fader

    // Filter envelope: sweeps filterCutoff over the note by filterEnvAmount
    // (Hz, bipolar) under its own ADSR, independent of the amp envelope
    // above — see engine::SynthVoice. Amount 0 (the default) is a no-op.
    float filterEnvAmount     = 0.0f;
    float filterEnvAttackMs   = 0.0f;
    float filterEnvDecayMs    = 0.0f;
    float filterEnvSustain    = 1.0f;
    float filterEnvReleaseMs  = 0.0f;

    // A sub-oscillator: a fixed sine one octave down, mixed in for low-end
    // weight (see engine::SynthVoice).
    bool  subOscEnabled = false;
    float subOscLevel   = 0.3f; // 0..1

    // unisonVoices copies of the main oscillator, detuned symmetrically
    // across unisonDetuneCents and summed (see engine::SynthVoice). 1 = off.
    int   unisonVoices      = 1;
    float unisonDetuneCents = 12.0f;

    // Four things that make a synth sound less like a calculation. All off by
    // default, which is exactly how every synth sounded before they existed.
    float unisonWidth    = 0.0f;  // 0..1: spreads the unison copies left to right
    float analog         = 0.0f;  // 0..1: oscillators that don't restart with each note, and wander in pitch
    float filterKeyTrack = 0.0f;  // 0..1: how far the cutoff follows the note; 1 = octave for octave
    bool  filterSteep    = false; // 24dB an octave rather than 12

    // How it responds to playing, and moves while a note is held. Off by default
    // for the same reason. The rates do nothing until their depth is turned up.
    float filterVelocity = 0.0f; // 0..1: how far playing harder opens the filter; a drawn note (0.8) leaves it be
    float vibratoCents   = 0.0f; // pitch wobble either way, eased in over each note
    float vibratoHz      = 5.5f;
    float wobble         = 0.0f; // 0..1: how far the cutoff swings, up to 2.5 octaves either way
    float wobbleHz       = 2.0f;
    float slideMs        = 0.0f; // how long a note takes to slide from the last one; 0 = it doesn't

    // More to make a note from than one oscillator. All silent by default.
    float pulseWidth    = 0.5f; // 0.05..0.5: how much of a square's cycle is high; 0.5 is a true square
    float noise         = 0.0f; // 0..1: hiss under the note, for breath and bow
    int   osc2Waveform  = 0;    // as waveform
    float osc2Level     = 0.0f; // 0..1
    float osc2Semitones = 0.0f; // above or below the note
    float osc2Cents     = 0.0f; // and a little more, to beat against the first
    // FM: an unheard sine, fmRatio times the note's pitch, bends the main
    // oscillator. Whole ratios ring true; others clang, like a bell.
    float fmAmount      = 0.0f; // 0..1, and more the harder the note is played
    float fmRatio       = 1.0f;
    float fmDecayMs     = 0.0f; // how long it takes to fade after the strike; 0 = it doesn't

    bool operator==(const SynthSettings&) const = default;
};

} // namespace looper::model
