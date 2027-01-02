#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

#include "engine/Node.h"
#include "engine/PerformanceControls.h"
#include "engine/SampleLibrary.h"
#include "rt/LatestHandoff.h"
#include "rt/SpscRingBuffer.h"

namespace looper::engine
{
/**
    Plays a recorded instrument: for each note, the recordings made nearest to
    it, moved to its pitch.

    Everything else here makes its sound. That suits strings and drums, and is
    hopeless for a violin section or a choir, where a recording is the only thing
    that will do. Good ones have several for each key, soft to loud, and more than
    one take of each, and which plays is the instrument's to say: see SfzParser.

    Listens to the sustain pedal, the pitch wheel and volume, as the synth does.
*/
class SamplerNode final : public Node
{
public:
    static constexpr int kMaxNotes = 64; // recordings sounding at once; more fade the oldest

    ~SamplerNode() override
    {
        collectRetired();
        delete current_;
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        for (auto& voice : voices_)
            voice = {};
        sustain_ = false;
        wheel_   = 0.0f;
        volume_  = targetVolume_ = 1.0f;
        takes_.fill(0);
        random_ = kRandomSeed; // so the same song exported twice is the same file
    }

    // ---- message thread ----
    /** Takes up @p instrument, or nullptr for none. It may still be loading: it
        is heard from when it is ready. */
    void setInstrument(std::shared_ptr<const SampledInstrument> instrument)
    {
        inbox_.submit(std::make_unique<Held>(Held { std::move(instrument) }));
    }

    void collectRetired()
    {
        Held* retired = nullptr;
        while (reclaim_.pop(retired))
            delete retired;
    }

    void setGainDb(float db)         { gain_.store(juce::Decibels::decibelsToGain(db), std::memory_order_relaxed); }
    void setTranspose(float semis)   { transpose_.store(semis, std::memory_order_relaxed); }
    void setAttackMs(float ms)       { attack_.store(0.001f * juce::jmax(0.0f, ms), std::memory_order_relaxed); }
    void setReleaseMs(float ms)      { release_.store(0.001f * juce::jmax(0.0f, ms), std::memory_order_relaxed); }
    void setDynamics(float amount)   { dynamics_.store(juce::jlimit(0.0f, 1.0f, amount), std::memory_order_relaxed); }

    void process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, const ProcessContext& context) override
    {
        if (auto* incoming = inbox_.take())
        {
            // The recordings go with the instrument, so nothing may go on
            // reading them.
            for (auto& voice : voices_)
                voice.region = nullptr;
            if (current_ != nullptr)
                reclaim_.push(current_);
            current_ = incoming;
        }

        // Stopping stops what would ring on, as on the piano.
        if (wasPlaying_ && ! context.transport.playing)
            for (auto& voice : voices_)
                letGo(voice, kStopSeconds);
        wasPlaying_ = context.transport.playing;

        const int numSamples = buffer.getNumSamples();
        int       position   = 0;
        for (const auto metadata : midi)
        {
            const int at = juce::jlimit(position, numSamples, metadata.samplePosition);
            render(buffer, position, at - position);
            position = at;
            handle(metadata.getMessage());
        }
        render(buffer, position, numSamples - position);
    }

    /** How many recordings are sounding. Audio thread, and tests. */
    int soundingVoices() const noexcept
    {
        int count = 0;
        for (const auto& voice : voices_)
            count += voice.region != nullptr ? 1 : 0;
        return count;
    }

private:
    using Region = SampledInstrument::Region;

    /** What goes to the audio thread and back, so that the last reference to an
        instrument is always let go of on the message thread. */
    struct Held
    {
        std::shared_ptr<const SampledInstrument> instrument;
    };

    enum class Stage { Delay, Attack, Hold, Decay, Release };

    struct Voice
    {
        const Region* region   = nullptr; // nullptr is silent
        int           note     = -1;
        bool          keyDown  = false;
        bool          leaving  = false; // let go of, or cut off
        uint64_t      started  = 0;
        double        position = 0.0, ratio = 1.0;
        float         left = 1.0f, right = 1.0f;
        Stage         stage    = Stage::Delay;
        double        stageLeft = 0.0; // seconds
        float         level    = 0.0f, attackStep = 1.0f, fall = 0.0f;

        // Its filter, and what that remembers of each side.
        bool                 filtered = false;
        float                damping = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
        std::array<float, 2> memory1 {}, memory2 {};

        /** One sample of a second-order low-pass (Simper's state variable form). */
        float filter(float in, size_t side) noexcept
        {
            const float v3 = in - memory2[side];
            const float v1 = a1 * memory1[side] + a2 * v3;
            const float v2 = memory2[side] + a2 * memory1[side] + a3 * v3;
            memory1[side]  = 2.0f * v1 - memory1[side];
            memory2[side]  = 2.0f * v2 - memory2[side];
            return v2;
        }
    };

