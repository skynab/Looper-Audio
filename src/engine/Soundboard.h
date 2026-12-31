#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>

namespace looper::engine
{
/**
    A piano's soundboard: the large wooden plate the strings drive, and the
    thing you actually hear.

    A string on its own moves almost no air. What reaches the ear is the board
    it pushes through the bridge, and a board is not neutral: it has dozens of
    resonances of its own, each lifting whatever partials land near it and
    ringing on briefly after them. That uneven, slightly blurred response is the
    "body" missing from a bare string model, and it is also the knock at the
    front of a note, which is the board answering the hammer.

    **Modes, not an impulse response.** docs/PLAN.md §34 expected this to reuse
    CabinetIr's direct convolution. That works for a close-mic'd speaker because
    its response is over in ten milliseconds. A soundboard's low modes ring for
    a few tenths of a second, which is tens of thousands of taps per sample —
    unaffordable directly, and an FFT convolver would add latency to an
    instrument played live. A resonance *is* a two-pole filter, so running one
    per mode gives the full-length response, no latency, and costs a few dozen
    multiplies.

    The board is a plate, so its modes are not harmonics of anything: they start
    around 60Hz and are spaced irregularly. That irregularity is generated from
    a fixed seed, so a project sounds the same on every run and every machine.

    JUCE-free and allocation-free. This only ever adds decaying resonators to
    its input — there is no feedback path back to the strings here — so it
    cannot run away whatever the strings do.
*/
class Soundboard
{
public:
    static constexpr int kMaxModes = 40;

    void prepare(double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        buildModes();
        measureResponse();
        updateLevel();
        reset();
    }

    void reset() noexcept
    {
        previousInput_ = 0.0;
        y1_.fill(0.0);
        y2_.fill(0.0);
    }

    /** How much of the board is heard over the bare strings, 0..1. At 0 the
        signal passes through untouched, sample for sample. */
    void setAmount(float amount) noexcept
    {
        const float clamped = std::clamp(amount, 0.0f, 1.0f);
        if (clamped == amount_)
            return;

        if (amount_ <= 0.0f)
            reset(); // the modes have not been running; don't resume a stale ring

        amount_ = clamped;
        updateLevel();
    }

    /** How differently the two ears hear the board, 0..1. Each mode moves some
        parts of the plate more than others, so its level depends on where you
        listen. Every mode keeps the same sign on both sides, so folding down to
        mono cannot cancel one. */
    void setWidth(float width) noexcept { width_ = std::clamp(width, 0.0f, 1.0f); }

    int modeCount() const noexcept { return modeCount_; }

    /** True while the board is still audibly moving. */
    bool isRinging() const noexcept
    {
        for (int m = 0; m < modeCount_; ++m)
            if (std::abs(y1_[(size_t) m]) > kSilence || std::abs(y2_[(size_t) m]) > kSilence)
                return true;
        return false;
    }

    /** One stereo sample of string signal in, the same signal with the board
        added out. */
    void process(float& left, float& right) noexcept
    {
        if (amount_ <= 0.0f)
            return;

        // The bridge sums every string before the board feels any of them.
        const double input = 0.5 * ((double) left + (double) right);

        double mid = 0.0, side = 0.0;

        for (int m = 0; m < modeCount_; ++m)
        {
            const auto   i = (size_t) m;
            const double y = a1_[i] * y1_[i] + a2_[i] * y2_[i] + b_[i] * previousInput_;

            y2_[i] = y1_[i];
            y1_[i] = y;

            mid  += y * midGain_[i];
            side += y * sideGain_[i];
        }

        previousInput_ = input;
        side *= (double) width_;

        left  = (float) (level_ * ((double) left  + (double) amount_ * (mid + side)));
        right = (float) (level_ * ((double) right + (double) amount_ * (mid - side)));
    }

private:
    static constexpr double kPi          = 3.14159265358979323846;
    static constexpr double kLowestMode  = 58.0;
    static constexpr double kHighestMode = 3600.0;
    static constexpr double kSilence     = 1.0e-6;

