#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "engine/StateVariableFilter.h"

namespace looper::engine
{
/**
    Modelled drums and cymbals: the built-in kits' sounds.

    DrumSynth.h makes one recording of each drum, and playing it louder is only
    ever turning it up. A real drum differs in two ways that matter more than
    how good any single hit is: hitting it harder makes it *brighter*, and no
    two hits are the same. So each sound here is rendered as a set — several
    strengths, several takes of each — and DrumKitNode picks one per hit.

    Drums are a struck membrane: a handful of inharmonic modes whose upper ones
    die first, struck by something soft or hard for a finite time. How long the
    stick stays in contact is what sets the brightness (a short contact excites
    high modes, a long one cannot), and it shortens as the blow gets harder.

    Cymbals are a plate: hundreds of modes, evenly spread in frequency, far too
    many to hear as pitches. Rendered in groups of neighbours, so the strengths
    of one take are different mixes of the same groups rather than each paying
    for every mode again.

    Rendered ahead of time on the message thread, not per sample while playing:
    a one-shot has nothing to react to once struck, so there is nothing to gain
    from doing it live. JUCE-free, and with its own random generator because the
    standard distributions give different numbers on different platforms.
*/
enum class DrumModelKind
{
    Kick, Snare, Tom, Clap, Cymbal,
    Rimshot,   // stick on the head and the rim at once
    SideStick, // the stick laid across the drum, its butt knocked on the rim
    Bell,      // the raised middle of a ride
    Brush,     // wires tapped on a drum; `attack` is the wires, `noise` the snare's own
    Sweep      // wires drawn across it
};

/** Whether @p kind is a plate, rendered as one. */
inline constexpr bool isCymbalKind(DrumModelKind kind) noexcept
{
    return kind == DrumModelKind::Cymbal || kind == DrumModelKind::Bell;
}

struct DrumModelSpec
{
    const char*   id;       // saved in projects; never rename or reuse one
    const char*   name;     // shown in the kit editor
    DrumModelKind kind;

