#include <catch2/catch_test_macros.hpp>

#include <engine/GuitarString.h>
#include <engine/TwoPlaneString.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace looper::engine;

namespace
{
    constexpr double kSampleRate = 48000.0;

    /** Standard tuning, low to high. */
    constexpr double kOpenStrings[6] = { 82.4069, 110.0, 146.832, 195.998, 246.942, 329.628 };

    double fretted(double openHz, int fret) { return openHz * std::pow(2.0, fret / 12.0); }

    std::vector<float> render(GuitarString& string, double seconds)
    {
        const int n = (int) (seconds * kSampleRate);
        std::vector<float> out((size_t) n);
        for (int i = 0; i < n; ++i)
            out[(size_t) i] = string.process();
        return out;
    }

    /** Magnitude of one frequency, by direct correlation — a single DFT bin. */
    double magnitudeAt(const std::vector<float>& signal, double frequency, int from, int count)
    {
        double real = 0.0, imaginary = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double angle = 2.0 * M_PI * frequency * (double) i / kSampleRate;
            real      += signal[(size_t) (from + i)] * std::cos(angle);
            imaginary += signal[(size_t) (from + i)] * std::sin(angle);
        }
        return std::hypot(real, imaginary) / (double) count;
    }

    /** Finds the actual fundamental by searching for the strongest response
        near @p nominal, refining twice. Precise enough to resolve a couple of
        cents, which a plain autocorrelation peak is not at short periods. */
    double measurePitch(const std::vector<float>& signal, double nominal)
    {
        // A long window matters most for the low strings: at 82Hz a 0.4s
        // window is only ~33 cycles, and the peak search can't resolve a
        // fraction of a cent from that. Measured error on the open low E fell
        // from 1.2 cents to well under 0.5 simply by widening this, which is
        // how we know it was the measurement and not the string.
        const int from  = (int) (0.05 * kSampleRate); // past the pluck transient
        const int count = std::min((int) signal.size() - from, (int) (1.0 * kSampleRate));

        double best = nominal, span = 60.0, step = 3.0; // cents
        for (int pass = 0; pass < 3; ++pass)
        {
            double bestMag = -1.0, centre = best;
            for (double c = -span; c <= span; c += step)
            {
                const double candidate = centre * std::pow(2.0, c / 1200.0);
                const double mag       = magnitudeAt(signal, candidate, from, count);
                if (mag > bestMag) { bestMag = mag; best = candidate; }
            }
            span = step * 2.0;
            step /= 10.0;
        }
        return best;
    }

    double centsBetween(double measured, double target) { return 1200.0 * std::log2(measured / target); }

    /** Time for the signal to fall 60dB below its early peak. */
    double measureT60(const std::vector<float>& signal)
    {
        const int   window = (int) (0.02 * kSampleRate);
        auto rmsAt = [&](int from)
        {
            double sum = 0.0;
            for (int i = 0; i < window && from + i < (int) signal.size(); ++i)
                sum += (double) signal[(size_t) (from + i)] * signal[(size_t) (from + i)];
            return std::sqrt(sum / window);
        };

        const double reference = rmsAt(0);
        if (reference <= 0.0)
            return 0.0;

        for (int from = window; from + window < (int) signal.size(); from += window)
            if (rmsAt(from) < reference * 0.001)
                return (double) from / kSampleRate;

        return (double) signal.size() / kSampleRate; // never got there
    }
}

TEST_CASE("Every open string is in tune", "[engine][guitar]")
{
    for (double open : kOpenStrings)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setDecaySeconds(4.0);
        string.setFrequency(open);
        string.pluck(1.0f);

        const auto signal = render(string, 1.2);
        REQUIRE(std::abs(centsBetween(measurePitch(signal, open), open)) < 1.0);
    }
}

TEST_CASE("Tuning holds all the way up the neck", "[engine][guitar]")
{
    // The check that matters: an integer delay line is roughly fine down low
    // and drifts badly as the period shortens — about 19 cents sharp at the
    // 24th fret of the high E. Sweeping the whole range is what catches it.
    for (double open : kOpenStrings)
    {
        for (int fret : { 5, 12, 19, 24 })
        {
            const double target = fretted(open, fret);

            GuitarString string;
            string.prepare(kSampleRate);
            string.setDecaySeconds(4.0);
            string.setFrequency(target);
            string.pluck(1.0f);

            const auto   signal = render(string, 1.2);
            const double error  = centsBetween(measurePitch(signal, target), target);
            INFO("open " << open << "Hz, fret " << fret << ", target " << target
                         << "Hz, error " << error << " cents");
            // Measured under 0.35 cents everywhere; asserted at 1.0 to leave
            // room for the stiffness/dispersion model still to come, which
            // legitimately shifts the fundamental a little. An integer delay
            // line fails this at fret 5 (-3.1 cents) and gets worse upward,
            // which is the regression this exists to catch.
            REQUIRE(std::abs(error) < 1.0);
        }
    }
}