    void handle(const juce::MidiMessage& message)
    {
        if (message.isNoteOn())
            noteOn(message.getNoteNumber(), message.getFloatVelocity());
        else if (message.isNoteOff())
            noteOff(message.getNoteNumber());
        else if (message.isSustainPedalOn())
            sustain_ = true;
        else if (message.isSustainPedalOff())
        {
            sustain_ = false;
            for (auto& voice : voices_)
                if (! voice.keyDown)
                    release(voice);
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
            for (auto& voice : voices_)
                letGo(voice, kStopSeconds);
        else if (message.isPitchWheel())
            wheel_ = PerformanceControls::bendFromWheel(message.getPitchWheelValue()) * PerformanceControls::kBendSemitones;
        else if (PerformanceControls::isVolume(message))
        {
            const float value = PerformanceControls::volumeFromCc(message.getControllerValue());
            targetVolume_     = value * value; // the MIDI standard's curve
        }
    }

    const SampledInstrument* ready() const noexcept
    {
        const auto* instrument = current_ != nullptr ? current_->instrument.get() : nullptr;
        return instrument != nullptr && instrument->state.load(std::memory_order_acquire) == SampledInstrument::State::Ready
                   ? instrument : nullptr;
    }

    void noteOn(int note, float velocity)
    {
        const auto* instrument = ready();
        if (instrument == nullptr)
            return;

        // The same key again: the last one is let go, pedal or not, or repeated
        // notes under a pedal would pile up without end.
        for (auto& voice : voices_)
            if (voice.region != nullptr && voice.note == note && ! voice.region->oneShot)
                release(voice);

        const int   strength = juce::jlimit(1, 127, juce::roundToInt(velocity * 127.0f));
        const int   take     = takes_[(size_t) juce::jlimit(0, 127, note)]++;
        const float chance   = nextRandom();
        noteStart_ = counter_ + 1;

        for (const auto& region : instrument->regions)
        {
            const auto& s = region.setup;
            if (note < s.lowKey || note > s.highKey || strength < s.lowVelocity || strength > s.highVelocity
                || take % s.sequenceLength + 1 != s.sequencePosition || chance < s.lowRandom || chance >= s.highRandom)
                continue;
            start(region, note, strength);
        }
    }

    void start(const Region& region, int note, int strength)
    {
        const auto& s = region.setup;
        if (s.group != 0)
            for (auto& voice : voices_)
                if (voice.region != nullptr && voice.region->setup.offBy == s.group && voice.started < noteStart_)
                    letGo(voice, kChokeSeconds);

        auto& voice    = freeVoice();
        voice          = {};
        voice.region   = &region;
        voice.note     = note;
        voice.keyDown  = true;
        voice.started  = ++counter_;
        voice.position = region.start;

        const double semitones = ((note - s.rootKey) * (double) s.keyTrack + s.cents) / 100.0
                               + (double) transpose_.load(std::memory_order_relaxed);
        voice.ratio = std::exp2(semitones / 12.0) * region.clip->sourceSampleRate / sampleRate_;

        // The format's curve: twice as hard is four times the power.
        const float v     = (float) strength / 127.0f;
        const float track = s.velocityTrack * dynamics_.load(std::memory_order_relaxed);
        float       gain  = track >= 0.0f ? 1.0f - track + track * v * v : 1.0f + track * v * v;
        gain *= juce::Decibels::decibelsToGain(s.gainDb, -144.0f) * crossfade(s, strength);
        voice.left  = gain * (s.pan <= 0.0f ? 1.0f : 1.0f - s.pan);
        voice.right = gain * (s.pan >= 0.0f ? 1.0f : 1.0f + s.pan);

        if (s.cutoffHz > 0.0f && s.cutoffHz < 0.45 * sampleRate_)
        {
            const float g  = (float) std::tan(juce::MathConstants<double>::pi * s.cutoffHz / sampleRate_);
            voice.filtered = true;
            voice.damping  = juce::MathConstants<float>::sqrt2 * std::pow(10.0f, -s.resonanceDb / 20.0f);
            voice.a1       = 1.0f / (1.0f + g * (g + voice.damping));
            voice.a2       = g * voice.a1;
            voice.a3       = g * voice.a2;
        }

        voice.stage      = Stage::Delay;
        voice.stageLeft  = s.delay;
        const float rise = s.attack + attack_.load(std::memory_order_relaxed);
        voice.attackStep = rise > 0.0f ? (float) (1.0 / (rise * sampleRate_)) : 1.0f;
    }

    /** How much of a recording is heard where it fades into its neighbour. Equal
        power, so that two halves are as loud as either whole. */
    static float crossfade(const SfzRegion& s, int strength) noexcept
    {
        const auto along = [strength](int low, int high)
        {
            return high > low ? juce::jlimit(0.0f, 1.0f, (float) (strength - low) / (float) (high - low))
                              : strength >= high ? 1.0f : 0.0f;
        };
        float gain = 1.0f;
        if (s.fadeInLow >= 0 && s.fadeInHigh >= 0)
            gain *= std::sqrt(along(s.fadeInLow, s.fadeInHigh));
        if (s.fadeOutLow >= 0 && s.fadeOutHigh >= 0)
            gain *= std::sqrt(1.0f - along(s.fadeOutLow, s.fadeOutHigh));
        return gain;
    }

    void noteOff(int note)
    {
        for (auto& voice : voices_)
            if (voice.region != nullptr && voice.note == note && voice.keyDown)
            {
                voice.keyDown = false;
                if (! sustain_)
                    release(voice);
            }
    }

    /** What the key or the pedal coming up does. */
    void release(Voice& voice) noexcept
    {
        if (voice.region == nullptr || voice.region->oneShot || voice.leaving)
            return;
        letGo(voice, voice.region->setup.release + release_.load(std::memory_order_relaxed));
    }

    void letGo(Voice& voice, double seconds) noexcept
    {
        if (voice.region == nullptr)
            return;
        const float fall = fallOver(juce::jmax(kLeastRelease, seconds));
        voice.fall       = voice.stage == Stage::Release ? juce::jmin(voice.fall, fall) : fall; // never slower
        voice.stage      = Stage::Release;
        voice.keyDown    = false;
        voice.leaving    = true;
    }

    /** What to multiply by each sample to be 60dB down in @p seconds. */
    float fallOver(double seconds) const noexcept { return (float) std::exp(-6.907755 / (seconds * sampleRate_)); }

    Voice& freeVoice() noexcept
    {
        Voice* oldest   = nullptr;
        Voice* spare    = nullptr;
        int    sounding = 0;
        for (auto& voice : voices_)
        {
            if (voice.region == nullptr)
            {
                spare = &voice;
                continue;
            }
            if (voice.leaving)
                continue;
            ++sounding;
            if (oldest == nullptr || voice.started < oldest->started)
                oldest = &voice;
        }
        if (sounding >= kMaxNotes && oldest != nullptr)
            letGo(*oldest, kChokeSeconds);
        if (spare != nullptr)
            return *spare;

        // Every one is taken, those fading out included: the quietest goes.
        auto* quietest = &voices_[0];
        for (auto& voice : voices_)
            if (voice.leaving && (! quietest->leaving || voice.level < quietest->level))
                quietest = &voice;
        return *quietest;
    }

    void render(juce::AudioBuffer<float>& buffer, int start, int count) noexcept
    {
        if (count <= 0)
            return;

        const int    channels = buffer.getNumChannels();
        const double bend     = std::exp2((double) wheel_ / 12.0);
        const float  gain     = gain_.load(std::memory_order_relaxed);
        const float  ease     = (float) (1.0 - std::exp(-1.0 / (kVolumeSmoothSeconds * sampleRate_)));
        float        volume   = volume_;

        for (auto& voice : voices_)
        {
            if (voice.region == nullptr)
                continue;

            const auto&  region = *voice.region;
            const auto&  clip   = *region.clip;
            const float* sourceLeft  = clip.audio.getReadPointer(0);
            const float* sourceRight = clip.numChannels > 1 ? clip.audio.getReadPointer(1) : sourceLeft;
            const double step   = voice.ratio * bend;
            const bool   loops  = region.loops && ! (region.loopsOnlyWhileHeld && voice.leaving);

            volume = volume_; // each makes the same journey
            for (int i = 0; i < count; ++i)
            {
                volume += (targetVolume_ - volume) * ease;
                if (! advance(voice))
                    break;
                if (voice.stage == Stage::Delay)
                    continue;

                if (loops && voice.position >= region.loopEnd)
                    voice.position = region.loopStart
                                   + std::fmod(voice.position - region.loopStart, region.loopEnd - region.loopStart);
                const double left = region.end - voice.position;
                if (left <= 0.0 && ! loops)
                {
                    voice.region = nullptr;
                    break;
                }

                // The end of a recording that was cut short is rounded off.
                const float ending = loops ? 1.0f : (float) juce::jmin(1.0, left / (kEndFadeSamples * step));
                const float amount = voice.level * volume * gain * ending;
                float       l      = read(sourceLeft, region, voice.position, loops);
                float       r      = sourceRight == sourceLeft ? l : read(sourceRight, region, voice.position, loops);
                if (voice.filtered)
                {
                    l = voice.filter(l, 0);
                    r = sourceRight == sourceLeft ? l : voice.filter(r, 1);
                }
                l *= voice.left * amount;
                r *= voice.right * amount;
                if (channels == 1)
                    buffer.addSample(0, start + i, 0.5f * (l + r));
                else
                {
                    buffer.addSample(0, start + i, l);
                    buffer.addSample(1, start + i, r);
                }
                voice.position += step;
            }
        }

        // However many voices there were, the same distance.
        volume_ = targetVolume_ + (volume_ - targetVolume_) * std::pow(1.0f - ease, (float) count);
        if (std::abs(volume_ - targetVolume_) < 1.0e-5f)
            volume_ = targetVolume_;
    }

    /** Moves the envelope on by a sample. False once the voice is silent. */
    bool advance(Voice& voice) noexcept
    {
        const auto&  s    = voice.region->setup;
        const double tick = 1.0 / sampleRate_;
        switch (voice.stage)
        {
            case Stage::Delay:
                voice.stageLeft -= tick;
                if (voice.stageLeft <= 0.0)
                    voice.stage = Stage::Attack;
                break;
            case Stage::Attack:
                voice.level += voice.attackStep;
                if (voice.level >= 1.0f)
                {
                    voice.level     = 1.0f;
                    voice.stage     = Stage::Hold;
                    voice.stageLeft = s.hold;
                }
                break;
            case Stage::Hold:
                voice.stageLeft -= tick;
                if (voice.stageLeft <= 0.0 && s.sustain < 1.0f)
                {
                    voice.stage = Stage::Decay;
                    voice.fall  = fallOver(juce::jmax(kLeastRelease, (double) s.decay));
                }
                break;
            case Stage::Decay:
                voice.level = s.sustain + (voice.level - s.sustain) * voice.fall;
                if (s.sustain <= 0.0f && voice.level < kSilence)
                    voice.region = nullptr;
                break;
            case Stage::Release:
                voice.level *= voice.fall;
                if (voice.level < kSilence)
                    voice.region = nullptr;
                break;
        }
        return voice.region != nullptr;
    }

    /** Between samples by a curve through four of them (Catmull-Rom). A straight
        line between two dulls a recording that has been moved down. */
    static float read(const float* data, const Region& region, double position, bool loops) noexcept
    {
        const int   length = region.clip->lengthSamples;
        const int   at     = (int) position;
        const float t      = (float) (position - at);
        const auto  sample = [&](int i)
        {
            if (loops && i >= (int) region.loopEnd)
                i -= (int) (region.loopEnd - region.loopStart);
            return i >= 0 && i < length ? data[i] : 0.0f;
        };
        const float a = sample(at - 1), b = sample(at), c = sample(at + 1), d = sample(at + 2);
        return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    }

    float nextRandom() noexcept // 0..1, never 1
    {
        random_ ^= random_ << 13;
        random_ ^= random_ >> 17;
        random_ ^= random_ << 5;
        return (float) (random_ >> 8) / 16777216.0f;
    }

    static constexpr uint32_t kRandomSeed          = 0x9E3779B9u;
    static constexpr double   kLeastRelease        = 0.006; // any faster is a click
    static constexpr double   kChokeSeconds        = 0.02;
    static constexpr double   kStopSeconds         = 0.08;
    static constexpr double   kEndFadeSamples      = 64.0;
    static constexpr double   kVolumeSmoothSeconds = 0.004;
    static constexpr float    kSilence             = 0.0005f;

    // More than sound at once, for those fading out.
    std::array<Voice, kMaxNotes + 32> voices_ {};
    std::array<int, 128>              takes_ {};
    Held*    current_      = nullptr;
    double   sampleRate_   = 48000.0;
    uint64_t counter_      = 0, noteStart_ = 0; // recordings of one note don't stop each other
    uint32_t random_       = kRandomSeed;
    float    wheel_        = 0.0f; // semitones
    float    volume_       = 1.0f, targetVolume_ = 1.0f;
    bool     sustain_      = false, wasPlaying_ = false;

    std::atomic<float> gain_ { 0.5f }, transpose_ { 0.0f }, attack_ { 0.0f }, release_ { 0.0f }, dynamics_ { 1.0f };

    rt::LatestHandoff<Held>   inbox_;          // message -> audio
    rt::SpscRingBuffer<Held*> reclaim_ { 32 }; // audio -> message
};

} // namespace looper::engine
