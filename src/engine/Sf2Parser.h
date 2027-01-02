#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/SfzParser.h"

namespace looper::engine
{
/**
    Reads what an SF2 file says about its instruments: everything but the
    recordings themselves.

    An SF2 is one file with many instruments ("presets") in it. Each is made of
    zones, each of those of an instrument with zones of its own, and a zone's
    settings come from up to four places. In the instrument a zone's replace the
    instrument's general ones, which replace the format's. The preset's are then
    added on top, worked out the same way.

    What comes out is the same SfzRegion an SFZ gives, so there is one player for
    both. Wobble, and envelopes other than loudness, are left out.

    JUCE-free, and trusts nothing: every index is checked, because files with bad
    ones exist.
*/
class Sf2Parser
{
public:
    struct Preset
    {
        int         number = 0; // bank * 128 + program
        std::string name;
    };

    struct Sample
    {
        uint32_t start = 0, end = 0, loopStart = 0, loopEnd = 0; // in the file's one long recording
        uint32_t rate  = 44100;
        int      rootKey = 60, cents = 0;
        bool     usable  = false;
    };

    struct Zone
    {
        int       sample = 0; // into samples()
        SfzRegion setup;      // offset, end and loop are from the sample's own start
    };

    /** @p chunk returns the bytes of one of the lists in the file's "pdta" part,
        by its four letters. @p recordingLength is how many samples there are. */
    template <typename Chunk>
    bool read(Chunk&& chunk, uint64_t recordingLength)
    {
        presetHeaders_ = readPresets(chunk("phdr"));
        presetBags_    = readBags(chunk("pbag"));
        presetGens_    = readGenerators(chunk("pgen"));
        instruments_   = readInstruments(chunk("inst"));
        instBags_      = readBags(chunk("ibag"));
        instGens_      = readGenerators(chunk("igen"));
        readSamples(chunk("shdr"), recordingLength);

        presets_.clear();
        for (size_t i = 0; i + 1 < presetHeaders_.size(); ++i) // the last only marks the end
            presets_.push_back({ presetHeaders_[i].number, presetHeaders_[i].name });
        std::stable_sort(presets_.begin(), presets_.end(), [](const Preset& a, const Preset& b) { return a.number < b.number; });
        return ! presets_.empty() && ! samples_.empty();
    }

    const std::vector<Preset>& presets() const noexcept { return presets_; }
    const std::vector<Sample>& samples() const noexcept { return samples_; }

    std::vector<Zone> zonesFor(int presetNumber) const
    {
        std::vector<Zone> zones;
        for (size_t p = 0; p + 1 < presetHeaders_.size(); ++p)
        {
            if (presetHeaders_[p].number != presetNumber)
                continue;

            Settings general = nothing();
            forEachZone(presetHeaders_[p].bag, presetHeaders_[p + 1].bag, presetBags_, presetGens_, kInstrument, general,
                        [&](const Settings& preset) { addInstrument(zones, preset); });
            break;
        }
        return zones;
    }

private:
    // The settings that are used, by the numbers the format gives them.
    enum Generator
    {
        kStart = 0, kEnd = 1, kLoopStart = 2, kLoopEnd = 3, kStartCoarse = 4, kCutoff = 8, kResonance = 9,
        kModEnvToCutoff = 11, kEndCoarse = 12, kPan = 17, kModEnvSustain = 29, kDelay = 33, kAttack = 34, kHold = 35,
        kDecay = 36, kSustain = 37, kRelease = 38, kInstrument = 41, kKeyRange = 43, kVelocityRange = 44,
        kLoopStartCoarse = 45, kAttenuation = 48, kLoopEndCoarse = 50, kCoarseTune = 51, kFineTune = 52, kSampleId = 53,
        kSampleModes = 54, kScaleTuning = 56, kExclusiveClass = 57, kRootKey = 58, kNumGenerators = 61
    };

    using Bytes    = std::vector<uint8_t>;
    using Settings = std::array<int, kNumGenerators>;

    struct Header        { std::string name; int number = 0; size_t bag = 0; };
    struct GeneratorItem { int kind = 0; int amount = 0; };

    static constexpr size_t kMostZones = 20000;

    static uint32_t u16(const Bytes& b, size_t at) { return (uint32_t) b[at] | (uint32_t) b[at + 1] << 8; }
    static uint32_t u32(const Bytes& b, size_t at) { return u16(b, at) | u16(b, at + 2) << 16; }

    static std::string nameAt(const Bytes& b, size_t at)
    {
        std::string name;
        for (size_t i = 0; i < 20 && b[at + i] != 0; ++i)
            name += b[at + i] >= 32 && b[at + i] < 127 ? (char) b[at + i] : ' ';
        while (! name.empty() && name.back() == ' ')
            name.pop_back();
        return name;
    }