TEST_CASE("Decay time follows the requested T60", "[engine][guitar]")
{
    GuitarString string;
    string.prepare(kSampleRate);
    string.setFrequency(110.0);
    string.setDecaySeconds(1.0);
    string.pluck(1.0f);

    const double measured = measureT60(render(string, 3.0));
    INFO("measured T60 " << measured << "s");
    REQUIRE(measured > 0.6);
    REQUIRE(measured < 1.6);
}

TEST_CASE("Decay time holds across the pitch range", "[engine][guitar]")
{
    // Without pitch compensation a fixed loop coefficient makes high notes die
    // far too fast, because they go round the loop more often per second. Two
    // octaves apart with the same requested T60 must decay at similar rates.
    double measured[2] = { 0.0, 0.0 };
    const double pitches[2] = { 82.41, 329.63 };

    for (int i = 0; i < 2; ++i)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(pitches[i]);
        string.setDecaySeconds(2.0);
        string.pluck(1.0f);
        measured[i] = measureT60(render(string, 5.0));
    }

    INFO("low " << measured[0] << "s, high " << measured[1] << "s");
    REQUIRE(measured[0] > 1.0);
    REQUIRE(measured[1] > 1.0);
    REQUIRE(std::abs(measured[0] - measured[1]) < 1.2);
}

TEST_CASE("A string never grows in amplitude", "[engine][guitar]")
{
    // Loop gain is < 1 by construction, but a filter or interpolator with gain
    // above unity anywhere would still let it run away — and a self-oscillating
    // string is a stuck note that only a restart clears.
    for (double frequency : { 82.41, 220.0, 880.0, 1318.51 })
    {
        for (double decay : { 0.5, 5.0, 30.0 })
        {
            GuitarString string;
            string.prepare(kSampleRate);
            string.setFrequency(frequency);
            string.setDecaySeconds(decay);
            string.setBrightness(1.0f); // least damping: the worst case
            string.pluck(1.0f);

            const auto signal = render(string, 10.0);

            float early = 0.0f, late = 0.0f;
            for (int i = 0; i < (int) (0.1 * kSampleRate); ++i)
                early = std::max(early, std::abs(signal[(size_t) i]));
            for (int i = (int) (9.0 * kSampleRate); i < (int) signal.size(); ++i)
                late = std::max(late, std::abs(signal[(size_t) i]));

            INFO("f " << frequency << "Hz, decay " << decay << "s");
            REQUIRE(late <= early);
            REQUIRE(std::isfinite(late));
        }
    }
}

TEST_CASE("A pluck produces sound and eventually retires", "[engine][guitar]")
{
    GuitarString string;
    string.prepare(kSampleRate);
    string.setFrequency(146.83);
    string.setDecaySeconds(0.4);

    REQUIRE_FALSE(string.isRinging()); // silent until plucked

    string.pluck(1.0f);
    const auto signal = render(string, 0.2);

    float peak = 0.0f;
    for (float sample : signal)
        peak = std::max(peak, std::abs(sample));
    REQUIRE(peak > 0.01f);

    render(string, 4.0);
    REQUIRE_FALSE(string.isRinging()); // and the voice can be reclaimed
}

TEST_CASE("Muting shortens the decay", "[engine][guitar]")
{
    auto decayWithMute = [](float mute)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(110.0);
        string.setDecaySeconds(3.0);
        string.mute(mute);
        string.pluck(1.0f);
        return measureT60(render(string, 4.0));
    };

    REQUIRE(decayWithMute(0.8f) < decayWithMute(0.0f));
}

TEST_CASE("Pick position changes the tone without changing the pitch", "[engine][guitar]")
{
    // The comb is meant to colour the excitation, not detune the string — an
    // easy thing to get wrong by folding it into the loop instead.
    auto pluckAt = [](float position)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(196.0);
        string.setDecaySeconds(3.0);
        string.setPickPosition(position);
        string.pluck(1.0f);
        return render(string, 1.2);
    };

    const auto nearBridge = pluckAt(0.05f);
    const auto atMiddle   = pluckAt(0.5f);

    REQUIRE(std::abs(centsBetween(measurePitch(nearBridge, 196.0), 196.0)) < 2.0);
    REQUIRE(std::abs(centsBetween(measurePitch(atMiddle, 196.0), 196.0)) < 2.0);

    // Plucking at the middle suppresses the even harmonics; near the bridge
    // keeps them. The second harmonic is where that shows most clearly.
    const int from = (int) (0.02 * kSampleRate), count = (int) (0.3 * kSampleRate);
    REQUIRE(magnitudeAt(atMiddle, 392.0, from, count) < magnitudeAt(nearBridge, 392.0, from, count));
}

// --- Phase 1: dynamics and coupling (see docs/PLAN.md §33) ----------------

