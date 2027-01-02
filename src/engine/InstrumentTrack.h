#pragma once

#include <atomic>
#include <cmath>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/AudioFilePlayerNode.h"
#include "engine/AutomationCurve.h"
#include "engine/DrumKitNode.h"
#include "engine/EffectChain.h"
#include "engine/EffectParams.h"
#include "engine/GuitarNode.h"
#include "engine/LatencyDelay.h"
#include "engine/LatencyPlan.h"
#include "engine/PerformanceControls.h"
#include "engine/PianoNode.h"
#include "engine/SamplerNode.h"
#include "engine/ProcessContext.h"
#include "engine/Sequencer.h"
#include "engine/SessionPlayer.h"
#include "engine/SynthInstrumentNode.h"
#include "engine/ThereminNode.h"
#include "rt/LatestHandoff.h"

namespace looper::engine
{
/**
    One mixer channel: a synth, drum kit, guitar, piano, theremin or sampler (see `instrument`) driven by its
    own sequencer, *and* an audio-clip player, both summed into the same
    per-track gain, mute, solo, pre-fader send, and post-gain peak metering.
    A track only uses whichever of these it's been given content for — an
    Instrument-type track gets a pattern for the synth, an Audio-type track
    gets a decoded clip via audioPlayer, a Drum-type track gets a pattern for
    the drum kit instead of the synth — but every node always exists on every
    pool slot, so there's no track-type branching in most of the engine.

    `instrument` is the one exception: unlike audioPlayer (which naturally
    stays silent with no clip submitted), every note-driven instrument produces
    *some* sound for any note it receives, so which one gets the track's notes
    has to be stated rather than left for content-gating to sort out.

    Tracks live in a fixed, pre-allocated pool inside the engine, so
    activating/deactivating a track is just an atomic flag — there is no real-time
    graph surgery. To apply per-track gain the synth renders into a scratch buffer
    which is then summed into the mix. The same render() is used by the live
    engine and the offline renderer, so the offline bounce genuinely exercises
    this path (gain included).

    Solo is resolved by the caller: it passes in whether *any* track in the pool
    is currently soloed (a single scan of atomics, done once per block), and this
    track goes silent if it's muted, or if some other track is soloed and this one
    isn't — the standard "solo overrides, mute always wins" behaviour.

    sendLevel sends a copy of the raw (pre-fader) synth output into the caller's
    shared send bus, independent of the track's own gainDb — so a track can be
    faded down in the main mix while still reaching the send bus at a fixed level
    (the usual "aux send" behaviour), or vice versa.
*/
struct InstrumentTrack
{
    SynthInstrumentNode      synth;
    DrumKitNode              drumKit;
    GuitarNode               guitar;
    PianoNode                piano;
    ThereminNode             theremin;
    SamplerNode              sampler;
    Sequencer                sequencer;
    SessionPlayer            session;
    AudioFilePlayerNode      audioPlayer;

    // This track's insert chain, applied to its own output before the fader
    // (and therefore before the send too, so a send carries the processed
    // sound — the usual behaviour). Owned by the audio thread and replaced
    // whole; see setEffectChain.
    EffectChain*                     effectChain_ = nullptr;
    rt::LatestHandoff<EffectChain>   effectChainInbox_;
    std::unique_ptr<EffectChain>     unheardChain_; // message thread; see setEffectChain
    rt::SpscRingBuffer<EffectChain*> effectChainReclaim_ { 16 };
    std::atomic<bool>        active      { false };
    std::atomic<bool>        muted       { false };
    std::atomic<bool>        solo        { false };

    /** A group bus: its scratch is filled by other tracks before it renders,
        so it generates nothing of its own and must not clear what it was
        given. See AudioEngine::processBlock, which does the clearing at the
        top of the block instead. */
    std::atomic<bool>        isBus       { false };
    std::atomic<TrackInstrument> instrument { TrackInstrument::Synth }; // which node gets the notes
    std::atomic<float>       gainDb      { 0.0f };
    std::atomic<float>       pan         { 0.0f }; // -1 = hard left, 0 = centre, +1 = hard right
    std::atomic<float>       sendLevel   { 0.0f }; // 0..1, pre-fader
    juce::MidiBuffer         trackMidi;
    juce::AudioBuffer<float> scratch;