    /** Lays the modes out up the spectrum and works out each one's filter. */
    void buildModes()
    {
        uint32_t state = 0x50494eu;
        const auto random = [&state] // 0..1, deterministic
        {
            state = state * 1664525u + 1013904223u;
            return (double) (state >> 8) / 16777216.0;
        };

        modeCount_ = 0;
        double hz  = kLowestMode;

        while (modeCount_ < kMaxModes && hz < std::min(kHighestMode, 0.45 * sampleRate_))
        {
            const auto i = (size_t) modeCount_;

            // Wood loses high frequencies faster, so higher modes die sooner:
            // roughly half a second at the bottom, a twentieth at the top.
            const double t60    = 0.45 * std::pow(kLowestMode / hz, 0.55);
            const double radius = std::pow(10.0, -3.0 / (t60 * sampleRate_));
            const double omega  = 2.0 * kPi * hz / sampleRate_;

            a1_[i] = 2.0 * radius * std::cos(omega);
            a2_[i] = -radius * radius;

            // Scaled so each mode peaks at the gain below whatever its decay
            // time: a resonator's peak grows with how long it rings, so
            // otherwise the lowest modes would drown out all the others.
            const std::complex<double> z = std::polar(1.0, -omega);
            b_[i] = std::abs(1.0 - a1_[i] * z - a2_[i] * z * z);

            const double sign  = random() < 0.5 ? -1.0 : 1.0;
            const double peak  = (0.6 + 0.4 * random()) / (1.0 + (hz / 2000.0) * (hz / 2000.0));
            const double left  = 0.3 + 0.7 * random();
            const double right = 0.3 + 0.7 * random();

            midGain_[i]  = sign * peak * 0.5 * (left + right);
            sideGain_[i] = sign * peak * 0.5 * (left - right);

            ++modeCount_;
            hz += (22.0 + 0.075 * hz) * (0.65 + 0.7 * random());
        }
    }

    /**
        Measures the board's average effect on level across the range a piano's
        energy sits in, so turning it up changes the tone and not the volume.

        The power of dry-plus-board is |1 + aM|² = 1 + 2a·Re(M) + a²|M|², so the
        two averages here are enough to level-match any amount without measuring
        again. The same reasoning as normaliseCabinetImpulse: a control that is
        also a volume control cannot be judged by ear.
    */
    void measureResponse()
    {
        constexpr int kPoints = 256;
        double real = 0.0, power = 0.0;

        for (int p = 0; p < kPoints; ++p)
        {
            const double hz = 55.0 * std::pow(2500.0 / 55.0, (double) p / (double) (kPoints - 1));
            const std::complex<double> z = std::polar(1.0, -2.0 * kPi * hz / sampleRate_);

            std::complex<double> sum = 0.0;
            for (int m = 0; m < modeCount_; ++m)
            {
                const auto i = (size_t) m;
                sum += midGain_[i] * b_[i] * z / (1.0 - a1_[i] * z - a2_[i] * z * z);
            }

            real  += sum.real();
            power += std::norm(sum);
        }

        meanReal_  = real / kPoints;
        meanPower_ = power / kPoints;
    }

    void updateLevel() noexcept
    {
        const double a = (double) amount_;
        level_ = 1.0 / std::sqrt(std::max(0.05, 1.0 + 2.0 * a * meanReal_ + a * a * meanPower_));
    }

    // Doubles, because a mode at 58Hz sits so close to the unit circle that a
    // float cannot place it accurately at high sample rates.
    std::array<double, kMaxModes> a1_ {}, a2_ {}, b_ {};
    std::array<double, kMaxModes> midGain_ {}, sideGain_ {};
    std::array<double, kMaxModes> y1_ {}, y2_ {};

    double sampleRate_    = 48000.0;
    double previousInput_ = 0.0;
    double meanReal_      = 0.0;
    double meanPower_     = 0.0;
    double level_         = 1.0;
    int    modeCount_     = 0;
    float  amount_        = 0.0f;
    float  width_         = 0.5f;
};

} // namespace looper::engine