namespace
{
    /** Energy above @p frequency relative to the fundamental — a crude but
        sufficient brightness figure. Normalised by the fundamental so a louder
        note isn't mistaken for a brighter one, which is the entire distinction
        being measured here. */
    double brightnessRatio(const std::vector<float>& signal, double /*fundamental*/)
    {
        // Measured across the *attack*, not the tail. The excitation's
        // spectrum is what velocity shapes, and the loop's damping filter
        // washes that difference out within a few hundred milliseconds — so a
        // window starting at 10ms and running for 250ms measures the loop
        // filter, not the pick, and reports almost no difference at all.
        const int count = (int) (0.03 * kSampleRate);

        // High-frequency content as the energy of the first difference,
        // normalised by the signal's own energy: a first difference is a
        // 6dB/oct highpass, so this rises with brightness and is blind to how
        // loud the note is — which is the whole distinction under test.
        double high  = 0.0;
        double total = 0.0;

        for (int i = 1; i < count; ++i)
        {
            const double difference = (double) signal[(size_t) i] - (double) signal[(size_t) (i - 1)];
            high  += difference * difference;
            total += (double) signal[(size_t) i] * (double) signal[(size_t) i];
        }

        return total > 0.0 ? high / total : 0.0;
    }

    std::vector<float> pluckAtVelocity(float velocity, float sensitivity)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(146.832);
        string.setDecaySeconds(3.0);
        string.setVelocitySensitivity(sensitivity);
        string.pluck(velocity);
        return render(string, 0.4);
    }
}

TEST_CASE("Picking harder is brighter, not just louder", "[engine][guitar]")
{
    // Velocity used to scale amplitude and nothing else, so every note in a
    // part had an identical spectrum — most of why a programmed guitar sounds
    // machine-gunned.
    const double soft = brightnessRatio(pluckAtVelocity(0.35f, 0.5f), 146.832);
    const double hard = brightnessRatio(pluckAtVelocity(1.0f,  0.5f), 146.832);

    INFO("soft " << soft << " hard " << hard);
    REQUIRE(hard > soft * 1.1);
}

TEST_CASE("Velocity sensitivity of zero restores the old behaviour",
          "[engine][guitar]")
{
    // The escape hatch, and the reason this could be added without retuning
    // every part already written.
    const double soft = brightnessRatio(pluckAtVelocity(0.35f, 0.0f), 146.832);
    const double hard = brightnessRatio(pluckAtVelocity(1.0f,  0.0f), 146.832);

    REQUIRE(std::abs(hard - soft) < soft * 0.02);
}

TEST_CASE("A note at the reference velocity is unaffected by sensitivity",
          "[engine][guitar]")
{
    // The mapping is a deviation from kReferenceVelocity, so a note there is
    // excited exactly as it was before velocity affected timbre at all —
    // which is what keeps existing parts sounding as written.
    const auto without = pluckAtVelocity(GuitarString::kReferenceVelocity, 0.0f);
    const auto with    = pluckAtVelocity(GuitarString::kReferenceVelocity, 1.0f);

    REQUIRE(without.size() == with.size());
    for (size_t i = 0; i < without.size(); ++i)
        REQUIRE(without[i] == with[i]);
}

TEST_CASE("Bridge coupling makes an untouched string ring", "[engine][guitar]")
{
    // Sympathetic resonance: the point of coupling, and what makes a chord
    // bloom rather than stack up as six independent notes.
    GuitarString struck;
    struck.prepare(kSampleRate);
    struck.setFrequency(146.832);
    struck.setDecaySeconds(3.0);

    GuitarString neighbour;
    neighbour.prepare(kSampleRate);
    neighbour.setFrequency(195.998);
    neighbour.setDecaySeconds(3.0);

    REQUIRE_FALSE(neighbour.isRinging());

    struck.pluck(1.0f);

    double neighbourEnergy = 0.0;
    for (int i = 0; i < (int) (0.5 * kSampleRate); ++i)
    {
        const float bridge = struck.process();
        const float voice  = neighbour.process();

        neighbour.couple(bridge * 0.03f);
        neighbourEnergy += (double) voice * (double) voice;
    }

    REQUIRE(neighbourEnergy > 0.0);
    REQUIRE(neighbour.isRinging());
}

TEST_CASE("With no coupling the neighbour stays silent", "[engine][guitar]")
{
    // The control for the test above: without the injection there is no path
    // between two strings at all, so any energy would be a bug elsewhere.
    GuitarString struck;
    struck.prepare(kSampleRate);
    struck.setFrequency(146.832);
    struck.pluck(1.0f);

    GuitarString neighbour;
    neighbour.prepare(kSampleRate);
    neighbour.setFrequency(195.998);

    double neighbourEnergy = 0.0;
    for (int i = 0; i < (int) (0.5 * kSampleRate); ++i)
    {
        struck.process();
        const float voice = neighbour.process();
        neighbourEnergy += (double) voice * (double) voice;
    }

    REQUIRE(neighbourEnergy == 0.0);
}