    // The last wheel and volume messages a muted track let go by, so it can
    // catch up when it is heard again. Audio thread.
    bool  heardLiveMidi_ = false, missedBend_ = false, missedVolume_ = false;
    float missedBendValue_ = 0.0f, missedVolumeValue_ = 1.0f;

    /** Whether `scratch` holds this block's audio. Audio thread only. */
    bool hasBlockOutput_ = false;
    std::atomic<float>       channelPeak_[2] {};

    TrackAutomation*                     automation_ = nullptr; // audio-thread owned
    rt::SpscRingBuffer<TrackAutomation*> automationInbox_   { 8 };  // message -> audio
    rt::SpscRingBuffer<TrackAutomation*> automationReclaim_ { 16 }; // audio -> message

    ~InstrumentTrack()
    {
        collectRetiredAutomation();
        delete automation_;

        TrackAutomation* straggler = nullptr;
        while (automationInbox_.pop(straggler))
            delete straggler;

        collectRetiredEffectChain();
        delete effectChain_;
    }

    /** Hands ownership of a rebuilt chain to the audio thread. Structural
        changes only — parameters are set on the live nodes' atomics.

        It always arrives, which the engine relies on: it goes on setting the
        newest chain's parameters. This was a queue of eight, and a track that
        isn't heard takes nothing from it, so four stems were enough to fill it.
        The ninth chain was then deleted while the engine still had hold of it.

        One that is replaced before it was heard is kept until the next
        collection, as one that was heard would be, because a plugin's window
        may still be open on it. */
    void setEffectChain(EffectChain* chain)
    {
        unheardChain_ = effectChainInbox_.submit(std::unique_ptr<EffectChain>(chain));
    }

    void collectRetiredEffectChain()
    {
        EffectChain* retired = nullptr;
        while (effectChainReclaim_.pop(retired))
            delete retired;
        unheardChain_.reset();
    }

    // ---- message thread ----
    /** Hands ownership of @p curves (this track's whole automation set) to the
        audio thread. nullptr clears automation. */
    void setAutomation(TrackAutomation* curves)
    {
        if (! automationInbox_.push(curves))
            delete curves;
    }

    /** Frees automation the audio thread has retired. Call periodically from
        the message thread (see AudioEngine::pump). */
    void collectRetiredAutomation()
    {
        TrackAutomation* retired = nullptr;
        while (automationReclaim_.pop(retired))
            delete retired;
    }

    void prepare(double sampleRate, int blockSize)
    {
        synth.prepare(sampleRate, blockSize);
        drumKit.prepare(sampleRate, blockSize);
        guitar.prepare(sampleRate, blockSize);
        piano.prepare(sampleRate, blockSize);
        theremin.prepare(sampleRate, blockSize);
        sampler.prepare(sampleRate, blockSize);
        audioPlayer.prepare(sampleRate, blockSize);
        trackMidi.ensureSize(2048);
        wakingMidi_.ensureSize(4096);
        scratch.setSize(2, juce::jmax(1, blockSize));
        leavingScratch_.setSize(2, juce::jmax(1, blockSize));
        settled_ = false;
        wasHeard_ = false;
        prepared_ = true;

        // For the old rate. Whoever prepares the tracks plans their waiting anew.
        waitForOutput_.reset();
        waitForMaster_.reset();
        preparedRate_  = sampleRate;
        preparedBlock_ = blockSize;
    }

    /** How long to hold this track back for the others; see planLatency. Message
        thread. */
    void setLatency(const LatencyOutput& plan)
    {
        if (plan.toOutput > 0 && preparedRate_ > 0.0)
            waitForOutput_.ensure(preparedRate_, preparedBlock_);
        if (plan.toMaster > 0 && preparedRate_ > 0.0)
            waitForMaster_.ensure(preparedRate_, preparedBlock_);

        toOutput_.store(plan.toOutput, std::memory_order_relaxed);
        toMaster_.store(plan.toMaster, std::memory_order_relaxed);
        contentLate_.store(plan.content, std::memory_order_relaxed);
    }

    /** Whether prepare() has run since the last forgetPreparation(). Building
        five instruments takes long enough, and enough memory, that the pool
        does it only for slots a track is using. Message thread. */
    bool isPrepared() const noexcept { return prepared_; }

