#pragma once

#include <atomic>
#include <cmath>
#include <memory>
#include <string>

#include "engine/PluginModule.h"

#include "engine/EffectChain.h"
#include "engine/LatencyDelay.h"

namespace looper::engine
{
/**
    A hosted plugin as one node of a track's effect chain.

    The instance is created on the message thread (see PluginHost) and reaches
    the audio thread inside a chain that is swapped in whole — so instantiation,
    which allocates and loads a binary, never happens under the audio thread.
    Destruction likewise: a retired chain is deleted by the message thread in
    AudioEngine::pump.

    **This is where the engine's no-allocation rule stops being enforceable.**
    Every other node here is code this project controls; a hosted plugin is
    not. Plugins allocate in prepareToPlay (fine, message thread) and some
    allocate or take locks in processBlock (not fine, and not something a host
    can prevent). Stating it is more useful than pretending the discipline
    extends into third-party code.
*/
class PluginNode final : public EffectProcessor,
                         private juce::AudioProcessorListener,
                         private juce::AudioPlayHead
{
public:
    /** @p instance may be null, for a plugin this machine doesn't have: the node
        then passes audio through, and keeps its place in the chain.

        @p instrument makes it the track's instrument: it plays the track's
        notes, and its sound replaces whatever reaches it. */
    explicit PluginNode(std::unique_ptr<juce::AudioPluginInstance> instance, bool instrument = false)
        : instance_(std::move(instance)), instrument_(instrument)
    {
        // Pre-allocated so processBlock never has to grow it. Effects get no
        // MIDI, but processBlock requires a buffer regardless.
        midi_.ensureSize(4096);

        defaults_ = saveState();
        baseline_ = defaults_;

        if (instance_ != nullptr)
        {
            instance_->addListener(this);
            instance_->setPlayHead(this);
        }
    }

    ~PluginNode() override
    {
        if (instance_ != nullptr)
        {
            instance_->removeListener(this);
            instance_->setPlayHead(nullptr);
            instance_->releaseResources();
        }
    }

    EffectNodeKind kind() const noexcept override { return EffectNodeKind::Plugin; }

    void prepare(double sampleRate, int blockSize) override
    {
        if (instance_ == nullptr)
            return;

        // Ask for stereo in/out. A plugin that refuses keeps whatever layout
        // it has; process() below copes with a mismatch rather than assuming.
        if (instrument_)
        {
            askForStereoOutOnly();
            instance_->setRateAndBufferSizeDetails(sampleRate, blockSize);
        }
        else
        {
            instance_->setPlayConfigDetails(2, 2, sampleRate, blockSize);
        }
        instance_->prepareToPlay(sampleRate, blockSize);
        scratch_.setSize(juce::jmax(2, pluginChannels()), juce::jmax(1, blockSize)); // for process()
        fade_.prepare(sampleRate, blockSize);
        late_.setSize(2, juce::jmax(1, blockSize));
        maxLatency_ = LatencyDelay::maxSamples(sampleRate);
        bypassDelay_ = ! instrument_ && instance_->getLatencySamples() > 0
                           ? std::make_unique<LatencyDelay>(sampleRate, blockSize) : nullptr;
        prepared_ = true;
    }

    bool isInstrument() const noexcept override { return instrument_; }

    /** The same bypassed as not: what passes through is held back to match, so
        that switching it moves nothing in time. */
    int latencySamples() const noexcept override
    {
        return instance_ != nullptr && prepared_ ? juce::jlimit(0, maxLatency_, instance_->getLatencySamples()) : 0;
    }

    void setPerformance(const juce::MidiBuffer& midi, const ProcessContext& context) override
    {
        context_ = context;
        midi_.clear();
        if (! instrument_)
            return;

        // It heard none of the note-offs sent while it was bypassed. Ahead of
        // this block's own events, so as not to cut a note just starting.
        if (asleep_)
            midi_.addEvent(juce::MidiMessage::allNotesOff(1), 0);

        for (const auto metadata : midi)
        {
            // This engine sends a palm mute's note-on on a channel of its own
            // (see PatternPlayback::channelFor) but every note-off on the first.
            // A plugin that minds channels would never let the note go.
            auto message = metadata.getMessage();
            if (message.getChannel() > 1)
                message.setChannel(1);
            midi_.addEvent(message, metadata.samplePosition);
        }
    }

    void process(juce::AudioBuffer<float>& buffer) override
    {
        if (instance_ == nullptr || ! prepared_)
            return;

        // Kept going whether or not it is bypassed, to be ready when it is.
        const int  numSamples = buffer.getNumSamples();
        const bool passesLate = bypassDelay_ != nullptr && numSamples <= late_.getNumSamples();
        if (passesLate)
        {
            constexpr float unity[2] { 1.0f, 1.0f };
            late_.clear();
            bypassDelay_->process(late_, &buffer, numSamples, latencySamples(), unity, unity);
        }

        if (! fade_.begin(! bypassed_, buffer))
        {
            asleep_ = true;
            if (passesLate)
                for (int ch = 0; ch < juce::jmin(buffer.getNumChannels(), 2); ++ch)
                    buffer.copyFrom(ch, 0, late_, ch, 0, numSamples);
            return;
        }
        if (passesLate)
            fade_.replaceDry(late_, numSamples);

        if (instrument_)
            buffer.clear();
        asleep_ = false;

        const int pluginChannels = this->pluginChannels();

        // A plugin may want more channels than the track's stereo buffer has.
        // Handing it a buffer that's too small would have it write past the
        // end, so widen into scratch space and copy back what fits.
        if (pluginChannels > buffer.getNumChannels())
        {
            scratch_.setSize(pluginChannels, buffer.getNumSamples(), false, false, true);
            scratch_.clear();
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                scratch_.copyFrom(ch, 0, buffer, ch, 0, buffer.getNumSamples());

            instance_->processBlock(scratch_, midi_);
            midi_.clear(); // of anything the plugin sent back

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.copyFrom(ch, 0, scratch_, ch, 0, buffer.getNumSamples());
            fade_.end(buffer);
            return;
        }

        instance_->processBlock(buffer, midi_);
        midi_.clear();
        if (instrument_ && instance_->getTotalNumOutputChannels() == 1 && buffer.getNumChannels() > 1)
            buffer.copyFrom(1, 0, buffer, 0, 0, buffer.getNumSamples()); // a mono one is heard on both sides
        fade_.end(buffer);
    }

    void setPluginParameter(int index, float value) override
    {
        if (instance_ == nullptr)
            return;
        const auto& parameters = instance_->getParameters();
        if (index >= 0 && index < parameters.size())
            parameters.getUnchecked(index)->setValue(value);
    }

    /** What the document calls a parameter: the plugin's own name for it where
        there is one, since its position can change between versions. */
    static std::string parameterId(const juce::AudioProcessorParameter& parameter)
    {
        if (auto* hosted = dynamic_cast<const juce::HostedAudioProcessorParameter*>(&parameter))
            return hosted->getParameterID().toStdString();
        return "#" + std::to_string(parameter.getParameterIndex());
    }

    /** Where the parameter with that id is now, or -1. Message thread. */
    int parameterIndex(const std::string& id) const
    {
        if (instance_ != nullptr)
            for (auto* parameter : instance_->getParameters())
                if (parameterId(*parameter) == id)
                    return parameter->getParameterIndex();
        return -1;
    }

    void setEnabled(bool enabled) override { bypassed_ = ! enabled; }
    void setBypassed(bool shouldBypass) noexcept { bypassed_ = shouldBypass; }

    /** The plugin's own opaque state, for saving into the document. Message
        thread — call it while this node isn't live, or accept that a plugin
        may be mid-block. */
    std::string saveState() const
    {
        if (instance_ == nullptr)
            return {};

        juce::MemoryBlock block;
        instance_->getStateInformation(block);
        return block.toBase64Encoding().toStdString();
    }

    /** Restores state saved by saveState(). Silently ignores a blob the plugin
        rejects — a plugin that changed its own format across versions is its
        own problem, and losing a preset is better than refusing to load the
        project. */
    void restoreState(const std::string& base64)
    {
        if (instance_ == nullptr || base64.empty())
            return;

        juce::MemoryBlock block;
        if (block.fromBase64Encoding(juce::String(base64)) && block.getSize() > 0)
            instance_->setStateInformation(block.getData(), (int) block.getSize());
    }

    /** Makes the plugin match the settings the document holds, if it doesn't
        already. Empty means the document has none, so the plugin's defaults.
        Does nothing when the document hasn't changed, so that syncing after an
        unrelated edit can't undo a change that hasn't been captured yet. */
    void loadSettings(const std::string& documentState)
    {
        if (documentState == documentState_)
            return;

        restoreState(documentState.empty() ? defaults_ : documentState);
        documentState_ = documentState;
        baseline_      = saveState();
        changed_.store(false, std::memory_order_relaxed);
    }

    /** What the document should hold for this plugin, given that it now holds
        @p documentState. Returns that unchanged unless the plugin really has
        been changed: many write their state differently from how they read it,
        and comparing the two would mark every project as edited on opening. */
    std::string captureSettings(const std::string& documentState)
    {
        // Cleared first, so a change made during the read is seen next time.
        changed_.store(false, std::memory_order_relaxed);

        auto live = saveState();
        if (live.empty() || (live == baseline_ && documentState == documentState_))
            return documentState;

        baseline_      = live;
        documentState_ = live;
        return live;
    }

    /** True once the plugin has reported a change. Not every plugin does, so
        this is for deciding when to look, not whether to save. */
    bool settingsMayHaveChanged() const noexcept { return changed_.load(std::memory_order_relaxed); }

    /** Carries on from the node this one replaces, including any change that
        hasn't been captured yet. */
    void takeOverFrom(const PluginNode& previous)
    {
        if (instance_ == nullptr || previous.instance_ == nullptr)
            return;

        restoreState(previous.saveState());
        documentState_ = previous.documentState_;
        baseline_      = previous.baseline_;
        changed_.store(true, std::memory_order_relaxed);
    }

    juce::AudioPluginInstance* instance() const noexcept { return instance_.get(); }

private:
    int pluginChannels() const
    {
        return juce::jmax(instance_->getTotalNumInputChannels(), instance_->getTotalNumOutputChannels());
    }

    /** Many instruments have a bus per drum or per part. Only the first is
        heard here, so the rest are turned off, if the plugin allows it. */
    void askForStereoOutOnly()
    {
        const auto was    = instance_->getBusesLayout();
        auto       wanted = was;
        for (auto& bus : wanted.inputBuses)
            bus = juce::AudioChannelSet::disabled();
        for (int i = 0; i < wanted.outputBuses.size(); ++i)
            wanted.outputBuses.set(i, i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
        if (instance_->setBusesLayout(wanted) || was.outputBuses.isEmpty())
            return;

        wanted = was;
        wanted.outputBuses.set(0, juce::AudioChannelSet::stereo());
        instance_->setBusesLayout(wanted);
    }

    /** What arpeggiators, sequencers and synced delays follow. The plugin asks
        from inside processBlock, so this is the block being rendered. */
    juce::Optional<PositionInfo> getPosition() const override
    {
        const auto&  t          = context_.transport;
        const double barQuarters = t.timeSigNumerator * 4.0 / juce::jmax(1, t.timeSigDenominator);

        PositionInfo info;
        info.setBpm(t.bpm);
        info.setTimeSignature(TimeSignature { t.timeSigNumerator, t.timeSigDenominator });
        info.setPpqPosition(t.ppqPosition);
        info.setPpqPositionOfLastBarStart(barQuarters > 0.0 ? std::floor(t.ppqPosition / barQuarters) * barQuarters : 0.0);
        info.setTimeInSamples(t.playheadSamples);
        if (context_.sampleRate > 0.0)
            info.setTimeInSeconds((double) t.playheadSamples / context_.sampleRate);
        info.setIsPlaying(t.playing);
        return info;
    }

    // Either can arrive on any thread, the audio thread included.
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override
    {
        changed_.store(true, std::memory_order_relaxed);
    }

    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override
    {
        changed_.store(true, std::memory_order_relaxed);
    }

    std::string       defaults_;      // the plugin's state when it was created
    std::string       documentState_; // what the document held when they last agreed
    std::string       baseline_;      // what the plugin itself reported then
    std::atomic<bool> changed_ { false };

    SwitchFade                                 fade_;
    std::unique_ptr<juce::AudioPluginInstance> instance_;
    juce::MidiBuffer                           midi_;
    juce::AudioBuffer<float>                   scratch_;
    bool                                       prepared_ = false;
    bool                                       bypassed_ = false;
    const bool                                 instrument_;
    std::unique_ptr<LatencyDelay>              bypassDelay_;
    juce::AudioBuffer<float>                   late_;
    int                                        maxLatency_ = 0;
    bool                                       asleep_ = false; // audio thread: bypassed last block
    ProcessContext                             context_;        // audio thread: the block being rendered
};

} // namespace looper::engine