TEST_CASE("A coupled pair cannot grow without bound", "[engine][guitar]")
{
    // Coupling is a feedback path between strings, so the existing "no string
    // may grow" guarantee has to hold at the coupled setting too — this is the
    // property that would fail catastrophically rather than subtly.
    GuitarString a, b;
    for (auto* string : { &a, &b })
    {
        string->prepare(kSampleRate);
        string->setDecaySeconds(30.0); // the least damped setting available
        string->setBrightness(1.0f);   // and the least lossy loop filter
    }
    a.setFrequency(82.4069);
    b.setFrequency(110.0);

    a.pluck(1.0f);
    b.pluck(1.0f);

    float peakEarly = 0.0f;
    float peakLate  = 0.0f;
    const int total = (int) (20.0 * kSampleRate);

    for (int i = 0; i < total; ++i)
    {
        const float va = a.process();
        const float vb = b.process();

        // Well above what GuitarNode ever applies (kMaxCoupling = 0.03), so
        // this is a margin check rather than a check of the exact setting.
        const float bridge = (va + vb) * 0.05f;
        a.couple(bridge);
        b.couple(bridge);

        const float magnitude = std::max(std::abs(va), std::abs(vb));
        if (i < (int) (0.5 * kSampleRate))
            peakEarly = std::max(peakEarly, magnitude);
        if (i > total - (int) (0.5 * kSampleRate))
            peakLate = std::max(peakLate, magnitude);
    }

    INFO("early " << peakEarly << " late " << peakLate);
    REQUIRE(std::isfinite(peakLate));
    REQUIRE(peakLate < peakEarly);
}

// --- Phase 2: string stiffness (see docs/PLAN.md §33) ---------------------

namespace
{
    std::vector<float> pluckWithStiffness(double frequency, float stiffness)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(frequency);
        string.setDecaySeconds(4.0);
        string.setBrightness(0.95f); // keep the upper partials alive to measure
        string.setStiffness(stiffness);
        string.pluck(1.0f);
        return render(string, 1.0);
    }

    /** How sharp partial @p n is, in cents, relative to where an ideal string
        would put it. */
    double partialStretchCents(const std::vector<float>& signal, double fundamental, int n)
    {
        const double ideal    = fundamental * n;
        const double measured = measurePitch(signal, ideal);
        return centsBetween(measured, ideal);
    }
}

TEST_CASE("A stiff string stretches its partials sharp", "[engine][guitar]")
{
    // The defining property of stiffness, and what a plain waveguide cannot
    // produce: partial n sits above n times the fundamental, further out the
    // higher it is.
    const auto stiff = pluckWithStiffness(110.0, 0.8f);

    const double fourth = partialStretchCents(stiff, 110.0, 4);
    const double eighth = partialStretchCents(stiff, 110.0, 8);

    INFO("4th " << fourth << " cents, 8th " << eighth << " cents");
    REQUIRE(eighth > 2.0);        // genuinely sharp, not rounding
    REQUIRE(eighth > fourth);     // and progressively so
}

TEST_CASE("An ideal string keeps its partials harmonic", "[engine][guitar]")
{
    // The control: at stiffness 0 the waveguide is exactly as harmonic as it
    // has always been, so this feature is opt-in rather than a retune.
    const auto ideal = pluckWithStiffness(110.0, 0.0f);

    REQUIRE(std::abs(partialStretchCents(ideal, 110.0, 4)) < 2.0);
    REQUIRE(std::abs(partialStretchCents(ideal, 110.0, 8)) < 2.0);
}

TEST_CASE("Stiffness does not detune the string", "[engine][guitar]")
{
    // The allpass cascade delays the fundamental as well, and without taking
    // that back out of the delay line the whole string plays flat — badly, at
    // four sections. This is the check that the compensation is right, and it
    // holds to the same 2 cents every other tuning claim here does.
    for (float stiffness : { 0.0f, 0.25f, 0.5f, 1.0f })
    {
        for (double openHz : kOpenStrings)
        {
            for (int fret : { 0, 7, 12, 19 })
            {
                const double target = fretted(openHz, fret);
                const auto   signal = pluckWithStiffness(target, stiffness);

                INFO("stiffness " << stiffness << " at " << target << " Hz");
                REQUIRE(std::abs(centsBetween(measurePitch(signal, target), target)) < 2.0);
            }
        }
    }
}

TEST_CASE("A stiff string still decays", "[engine][guitar]")
{
    // An allpass is unity-gain, so it cannot add energy — but it is inside the
    // feedback loop, and "cannot in theory" is exactly the kind of claim worth
    // measuring once.
    const auto stiff = pluckWithStiffness(82.4069, 1.0f);

    const int window = (int) (0.1 * kSampleRate);
    double early = 0.0, late = 0.0;
    for (int i = 0; i < window; ++i)
    {
        early = std::max(early, (double) std::abs(stiff[(size_t) i]));
        late  = std::max(late,  (double) std::abs(stiff[stiff.size() - 1 - (size_t) i]));
    }

    REQUIRE(std::isfinite(late));
    REQUIRE(late < early);
}

// --- Piano step 1: hammer excitation (see docs/PLAN.md §34) ---------------

namespace
{
    std::vector<float> strikeAt(float velocity, float hardness, double frequency = 220.0)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setFrequency(frequency);
        string.setDecaySeconds(6.0);
        string.setBrightness(0.9f);
        string.setPickPosition(0.125f); // a piano's strike point: an eighth along
        string.setHammerHardness(hardness);
        string.strike(velocity);
        return render(string, 0.5);
    }
}