    float hz;               // drum fundamental, or a cymbal's lowest mode
    float decaySeconds;     // of the fundamental, or of a cymbal's low modes
    float glide;            // how far sharp a hard hit starts, as a fraction
    float attack;           // level of the stick or beater
    float brightness;       // 0..1
    float noise;            // snare wires, or a cymbal's wash
    float noiseSeconds;
    float room;             // 0..1, how much of the room is heard
    float drive;            // 1 = clean
    float level;            // trims sounds against each other
    int   chokeGroup;       // 0 = none; hits in a group silence each other
    unsigned seed;
};

inline constexpr int kDrumModelSampleRate = 48000;

/** Sounds in one choke group: every hat of every kit. */
inline constexpr int kHatChokeGroup = 1;

inline const std::vector<DrumModelSpec>& drumModelSpecs()
{
    using K = DrumModelKind;
    static const std::vector<DrumModelSpec> specs {
        // id                    name                    kind       hz      decay   glide  attack bright noise  n.sec  room   drive  level  choke           seed
        // Studio: a dry-ish acoustic kit.
        { "studio-kick",          "Studio Kick",          K::Kick,   56.0f,  0.16f,  0.45f, 0.55f, 0.50f, 0.10f, 0.05f, 0.10f, 2.00f, 1.00f, 0,              11 },
        { "studio-snare",         "Studio Snare",         K::Snare,  190.0f, 0.11f,  0.06f, 0.50f, 0.60f, 1.00f, 0.13f, 0.18f, 1.50f, 1.00f, 0,              12 },
        { "studio-hat",           "Studio Hat",           K::Cymbal, 420.0f, 0.045f, 0.00f, 0.50f, 0.90f, 0.50f, 0.03f, 0.06f, 1.00f, 0.85f, kHatChokeGroup, 13 },
        { "studio-open-hat",      "Studio Open Hat",      K::Cymbal, 420.0f, 0.42f,  0.00f, 0.40f, 0.85f, 0.50f, 0.25f, 0.06f, 1.00f, 0.60f, kHatChokeGroup, 13 },
        { "studio-clap",          "Studio Clap",          K::Clap,   1250.0f,0.09f,  0.00f, 1.00f, 0.50f, 0.00f, 0.00f, 0.22f, 1.00f, 0.80f, 0,              14 },
        { "studio-low-tom",       "Studio Low Tom",       K::Tom,    82.0f,  0.25f,  0.16f, 0.35f, 0.50f, 0.05f, 0.06f, 0.16f, 1.50f, 0.90f, 0,              15 },
        { "studio-mid-tom",       "Studio Mid Tom",       K::Tom,    118.0f, 0.21f,  0.16f, 0.35f, 0.52f, 0.05f, 0.06f, 0.16f, 1.50f, 0.90f, 0,              16 },
        { "studio-high-tom",      "Studio High Tom",      K::Tom,    160.0f, 0.17f,  0.16f, 0.35f, 0.55f, 0.05f, 0.06f, 0.16f, 1.50f, 0.90f, 0,              17 },
        { "studio-crash",         "Studio Crash",         K::Cymbal, 260.0f, 1.10f,  0.00f, 0.25f, 0.65f, 0.80f, 0.45f, 0.10f, 1.00f, 0.75f, 0,              18 },
        { "studio-ride",          "Studio Ride",          K::Cymbal, 330.0f, 1.00f,  0.00f, 1.00f, 0.45f, 0.20f, 0.20f, 0.06f, 1.00f, 0.60f, 0,              19 },

        // Industrial: short, hard, overdriven.
        { "industrial-kick",      "Industrial Kick",      K::Kick,   50.0f,  0.17f,  1.10f, 0.95f, 0.85f, 0.20f, 0.05f, 0.10f, 5.00f, 1.00f, 0,              31 },
        { "industrial-snare",     "Industrial Snare",     K::Snare,  235.0f, 0.10f,  0.12f, 0.90f, 0.95f, 1.40f, 0.17f, 0.28f, 4.00f, 0.90f, 0,              32 },
        { "industrial-hat",       "Industrial Hat",       K::Cymbal, 900.0f, 0.028f, 0.00f, 0.90f, 1.00f, 0.60f, 0.02f, 0.04f, 2.00f, 0.85f, kHatChokeGroup, 33 },
        { "industrial-open-hat",  "Industrial Open Hat",  K::Cymbal, 900.0f, 0.30f,  0.00f, 0.70f, 1.00f, 0.70f, 0.18f, 0.08f, 2.00f, 0.60f, kHatChokeGroup, 33 },
        { "industrial-clap",      "Industrial Clap",      K::Clap,   1700.0f,0.07f,  0.00f, 1.00f, 0.90f, 0.00f, 0.00f, 0.30f, 3.50f, 0.70f, 0,              34 },
        { "industrial-low-tom",   "Industrial Low Tom",   K::Tom,    74.0f,  0.26f,  0.45f, 0.70f, 0.80f, 0.12f, 0.05f, 0.24f, 4.00f, 0.85f, 0,              35 },
        { "industrial-mid-tom",   "Industrial Mid Tom",   K::Tom,    108.0f, 0.22f,  0.45f, 0.70f, 0.80f, 0.12f, 0.05f, 0.24f, 4.00f, 0.85f, 0,              36 },
        { "industrial-high-tom",  "Industrial High Tom",  K::Tom,    152.0f, 0.18f,  0.45f, 0.70f, 0.80f, 0.12f, 0.05f, 0.24f, 4.00f, 0.85f, 0,              37 },
        { "industrial-crash",     "Industrial Crash",     K::Cymbal, 480.0f, 0.75f,  0.00f, 0.50f, 0.95f, 1.00f, 0.35f, 0.22f, 2.50f, 0.75f, 0,              38 },
        { "industrial-ride",      "Industrial Ride",      K::Cymbal, 620.0f, 0.60f,  0.00f, 1.00f, 0.75f, 0.30f, 0.15f, 0.12f, 2.00f, 0.60f, 0,              39 },

        // Midtempo: deep and long, in a bigger room.
        { "midtempo-kick",        "Midtempo Kick",        K::Kick,   44.0f,  0.28f,  0.80f, 0.45f, 0.40f, 0.08f, 0.06f, 0.14f, 2.40f, 1.00f, 0,              51 },
        { "midtempo-snare",       "Midtempo Snare",       K::Snare,  155.0f, 0.17f,  0.08f, 0.55f, 0.50f, 1.00f, 0.20f, 0.40f, 1.40f, 1.00f, 0,              52 },
        { "midtempo-hat",         "Midtempo Hat",         K::Cymbal, 340.0f, 0.055f, 0.00f, 0.40f, 0.70f, 0.50f, 0.04f, 0.12f, 1.00f, 0.85f, kHatChokeGroup, 53 },
        { "midtempo-open-hat",    "Midtempo Open Hat",    K::Cymbal, 340.0f, 0.55f,  0.00f, 0.35f, 0.70f, 0.50f, 0.30f, 0.12f, 1.00f, 0.60f, kHatChokeGroup, 53 },
        { "midtempo-clap",        "Midtempo Clap",        K::Clap,   1050.0f,0.14f,  0.00f, 1.00f, 0.40f, 0.00f, 0.00f, 0.45f, 1.20f, 0.80f, 0,              54 },
        { "midtempo-low-tom",     "Midtempo Low Tom",     K::Tom,    64.0f,  0.38f,  0.20f, 0.35f, 0.42f, 0.05f, 0.08f, 0.32f, 1.40f, 0.90f, 0,              55 },
        { "midtempo-mid-tom",     "Midtempo Mid Tom",     K::Tom,    92.0f,  0.32f,  0.20f, 0.35f, 0.44f, 0.05f, 0.08f, 0.32f, 1.40f, 0.90f, 0,              56 },
        { "midtempo-high-tom",    "Midtempo High Tom",    K::Tom,    128.0f, 0.27f,  0.20f, 0.35f, 0.46f, 0.05f, 0.08f, 0.32f, 1.40f, 0.90f, 0,              57 },
        { "midtempo-crash",       "Midtempo Crash",       K::Cymbal, 210.0f, 1.45f,  0.00f, 0.20f, 0.50f, 0.80f, 0.60f, 0.24f, 1.00f, 0.75f, 0,              58 },
        { "midtempo-ride",        "Midtempo Ride",        K::Cymbal, 280.0f, 1.25f,  0.00f, 0.90f, 0.35f, 0.20f, 0.25f, 0.14f, 1.00f, 0.60f, 0,              59 },

        // Other ways of hitting them, for each kit.
        { "studio-rimshot",        "Studio Rimshot",        K::Rimshot,    201.4f, 0.1f, 0.08f, 0.9f, 0.8f, 0.8f, 0.11f, 0.16f, 1.5f, 1.0f, 0, 111 },
        { "studio-side-stick",     "Studio Side Stick",     K::SideStick,  513.0f, 0.03f, 0.0f, 0.7f, 0.6f, 0.0f, 0.01f, 0.16f, 1.05f, 0.7f, 0, 112 },
        { "studio-half-hat",       "Studio Half Hat",       K::Cymbal,     420.0f, 0.15f, 0.0f, 0.45f, 0.85f, 0.8f, 0.11f, 0.108f, 1.0f, 0.72f, kHatChokeGroup, 13 },
        { "studio-pedal-hat",      "Studio Pedal Hat",      K::Cymbal,     378.0f, 0.03f, 0.0f, 0.08f, 0.6f, 0.9f, 0.022f, 0.108f, 1.0f, 0.6f, kHatChokeGroup, 13 },
        { "studio-ride-bell",      "Studio Ride Bell",      K::Bell,       330.0f, 0.9f, 0.0f, 0.7f, 0.48f, 0.08f, 0.1f, 0.092f, 1.0f, 0.62f, 0, 19 },
        { "industrial-rimshot",    "Industrial Rimshot",    K::Rimshot,    249.1f, 0.1f, 0.08f, 0.9f, 1.0f, 0.8f, 0.11f, 0.26f, 4.0f, 1.0f, 0, 131 },
        { "industrial-side-stick", "Industrial Side Stick", K::SideStick,  634.5f, 0.03f, 0.0f, 0.7f, 0.95f, 0.0f, 0.01f, 0.26f, 2.8f, 0.7f, 0, 132 },
        { "industrial-half-hat",   "Industrial Half Hat",   K::Cymbal,     900.0f, 0.11f, 0.0f, 0.45f, 1.0f, 0.8f, 0.11f, 0.138f, 2.0f, 0.72f, kHatChokeGroup, 33 },
        { "industrial-pedal-hat",  "Industrial Pedal Hat",  K::Cymbal,     810.0f, 0.03f, 0.0f, 0.08f, 0.95f, 0.9f, 0.022f, 0.138f, 2.0f, 0.6f, kHatChokeGroup, 33 },
        { "industrial-ride-bell",  "Industrial Ride Bell",  K::Bell,       620.0f, 0.6f, 0.0f, 0.7f, 0.76f, 0.08f, 0.1f, 0.112f, 2.0f, 0.62f, 0, 39 },
        { "midtempo-rimshot",      "Midtempo Rimshot",      K::Rimshot,    164.3f, 0.1f, 0.08f, 0.9f, 0.7f, 0.8f, 0.11f, 0.36f, 1.4f, 1.0f, 0, 151 },
        { "midtempo-side-stick",   "Midtempo Side Stick",   K::SideStick,  418.5f, 0.03f, 0.0f, 0.7f, 0.5f, 0.0f, 0.01f, 0.36f, 1.0f, 0.7f, 0, 152 },
        { "midtempo-half-hat",     "Midtempo Half Hat",     K::Cymbal,     340.0f, 0.2f, 0.0f, 0.45f, 0.75f, 0.8f, 0.11f, 0.168f, 1.0f, 0.72f, kHatChokeGroup, 53 },
        { "midtempo-pedal-hat",    "Midtempo Pedal Hat",    K::Cymbal,     306.0f, 0.03f, 0.0f, 0.08f, 0.5f, 0.9f, 0.022f, 0.168f, 1.0f, 0.6f, kHatChokeGroup, 53 },
        { "midtempo-ride-bell",    "Midtempo Ride Bell",    K::Bell,       280.0f, 1.1f, 0.0f, 0.7f, 0.4f, 0.08f, 0.1f, 0.132f, 1.0f, 0.62f, 0, 59 },

        // Brushes: many thin wires, landing one after another.
        { "brush-tap",             "Brush Tap",             K::Brush,      182.0f, 0.09f, 0.03f, 0.7f, 0.55f, 0.35f, 0.09f, 0.16f, 1.0f, 0.7f, 0, 171 },
        { "brush-slap",            "Brush Slap",            K::Brush,      188.0f, 0.12f, 0.06f, 1.0f, 0.85f, 0.75f, 0.13f, 0.2f, 1.2f, 0.95f, 0, 172 },
        { "brush-sweep",           "Brush Sweep",           K::Sweep,      182.0f, 0.05f, 0.0f, 0.5f, 0.5f, 0.3f, 0.13f, 0.14f, 1.0f, 0.42f, 0, 173 },
        { "brush-low-tom",         "Brush Low Tom",         K::Brush,      82.0f, 0.24f, 0.1f, 0.45f, 0.45f, 0.0f, 0.05f, 0.18f, 1.0f, 0.8f, 0, 174 },
        { "brush-mid-tom",         "Brush Mid Tom",         K::Brush,      118.0f, 0.2f, 0.1f, 0.45f, 0.45f, 0.0f, 0.05f, 0.18f, 1.0f, 0.8f, 0, 175 },
        { "brush-high-tom",        "Brush High Tom",        K::Brush,      160.0f, 0.16f, 0.1f, 0.45f, 0.48f, 0.0f, 0.05f, 0.18f, 1.0f, 0.8f, 0, 176 },
        { "brush-hat",             "Brush Hat",             K::Cymbal,     420.0f, 0.05f, 0.0f, 0.15f, 0.75f, 0.9f, 0.045f, 0.08f, 1.0f, 0.6f, kHatChokeGroup, 13 },
        { "brush-ride",            "Brush Ride",            K::Cymbal,     330.0f, 0.8f, 0.0f, 0.12f, 0.4f, 0.5f, 0.16f, 0.08f, 1.0f, 0.45f, 0, 19 },
    };
    return specs;
}

inline const DrumModelSpec* findDrumModelSpec(const char* id)
{
    if (id != nullptr)
        for (const auto& spec : drumModelSpecs())
            if (std::strcmp(spec.id, id) == 0)
                return &spec;
    return nullptr;
}

/** One rendered hit, in stereo. */
struct DrumModelHit
{
    std::vector<float> left, right;
};

/** Every strength and take of one sound: hits[strength * takes + take],
    softest first. */
struct DrumModelSet
{
    int strengths = 0;
    int takes     = 0;
    std::vector<DrumModelHit> hits;

