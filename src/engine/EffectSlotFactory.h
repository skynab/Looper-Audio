#pragma once

#include <memory>
#include <utility>

#include "engine/EffectChain.h"
#include "engine/EffectParams.h"
#include "model/Effects.h"

namespace looper::engine
{
/**
    Turns a document effect slot into the engine node and parameter set that
    realise it.

    Shared rather than duplicated because it had already been duplicated three
    times - MainComponent, AudioEngine's rebuild switch, and the bounce tool -
    and the bounce tool's copy drifted. A verification tool that builds the
    chain differently from the app verifies the wrong thing, and it does so
    silently: everything still runs, the numbers just describe a signal path
    nobody hears.

    The two functions stay free rather than becoming members of EffectChain
    because they map *model* types, and EffectChain is deliberately reachable
    from code that has no model at all.
*/
/** One engine node for a built-in effect kind, or nullptr for a kind that
    can't be built here (Plugin, which needs the plugin host). Mirrors
    AudioEngine::rebuildTrackEffectChain's switch. */
inline std::unique_ptr<EffectProcessor> makeEffectNode(model::EffectKind kind)
{
    switch (kind)
    {
        case model::EffectKind::Filter:     return std::make_unique<FilterNode>();
        case model::EffectKind::Delay:      return std::make_unique<DelayNode>();
        case model::EffectKind::Reverb:     return std::make_unique<ReverbNode>();
        case model::EffectKind::Drive:      return std::make_unique<DriveNode>();
        case model::EffectKind::Compressor: return std::make_unique<CompressorNode>();
        case model::EffectKind::Tremolo:    return std::make_unique<TremoloNode>();
        case model::EffectKind::Chorus:     return std::make_unique<ChorusNode>();
        case model::EffectKind::Wobble:     return std::make_unique<WobbleNode>();
        case model::EffectKind::Gate:       return std::make_unique<GateNode>();
        case model::EffectKind::Eq:         return std::make_unique<EqNode>();
        case model::EffectKind::Plugin:     return nullptr;
    }
    return nullptr;
}

inline EffectSlotParams toSlotParams(const model::EffectSlot& slot)
{
    EffectSlotParams params;
    params.enabled         = slot.enabled;
    params.filterMode      = slot.filter.mode;
    params.filterCutoff    = slot.filter.cutoff;
    params.filterResonance = slot.filter.resonance;
    params.delayTimeMs     = slot.delay.timeMs;
    params.delayFeedback   = slot.delay.feedback;
    params.delayMix        = slot.delay.mix;
    params.delayTone       = slot.delay.tone;
    params.delayPingPong   = slot.delay.pingPong;
    params.delayTimeBeats  = slot.delay.timeBeats;
    params.reverbRoomSize  = slot.reverb.roomSize;
    params.reverbDamping   = slot.reverb.damping;
    params.reverbMix       = slot.reverb.mix;
    params.reverbStyle     = (int) slot.reverb.style;
    params.driveAmount     = slot.drive.drive;
    params.driveTone       = slot.drive.tone;
    params.driveLevel      = slot.drive.level;
    params.driveHardClip   = slot.drive.hardClip;
    params.driveCabinet    = slot.drive.cabinet;
    params.driveAsymmetry  = slot.drive.asymmetry;
    params.driveOversample = slot.drive.oversample;
    params.driveStages     = slot.drive.stages;
    params.driveCabinetIr  = slot.drive.cabinetIr;
    params.eqLowShelfHz    = slot.eqPedal.lowShelfHz;
    params.eqLowShelfDb    = slot.eqPedal.lowShelfDb;
    params.eqMidHz         = slot.eqPedal.midHz;
    params.eqMidDb         = slot.eqPedal.midDb;
    params.eqMidQ          = slot.eqPedal.midQ;
    params.eqHighShelfHz   = slot.eqPedal.highShelfHz;
    params.eqHighShelfDb   = slot.eqPedal.highShelfDb;
    params.compThresholdDb = slot.compressor.thresholdDb;
    params.compRatio       = slot.compressor.ratio;
    params.compAttackMs    = slot.compressor.attackMs;
    params.compReleaseMs   = slot.compressor.releaseMs;
    params.compMakeUpDb    = slot.compressor.makeUpDb;
    params.tremoloRateHz   = slot.tremolo.rateHz;
    params.tremoloDepth    = slot.tremolo.depth;
    params.chorusRateHz    = slot.chorus.rateHz;
    params.chorusDepth     = slot.chorus.depth;
    params.chorusMix       = slot.chorus.mix;
    params.wobbleRateBeats    = slot.wobble.rateBeats;
    params.wobbleDepth        = slot.wobble.depth;
    params.wobbleBaseCutoffHz = slot.wobble.baseCutoffHz;
    params.wobbleResonance    = slot.wobble.resonance;
    params.wobbleMix          = slot.wobble.mix;
    params.gateThresholdDb = slot.gate.thresholdDb;
    params.gateRangeDb     = slot.gate.rangeDb;
    params.gateAttackMs    = slot.gate.attackMs;
    params.gateHoldMs      = slot.gate.holdMs;
    params.gateReleaseMs   = slot.gate.releaseMs;
    return params;
}

/** The document's copy of what @p param sets, or nullptr if this isn't an effect
    that has it. The other direction from toSlotParams, one setting at a time. */
inline float* slotValue(model::EffectSlot& slot, const EffectParam& param)
{
    const std::pair<float EffectSlotParams::*, float*> places[] = {
        { &EffectSlotParams::filterCutoff, &slot.filter.cutoff },
        { &EffectSlotParams::filterResonance, &slot.filter.resonance },
        { &EffectSlotParams::delayTimeMs, &slot.delay.timeMs },
        { &EffectSlotParams::delayFeedback, &slot.delay.feedback },
        { &EffectSlotParams::delayMix, &slot.delay.mix },
        { &EffectSlotParams::delayTone, &slot.delay.tone },
        { &EffectSlotParams::reverbRoomSize, &slot.reverb.roomSize },
        { &EffectSlotParams::reverbDamping, &slot.reverb.damping },
        { &EffectSlotParams::reverbMix, &slot.reverb.mix },
        { &EffectSlotParams::driveAmount, &slot.drive.drive },
        { &EffectSlotParams::driveTone, &slot.drive.tone },
        { &EffectSlotParams::driveLevel, &slot.drive.level },
        { &EffectSlotParams::driveAsymmetry, &slot.drive.asymmetry },
        { &EffectSlotParams::compThresholdDb, &slot.compressor.thresholdDb },
        { &EffectSlotParams::compRatio, &slot.compressor.ratio },
        { &EffectSlotParams::compAttackMs, &slot.compressor.attackMs },
        { &EffectSlotParams::compReleaseMs, &slot.compressor.releaseMs },
        { &EffectSlotParams::compMakeUpDb, &slot.compressor.makeUpDb },
        { &EffectSlotParams::tremoloRateHz, &slot.tremolo.rateHz },
        { &EffectSlotParams::tremoloDepth, &slot.tremolo.depth },
        { &EffectSlotParams::chorusRateHz, &slot.chorus.rateHz },
        { &EffectSlotParams::chorusDepth, &slot.chorus.depth },
        { &EffectSlotParams::chorusMix, &slot.chorus.mix },
        { &EffectSlotParams::wobbleRateBeats, &slot.wobble.rateBeats },
        { &EffectSlotParams::wobbleDepth, &slot.wobble.depth },
        { &EffectSlotParams::wobbleBaseCutoffHz, &slot.wobble.baseCutoffHz },
        { &EffectSlotParams::wobbleResonance, &slot.wobble.resonance },
        { &EffectSlotParams::wobbleMix, &slot.wobble.mix },
        { &EffectSlotParams::gateThresholdDb, &slot.gate.thresholdDb },
        { &EffectSlotParams::gateRangeDb, &slot.gate.rangeDb },
        { &EffectSlotParams::gateAttackMs, &slot.gate.attackMs },
        { &EffectSlotParams::gateHoldMs, &slot.gate.holdMs },
        { &EffectSlotParams::gateReleaseMs, &slot.gate.releaseMs },
        { &EffectSlotParams::eqLowShelfHz, &slot.eqPedal.lowShelfHz },
        { &EffectSlotParams::eqLowShelfDb, &slot.eqPedal.lowShelfDb },
        { &EffectSlotParams::eqMidHz, &slot.eqPedal.midHz },
        { &EffectSlotParams::eqMidDb, &slot.eqPedal.midDb },
        { &EffectSlotParams::eqMidQ, &slot.eqPedal.midQ },
        { &EffectSlotParams::eqHighShelfHz, &slot.eqPedal.highShelfHz },
        { &EffectSlotParams::eqHighShelfDb, &slot.eqPedal.highShelfDb },
    };
    if ((int) slot.kind == (int) param.kind)
        for (const auto& [field, value] : places)
            if (field == param.field)
                return value;
    return nullptr;
}

inline void setSlotValue(model::EffectSlot& slot, const EffectParam& param, float value)
{
    if (auto* place = slotValue(slot, param))
        *place = value;
}

/** The node for @p slot, already configured - which is what every caller
    actually wants. Returns null for a Plugin slot, which needs a host. */
inline std::unique_ptr<EffectProcessor> makeConfiguredNode(const model::EffectSlot& slot)
{
    auto node = makeEffectNode(slot.kind);
    if (node != nullptr)
        applyParams(*node, toSlotParams(slot));
    return node;
}

} // namespace looper::engine
