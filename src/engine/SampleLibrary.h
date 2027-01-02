#pragma once

#include <atomic>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/ClipData.h"
#include "engine/SfzParser.h"

namespace looper::engine
{
/** A recorded instrument, decoded. Filled in on a worker thread; until `state`
    is Ready nothing else here may be touched, and it plays nothing. */
struct SampledInstrument
{
    enum class State { Loading, Ready, Failed };

    struct Region
    {
        SfzRegion                       setup;
        std::shared_ptr<const ClipData> clip;
        double start = 0.0, end = 0.0;         // samples
        double loopStart = 0.0, loopEnd = 0.0; // the same when it doesn't loop
        bool   loops = false, loopsOnlyWhileHeld = false, oneShot = false;
    };

    std::atomic<State>  state { State::Loading };
    std::vector<Region> regions;
    juce::String        problem; // what went wrong, or was left out
};

/**
    Every recorded instrument in use, read once each and shared by all tracks.

    In the background, like DrumSoundBank, because one can be hundreds of
    megabytes. It is handed out at once and fills in when it is done. Message
    thread only, apart from the worker it owns.
*/
class SampleLibrary
{
public:
    /** All of an instrument is held in memory. Past this it isn't opened, since
        running the machine out of memory would take the project with it. */
    static constexpr juce::int64 kMostBytes = (juce::int64) 1536 * 1024 * 1024;

    SampleLibrary()
        : pool_(juce::ThreadPoolOptions{}
                    .withThreadName("Instruments")
                    .withNumberOfThreads(1)
                    .withDesiredThreadPriority(juce::Thread::Priority::normal))
    {
    }

    ~SampleLibrary()
    {
        stopping_ = true;
        pool_.removeAllJobs(true, 60000);
    }

    std::shared_ptr<const SampledInstrument> get(const juce::File& file)
    {
        // Any that no track has any more, and any that failed: the file may have
        // been put right since.
        for (auto it = instruments_.begin(); it != instruments_.end();)
        {
            const auto state = it->second->state.load(std::memory_order_acquire);
            const bool idle  = it->second.use_count() == 1 && state != SampledInstrument::State::Loading;
            it = idle || state == SampledInstrument::State::Failed ? instruments_.erase(it) : std::next(it);
        }

        auto& instrument = instruments_[file.getFullPathName()];
        if (instrument == nullptr)
        {
            instrument = std::make_shared<SampledInstrument>();
            pool_.addJob([this, target = instrument, file] { load(*target, file); });
        }
        return instrument;
    }

    /** Blocks until everything asked for has been read. For an export. */
    void waitUntilReady() const
    {
        for (const auto& entry : instruments_)
            while (entry.second->state.load(std::memory_order_acquire) == SampledInstrument::State::Loading)
                juce::Thread::sleep(2);
    }

private:
    void load(SampledInstrument& target, const juce::File& file) const
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        if (! file.existsAsFile())
            target.problem = "The file is missing";
        else if (file.hasFileExtension("sfz"))
            loadSfz(target, file, formats);
        else
            loadOne(target, file, formats);

        target.state.store(target.regions.empty() ? SampledInstrument::State::Failed
                                                  : SampledInstrument::State::Ready, std::memory_order_release);
    }

    struct Decoded
    {
        std::shared_ptr<const ClipData> clip;
        double loopStart = -1.0, loopEnd = -1.0; // as the recording itself says
        int    rootKey   = -1;
        bool   tooBig    = false;
    };

    static Decoded decode(const juce::File& file, juce::AudioFormatManager& formats, juce::int64& bytes)
    {
        Decoded result;
        const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
            return result;

        const int channels = juce::jlimit(1, 2, (int) reader->numChannels);
        bytes += reader->lengthInSamples * channels * (juce::int64) sizeof(float);
        if (bytes > kMostBytes || reader->lengthInSamples > std::numeric_limits<int>::max() / 2)
        {
            result.tooBig = true;
            return result;
        }

        auto clip = std::make_shared<ClipData>();
        clip->numChannels      = channels;
        clip->lengthSamples    = (int) reader->lengthInSamples;
        clip->sourceSampleRate = reader->sampleRate;
        clip->audio.setSize(channels, clip->lengthSamples);
        reader->read(&clip->audio, 0, clip->lengthSamples, 0, true, true);
        result.clip = std::move(clip);

        const auto& notes = reader->metadataValues;
        if (notes.getValue("NumSampleLoops", "0").getIntValue() > 0)
        {
            result.loopStart = notes.getValue("Loop0Start", "-1").getDoubleValue();
            result.loopEnd   = notes.getValue("Loop0End", "-1").getDoubleValue();
        }
        if (notes.containsKey("MidiUnityNote"))
            result.rootKey = notes.getValue("MidiUnityNote", "60").getIntValue();
        return result;
    }