    const DrumModelHit& hit(int strength, int take) const
    {
        return hits[(size_t) (strength * takes + take)];
    }
};

/** Which of @p strengths layers a hit at @p velocity (0..1) plays. */
inline int drumStrengthForVelocity(float velocity, int strengths) noexcept
{
    if (strengths <= 1)
        return 0;
    return std::clamp((int) (std::clamp(velocity, 0.0f, 1.0f) * (float) strengths), 0, strengths - 1);
}

namespace drum_model_detail
{
    constexpr double kTwoPi = 6.283185307179586;

    /** Time constants a mode is run for: by seven it is 61dB down. */
    constexpr double kRingTimes = 7.0;

    /** xorshift64*: small, and the same everywhere. */
    class Random
    {
    public:
        explicit Random(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull)
        {
            if (state_ == 0)
                state_ = 1;
            for (int i = 0; i < 4; ++i)
                next();
        }

        /** 0..1 */
        float unit() noexcept { return (float) (next() >> 40) * (1.0f / 16777216.0f); }
        /** -1..1 */
        float bipolar() noexcept { return unit() * 2.0f - 1.0f; }

    private:
        std::uint64_t next() noexcept
        {
            state_ ^= state_ >> 12;
            state_ ^= state_ << 25;
            state_ ^= state_ >> 27;
            return state_ * 0x2545F4914F6CDD1Dull;
        }