TEST_CASE("A harder blow is brighter, not just louder", "[engine][piano]")
{
    // The defining property of a hammer, and the whole dynamic range of a
    // piano: harder playing compresses the felt, the hammer leaves sooner, and
    // the string keeps far more high-frequency energy. Unlike a pluck, this is
    // intrinsic — there is no sensitivity control to switch it off, because a
    // hammer that ignored velocity would not be a hammer.
    const double soft = brightnessRatio(strikeAt(0.2f, 0.5f), 220.0);
    const double hard = brightnessRatio(strikeAt(1.0f, 0.5f), 220.0);

    INFO("soft " << soft << " hard " << hard);
    REQUIRE(hard > soft * 1.2);
}

TEST_CASE("Harder felt is brighter at the same blow", "[engine][piano]")
{
    // Which is why a brightly voiced piano sounds bright even played gently.
    const double worn   = brightnessRatio(strikeAt(0.6f, 0.0f), 220.0);
    const double voiced = brightnessRatio(strikeAt(0.6f, 1.0f), 220.0);

    INFO("worn " << worn << " voiced " << voiced);
    REQUIRE(voiced > worn * 1.2);
}

TEST_CASE("A struck string sounds and then decays", "[engine][piano]")
{
    const auto signal = strikeAt(0.8f, 0.5f);

    const int window = (int) (0.05 * kSampleRate);
    double early = 0.0, late = 0.0;
    for (int i = 0; i < window; ++i)
    {
        early = std::max(early, (double) std::abs(signal[(size_t) i]));
        late  = std::max(late,  (double) std::abs(signal[signal.size() - 1 - (size_t) i]));
    }

    REQUIRE(early > 0.01);
    REQUIRE(late < early);
}

TEST_CASE("A strike leaves no DC thump", "[engine][piano]")
{
    // A hammer's force pulse is one-sided and therefore full of DC, and the
    // loop filter has unity gain at DC by design — so an offset would sit in
    // the string and decay only as slowly as the note itself, heard as a thump
    // under every key. The strike-position comb differences it away; this is
    // the check that it really does.
    const auto signal = strikeAt(1.0f, 1.0f);

    double sum = 0.0;
    double peak = 0.0;
    for (float sample : signal)
    {
        sum  += (double) sample;
        peak  = std::max(peak, (double) std::abs(sample));
    }

    const double mean = sum / (double) signal.size();
    REQUIRE(peak > 0.01);
    REQUIRE(std::abs(mean) < peak * 0.02);
}

TEST_CASE("Striking does not detune the string", "[engine][piano]")
{
    // A different excitation must not move the pitch — the loop decides that,
    // and this is the same 2 cents every other tuning claim here holds to.
    for (double openHz : kOpenStrings)
    {
        for (int fret : { 0, 12 })
        {
            const double target = fretted(openHz, fret);
            const auto   signal = strikeAt(0.8f, 0.5f, target);

            INFO("struck at " << target << " Hz");
            REQUIRE(std::abs(centsBetween(measurePitch(signal, target), target)) < 2.0);
        }
    }
}

TEST_CASE("A hammer does not sound like a pick", "[engine][piano]")
{
    // They are different excitations of the same string, so the notes must
    // differ — otherwise the whole distinction is decorative.
    GuitarString plucked;
    plucked.prepare(kSampleRate);
    plucked.setFrequency(220.0);
    plucked.setDecaySeconds(6.0);
    plucked.setBrightness(0.9f);
    plucked.setPickPosition(0.125f);
    plucked.pluck(0.8f);
    const auto pluckedSignal = render(plucked, 0.5);

    const auto struckSignal = strikeAt(0.8f, 0.5f);

    double difference = 0.0;
    for (size_t i = 0; i < struckSignal.size(); ++i)
        difference += std::abs(struckSignal[i] - pluckedSignal[i]);

    REQUIRE(difference > 1.0);
}

namespace
{
    /** Bends @p string to @p semitones the way GuitarNode does: easing, in
        pieces of sixteen samples. */
    std::vector<float> bendTo(GuitarString& string, double& bend, double semitones, double seconds)
    {
        std::vector<float> out;
        for (int done = 0; done < (int) (seconds * kSampleRate); done += 16)
        {
            bend += (semitones - bend) * (1.0 - std::exp(-16.0 / (0.012 * kSampleRate)));
            string.setBend(std::exp2(bend / 12.0), 16);
            for (int i = 0; i < 16; ++i)
                out.push_back(string.process());
        }
        return out;
    }

    /** The largest corner in the wave: what a click is, and a dull string isn't. */
    double sharpestCorner(const std::vector<float>& signal)
    {
        double worst = 0.0;
        for (size_t i = 2; i < signal.size(); ++i)
            worst = std::max(worst, std::abs((double) signal[i] - 2.0 * signal[i - 1] + signal[i - 2]));
        return worst;
    }
}