    static SampledInstrument::Region regionFor(const SfzRegion& setup, const Decoded& sample)
    {
        SampledInstrument::Region r;
        r.setup = setup;
        r.clip  = sample.clip;
        if (setup.rootFromFile && sample.rootKey >= 0)
            r.setup.rootKey = sample.rootKey;

        const double length = (double) sample.clip->lengthSamples;
        r.end   = setup.end >= 0 ? juce::jmin(length, (double) setup.end + 1.0) : length; // the last one is played
        r.start = juce::jmin((double) setup.offset, r.end);

        using Loop        = SfzRegion::Loop;
        const bool inFile = sample.loopEnd > sample.loopStart && sample.loopStart >= 0.0;
        const auto mode   = setup.loop != Loop::FromFile ? setup.loop : inFile ? Loop::Continuous : Loop::None;
        r.oneShot         = mode == Loop::OneShot;
        if (mode == Loop::Continuous || mode == Loop::Sustain)
        {
            r.loopStart = setup.loopStart >= 0 ? (double) setup.loopStart : inFile ? sample.loopStart : 0.0;
            r.loopEnd   = juce::jmin(length, 1.0 + (setup.loopEnd >= 0 ? (double) setup.loopEnd
                                                                       : inFile ? sample.loopEnd : length));
            r.loops     = r.loopEnd - r.loopStart >= 2.0;
            r.loopsOnlyWhileHeld = mode == Loop::Sustain;
        }
        return r;
    }

    static void loadOne(SampledInstrument& target, const juce::File& file, juce::AudioFormatManager& formats)
    {
        juce::int64 bytes  = 0;
        const auto  sample = decode(file, formats, bytes);
        if (sample.clip == nullptr)
        {
            target.problem = sample.tooBig ? "The recording is too big" : "This isn't a recording that can be read";
            return;
        }
        SfzRegion setup;
        setup.rootFromFile = true;
        setup.release      = 0.15f;
        target.regions.push_back(regionFor(setup, sample));
    }

    void loadSfz(SampledInstrument& target, const juce::File& file, juce::AudioFormatManager& formats) const
    {
        const auto folder  = file.getParentDirectory();
        const auto parsed  = SfzParser::parse(file.loadFileAsString().toStdString(),
            [&folder](const std::string& path) -> std::optional<std::string>
            {
                const auto included = beside(folder, path);
                if (! included.existsAsFile())
                    return {};
                return included.loadFileAsString().toStdString();
            });

        std::map<std::string, Decoded> samples;
        juce::int64                    bytes   = 0;
        int                            missing = 0;
        for (const auto& setup : parsed.regions)
        {
            if (stopping_)
                return;
            auto found = samples.find(setup.sample);
            if (found == samples.end())
            {
                found = samples.emplace(setup.sample, decode(beside(folder, setup.sample), formats, bytes)).first;
                missing += found->second.clip == nullptr ? 1 : 0;
            }
            if (found->second.tooBig)
            {
                target.regions.clear();
                target.problem = "The instrument is too big to hold in memory";
                return;
            }
            if (found->second.clip != nullptr)
                target.regions.push_back(regionFor(setup, found->second));
        }

        if (missing > 0)
            target.problem = juce::String(missing) + (missing == 1 ? " recording is" : " recordings are") + " missing or can't be read";
        else if (parsed.regions.empty())
            target.problem = "There is nothing in it that can be played";
    }

    /** @p path from a file in @p folder. Most instruments are made on Windows, so
        the slashes may be backwards, and the capitals not as they are on disk. */
    static juce::File beside(const juce::File& folder, const std::string& path)
    {
        const auto text = juce::String::fromUTF8(path.c_str()).replaceCharacter('\\', '/');
        if (juce::File::isAbsolutePath(text))
            return juce::File(text);

        auto at = folder;
        for (const auto& part : juce::StringArray::fromTokens(text, "/", ""))
        {
            if (part.isEmpty() || part == ".")
                continue;
            if (part == "..")
            {
                at = at.getParentDirectory();
                continue;
            }
            auto next = at.getChildFile(part);
            if (! next.exists())
                for (const auto& entry : juce::RangedDirectoryIterator(at, false, "*", juce::File::findFilesAndDirectories))
                    if (entry.getFile().getFileName().equalsIgnoreCase(part))
                    {
                        next = entry.getFile();
                        break;
                    }
            at = next;
        }
        return at;
    }

    std::map<juce::String, std::shared_ptr<SampledInstrument>> instruments_;
    std::atomic<bool>                                          stopping_ { false };
    juce::ThreadPool                                           pool_; // last: stops before the instruments go

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SampleLibrary)
};

} // namespace looper::engine