    /** Marks an idle slot as prepared for a rate the engine no longer runs at. */
    void forgetPreparation() noexcept { prepared_ = false; }

private:
    bool   prepared_      = false;
    double preparedRate_  = 0.0;
    int    preparedBlock_ = 512;

    // One for the way through the fader, one for the send, which can be in time
    // with different things when the track is in a group.
    OnDemand<>       waitForOutput_, waitForMaster_;
    std::atomic<int> toOutput_ { 0 }, toMaster_ { 0 }, contentLate_ { 0 };

    /** Lets out what is still being held, when the track has nothing to add. */
    void releaseHeld(juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& sendBus, int numSamples,
                     int toOutput, int toMaster) noexcept
    {
        constexpr float none[2] {};
        if (auto* wait = waitForOutput_.get(); wait != nullptr && wait->isNeeded(toOutput))
            wait->process(mix, nullptr, numSamples, toOutput, none, none);
        if (auto* wait = waitForMaster_.get(); wait != nullptr && wait->isNeeded(toMaster))
            wait->process(sendBus, nullptr, numSamples, toMaster, none, none);
    }

    // Automation lookups. Each returns nullptr when that parameter isn't
    // automated, which is what makes the track fall back to its static value.
    const AutomationCurve* automationGain() const noexcept
    {
        return (automation_ != nullptr && ! automation_->gain.empty()) ? &automation_->gain : nullptr;
    }
    const AutomationCurve* automationPan() const noexcept
    {
        return (automation_ != nullptr && ! automation_->pan.empty()) ? &automation_->pan : nullptr;
    }
    const AutomationCurve* automationSend() const noexcept
    {
        return (automation_ != nullptr && ! automation_->sendLevel.empty()) ? &automation_->sendLevel : nullptr;
    }

    static float decibelsAt(const AutomationCurve* curve, double beat, float staticDb)
    {
        return juce::Decibels::decibelsToGain(curve != nullptr ? curve->valueAt(beat, staticDb) : staticDb);
    }

    /** Unity-centre linear pan law — see the note in render(). */
    static float panGainFor(int channel, float panPosition) noexcept
    {
        const float p = juce::jlimit(-1.0f, 1.0f, panPosition);
        if (channel == 0) return p <= 0.0f ? 1.0f : 1.0f - p;
        if (channel == 1) return p >= 0.0f ? 1.0f : 1.0f + p;
        return 1.0f;
    }

    /** Puts the wheel and volume where they should be, ahead of everything else
        in the block. Two ways they can be left wrong: a muted track renders
        nothing, so it misses their last movement; and a track that stops
        receiving the keyboard stops hearing its fader. Either could leave it
        bent, or silent, with nothing on screen to say why. */
    void restoreControls(bool receivesLiveMidi)
    {
        if (heardLiveMidi_ && ! receivesLiveMidi)
        {
            trackMidi.addEvent(PerformanceControls::bendMessage(0.0f), 0);
            trackMidi.addEvent(PerformanceControls::volumeMessage(1.0f), 0);
        }
        heardLiveMidi_ = receivesLiveMidi;

        if (missedBend_)
            trackMidi.addEvent(PerformanceControls::bendMessage(missedBendValue_), 0);
        if (missedVolume_)
            trackMidi.addEvent(PerformanceControls::volumeMessage(missedVolumeValue_), 0);
        missedBend_ = missedVolume_ = false; // set again below if still muted
    }

    // Audio thread: where this track's level had got to at the end of the last
    // block, so that a fader, a mute or a solo moves from there.
    void rememberLevels() noexcept
    {
        lastGainDb_ = gainDb.load(std::memory_order_relaxed);
        lastPan_    = pan.load(std::memory_order_relaxed);
        lastSend_   = sendLevel.load(std::memory_order_relaxed);
    }
    float lastAudible_ = 0.0f, lastGainDb_ = 0.0f, lastPan_ = 0.0f, lastSend_ = 0.0f;
    bool  ownInstrumentRested_ = false; // while a plugin played the notes
    bool  settled_  = false; // a block has been rendered since prepare()
    bool  wasHeard_ = false; // and at least one of them was audible
    juce::AudioBuffer<float> leavingScratch_;
    juce::MidiBuffer         wakingMidi_;

