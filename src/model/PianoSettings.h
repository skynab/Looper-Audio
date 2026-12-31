#pragma once

namespace looper::model
{
/**
    Per-track piano settings (model::Track::pianoSettings) — the model-side
    counterpart to engine::PianoNode, the same way GuitarSettings pairs with
    GuitarNode.

    The defaults are the node's own, so a freshly added piano track sounds like
    a piano without touching anything.
*/
struct PianoSettings
{
    float decaySeconds   = 20.0f;  // how long the lowest strings ring; shorter up the keyboard
    float brightness     = 0.72f;  // 0 = dull, 1 = bright
    float hammerHardness = 0.45f;  // 0 = soft felt, 1 = hard
    float strikePosition = 0.125f; // where the hammer lands: a seventh to a ninth along
    float detuneCents    = 1.2f;   // spread within each note's two or three strings
    float coupling       = 0.7f;   // the bridge's load on them: the fast-then-slow decay
    float stiffness      = 0.8f;   // how far the partials stretch sharp
    float soundboard     = 0.6f;   // see engine::Soundboard
    float stereoWidth    = 0.35f;  // low notes left, high notes right
    float damperStrength = 0.85f;  // how firmly a released key stops its strings
    float resonance      = 0.4f;   // the other strings, with the pedal down: see engine::SympatheticStrings

    bool operator==(const PianoSettings&) const = default;
};

} // namespace looper::model