        std::uint64_t state_;
    };

    /** How much of a mode at @p hz a blow lasting @p contactMs excites. */
    inline double contactGain(double hz, double contactMs) noexcept
    {
        const double x = hz * contactMs * 0.001;
        return 1.0 / (1.0 + x * x);
    }

    /** Adds one decaying mode whose pitch starts @p glide sharp and settles. */
    inline void addDrumMode(float* out, int length, double hz, double glide, double glideSeconds,
                            double decaySeconds, double gain) noexcept
    {
        const double rate      = (double) kDrumModelSampleRate;
        const double decayStep = std::exp(-1.0 / (decaySeconds * rate));
        const double glideStep = std::exp(-1.0 / (glideSeconds * rate));
        const int    end       = std::min(length, (int) (decaySeconds * rate * kRingTimes));

        double phase = 0.0, amp = gain, bend = glide;
        for (int i = 0; i < end; ++i)
        {
            out[i] += (float) (std::sin(phase) * amp);
            phase += kTwoPi * hz * (1.0 + bend) / rate;
            amp *= decayStep;
            bend *= glideStep;
        }
    }

    /** Adds a burst of filtered noise. @p attackSeconds of rise, then decay. */
    inline void addNoise(float* out, int length, Random& random, double highPassHz, double lowPassHz,
                         double attackSeconds, double decaySeconds, double gain, int start = 0)
    {
        const double rate = (double) kDrumModelSampleRate;
        StateVariableFilter high, low;
        high.prepare(rate);
        high.setMode(StateVariableFilter::Mode::HighPass);
        high.setCutoff((float) highPassHz);
        high.setResonance(0.707f);
        low.prepare(rate);
        low.setMode(StateVariableFilter::Mode::LowPass);
        low.setCutoff((float) lowPassHz);
        low.setResonance(0.707f);

        const double decayStep  = std::exp(-1.0 / (decaySeconds * rate));
        const double attackStep = attackSeconds > 0.0 ? std::exp(-1.0 / (attackSeconds * rate)) : 0.0;
        const int    end        = std::min(length, start + (int) (decaySeconds * rate * kRingTimes));

        double amp = gain, rise = 1.0;
        for (int i = start; i < end; ++i)
        {
            rise *= attackStep;
            out[i] += low.processSample(high.processSample(random.bipolar())) * (float) (amp * (1.0 - rise));
            amp *= decayStep;
        }
    }

    inline double lerp(double a, double b, double t) noexcept { return a + (b - a) * t; }

    /** Ideal circular membrane, the ratios its modes are heard at. */
    inline constexpr std::array<double, 7> kMembraneRatios { 1.0, 1.594, 2.136, 2.296, 2.653, 2.918, 3.501 };

    inline void renderKick(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        const int    length  = (int) out.size();
        const double tune    = 1.0 + 0.004 * random.bipolar();
        const double glide   = spec.glide * lerp(0.6, 1.2, strength);
        const double contact = lerp(7.0, 2.2, strength) * lerp(1.4, 0.6, spec.brightness);

        // A kick's head is damped, so only its fundamental lasts; the rest is
        // the thud of the first few hundredths of a second.
        for (size_t m = 0; m < 5; ++m)
        {
            const double hz    = spec.hz * tune * kMembraneRatios[m];
            const double decay = m == 0 ? (double) spec.decaySeconds : 0.07 / (1.0 + 0.35 * (double) m);
            const double gain  = (m == 0 ? 1.0 : 1.1 / (double) m)
                               * contactGain(hz, contact) / contactGain(spec.hz, contact)
                               * (1.0 + (m == 0 ? 0.0 : 0.2 * random.bipolar()));
            addDrumMode(out.data(), length, hz, glide, 0.022, decay, gain);
        }

        // The beater: a knock and a click, both much quieter when played softly.
        const double click = spec.attack * lerp(0.15, 1.0, strength * strength);
        addDrumMode(out.data(), length, 1150.0 * (1.0 + 0.05 * random.bipolar()), 0.0, 0.01, 0.009, 0.7 * click);
        addNoise(out.data(), length, random, 900.0, lerp(2500.0, 9000.0, spec.brightness * (0.4 + 0.6 * strength)),
                 0.0002, 0.006, 4.0 * click);
        addNoise(out.data(), length, random, 60.0, 420.0, 0.002, spec.noiseSeconds, 2.0 * spec.noise);
    }

    inline void renderSnare(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        const int    length  = (int) out.size();
        const double tune    = 1.0 + 0.004 * random.bipolar();
        const double contact = lerp(1.6, 0.5, strength) * lerp(1.3, 0.7, spec.brightness);

        // The two heads, coupled by the air between them, split the lowest mode
        // into a pair. That pair is most of what makes a snare a drum.
        constexpr std::array<double, 7> ratios { 1.0, 1.78, 2.05, 2.55, 3.05, 3.6, 4.35 };
        constexpr std::array<double, 7> gains  { 1.0, 0.62, 0.34, 0.30, 0.22, 0.17, 0.12 };
        for (size_t m = 0; m < ratios.size(); ++m)
        {
            const double hz    = spec.hz * tune * ratios[m];
            const double decay = spec.decaySeconds / (1.0 + 0.5 * (double) m);
            const double gain  = gains[m] * contactGain(hz, contact) / contactGain(spec.hz, contact)
                               * (1.0 + (m == 0 ? 0.05 : 0.3) * random.bipolar());
            addDrumMode(out.data(), length, hz, spec.glide * strength, 0.012, decay, 0.42 * gain);
        }

        // The wires: driven by the bottom head, so a moment after the stick,
        // and heard as a fast rattle over a longer, thinner tail.
        const double top = lerp(4500.0, 13000.0, 0.45 * spec.brightness + 0.55 * strength);
        const double wires = spec.noise * lerp(0.75, 1.0, strength);
        addNoise(out.data(), length, random, 1300.0, top, 0.0012, spec.noiseSeconds * 0.35, 1.7 * wires);
        addNoise(out.data(), length, random, 2200.0, top, 0.004,  spec.noiseSeconds * 0.9,  0.85 * wires);

        addNoise(out.data(), length, random, 2500.0, lerp(6000.0, 16000.0, strength),
                 0.0001, 0.0018, 3.0 * spec.attack * lerp(0.2, 1.0, strength));
    }