    static std::vector<Header> readPresets(const Bytes& b)
    {
        std::vector<Header> list;
        for (size_t at = 0; at + 38 <= b.size(); at += 38)
            list.push_back({ nameAt(b, at), (int) (u16(b, at + 22) * 128 + (u16(b, at + 20) & 127)), u16(b, at + 24) });
        return list;
    }

    static std::vector<Header> readInstruments(const Bytes& b)
    {
        std::vector<Header> list;
        for (size_t at = 0; at + 22 <= b.size(); at += 22)
            list.push_back({ nameAt(b, at), 0, u16(b, at + 20) });
        return list;
    }

    /** Where each zone's settings begin. */
    static std::vector<size_t> readBags(const Bytes& b)
    {
        std::vector<size_t> list;
        for (size_t at = 0; at + 4 <= b.size(); at += 4)
            list.push_back(u16(b, at));
        return list;
    }

    static std::vector<GeneratorItem> readGenerators(const Bytes& b)
    {
        std::vector<GeneratorItem> list;
        for (size_t at = 0; at + 4 <= b.size(); at += 4)
            list.push_back({ (int) u16(b, at), (int) (int16_t) u16(b, at + 2) });
        return list;
    }

    void readSamples(const Bytes& b, uint64_t recordingLength)
    {
        samples_.clear();
        for (size_t at = 0; at + 46 * 2 <= b.size(); at += 46) // the last only marks the end
        {
            Sample s;
            s.start     = u32(b, at + 20);
            s.end       = (uint32_t) std::min<uint64_t>(u32(b, at + 24), recordingLength);
            s.loopStart = u32(b, at + 28);
            s.loopEnd   = u32(b, at + 32);
            s.rate      = u32(b, at + 36);
            s.rootKey   = b[at + 40] <= 127 ? b[at + 40] : 60;
            s.cents     = (int) (int8_t) b[at + 41];

            // Not those in a sound card's memory, nor ones packed with Vorbis.
            s.usable = (u16(b, at + 44) & 0x8010) == 0 && s.end > s.start && s.rate >= 400 && s.rate <= 400000;
            samples_.push_back(s);
        }
    }

    static Settings nothing()
    {
        Settings s {};
        s[kKeyRange] = s[kVelocityRange] = 127 << 8; // low in the first byte, high in the second
        return s;
    }

    static Settings instrumentDefaults()
    {
        auto s = nothing();
        s[kDelay] = s[kAttack] = s[kHold] = s[kDecay] = s[kRelease] = -12000; // a millisecond
        s[kCutoff]       = 13500;                                            // wide open
        s[kScaleTuning]  = 100;
        s[kRootKey]      = -1;
        return s;
    }

    /** Calls @p visit with each zone's settings. One that doesn't end by naming
        what it plays is, if it comes first, what the rest begin from, and is
        otherwise nothing. */
    template <typename Visit>
    static void forEachZone(size_t firstBag, size_t lastBag, const std::vector<size_t>& bags,
                            const std::vector<GeneratorItem>& gens, Generator names, Settings general, Visit&& visit)
    {
        for (size_t bag = firstBag; bag < lastBag && bag + 1 < bags.size(); ++bag)
        {
            auto settings = general;
            bool named    = false;
            for (size_t g = bags[bag]; g < bags[bag + 1] && g < gens.size() && ! named; ++g)
            {
                if (gens[g].kind >= kNumGenerators)
                    continue;
                settings[(size_t) gens[g].kind] = gens[g].amount;
                named = gens[g].kind == names;
            }
            if (named)
                visit(settings);
            else if (bag == firstBag)
                general = settings;
        }
    }

    void addInstrument(std::vector<Zone>& zones, const Settings& preset) const
    {
        const auto index = (size_t) (uint16_t) preset[kInstrument];
        if (index + 1 >= instruments_.size())
            return;
        forEachZone(instruments_[index].bag, instruments_[index + 1].bag, instBags_, instGens_, kSampleId, instrumentDefaults(),
                    [&](const Settings& own)
                    {
                        const auto sample = (size_t) (uint16_t) own[kSampleId];
                        if (sample < samples_.size() && samples_[sample].usable && zones.size() < kMostZones)
                            addZone(zones, own, preset, sample);
                    });
    }