    /** The effect has to be checked for: a chain and the automation for it are
        handed over separately, so for a block one can be ahead of the other. */
    void setEffectParameter(const EffectAutomation& effect, float value)
    {
        auto* node = effectChain_ != nullptr ? effectChain_->nodeAt((size_t) effect.slot) : nullptr;
        if (node == nullptr)
            return;
        if (effect.param != nullptr && node->kind() == effect.param->kind)
            effect.param->apply(*node, value);
        else if (effect.param == nullptr && node->kind() == EffectNodeKind::Plugin)
            node->setPluginParameter(effect.pluginParameter, value);
    }

    void playOwnInstrument(juce::MidiBuffer& midi, const ProcessContext& context)
    {
        switch (instrument.load(std::memory_order_relaxed))
        {
            case TrackInstrument::Drum:     drumKit.process(scratch, midi, context);  break;
            case TrackInstrument::Guitar:   guitar.process(scratch, midi, context);   break;
            case TrackInstrument::Piano:    piano.process(scratch, midi, context);    break;
            case TrackInstrument::Theremin: theremin.process(scratch, midi, context); break;
            case TrackInstrument::Sampler:  sampler.process(scratch, midi, context);  break;
            case TrackInstrument::Synth:    synth.process(scratch, midi, context);    break;
        }
    }

    void rememberMissedControls()
    {
        for (const auto metadata : trackMidi)
        {
            const auto message = metadata.getMessage();
            if (message.isPitchWheel())
            {
                missedBend_      = true;
                missedBendValue_ = PerformanceControls::bendFromWheel(message.getPitchWheelValue());
            }
            else if (PerformanceControls::isVolume(message))
            {
                missedVolume_      = true;
                missedVolumeValue_ = PerformanceControls::volumeFromCc(message.getControllerValue());
            }
        }
    }

    static double beatsPerBlock(const ProcessContext& context) noexcept
    {
        if (context.sampleRate <= 0.0 || context.transport.bpm <= 0.0)
            return 0.0;
        return (double) context.numSamples * context.transport.bpm / (60.0 * context.sampleRate);
    }

public:
    /** Read by the UI thread for the mixer strip's meter. */
    float peak(int channel) const noexcept
    {
        return (channel >= 0 && channel < 2)
            ? channelPeak_[channel].load(std::memory_order_relaxed)
            : 0.0f;
    }

    /** Audio thread: render this track (post-gain) additively into @p mix, and
        its pre-fader send additively into @p sendBus. */
    /** @p sidechainInput is the detector signal for any compressor in this
        track's chain, or nullptr for "each compressor listens to its own
        input". Borrowed for this block only. */
    /** Readies a bus to receive this block: sizes and clears the buffer its
        members will sum into. Called by the engine before any member renders,
        because the bus itself renders *after* them and so cannot do it. */
    void prepareBusInput(int numSamples)
    {
        scratch.setSize(2, juce::jmax(1, numSamples), false, false, true);
        scratch.clear();
        hasBlockOutput_ = false;
    }

    /** The buffer a bus's members sum into — its scratch, before it renders.
        Only meaningful on a bus track, and only between prepareBusInput() and
        this track's own render(). */
    juce::AudioBuffer<float>& busInput() noexcept { return scratch; }

    /** This block's rendered audio (post-inserts, pre-fader), or nullptr if
        the track produced none — inactive, muted, or soloed out. Valid only
        until the next render(). */
    const juce::AudioBuffer<float>* blockOutput() const noexcept
    {
        return hasBlockOutput_ ? &scratch : nullptr;
    }

