#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>

namespace looper::engine
{
/**
    Something wooden that strings drive, as a bank of its resonances: what a
    piano's Soundboard and a guitar's GuitarBody share. Each says where its
    resonances are, in buildModes().

    JUCE-free and allocation-free. Nothing here feeds back to the strings, so it
    cannot run away whatever they do.
*/
class ModalBody
{
public:
    static constexpr int kMaxModes = 40;

    void prepare(double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        modeCount_  = 0;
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

        left  = (float) (level_ * (dry_ * (double) left  + (double) amount_ * (mid + side)));
        right = (float) (level_ * (dry_ * (double) right + (double) amount_ * (mid - side)));
    }

protected:
    ModalBody()  = default;
    ~ModalBody() = default;

    /** Adds the modes, lowest first, with addMode(). */
    virtual void buildModes() = 0;

    /** One resonance at @p hz, dying away by 60dB in @p t60 seconds. @p peak is
        its strength and sign, and @p left and @p right how much of it each ear
        gets. */
    void addMode(double hz, double t60, double peak, double left, double right)
    {
        if (modeCount_ >= kMaxModes)
            return;
        const auto   i      = (size_t) modeCount_;
        const double radius = std::pow(10.0, -3.0 / (t60 * sampleRate_));
        const double omega  = 2.0 * kPi * hz / sampleRate_;

        a1_[i] = 2.0 * radius * std::cos(omega);
        a2_[i] = -radius * radius;

        // Scaled so each mode peaks at the gain below whatever its decay
        // time: a resonator's peak grows with how long it rings, so
        // otherwise the lowest modes would drown out all the others.
        const std::complex<double> z = std::polar(1.0, -omega);
        b_[i] = std::abs(1.0 - a1_[i] * z - a2_[i] * z * z);

        midGain_[i]  = peak * 0.5 * (left + right);
        sideGain_[i] = peak * 0.5 * (left - right);
        ++modeCount_;
    }

    /** Where the instrument's energy sits, which is where the level is matched. */
    double matchLowHz_ = 55.0, matchHighHz_ = 2500.0;

    /** How much of the bare strings is gone with the body all the way up. */
    double dryLoss_ = 0.0;

    double sampleRate_ = 48000.0;
    int    modeCount_  = 0;

private:
    static constexpr double kPi      = 3.14159265358979323846;
    static constexpr double kSilence = 1.0e-6;

    /**
        Measures the board's average effect on level across the range the
        instrument's energy sits in, so turning it up changes the tone and not the volume.

        The power of dry-plus-board is |d + aM|² = d² + 2da·Re(M) + a²|M|², so the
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
            const double hz = matchLowHz_ * std::pow(matchHighHz_ / matchLowHz_, (double) p / (double) (kPoints - 1));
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
        dry_   = 1.0 - dryLoss_ * a;
        level_ = 1.0 / std::sqrt(std::max(0.05, dry_ * dry_ + 2.0 * dry_ * a * meanReal_ + a * a * meanPower_));
    }

    // Doubles, because a mode at 58Hz sits so close to the unit circle that a
    // float cannot place it accurately at high sample rates.
    std::array<double, kMaxModes> a1_ {}, a2_ {}, b_ {};
    std::array<double, kMaxModes> midGain_ {}, sideGain_ {};
    std::array<double, kMaxModes> y1_ {}, y2_ {};

    double previousInput_ = 0.0;
    double meanReal_      = 0.0;
    double meanPower_     = 0.0;
    double level_         = 1.0;
    double dry_           = 1.0;
    float  amount_        = 0.0f;
    float  width_         = 0.5f;
};

} // namespace looper::engine