TEST_CASE("A bent string is in tune where it arrives, and when let back", "[engine][guitar]")
{
    for (double open : kOpenStrings)
        for (float stiffness : { 0.0f, 1.0f })
            for (double semitones : { 2.0, 1.0, -2.0 })
            {
                GuitarString string;
                string.prepare(kSampleRate);
                string.setDecaySeconds(8.0);
                string.setStiffness(stiffness);
                const double fret7 = fretted(open, 7);
                string.setFrequency(fret7);
                string.pluck(1.0f);
                render(string, 0.2);

                double bend = 0.0;
                bendTo(string, bend, semitones, 0.2);
                const double target = fret7 * std::exp2(semitones / 12.0);
                INFO("open " << open << " stiffness " << stiffness << " bend " << semitones);
                REQUIRE(std::abs(centsBetween(measurePitch(render(string, 1.2), target), target)) < 1.5);

                bendTo(string, bend, 0.0, 0.2);
                REQUIRE(std::abs(centsBetween(measurePitch(render(string, 1.2), fret7), fret7)) < 1.5);
            }
}

TEST_CASE("A bend does not click", "[engine][guitar]")
{
    for (double open : kOpenStrings)
        for (float stiffness : { 0.0f, 1.0f })
        {
            GuitarString string;
            string.prepare(kSampleRate);
            string.setDecaySeconds(8.0);
            string.setBrightness(0.1f);
            string.setStiffness(stiffness);
            string.setFrequency(open);
            string.pluck(1.0f);
            render(string, 1.0); // long enough for a dull string to go smooth

            const double still = sharpestCorner(render(string, 0.2));
            double       bend  = 0.0;
            const double up    = sharpestCorner(bendTo(string, bend, 2.0, 0.2));
            const double down  = sharpestCorner(bendTo(string, bend, -2.0, 0.2));
            INFO("open " << open << " stiffness " << stiffness << " still " << still << " up " << up
                         << " down " << down);
            REQUIRE(up < 1.6 * still);
            REQUIRE(down < 1.6 * still);
        }
}

TEST_CASE("Bending back and forth never adds energy", "[engine][guitar]")
{
    GuitarString string;
    string.prepare(kSampleRate);
    string.setDecaySeconds(30.0);
    string.setBrightness(1.0f);
    string.setStiffness(1.0f);
    string.setFrequency(kOpenStrings[2]);
    string.pluck(1.0f);

    const auto peakOf = [](const std::vector<float>& signal)
    {
        float peak = 0.0f;
        for (float x : signal)
            peak = std::max(peak, std::abs(x));
        return peak;
    };

    const float start = peakOf(render(string, 0.2));
    double      bend  = 0.0;
    for (int i = 0; i < 100; ++i)
    {
        const float now = peakOf(bendTo(string, bend, i % 2 == 0 ? 2.0 : -2.0, 0.05));
        REQUIRE(std::isfinite(now));
        REQUIRE(now < 1.3f * start);
    }
}

TEST_CASE("A string that is never bent sounds exactly as it did", "[engine][guitar]")
{
    GuitarString plain, touched;
    for (auto* string : { &plain, &touched })
    {
        string->prepare(kSampleRate);
        string->setStiffness(0.4f);
        string->setFrequency(146.832);
    }
    touched.setBend(1.0, 0);
    plain.pluck(0.8f);
    touched.pluck(0.8f);
    REQUIRE(render(plain, 0.5) == render(touched, 0.5));
}

namespace
{
    GuitarString pickedString(double hz, bool natural, float hardness = 0.6f)
    {
        GuitarString string;
        string.prepare(kSampleRate);
        string.setNaturalPick(natural);
        string.setDecaySeconds(3.0);
        string.setBrightness(0.7f);
        string.setPickHardness(hardness);
        string.setPickPosition(0.22f);
        string.setFrequency(hz);
        return string;
    }

    double rmsOf(const std::vector<float>& signal, size_t from, size_t count)
    {
        double sum = 0.0;
        for (size_t i = from; i < from + count; ++i)
            sum += (double) signal[i] * signal[i];
        return std::sqrt(sum / (double) count);
    }

    double sharpestCorner(const std::vector<float>& signal, size_t from, size_t to)
    {
        double worst = 0.0;
        for (size_t i = from + 1; i + 1 < to; ++i)
            worst = std::max(worst, (double) std::abs(signal[i + 1] - 2.0f * signal[i] + signal[i - 1]));
        return worst;
    }
}

TEST_CASE("The same note picked again has the same tone", "[engine][guitar]")
{
    for (const double hz : { 65.41, 82.41, 146.83, 329.63, 659.26 })
    {
        auto natural = pickedString(hz, true), burst = pickedString(hz, false);

        // The widest swing of the first three harmonics over a run of strokes.
        const auto spread = [hz](GuitarString& string)
        {
            double lowest[3] { 1.0e9, 1.0e9, 1.0e9 }, highest[3] {};
            for (int stroke = 0; stroke < 12; ++stroke)
            {
                string.pluck(0.8f);
                const auto note = render(string, 0.3);
                for (int h = 0; h < 3; ++h)
                {
                    const double level = magnitudeAt(note, hz * (h + 1), 2400, 9600);
                    lowest[h]  = std::min(lowest[h], level);
                    highest[h] = std::max(highest[h], level);
                }
            }
            double worst = 0.0;
            for (int h = 0; h < 3; ++h)
                worst = std::max(worst, 20.0 * std::log10(highest[h] / lowest[h]));
            return worst;
        };

        INFO(hz << "Hz");
        const double now = spread(natural);
        CHECK(now < 5.0);
        CHECK(now > 0.05); // alike, not identical
        CHECK(spread(burst) > 10.0);
    }
}

