#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace looper::engine
{
/**
    A theremin: one continuous tone that slides between notes.

    Ported from theremin.py in the NatNet-Theremin project (MIT, © 2026 Anthony
    Lazzaro), and checked against samples rendered by that code — see
    ThereminTests. The tone is entirely in the details carried over from it:

      - **Glide** eases in log-frequency, one sample at a time, so every
        interval takes the same time and a slide has no steps in it.
      - **Harmonics** 2 to 7 sit over the fundamental, like a real theremin's
        slightly distorted oscillator, scaled so brightness doesn't change
        loudness.
      - **Vibrato** behaves like a player's: it fades in once a note is held and
        drops out while the pitch is moving.
      - **Volume** is loudness, not amplitude: amplitude = volume ^ 1.66.

    What differs is who is playing. There, two hands in the air set pitch and
    volume continuously; here, notes do. So this is monophonic, a note played
    while another is held slides to it, letting go slides back, and velocity
    stands in for the volume hand. The original's note and scale lock has no
    counterpart because notes are already in tune.

    JUCE-free and allocation-free.
*/
class ThereminVoice
{
public:
    /** Peak level of a full-velocity note's oscillator. The original used 0.5
        as the only sound in the room; this is SynthVoice's level, so a
        theremin track sits in a mix like the others do. */
    static constexpr double kOutputLevel = 0.3;

    void prepare(double sampleRate) noexcept
    {
        sampleRate_    = sampleRate > 0.0 ? sampleRate : 48000.0;
        ampCoeff_      = easing(kAmpSmoothMs);
        vibratoCoeff_  = easing(kVibratoSettleMs);
        setGlideMs(glideMs_);
        setVibratoHz(vibratoHz_);
        brightness_    = targetBrightness_;
        phase_ = vibratoPhase_ = vibratoAmount_ = amp_ = targetAmp_ = 0.0;
        heldCount_ = 0;
        bend_ = targetBend_ = 0.0;
        volume_ = 1.0;
        bendCoeff_ = easing(kBendSmoothMs);
    }

    void setGlideMs(double ms) noexcept
    {
        glideMs_    = std::clamp(ms, 0.0, 2000.0);
        glideCoeff_ = easing(glideMs_);
    }

    void setBrightness(double value) noexcept { targetBrightness_ = std::clamp(value, 0.0, 1.0); }

    void setVibratoHz(double hz) noexcept
    {
        vibratoHz_  = std::clamp(hz, 0.0, 15.0);
        vibratoInc_ = kTwoPi * vibratoHz_ / sampleRate_;
    }

    void setVibratoCents(double cents) noexcept
    {
        vibratoDepth_ = std::clamp(cents, 0.0, 100.0) / 1200.0 * kLog2;
    }

    /** Bends the pitch without counting as a move to another note, so vibrato
        carries on through it. */
    void setBend(double semitones) noexcept { targetBend_ = semitones * kLog2 / 12.0; }

    /** The volume hand: 0..1, on top of the note's velocity. */
    void setVolume(double volume) noexcept
    {
        volume_ = std::clamp(volume, 0.0, 1.0);
        aimAmplitude();
    }

    void noteOn(int midiNote, float velocity) noexcept
    {
        remove(midiNote);

        if (heldCount_ == held_.size()) // more keys than hands: forget the oldest
        {
            std::move(held_.begin() + 1, held_.end(), held_.begin());
            --heldCount_;
        }
        held_[heldCount_++] = { midiNote, velocity };

        // From silence, start on the note: a player finds the pitch before
        // bringing the volume up. Glide is for moving while it can be heard,
        // which includes notes close enough together that the first has not
        // finished fading.
        if (amp_ < kInaudible)
        {
            logFrequency_  = logFrequencyOf(midiNote);
            bend_          = targetBend_;
            vibratoAmount_ = 0.0;
        }

        follow();
    }

    void noteOff(int midiNote) noexcept
    {
        remove(midiNote);
        follow();
    }

    void allNotesOff() noexcept
    {
        heldCount_ = 0;
        follow();
    }

    bool isSounding() const noexcept { return targetAmp_ > 0.0 || amp_ > 0.0; }

    /** The pitch being sounded right now, without vibrato. */
    double currentFrequency() const noexcept { return std::exp(logFrequency_ + bend_); }

    float process() noexcept
    {
        if (! isSounding())
            return 0.0f;

        logFrequency_ = ease(logFrequency_, targetLogFrequency_, glideCoeff_);
        amp_          = ease(amp_, targetAmp_, ampCoeff_);
        brightness_   = ease(brightness_, targetBrightness_, ampCoeff_);
        bend_         = ease(bend_, targetBend_, bendCoeff_);

        if (targetAmp_ <= 0.0 && amp_ < 1.0e-6)
        {
            amp_ = 0.0;
            return 0.0f;
        }

        const bool moving = std::abs(targetLogFrequency_ - logFrequency_)
                            > kVibratoMovingSemitones * kLog2 / 12.0;
        vibratoAmount_ = ease(vibratoAmount_, moving ? 0.0 : 1.0, vibratoCoeff_);

        const double wobble    = vibratoDepth_ * vibratoAmount_ * std::sin(vibratoPhase_);
        const double frequency = std::exp(logFrequency_ + bend_ + wobble);

        double wave  = std::sin(phase_);
        double power = 1.0;

        for (size_t i = 0; i < kHarmonics.size(); ++i)
        {
            // Fade each harmonic out as it nears the top of the band rather
            // than cutting it, so a high slide can't click as one drops out.
            const double harmonic = (double) (i + 2);
            const double room     = (0.45 - harmonic * frequency / sampleRate_) / 0.05;
            if (room <= 0.0)
                break; // this and everything above it would alias

            const double level = kHarmonics[i] * brightness_ * std::min(1.0, room);
            wave  += level * std::sin(harmonic * phase_);
            power += level * level;
        }

        vibratoPhase_ = wrap(vibratoPhase_ + vibratoInc_);
        phase_        = wrap(phase_ + kTwoPi * frequency / sampleRate_);

        return (float) (kOutputLevel * amp_ * wave / std::sqrt(power));
    }

private:
    struct HeldNote
    {
        int   midiNote = 69;
        float velocity = 0.0f;
    };

    static constexpr double kTwoPi = 6.28318530717958647693;
    static constexpr double kLog2  = 0.69314718055994530942;

    /** Relative level of harmonics 2, 3, 4... at full brightness: a strong 2nd
        and 3rd falling away quickly, which reads as warm and vocal. */
    static constexpr std::array<double, 6> kHarmonics { 0.45, 0.30, 0.12, 0.08, 0.05, 0.03 };

    static constexpr double kVolumeExponent         = 1.66;
    static constexpr double kAmpSmoothMs            = 10.0;
    static constexpr double kBendSmoothMs           = 4.0;
    static constexpr double kVibratoSettleMs        = 350.0;
    static constexpr double kVibratoMovingSemitones = 0.5;
    static constexpr double kInaudible              = 1.0e-3;

    static double logFrequencyOf(int midiNote) noexcept
    {
        return std::log(440.0) + (midiNote - 69) * kLog2 / 12.0;
    }

    static double wrap(double phase) noexcept { return phase >= kTwoPi ? phase - kTwoPi : phase; }

    static double ease(double from, double target, double coeff) noexcept
    {
        return target + (from - target) * coeff;
    }

    /** One-pole coefficient that covers 63% of the distance in @p ms. */
    double easing(double ms) const noexcept
    {
        return ms <= 0.0 ? 0.0 : std::exp(-1.0 / (ms * 1.0e-3 * sampleRate_));
    }

    void remove(int midiNote) noexcept
    {
        const auto end = held_.begin() + (std::ptrdiff_t) heldCount_;
        const auto it  = std::find_if(held_.begin(), end,
                                      [midiNote](const HeldNote& n) { return n.midiNote == midiNote; });
        if (it == end)
            return;
        std::move(it + 1, end, it);
        --heldCount_;
    }

    /** Aims pitch and volume at the most recent key still down. With none, the
        volume falls and the pitch stays where it is. */
    void follow() noexcept
    {
        if (heldCount_ == 0)
        {
            targetAmp_          = 0.0;
            targetLogFrequency_ = logFrequency_;
            return;
        }

        const auto& note    = held_[heldCount_ - 1];
        targetLogFrequency_ = logFrequencyOf(note.midiNote);
        aimAmplitude();
    }

    void aimAmplitude() noexcept
    {
        if (heldCount_ > 0)
            targetAmp_ = std::pow(std::clamp((double) held_[heldCount_ - 1].velocity, 0.0, 1.0) * volume_,
                                  kVolumeExponent);
    }

    std::array<HeldNote, 16> held_ {};
    size_t                   heldCount_ = 0;

    double sampleRate_ = 48000.0;

    double phase_ = 0.0, vibratoPhase_ = 0.0, vibratoAmount_ = 0.0;
    double amp_ = 0.0, targetAmp_ = 0.0;
    double logFrequency_ = 6.08677472691230765, targetLogFrequency_ = 6.08677472691230765; // 440Hz
    double brightness_ = 0.5, targetBrightness_ = 0.5;

    double bend_ = 0.0, targetBend_ = 0.0; // in log frequency
    double volume_ = 1.0;

    double glideMs_ = 40.0, vibratoHz_ = 5.5;
    double vibratoDepth_ = 15.0 / 1200.0 * kLog2;
    double glideCoeff_ = 0.0, ampCoeff_ = 0.0, bendCoeff_ = 0.0, vibratoCoeff_ = 0.0, vibratoInc_ = 0.0;
};

} // namespace looper::engine