    inline void renderRimshot(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        renderSnare(spec, strength, random, out);

        // The hoop is steel and rings like it, briefly, and the shaft drives the
        // shell from there as well. That crack is what carries over a band.
        constexpr std::array<double, 5> ratios { 2.7, 4.4, 6.9, 10.3, 14.6 };
        const double contact = lerp(0.30, 0.10, strength);
        for (size_t m = 0; m < ratios.size(); ++m)
        {
            const double hz   = spec.hz * ratios[m] * (1.0 + 0.006 * random.bipolar());
            const double gain = contactGain(hz, contact) * (1.0 + 0.25 * random.bipolar());
            addDrumMode(out.data(), (int) out.size(), hz, 0.0, 0.01, 0.045 / (1.0 + 0.35 * (double) m),
                        0.55 * spec.attack * gain);
        }
    }

    inline void renderSideStick(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        // Mostly the stick itself: a short wooden bar, so its tones are far apart
        // and gone at once. The hand on the head leaves only a thud of the drum.
        const int    length  = (int) out.size();
        const double tune    = 1.0 + 0.008 * random.bipolar();
        const double contact = lerp(0.9, 0.25, strength) * lerp(1.3, 0.7, spec.brightness);
        constexpr std::array<double, 5> ratios { 1.0, 2.1, 3.37, 5.4, 8.2 };
        constexpr std::array<double, 5> gains  { 0.55, 0.8, 1.0, 0.55, 0.35 };
        for (size_t m = 0; m < ratios.size(); ++m)
        {
            const double hz = spec.hz * tune * ratios[m];
            addDrumMode(out.data(), length, hz, 0.0, 0.01, spec.decaySeconds / (1.0 + 0.45 * (double) m),
                        gains[m] * contactGain(hz, contact) / contactGain(spec.hz, contact) * (1.0 + 0.2 * random.bipolar()));
        }
        addDrumMode(out.data(), length, spec.hz * 0.37 * tune, 0.0, 0.01, 0.022, 0.3);
        addNoise(out.data(), length, random, 1500.0, lerp(5000.0, 13000.0, strength), 0.0001, 0.0015,
                 1.6 * spec.attack * lerp(0.3, 1.0, strength));
    }

    inline void renderBrush(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        const int    length  = (int) out.size();
        const double rate    = (double) kDrumModelSampleRate;
        const double tune    = 1.0 + 0.004 * random.bipolar();
        const double contact = lerp(7.0, 3.0, strength); // nothing hard ever touches the head
        for (size_t m = 0; m < 5; ++m)
        {
            const double hz = spec.hz * tune * kMembraneRatios[m];
            addDrumMode(out.data(), length, hz, spec.glide * strength, 0.03, spec.decaySeconds / (1.0 + 0.8 * (double) m),
                        0.6 * contactGain(hz, contact) / contactGain(spec.hz, contact) * (1.0 + 0.2 * random.bipolar()));
        }

        // The wires arrive over a hundredth of a second or two, bunched closer
        // the harder they are thrown, and each bends as it lands.
        const double top    = lerp(3500.0, 12000.0, 0.4 * spec.brightness + 0.6 * strength);
        const double spread = lerp(0.022, 0.012, strength);
        for (int bunch = 0; bunch < 6; ++bunch)
            addNoise(out.data(), length, random, 1400.0, top, 0.003, 0.013,
                     0.9 * spec.attack * (1.0 + 0.5 * random.bipolar()),
                     (int) (spread * rate * (double) bunch / 5.0 * (0.7 + 0.3 * (double) random.unit())));
        if (spec.noise > 0.0f)
            addNoise(out.data(), length, random, 1700.0, top, 0.004, spec.noiseSeconds * 0.6, 0.8 * spec.noise);
    }

    inline void renderSweep(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        // No blow at all: it swells and dies as the hand comes round, rougher
        // and brighter the harder it presses.
        const int    length = (int) out.size();
        const double rate   = (double) kDrumModelSampleRate;
        const double top    = lerp(2800.0, 9000.0, 0.3 * spec.brightness + 0.7 * strength);
        for (int part = 0; part < 4; ++part)
            addNoise(out.data(), length, random, lerp(700.0, 1300.0, strength), top, 0.07, spec.noiseSeconds,
                     1.0 + 0.3 * random.bipolar(), (int) (0.03 * rate * ((double) part + 0.5 * (double) random.unit())));
        addNoise(out.data(), length, random, 200.0, 700.0, 0.06, spec.noiseSeconds, 0.5 * spec.noise);
    }

    inline void renderTom(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        const int    length  = (int) out.size();
        const double tune    = 1.0 + 0.003 * random.bipolar();
        const double contact = lerp(3.2, 1.0, strength) * lerp(1.4, 0.6, spec.brightness);

        for (size_t m = 0; m < kMembraneRatios.size(); ++m)
        {
            const double hz    = spec.hz * tune * kMembraneRatios[m];
            const double decay = spec.decaySeconds / (1.0 + 0.8 * (double) m);
            const double gain  = (m == 0 ? 1.0 : 1.1 / (1.0 + 0.4 * (double) m))
                               * contactGain(hz, contact) / contactGain(spec.hz, contact)
                               * (1.0 + (m == 0 ? 0.04 : 0.3) * random.bipolar());
            addDrumMode(out.data(), length, hz, spec.glide * lerp(0.15, 1.0, strength), 0.06, decay, gain);
        }

        const double stick = spec.attack * lerp(0.2, 1.0, strength);
        addNoise(out.data(), length, random, 1200.0, lerp(3500.0, 10000.0, strength), 0.0002, 0.006, 3.6 * stick);
        addNoise(out.data(), length, random, 150.0, 900.0, 0.001, spec.noiseSeconds, 1.5 * spec.noise);
    }