    void render(juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& sendBus,
                const juce::MidiBuffer& liveMidi,
                const ProcessContext& context, bool receivesLiveMidi, bool anySoloActive,
                double launchQuantumSamples = 0.0,
                const juce::AudioBuffer<float>* sidechainInput = nullptr, bool asStem = false)
    {
        // A stem skips its bus, so there it is the rest of the song it waits for.
        const int toMaster = toMaster_.load(std::memory_order_relaxed);
        const int toOutput = asStem ? toMaster : toOutput_.load(std::memory_order_relaxed);
        if (! settled_)
        {
            if (auto* wait = waitForOutput_.get())
                wait->startAt(toOutput);
            if (auto* wait = waitForMaster_.get())
                wait->startAt(toMaster);
        }

        // Cleared up front so an early return below cannot leave last block's
        // audio readable as if it were this block's — a stale detector signal
        // would duck another track to a kick that isn't playing any more.
        const bool bus = isBus.load(std::memory_order_relaxed);
        if (! bus)
            hasBlockOutput_ = false;

        TrackAutomation* incoming = nullptr;
        while (automationInbox_.pop(incoming))
        {
            if (automation_ != nullptr)
                automationReclaim_.push(automation_); // rare drop-on-full leaks until dtor
            automation_ = incoming;

            // Each in turn, not only the last to arrive: what one lets go of,
            // the next no longer mentions.
            if (automation_ != nullptr)
                for (const auto& effect : automation_->effects)
                    if (effect.curve.empty())
                        setEffectParameter(effect, effect.restingValue);
        }

        trackMidi.clear();
        restoreControls(receivesLiveMidi);

        // A launched session clip takes the track over completely: the
        // arrangement's clips are ignored while one is engaged, and its
        // sequencer is reset so nothing it left sounding hangs behind the
        // session clip. Stopping the session hands the track back. Summing
        // both would have no musical meaning.
        //
        // Reset first: it lets go of the arrangement's notes, pedal, bend and
        // volume, and doing that afterwards would undo what the session clip
        // has just set on the same sample.
        if (session.isEngaged())
            sequencer.reset(trackMidi);
        if (! session.renderBlock(trackMidi, context, launchQuantumSamples))
            sequencer.renderBlock(trackMidi, context);

        if (receivesLiveMidi)
            trackMidi.addEvents(liveMidi, 0, context.numSamples, 0);

        // A bus is not silenced by another track's solo: soloing a kick has to
        // keep playing *through* the drum bus, and a bus that vanished when
        // anyone hit solo would take its members' audio with it. Its own mute
        // still works, and muting a bus mutes the whole group — which is one
        // of the two reasons to have one.
        const bool audible = ! muted.load(std::memory_order_relaxed)
                           && (bus || ! anySoloActive || solo.load(std::memory_order_relaxed));

        // Once a track has been heard, muting it only turns it down: it goes on
        // playing underneath, so it fades rather than stopping dead, and comes
        // back in the right place with no old note stuck or left ringing. One
        // that was muted from the start costs nothing, which is what keeps a
        // render of one soloed stem from rendering every other track too.
        if (! audible && ! wasHeard_)
        {
            settled_      = true;
            lastAudible_  = 0.0f;
            rememberLevels();
            rememberMissedControls();
            channelPeak_[0].store(0.0f, std::memory_order_relaxed);
            channelPeak_[1].store(0.0f, std::memory_order_relaxed);
            releaseHeld(mix, sendBus, context.numSamples, toOutput, toMaster);
            return;
        }

        wasHeard_ = true;

        const int numSamples = context.numSamples;

        if (! bus)
        {
            // No reallocation: scratch was prepared to the maximum block size.
            scratch.setSize(2, juce::jmax(1, numSamples), false, false, true);
            scratch.clear();
        }

        // A new chain is taken up before anything makes a sound, because it may
        // bring an instrument of its own.
        EffectChain* const incomingChain = effectChainInbox_.take();
        EffectChain* const leavingChain  = incomingChain != nullptr ? effectChain_ : nullptr;
        const bool         chainChanged  = incomingChain != nullptr;
        if (chainChanged)
            effectChain_ = incomingChain;

        // The track's own instrument rests while a plugin plays its notes. It
        // still plays the block in which one takes over from the other, for the
        // sound to cross between them.
        const auto playsItself = [](const EffectChain* chain) { return chain == nullptr || ! chain->hasInstrument(); };
        const bool ownInstrument = playsItself(effectChain_) || (chainChanged && playsItself(leavingChain));

        if (! bus)
        {
            if (ownInstrument && ownInstrumentRested_)
            {
                // It heard none of the note-offs sent while it rested. Ahead of
                // this block's own events, so as not to cut a note just starting.
                wakingMidi_.clear();
                for (int note = 0; note < 128; ++note)
                    wakingMidi_.addEvent(juce::MidiMessage::noteOff(1, note), 0);
                wakingMidi_.addEvents(trackMidi, 0, -1, 0);
                playOwnInstrument(wakingMidi_, context);
            }
            else if (ownInstrument)
            {
                playOwnInstrument(trackMidi, context);
            }
            ownInstrumentRested_ = ! ownInstrument;

            audioPlayer.process(scratch, trackMidi, context); // adds in; midi is ignored
        }
        // A bus's scratch already holds everything routed into it, summed
        // there by its members' own render() calls. Clearing it here would
        // throw away the entire group, which is precisely what it is for.

        // Inserts run on the summed track output, before gain and before the
        // send is taken — so lowering the fader doesn't change the effect, and
        // the send carries the processed sound.
        //
        // Adding, removing or moving an effect replaces the whole chain. The old
        // one plays this block too, and the sound crosses from it to the new.
        const bool crossChains = chainChanged && settled_ && numSamples <= leavingScratch_.getNumSamples();
        if (crossChains)
        {
            for (int ch = 0; ch < 2; ++ch)
                leavingScratch_.copyFrom(ch, 0, scratch, ch, 0, numSamples);
            if (leavingChain != nullptr)
            {
                juce::AudioBuffer<float> view(leavingScratch_.getArrayOfWritePointers(), 2, numSamples);
                leavingChain->setBpm(context.transport.bpm);
                leavingChain->setSidechainInput(sidechainInput);
                leavingChain->setPerformance(trackMidi, context);
                leavingChain->process(view);
            }
        }

        if (effectChain_ != nullptr)
        {
            if (automation_ != nullptr)
                for (auto& effect : automation_->effects)
                {
                    if (effect.curve.empty())
                        continue;
                    const float position = effect.curve.valueAt(context.transport.ppqPosition, 0.0f);
                    if (effect.param != nullptr)
                        setEffectParameter(effect, effect.param->toValue(position));
                    else if (chainChanged || position != effect.lastSent)
                        setEffectParameter(effect, position);
                    effect.lastSent = position;
                }

            // Pushed every block rather than only on rebuild, like the rest
            // of this chain's live parameters — a tempo change mid-playback
            // reaches a wobble immediately instead of waiting for the next
            // structural rebuild.
            effectChain_->setBpm(context.transport.bpm);
            effectChain_->setSidechainInput(sidechainInput);
            effectChain_->setPerformance(trackMidi, context);
            effectChain_->process(scratch);
        }

        if (crossChains)
            for (int ch = 0; ch < 2; ++ch)
            {
                scratch.applyGainRamp(ch, 0, numSamples, 0.0f, 1.0f);
                scratch.addFromWithRamp(ch, 0, leavingScratch_.getReadPointer(ch), numSamples, 1.0f, 0.0f);
            }
        if (leavingChain != nullptr)
            effectChainReclaim_.push(leavingChain);

        // Where the level sets out from this block: wherever it had got to.
        // Nothing before the first block counts as a change.
        if (! settled_)
        {
            settled_     = true;
            lastAudible_ = audible ? 1.0f : 0.0f;
            rememberLevels();
        }
        const float audibleStart = lastAudible_, audibleEnd = audible ? 1.0f : 0.0f;
        const float fromGainDb = lastGainDb_, fromPan = lastPan_, fromSend = lastSend_;
        lastAudible_ = audibleEnd;
        rememberLevels();

        if (audibleStart <= 0.0f && audibleEnd <= 0.0f)
        {
            channelPeak_[0].store(0.0f, std::memory_order_relaxed);
            channelPeak_[1].store(0.0f, std::memory_order_relaxed);
            hasBlockOutput_ = false;
            releaseHeld(mix, sendBus, numSamples, toOutput, toMaster);
            return;
        }

        // Readable by other tracks as a sidechain source from here on: the
        // track's own sound, after its inserts but before its fader — the same
        // point the send is taken from, and for the same reason. Pulling a
        // fader down should change how loud a track is, not how hard it ducks
        // something else.
        hasBlockOutput_ = true;

        const float staticGainDb = lastGainDb_, staticPan = lastPan_, staticSend = lastSend_;

        // Automation is evaluated at both ends of the block and ramped across
        // it, rather than held at one value per block. Within a straight
        // segment that ramp *is* the curve, so a fade is smooth to the sample;
        // only a breakpoint landing mid-block is approximated, and then by at
        // most one block. This is what the message thread can't do — it only
        // gets to set a value every ~33ms, which steps audibly on a fast move.
        //
        // The curves are read where the sound is in the song, which behind a
        // plugin that delays it is a little way back.
        const int    contentLate = contentLate_.load(std::memory_order_relaxed);
        const double beatAtStart = context.transport.ppqPosition
                                 - (contentLate > 0 ? beatsPerBlock(context) * contentLate / juce::jmax(1, numSamples) : 0.0);
        const double beatAtEnd   = beatAtStart + beatsPerBlock(context);

        const float gainStart = decibelsAt(automationGain(), beatAtStart, fromGainDb) * audibleStart;
        const float gainEnd   = decibelsAt(automationGain(), beatAtEnd, staticGainDb) * audibleEnd;
        const float panStart  = automationPan() != nullptr ? automationPan()->valueAt(beatAtStart, fromPan) : fromPan;
        const float panEnd    = automationPan() != nullptr ? automationPan()->valueAt(beatAtEnd, staticPan) : staticPan;
        const float sendStart = audibleStart * (automationSend() != nullptr ? automationSend()->valueAt(beatAtStart, fromSend) : fromSend);
        const float sendEnd   = audibleEnd * (automationSend() != nullptr ? automationSend()->valueAt(beatAtEnd, staticSend) : staticSend);

        const int channels = juce::jmin(mix.getNumChannels(), scratch.getNumChannels());

        auto* outputWait = waitForOutput_.get();
        auto* masterWait = waitForMaster_.get();
        const bool outputWaits = outputWait != nullptr && outputWait->isNeeded(toOutput);
        const bool sendWaits   = masterWait != nullptr && masterWait->isNeeded(toMaster);
        float gainsStart[2] {}, gainsEnd[2] {};

        for (int ch = 0; ch < channels; ++ch)
        {
            // A linear pan law with a unity centre, the same one the drum pads
            // use: at pan 0 both sides stay at 1.0, so a centred track sums
            // bit-identically to how it did before panning existed. An
            // equal-power law would drop every centred track to ~0.707.
            const float channelGainStart = gainStart * panGainFor(ch, panStart);
            const float channelGainEnd   = gainEnd   * panGainFor(ch, panEnd);

            if (ch < 2)
            {
                gainsStart[ch] = channelGainStart;
                gainsEnd[ch]   = channelGainEnd;
            }

            if (! outputWaits && channelGainStart == channelGainEnd)
                mix.addFrom(ch, 0, scratch, ch, 0, numSamples, channelGainStart);
            else if (! outputWaits)
                mix.addFromWithRamp(ch, 0, scratch.getReadPointer(ch), numSamples,
                                    channelGainStart, channelGainEnd);

            // The send stays pre-fader *and* pre-pan: it's a mono-ish aux
            // feed, and panning it would move the track's reverb around the
            // stereo field independently of the track, which isn't wanted.
            if (! sendWaits && ch < sendBus.getNumChannels() && (sendStart > 0.0f || sendEnd > 0.0f))
            {
                if (sendStart == sendEnd)
                    sendBus.addFrom(ch, 0, scratch, ch, 0, numSamples, sendStart);
                else
                    sendBus.addFromWithRamp(ch, 0, scratch.getReadPointer(ch), numSamples, sendStart, sendEnd);
            }

            if (ch < 2)
            {
                // Metered against the loudest end of the ramp, so a peak can't
                // hide inside a fade.
                const float peakGain = std::max(std::abs(channelGainStart), std::abs(channelGainEnd));
                float       peak     = 0.0f;
                const float* data    = scratch.getReadPointer(ch);
                for (int i = 0; i < numSamples; ++i)
                    peak = std::max(peak, std::abs(data[i]) * peakGain);
                channelPeak_[ch].store(peak, std::memory_order_relaxed);
            }
        }

        if (outputWaits)
            outputWait->process(mix, &scratch, numSamples, toOutput, gainsStart, gainsEnd);
        if (sendWaits)
        {
            const float from[2] { sendStart, sendStart }, to[2] { sendEnd, sendEnd };
            masterWait->process(sendBus, &scratch, numSamples, toMaster, from, to);
        }
    }
};

} // namespace looper::engine
