#pragma once

namespace looper::model
{
/**
    Per-track theremin settings (model::Track::thereminSettings) — the
    model-side counterpart to engine::ThereminNode.

    The defaults are the NatNet-Theremin project's, which is where this voice
    comes from: they are the sound, not a starting point to be tuned later.
*/
struct ThereminSettings
{
    float glideMs       = 40.0f; // how slowly it slides to a new note; 0 = instantly
    float brightness    = 0.5f;  // 0 = pure sine, 1 = the most voice- or violin-like
    float vibratoHz     = 5.5f;  // wobble rate
    float vibratoCents  = 15.0f; // wobble depth either way; 0 = off
    float reverbMix     = 0.25f; // 0 = dry, 1 = all room
    float reverbSeconds = 1.8f;  // time for the tail to fall by 60 dB

    bool operator==(const ThereminSettings&) const = default;
};

} // namespace looper::model
