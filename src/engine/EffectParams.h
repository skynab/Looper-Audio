#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

#include "engine/EffectChain.h"

namespace looper::engine
{
/**
    The settings of the built-in effects that can be automated.

    Continuous ones only: a switch or a choice, such as which reverb, can mean
    building something, which the audio thread must not do. Every setter here
    is a single atomic store.

    An automation lane holds 0..1 of a parameter's range rather than its value,
    which is what makes a sweep of a frequency sound even from end to end, and
    is all a hosted plugin offers for its own parameters anyway.
*/
struct EffectParam
{
    EffectNodeKind kind;
    const char*    key;  // written to the project file: never change one
    const char*    name;
    float          low, high;
    bool           logarithmic;
    const char*    unit;
    float          shownAs; // what to multiply by for display
    float EffectSlotParams::* field;
    void (*apply)(EffectProcessor&, float);

    float toValue(float position) const noexcept
    {
        const float p = std::clamp(position, 0.0f, 1.0f);
        return logarithmic ? low * std::pow(high / low, p) : low + (high - low) * p;
    }

    float toPosition(float value) const noexcept
    {
        const float v = std::clamp(value, low, high);
        return logarithmic ? std::log(v / low) / std::log(high / low) : (v - low) / (high - low);
    }
};

#define LOOPER_EFFECT_PARAM(Kind, key, name, low, high, log, unit, shownAs, field, setter) \
    { EffectNodeKind::Kind, key, name, low, high, log, unit, shownAs, &EffectSlotParams::field, \
      [](EffectProcessor& node, float v) { static_cast<Kind##Node&>(node).effect.setter(v); } }

inline constexpr EffectParam kEffectParams[] = {
    LOOPER_EFFECT_PARAM(Filter, "cutoff",    "Cutoff",    20.0f, 18000.0f, true,  " Hz", 1.0f, filterCutoff,    setCutoff),
    LOOPER_EFFECT_PARAM(Filter, "resonance", "Resonance", 0.1f,  5.0f,     false, " Q",  1.0f, filterResonance, setResonance),

    LOOPER_EFFECT_PARAM(Delay, "time",     "Time",     20.0f, 1000.0f, false, " ms", 1.0f,   delayTimeMs,   setTimeMs),
    LOOPER_EFFECT_PARAM(Delay, "feedback", "Feedback", 0.0f,  0.95f,   false, " %",  100.0f, delayFeedback, setFeedback),
    LOOPER_EFFECT_PARAM(Delay, "mix",      "Mix",      0.0f,  1.0f,    false, " %",  100.0f, delayMix,      setMix),
    LOOPER_EFFECT_PARAM(Delay, "tone",     "Tone",     0.0f,  1.0f,    false, " %",  100.0f, delayTone,     setTone),

    LOOPER_EFFECT_PARAM(Reverb, "size",    "Size",    0.0f, 1.0f, false, " %", 100.0f, reverbRoomSize, setRoomSize),
    LOOPER_EFFECT_PARAM(Reverb, "damping", "Damping", 0.0f, 1.0f, false, " %", 100.0f, reverbDamping,  setDamping),
    LOOPER_EFFECT_PARAM(Reverb, "mix",     "Mix",     0.0f, 1.0f, false, " %", 100.0f, reverbMix,      setMix),

    LOOPER_EFFECT_PARAM(Drive, "drive", "Drive", 1.0f,  40.0f, false, " x", 1.0f,   driveAmount,    setDrive),
    LOOPER_EFFECT_PARAM(Drive, "tone",  "Tone",  0.0f,  1.0f,  false, " %", 100.0f, driveTone,      setTone),
    LOOPER_EFFECT_PARAM(Drive, "level", "Level", 0.0f,  1.5f,  false, " %", 100.0f, driveLevel,     setLevel),
    LOOPER_EFFECT_PARAM(Drive, "bias",  "Bias",  -1.0f, 1.0f,  false, " %", 100.0f, driveAsymmetry, setAsymmetry),

    LOOPER_EFFECT_PARAM(Compressor, "threshold", "Threshold", -60.0f, 0.0f,    false, " dB", 1.0f, compThresholdDb, setThresholdDb),
    LOOPER_EFFECT_PARAM(Compressor, "ratio",     "Ratio",     1.0f,   20.0f,   false, " :1", 1.0f, compRatio,       setRatio),
    LOOPER_EFFECT_PARAM(Compressor, "attack",    "Attack",    0.5f,   200.0f,  true,  " ms", 1.0f, compAttackMs,    setAttackMs),
    LOOPER_EFFECT_PARAM(Compressor, "release",   "Release",   10.0f,  1000.0f, true,  " ms", 1.0f, compReleaseMs,   setReleaseMs),
    LOOPER_EFFECT_PARAM(Compressor, "makeup",    "Make-up",   -12.0f, 24.0f,   false, " dB", 1.0f, compMakeUpDb,    setMakeUpDb),

    LOOPER_EFFECT_PARAM(Tremolo, "rate",  "Rate",  0.1f, 20.0f, true,  " Hz", 1.0f,   tremoloRateHz, setRateHz),
    LOOPER_EFFECT_PARAM(Tremolo, "depth", "Depth", 0.0f, 1.0f,  false, " %",  100.0f, tremoloDepth,  setDepth),

    LOOPER_EFFECT_PARAM(Chorus, "rate",  "Rate",  0.05f, 8.0f, true,  " Hz", 1.0f,   chorusRateHz, setRateHz),
    LOOPER_EFFECT_PARAM(Chorus, "depth", "Depth", 0.0f,  1.0f, false, " %",  100.0f, chorusDepth,  setDepth),
    LOOPER_EFFECT_PARAM(Chorus, "mix",   "Mix",   0.0f,  1.0f, false, " %",  100.0f, chorusMix,    setMix),

    LOOPER_EFFECT_PARAM(Wobble, "rate",      "Rate",      0.0625f, 4.0f,    true,  " beats", 1.0f,   wobbleRateBeats,    setRateInBeats),
    LOOPER_EFFECT_PARAM(Wobble, "depth",     "Depth",     0.0f,    1.0f,    false, " %",     100.0f, wobbleDepth,        setDepth),
    LOOPER_EFFECT_PARAM(Wobble, "cutoff",    "Cutoff",    40.0f,   4000.0f, true,  " Hz",    1.0f,   wobbleBaseCutoffHz, setBaseCutoffHz),
    LOOPER_EFFECT_PARAM(Wobble, "resonance", "Resonance", 0.1f,    5.0f,    false, " Q",     1.0f,   wobbleResonance,    setResonance),
    LOOPER_EFFECT_PARAM(Wobble, "mix",       "Mix",       0.0f,    1.0f,    false, " %",     100.0f, wobbleMix,          setMix),

    LOOPER_EFFECT_PARAM(Gate, "threshold", "Threshold", -80.0f, 0.0f,    false, " dB", 1.0f, gateThresholdDb, setThresholdDb),
    LOOPER_EFFECT_PARAM(Gate, "range",     "Range",     0.0f,   90.0f,   false, " dB", 1.0f, gateRangeDb,     setRangeDb),
    LOOPER_EFFECT_PARAM(Gate, "attack",    "Attack",    0.1f,   50.0f,   true,  " ms", 1.0f, gateAttackMs,    setAttackMs),
    LOOPER_EFFECT_PARAM(Gate, "hold",      "Hold",      0.0f,   500.0f,  false, " ms", 1.0f, gateHoldMs,      setHoldMs),
    LOOPER_EFFECT_PARAM(Gate, "release",   "Release",   1.0f,   2000.0f, true,  " ms", 1.0f, gateReleaseMs,   setReleaseMs),

    LOOPER_EFFECT_PARAM(Eq, "lowfreq",  "Low freq",  20.0f,   1000.0f,  true,  " Hz", 1.0f, eqLowShelfHz,  setLowShelfHz),
    LOOPER_EFFECT_PARAM(Eq, "low",      "Low",       -24.0f,  24.0f,    false, " dB", 1.0f, eqLowShelfDb,  setLowShelfDb),
    LOOPER_EFFECT_PARAM(Eq, "midfreq",  "Mid freq",  100.0f,  8000.0f,  true,  " Hz", 1.0f, eqMidHz,       setMidHz),
    LOOPER_EFFECT_PARAM(Eq, "mid",      "Mid",       -24.0f,  24.0f,    false, " dB", 1.0f, eqMidDb,       setMidDb),
    LOOPER_EFFECT_PARAM(Eq, "midwidth", "Mid width", 0.2f,    8.0f,     true,  "",    1.0f, eqMidQ,        setMidQ),
    LOOPER_EFFECT_PARAM(Eq, "highfreq", "High freq", 1000.0f, 16000.0f, true,  " Hz", 1.0f, eqHighShelfHz, setHighShelfHz),
    LOOPER_EFFECT_PARAM(Eq, "high",     "High",      -24.0f,  24.0f,    false, " dB", 1.0f, eqHighShelfDb, setHighShelfDb),
};

#undef LOOPER_EFFECT_PARAM

inline const EffectParam* findEffectParam(EffectNodeKind kind, const char* key) noexcept
{
    for (const auto& param : kEffectParams)
        if (param.kind == kind && std::strcmp(param.key, key) == 0)
            return &param;
    return nullptr;
}

} // namespace looper::engine