    inline void renderClap(const DrumModelSpec& spec, double strength, Random& random, std::vector<float>& out)
    {
        const int length = (int) out.size();
        const double rate = (double) kDrumModelSampleRate;

        // A few people, not quite together. Each pair of hands has its own
        // cavity, so its own pitch.
        double at = 0.0;
        for (int hand = 0; hand < 6; ++hand)
        {
            const double centre = spec.hz * (1.0 + 0.35 * random.bipolar());
            const double gain   = 1.0 + 0.4 * random.bipolar();
            addNoise(out.data(), length, random, centre * 0.7,
                     centre * lerp(1.5, 3.8, 0.4 * spec.brightness + 0.6 * strength),
                     0.0003, hand == 5 ? 0.012 : 0.0035, gain, (int) (at * rate));
            at += 0.0045 + 0.0055 * (double) random.unit();
        }
        addNoise(out.data(), length, random, spec.hz * 0.65, spec.hz * lerp(1.8, 3.2, strength),
                 0.002, spec.decaySeconds * 0.5, 0.38, (int) (0.02 * rate));
    }

    /** Modes in one cymbal group. Neighbours in frequency, run side by side. */
    inline constexpr int kGroupModes = 16;
    inline constexpr int kGroups     = 30;

    /** Adds the group's modes to @p left and @p right. All gains are positive,
        so a cymbal never cancels when the two sides are summed to mono. */
    inline void renderGroup(const std::array<double, kGroupModes>& hz, double decaySeconds, double riseSeconds,
                            Random& random, float* left, float* right, int length) noexcept
    {
        const double rate = (double) kDrumModelSampleRate;
        float re[kGroupModes], im[kGroupModes], stepRe[kGroupModes], stepIm[kGroupModes];
        float gainL[kGroupModes], gainR[kGroupModes];

        for (int k = 0; k < kGroupModes; ++k)
        {
            const double decay = decaySeconds * (1.0 + 0.35 * random.bipolar());
            const double r     = std::exp(-1.0 / (decay * rate));
            const double w     = kTwoPi * hz[(size_t) k] / rate;
            stepRe[k] = (float) (r * std::cos(w));
            stepIm[k] = (float) (r * std::sin(w));

            const double phase = kTwoPi * (double) random.unit();
            const double gain  = 0.3 + 0.7 * (double) random.unit(); // where the stick lands
            re[k] = (float) (gain * std::cos(phase));
            im[k] = (float) (gain * std::sin(phase));

            const float pan = random.unit();
            gainL[k] = 0.35f + 0.65f * pan;
            gainR[k] = 0.35f + 0.65f * (1.0f - pan);
        }

        const int   end      = std::min(length, (int) (decaySeconds * rate * kRingTimes));
        const float riseStep = (float) std::exp(-1.0 / (std::max(1.0e-5, riseSeconds) * rate));
        float       rise     = 1.0f;

        // Split into plain passes over fixed-size arrays so the compiler can run
        // four modes at once; written as one loop it runs them one by one.
        float nextRe[kGroupModes], nextIm[kGroupModes];
        for (int i = 0; i < end; ++i)
        {
            for (int k = 0; k < kGroupModes; ++k)
                nextRe[k] = re[k] * stepRe[k] - im[k] * stepIm[k];
            for (int k = 0; k < kGroupModes; ++k)
                nextIm[k] = re[k] * stepIm[k] + im[k] * stepRe[k];
            for (int k = 0; k < kGroupModes; ++k)
                re[k] = nextRe[k];
            for (int k = 0; k < kGroupModes; ++k)
                im[k] = nextIm[k];

            float outL[4], outR[4];
            for (int j = 0; j < 4; ++j)
                outL[j] = re[j] * gainL[j] + re[j + 4] * gainL[j + 4]
                        + re[j + 8] * gainL[j + 8] + re[j + 12] * gainL[j + 12];
            for (int j = 0; j < 4; ++j)
                outR[j] = re[j] * gainR[j] + re[j + 4] * gainR[j + 4]
                        + re[j + 8] * gainR[j + 8] + re[j + 12] * gainR[j + 12];
            rise *= riseStep;
            const float env = 1.0f - rise;
            left[i]  = (outL[0] + outL[1] + outL[2] + outL[3]) * env;
            right[i] = (outR[0] + outR[1] + outR[2] + outR[3]) * env;
        }
    }