TEST_CASE("A natural pick is as loud as the noise burst was on average", "[engine][guitar]")
{
    for (const float hardness : { 0.25f, 0.6f, 0.95f })
        for (const double hz : { 82.41, 146.83, 329.63, 659.26 })
        {
            auto   natural = pickedString(hz, true, hardness), burst = pickedString(hz, false, hardness);
            double levels[2] {};
            for (int stroke = 0; stroke < 24; ++stroke)
            {
                natural.pluck(0.8f);
                burst.pluck(0.8f);
                const auto a = render(natural, 0.5), b = render(burst, 0.5);
                levels[0] += rmsOf(a, 0, a.size());
                levels[1] += rmsOf(b, 0, b.size());
            }
            INFO(hz << "Hz, hardness " << hardness);
            CHECK(std::abs(20.0 * std::log10(levels[0] / levels[1])) < 3.0);
        }
}

TEST_CASE("A natural pick is in tune, brighter when harder, and leaves no DC", "[engine][guitar]")
{
    for (const double hz : { 82.41, 196.0, 329.63, 880.0 })
    {
        auto string = pickedString(hz, true);
        string.pluck(0.8f);
        INFO(hz << "Hz");
        CHECK(std::abs(centsBetween(measurePitch(render(string, 1.2), hz), hz)) < 3.0);
    }

    double brightness[2] {};
    for (const int hard : { 0, 1 })
    {
        auto string = pickedString(110.0, true, hard == 1 ? 0.9f : 0.2f);
        string.pluck(0.8f);
        const auto note = render(string, 0.5);
        brightness[hard] = magnitudeAt(note, 1760.0, 1000, 9600) / magnitudeAt(note, 110.0, 1000, 9600);

        double sum = 0.0;
        for (const float sample : note)
            sum += sample;
        CHECK(std::abs(sum / (double) note.size()) < 0.01);
    }
    CHECK(brightness[1] > 2.0 * brightness[0]);
}

TEST_CASE("Picking a ringing string does not cut it off with a step", "[engine][guitar]")
{
    // Soft and dull, so that a step would have nothing to hide behind.
    double steps[2] {};
    for (const int natural : { 0, 1 })
        for (int length = 9000; length < 9400; length += 37) // wherever in its swing it is caught
        {
            auto string = pickedString(110.0, natural == 1, 0.0f);
            string.setBrightness(0.2f);
            string.pluck(0.8f);
            float last = 0.0f;
            for (int i = 0; i < length; ++i)
                last = string.process();
            string.pluck(0.1f);
            steps[natural] = std::max(steps[natural], (double) std::abs(string.process() - last));
        }
    CHECK(steps[1] < 0.01);
    CHECK(steps[0] > 4.0 * steps[1]);
}

TEST_CASE("A hammer-on sounds late in a note, in tune, and softer than a pick", "[engine][guitar]")
{
    auto string = pickedString(110.0, true);
    string.pluck(0.8f);
    const auto picked = render(string, 2.0); // most of the way gone
    const auto before = rmsOf(picked, picked.size() - 4800, 4800);
    string.refret(130.81, 0.8f);
    const auto hammered = render(string, 1.2);

    CHECK(rmsOf(hammered, 2400, 4800) > 2.0 * before);
    CHECK(rmsOf(hammered, 0, 4800) < 0.6 * rmsOf(picked, 0, 4800));
    CHECK(std::abs(centsBetween(measurePitch(hammered, 130.81), 130.81)) < 3.0);
}

TEST_CASE("Moving a ringing string to a new pitch does not click", "[engine][guitar]")
{
    for (const double to : { 98.0, 123.47, 130.81, 220.0 })
    {
        auto string = pickedString(110.0, true, 0.2f);
        string.setBrightness(0.3f);
        string.setStiffness(0.4f);
        string.pluck(0.8f);
        auto       note  = render(string, 0.5);
        const auto moved = note.size();
        string.refret(to, 0.0f); // the move alone, without the finger
        const auto rest = render(string, 0.5);
        note.insert(note.end(), rest.begin(), rest.end());

        INFO("to " << to << "Hz");
        // Against the string's own motion, which sharpens with the square of
        // the pitch. Jumping the length was up to 20 times it.
        const double ratio = std::max(1.0, to / 110.0);
        const double own   = sharpestCorner(note, moved - 4800, moved - 2);
        CHECK(sharpestCorner(note, moved - 2, moved + 2400) < 3.0 * own * ratio * ratio);
        CHECK(rmsOf(rest, 0, 4800) < 1.5 * rmsOf(note, moved - 4800, 4800)); // and adds nothing
    }
}