    void addZone(std::vector<Zone>& zones, const Settings& own, const Settings& preset, size_t index) const
    {
        const auto& sample = samples_[index];
        const auto  total  = [&](Generator g) { return own[(size_t) g] + preset[(size_t) g]; };
        const auto  low    = [](int range) { return range & 255; };
        const auto  high   = [](int range) { return std::min(127, (range >> 8) & 255); };

        Zone zone;
        zone.sample = (int) index;
        auto& r     = zone.setup;

        r.lowKey       = std::max(low(own[kKeyRange]), low(preset[kKeyRange]));
        r.highKey      = std::min(high(own[kKeyRange]), high(preset[kKeyRange]));
        r.lowVelocity  = std::max(low(own[kVelocityRange]), low(preset[kVelocityRange]));
        r.highVelocity = std::min(high(own[kVelocityRange]), high(preset[kVelocityRange]));
        if (r.lowKey > r.highKey || r.lowVelocity > r.highVelocity)
            return;

        r.rootKey  = own[kRootKey] >= 0 && own[kRootKey] <= 127 ? own[kRootKey] : sample.rootKey;
        r.keyTrack = (float) std::clamp(total(kScaleTuning), 0, 1200);
        r.cents    = (float) std::clamp(100 * total(kCoarseTune) + total(kFineTune) + sample.cents, -12000, 12000);

        // Two things everyone who plays these has to know. Makers set levels by
        // ear on hardware that gave four tenths of what was asked for. And a
        // zone in the middle is 3dB down on each side, where here it isn't.
        const double pan = std::clamp(total(kPan) / 500.0, -1.0, 1.0);
        r.pan    = (float) pan;
        r.gainDb = (float) (-0.04 * std::clamp(total(kAttenuation), 0, 1440)
                            + 20.0 * std::log10(std::cos((1.0 - std::abs(pan)) * 0.7853981633974483)));

        // Lengths are for a fall of 100dB, and the player counts 60.
        r.delay   = seconds(total(kDelay));
        r.attack  = seconds(total(kAttack));
        r.hold    = seconds(total(kHold));
        r.decay   = 0.6f * seconds(total(kDecay));
        r.release = 0.6f * seconds(total(kRelease));
        r.sustain = (float) std::pow(10.0, -std::clamp(total(kSustain), 0, 1440) / 200.0);

        // The filter stands still, where its envelope would leave it on a held note.
        const double opened = total(kModEnvToCutoff) * (1.0 - std::clamp(total(kModEnvSustain), 0, 1000) / 1000.0);
        const double cutoff = total(kCutoff) + opened;
        if (cutoff < 13500.0)
        {
            const double resonance = std::clamp(total(kResonance), 0, 960) / 10.0; // dB
            r.cutoffHz    = (float) (8.176 * std::exp2(std::max(1500.0, cutoff) / 1200.0));
            r.resonanceDb = (float) std::min(24.0, resonance);
            r.gainDb     -= 0.5f * r.resonanceDb; // so that a peak doesn't make it louder
        }

        r.group = r.offBy = own[kExclusiveClass];

        // The last is the first that isn't played, for the end and the loop alike.
        const int64_t length = (int64_t) sample.end - sample.start;
        const auto    place  = [&](int64_t from, Generator fine, Generator coarse)
        { return std::clamp<int64_t>(from + own[fine] + 32768LL * own[coarse], 0, length); };
        r.offset = place(0, kStart, kStartCoarse);
        r.end    = place(length, kEnd, kEndCoarse) - 1;
        if (r.end <= r.offset)
            return;

        const int     mode = own[kSampleModes] & 3;
        const int64_t loopStart = place((int64_t) sample.loopStart - sample.start, kLoopStart, kLoopStartCoarse);
        const int64_t loopEnd   = place((int64_t) sample.loopEnd - sample.start, kLoopEnd, kLoopEndCoarse);
        r.loop = (mode == 1 || mode == 3) && loopEnd - loopStart >= 2
                     ? (mode == 1 ? SfzRegion::Loop::Continuous : SfzRegion::Loop::Sustain) : SfzRegion::Loop::None;
        if (r.loop != SfzRegion::Loop::None)
        {
            r.loopStart = loopStart;
            r.loopEnd   = loopEnd - 1;
        }
        zones.push_back(std::move(zone));
    }

    /** From the format's "timecents", where 0 is a second and 1200 twice that. */
    static float seconds(int timecents)
    {
        return timecents <= -12000 ? 0.0f : (float) std::min(100.0, std::exp2(timecents / 1200.0));
    }

    std::vector<Header>        presetHeaders_, instruments_;
    std::vector<size_t>        presetBags_, instBags_;
    std::vector<GeneratorItem> presetGens_, instGens_;
    std::vector<Sample>        samples_;
    std::vector<Preset>        presets_;
};

} // namespace looper::engine