    /** One take of a cymbal at every strength at once. */
    inline void renderCymbalTake(const DrumModelSpec& spec, Random& random, int strengths,
                                 std::vector<DrumModelHit>& out, int length)
    {
        constexpr double kTopHz = 17000.0;

        // The cymbal itself is the same in every take, so its modes come from
        // the sound's own seed. Only how it was struck varies.
        Random metal(spec.seed);

        const bool   bell  = spec.kind == DrumModelKind::Bell;
        const bool   ride  = ! bell && spec.attack >= 0.8f && spec.decaySeconds > 0.5f;
        const double width = (kTopHz - (double) spec.hz) / (double) (kGroups * kGroupModes);

        std::vector<float> left((size_t) length), right((size_t) length);

        for (int g = 0; g < kGroups; ++g)
        {
            std::array<double, kGroupModes> hz {};
            for (int k = 0; k < kGroupModes; ++k)
                hz[(size_t) k] = (double) spec.hz
                               + width * ((double) (g * kGroupModes + k) + 0.5 + 0.85 * (double) metal.bipolar());

            const double centre = (double) spec.hz + width * kGroupModes * ((double) g + 0.5);
            const double octave = std::log2(centre / 1000.0);

            // Highs die faster, and arrive later: energy climbs from the low
            // modes into the high ones over the first few milliseconds.
            const double decay = (double) spec.decaySeconds / (1.0 + std::pow(centre / 5500.0, 1.3));
            const double rise  = std::min(0.004, (double) spec.decaySeconds * 0.01)
                               * std::sqrt(centre / 4000.0);

            std::fill(left.begin(), left.end(), 0.0f);
            std::fill(right.begin(), right.end(), 0.0f);
            renderGroup(hz, decay, rise, random, left.data(), right.data(), length);

            const int end = std::min(length, (int) (decay * (double) kDrumModelSampleRate * kRingTimes));
            for (int s = 0; s < strengths; ++s)
            {
                const double strength = strengths > 1 ? (double) s / (double) (strengths - 1) : 1.0;
                // dB per octave above 1kHz. Soft hits barely wake the highs.
                const double tilt = lerp(-5.0, 4.0, spec.brightness) - lerp(3.5, 0.0, strength);
                double       db   = tilt * octave;
                if (octave < 0.0) // thin out the gong-like bottom
                    db = lerp(4.0, 14.0, spec.brightness) * octave;

                float gain = (float) std::pow(10.0, db / 20.0);
                if (bell) // thick metal, and little of the rest of the plate joins in
                    gain *= 0.3f;
                float*      l    = out[(size_t) s].left.data();
                float*      r    = out[(size_t) s].right.data();
                for (int i = 0; i < end; ++i)
                {
                    l[i] += left[(size_t) i] * gain;
                    r[i] += right[(size_t) i] * gain;
                }
            }
        }

        // The wash fills between the modes, the stick starts it, and a ride's
        // ping is a few modes that ring clear above the rest.
        const double        bright    = lerp(3000.0, 6500.0, spec.brightness);
        const std::uint64_t noiseSeed = 2u * (std::uint64_t) (random.unit() * 1.0e6f);
        for (int s = 0; s < strengths; ++s)
        {
            const double strength = strengths > 1 ? (double) s / (double) (strengths - 1) : 1.0;
            auto&        hit      = out[(size_t) s];
            Random       noiseL(noiseSeed), noiseR(noiseSeed + 1u); // the same at every strength

            const double body  = 6.0 * lerp(0.8, 1.6, spec.brightness);
            const double wash  = body * spec.noise * lerp(0.3, 1.0, strength);
            const double stick = body * spec.attack * lerp(0.4, 1.0, strength);
            const double top   = lerp(9000.0, 18000.0, strength);
            addNoise(hit.left.data(),  length, noiseL, bright, top, 0.003, spec.noiseSeconds, wash);
            addNoise(hit.right.data(), length, noiseR, bright, top, 0.003, spec.noiseSeconds, wash);

            Random click = random;
            std::vector<float> tick((size_t) std::min(length, 2400), 0.0f);
            addNoise(tick.data(), (int) tick.size(), click, 2500.0, top, 0.0001, 0.0015, stick);
            if (ride)
                for (double ratio : { 1.0, 1.37, 1.71, 2.26 })
                {
                    const double hz = 2700.0 * ratio * ((double) spec.hz / 330.0 * 0.3 + 0.7);
                    addDrumMode(hit.left.data(),  length, hz,          0.0, 0.01, 0.20 / ratio, 0.55 * stick / ratio);
                    addDrumMode(hit.right.data(), length, hz * 1.0004, 0.0, 0.01, 0.20 / ratio, 0.55 * stick / ratio);
                }
            if (bell)
            {
                // A few clear tones, out of step with each other like any bell's.
                Random where(noiseSeed + 2u);
                const double base = 980.0 * ((double) spec.hz / 330.0 * 0.4 + 0.6);
                for (double ratio : { 1.0, 1.52, 2.31, 3.17, 4.46, 5.9 })
                {
                    const double hz    = base * ratio;
                    const double decay = (double) spec.decaySeconds * 0.5 / std::sqrt(ratio);
                    const double gain  = body * 0.9 / std::pow(ratio, lerp(1.3, 0.45, strength))
                                       * (1.0 + 0.25 * where.bipolar());
                    addDrumMode(hit.left.data(),  length, hz,          0.0, 0.01, decay, gain);
                    addDrumMode(hit.right.data(), length, hz * 1.0003, 0.0, 0.01, decay, gain);
                }
            }
            for (size_t i = 0; i < tick.size(); ++i)
            {
                hit.left[i]  += tick[i];
                hit.right[i] += tick[i];
            }
        }
    }

    /** A small room: a few early reflections a side, then a short, darkening
        tail. Baked in, because it is what tells the ear the drums share one. */
    inline void addRoom(DrumModelHit& hit, float amount)
    {
        if (amount <= 0.0f)
            return;

        const int length = (int) hit.left.size();
        std::vector<float> source((size_t) length);
        for (int i = 0; i < length; ++i)
            source[(size_t) i] = 0.5f * (hit.left[(size_t) i] + hit.right[(size_t) i]);

        constexpr std::array<int, 5>   tapsL { 331, 587, 911, 1303, 1777 };
        constexpr std::array<int, 5>   tapsR { 397, 653, 829, 1409, 1693 };
        constexpr std::array<float, 5> gains { 0.55f, 0.42f, 0.36f, 0.27f, 0.22f };

        constexpr std::array<int, 4> delays { 1031, 1327, 1523, 1801 };
        std::array<std::vector<float>, 4> lines;
        for (size_t d = 0; d < 4; ++d)
            lines[d].assign((size_t) delays[d], 0.0f);
        std::array<float, 4>  damp {};
        std::array<size_t, 4> index {};

        const float feedback = 0.58f + 0.28f * amount;
        for (int i = 0; i < length; ++i)
        {
            float early[2] = {};
            for (size_t t = 0; t < tapsL.size(); ++t)
            {
                if (i >= tapsL[t]) early[0] += gains[t] * source[(size_t) (i - tapsL[t])];
                if (i >= tapsR[t]) early[1] += gains[t] * source[(size_t) (i - tapsR[t])];
            }

            float v[4];
            for (size_t d = 0; d < 4; ++d)
            {
                damp[d] += 0.42f * (lines[d][index[d]] - damp[d]);
                v[d] = damp[d];
            }
            const float half = 0.5f * (v[0] + v[1] + v[2] + v[3]); // Householder: lossless mixing
            for (size_t d = 0; d < 4; ++d)
            {
                lines[d][index[d]] = source[(size_t) i] * 0.5f + feedback * (v[d] - half);
                index[d] = index[d] + 1 == lines[d].size() ? 0 : index[d] + 1;
            }

            hit.left[(size_t) i]  += amount * (early[0] + 0.8f * (v[0] + v[2]));
            hit.right[(size_t) i] += amount * (early[1] + 0.8f * (v[1] + v[3]));
        }
    }