TEST_CASE("Hammering on for ever never adds up", "[engine][guitar]")
{
    auto  string = pickedString(110.0, true);
    float peak   = 0.0f;
    string.setDecaySeconds(12.0);
    string.pluck(1.0f);
    for (int i = 0; i < 200; ++i)
    {
        string.refret(i % 2 == 0 ? 123.47 : 110.0, 1.0f);
        for (const float sample : render(string, 0.05))
            peak = std::max(peak, std::abs(sample));
    }
    CHECK(peak < 4.0f);
}

namespace
{
    TwoPlaneString bloomingString(double hz, float bloom)
    {
        TwoPlaneString string;
        string.setBloom(bloom);
        string.prepare(kSampleRate);
        string.setNaturalPick(true);
        string.setDecaySeconds(3.0, false);
        string.setBrightness(0.7f);
        string.setPickHardness(0.6f);
        string.setPickPosition(0.22f);
        string.setFrequency(hz);
        return string;
    }

    std::vector<float> renderBoth(TwoPlaneString& string, double seconds)
    {
        std::vector<float> out((size_t) (seconds * kSampleRate));
        for (auto& sample : out)
            sample = string.process();
        return out;
    }

    double fallDb(const std::vector<float>& note, double from, double to)
    {
        const auto level = [&note](double at) { return rmsOf(note, (size_t) (at * kSampleRate), 9600); };
        return 20.0 * std::log10(level(from) / level(to));
    }
}

TEST_CASE("Without bloom a two-way string is exactly a string", "[engine][guitar]")
{
    auto one = pickedString(146.83, true);
    auto two = bloomingString(146.83, 0.0f);
    one.pluck(0.7f);
    two.pluck(0.7f);
    REQUIRE(render(one, 0.5) == renderBoth(two, 0.5));
}

TEST_CASE("Bloom makes a note settle fast and then hang on", "[engine][guitar]")
{
    for (const double hz : { 82.41, 196.0, 329.63 })
    {
        auto plain = bloomingString(hz, 0.0f), blooming = bloomingString(hz, 0.6f);
        plain.pluck(0.8f);
        blooming.pluck(0.8f);
        const auto a = renderBoth(plain, 3.0), b = renderBoth(blooming, 3.0);

        INFO(hz << "Hz");
        CHECK(std::abs(20.0 * std::log10(rmsOf(b, 0, 1200) / rmsOf(a, 0, 1200))) < 0.5); // the attack is as loud
        CHECK(fallDb(b, 0.0, 0.5) > fallDb(a, 0.0, 0.5) + 1.0);                          // settles faster
        CHECK(fallDb(b, 1.5, 2.5) < 0.8 * fallDb(a, 1.5, 2.5));                          // then lasts
        CHECK(std::abs(centsBetween(measurePitch(b, hz), hz)) < 3.0);
    }
}

TEST_CASE("A palm-muted or damped note does not bloom", "[engine][guitar]")
{
    auto open = bloomingString(82.41, 0.6f), muted = bloomingString(82.41, 0.6f), plain = bloomingString(82.41, 0.0f);
    for (auto* string : { &open, &muted, &plain })
        string->setDecaySeconds(0.18, string != &open);
    for (auto* string : { &open, &muted, &plain })
        string->pluck(0.8f);
    const auto a = renderBoth(open, 0.4), b = renderBoth(muted, 0.4), c = renderBoth(plain, 0.4);
    CHECK(rmsOf(a, 9600, 4800) > 2.0 * rmsOf(b, 9600, 4800));
    CHECK(rmsOf(b, 9600, 4800) < 1.3 * rmsOf(c, 9600, 4800));
}

TEST_CASE("Bringing in bloom under a ringing note does not click or let out an old one", "[engine][guitar]")
{
    auto string = bloomingString(110.0, 0.0f);
    string.pluck(1.0f);
    auto       note = renderBoth(string, 1.0);
    const auto from = note.size();
    string.setBloom(1.0f);
    const auto rest = renderBoth(string, 0.5);
    note.insert(note.end(), rest.begin(), rest.end());
    CHECK(sharpestCorner(note, from - 2, note.size()) < 1.5 * sharpestCorner(note, from - 4800, from - 2));
    CHECK(rmsOf(rest, 0, 4800) < 1.05 * rmsOf(note, from - 4800, 4800));
}

TEST_CASE("The first note after bloom is turned on already blooms", "[engine][guitar]")
{
    auto late = bloomingString(196.0, 0.0f), always = bloomingString(196.0, 0.6f);
    late.setBloom(0.6f);
    late.setDecaySeconds(3.0, false);
    late.pluck(0.8f);
    always.pluck(0.8f);
    const auto a = renderBoth(late, 2.0), b = renderBoth(always, 2.0);
    CHECK(std::abs(20.0 * std::log10(rmsOf(a, 72000, 9600) / rmsOf(b, 72000, 9600))) < 0.1);
}