    inline double energy(const DrumModelHit& hit) noexcept
    {
        double sum = 0.0;
        for (float s : hit.left)  sum += (double) s * s;
        for (float s : hit.right) sum += (double) s * s;
        return sum;
    }

    inline float peak(const DrumModelHit& hit) noexcept
    {
        float top = 0.0f;
        for (float s : hit.left)  top = std::max(top, std::abs(s));
        for (float s : hit.right) top = std::max(top, std::abs(s));
        return top;
    }

    inline void scale(DrumModelHit& hit, float gain) noexcept
    {
        for (float& s : hit.left)  s *= gain;
        for (float& s : hit.right) s *= gain;
    }

    inline void applyDrive(DrumModelHit& hit, float drive) noexcept
    {
        if (drive <= 1.0f)
            return;
        const float top = peak(hit);
        if (top <= 0.0f)
            return;
        const float in = drive / top, out = 1.0f / std::tanh(drive);
        for (float& s : hit.left)  s = std::tanh(s * in) * out;
        for (float& s : hit.right) s = std::tanh(s * in) * out;
    }

    /** Takes the last fifth to exact silence, so a hit never ends on a step. */
    inline void fadeEnd(DrumModelHit& hit) noexcept
    {
        const int length = (int) hit.left.size();
        const int fade   = length / 5;
        for (int i = 0; i < fade; ++i)
        {
            const float gain = (float) i / (float) fade;
            hit.left[(size_t) (length - 1 - i)]  *= gain;
            hit.right[(size_t) (length - 1 - i)] *= gain;
        }
    }
} // namespace drum_model_detail

/** How long a hit of @p spec is, including its room. */
inline int drumModelLength(const DrumModelSpec& spec) noexcept
{
    const double ring = std::max((double) spec.decaySeconds * (isCymbalKind(spec.kind) ? 3.0 : 4.6),
                                 (double) spec.noiseSeconds * 4.0);
    const double tail = 0.10 + 0.5 * (double) spec.room;
    return (int) (std::min(3.5, ring + tail) * (double) kDrumModelSampleRate);
}

/** Renders every strength and take of @p spec. Message thread: it allocates,
    and a crash takes real time. */
inline DrumModelSet renderDrumModel(const DrumModelSpec& spec)
{
    using namespace drum_model_detail;

    const bool cymbal = isCymbalKind(spec.kind);

    DrumModelSet set;
    // Memory is the limit here: a crash is 3.5 seconds of stereo per hit. So
    // the sounds a part repeats most get the most takes, and long ones fewer.
    const bool shortCymbal = cymbal && spec.decaySeconds < 0.1f;
    const bool isLong      = (cymbal && ! shortCymbal) || spec.kind == DrumModelKind::Tom;
    set.strengths = cymbal || isLong ? 4 : 5;
    set.takes     = isLong ? 3 : shortCymbal ? 5 : 4;
    set.hits.resize((size_t) (set.strengths * set.takes));

    const int length = drumModelLength(spec);
    for (auto& hit : set.hits)
    {
        hit.left.assign((size_t) length, 0.0f);
        hit.right.assign((size_t) length, 0.0f);
    }

    for (int take = 0; take < set.takes; ++take)
    {
        const std::uint64_t takeSeed = (std::uint64_t) spec.seed * 1000u + (std::uint64_t) take + 1u;

        if (cymbal)
        {
            std::vector<DrumModelHit> strengths((size_t) set.strengths);
            for (int s = 0; s < set.strengths; ++s)
                strengths[(size_t) s] = std::move(set.hits[(size_t) (s * set.takes + take)]);
            Random random(takeSeed);
            renderCymbalTake(spec, random, set.strengths, strengths, length);
            for (int s = 0; s < set.strengths; ++s)
                set.hits[(size_t) (s * set.takes + take)] = std::move(strengths[(size_t) s]);
            continue;
        }

        for (int s = 0; s < set.strengths; ++s)
        {
            Random       random(takeSeed); // the same take, hit harder
            const double strength = (double) s / (double) (set.strengths - 1);
            auto&        hit      = set.hits[(size_t) (s * set.takes + take)];
            switch (spec.kind)
            {
                case DrumModelKind::Kick:   renderKick(spec, strength, random, hit.left);  break;
                case DrumModelKind::Snare:  renderSnare(spec, strength, random, hit.left); break;
                case DrumModelKind::Tom:    renderTom(spec, strength, random, hit.left);   break;
                case DrumModelKind::Clap:   renderClap(spec, strength, random, hit.left);  break;
                case DrumModelKind::Rimshot:   renderRimshot(spec, strength, random, hit.left);   break;
                case DrumModelKind::SideStick: renderSideStick(spec, strength, random, hit.left); break;
                case DrumModelKind::Brush:     renderBrush(spec, strength, random, hit.left);     break;
                case DrumModelKind::Sweep:     renderSweep(spec, strength, random, hit.left);     break;
                case DrumModelKind::Cymbal:
                case DrumModelKind::Bell:   break;
            }
            hit.right = hit.left;
        }
    }

    // Level-matched, so velocity's own gain stays the only thing that makes a
    // hit louder: the strengths change tone alone. Then one scale for the whole
    // set puts its loudest sample at the sound's level.
    float top = 0.0f;
    for (auto& hit : set.hits)
    {
        applyDrive(hit, spec.drive);
        addRoom(hit, spec.room);
        fadeEnd(hit);
        const double e = energy(hit);
        if (e > 0.0)
            scale(hit, (float) (1.0 / std::sqrt(e)));
        top = std::max(top, peak(hit));
    }
    if (top > 0.0f)
        for (auto& hit : set.hits)
            scale(hit, 0.9f * spec.level / top);

    return set;
}

} // namespace looper::engine
