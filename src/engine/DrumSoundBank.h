#pragma once

#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "engine/ClipData.h"
#include "engine/DrumModel.h"

namespace looper::engine
{
/** A modelled drum sound as DrumSampleVoice plays it: every strength and take,
    already decoded. Filled in on a worker thread; until `ready` is set the
    audio thread must not touch anything else here, and the pad is silent. */
struct DrumHitSet
{
    std::atomic<bool>     ready { false };
    int                   strengths = 0;
    int                   takes     = 0;
    std::vector<ClipData> clips; // [strength * takes + take]

    const ClipData* clipFor(int strength, int take) const noexcept
    {
        return &clips[(size_t) (strength * takes + take)];
    }
};

/** Renders @p spec into @p set and publishes it. */
inline void fillDrumHitSet(DrumHitSet& set, const DrumModelSpec& spec)
{
    auto rendered = renderDrumModel(spec);

    set.strengths = rendered.strengths;
    set.takes     = rendered.takes;
    set.clips.reserve(rendered.hits.size());
    for (auto& hit : rendered.hits)
    {
        const int length = (int) hit.left.size();

        ClipData clip;
        clip.audio.setSize(2, length);
        clip.audio.copyFrom(0, 0, hit.left.data(), length);
        clip.audio.copyFrom(1, 0, hit.right.data(), length);
        clip.sourceSampleRate = (double) kDrumModelSampleRate;
        clip.numChannels      = 2;
        clip.lengthSamples    = length;
        set.clips.push_back(std::move(clip));

        hit = {}; // a crash is large; don't hold it twice
    }
    set.ready.store(true, std::memory_order_release);
}

/**
    Every modelled drum sound in use, rendered once each and shared by all
    tracks.

    In the background, because a kit takes about a second (several in a debug
    build) and that would otherwise be spent with the window frozen. A sound is
    handed out at once and fills in when it is done, so nothing has to be told
    again. Message thread only, apart from the worker it owns.
*/
class DrumSoundBank
{
public:
    DrumSoundBank()
        : pool_(juce::ThreadPoolOptions{}
                    .withThreadName("Drum sounds")
                    .withNumberOfThreads(2)
                    .withDesiredThreadPriority(juce::Thread::Priority::low))
    {
    }

    /** Drops whatever has not started and waits for what has. */
    ~DrumSoundBank() { pool_.removeAllJobs(true, 60000); }

    /** The sound with this id, or nullptr if there is no such sound (a project
        from a newer version). */
    std::shared_ptr<const DrumHitSet> get(const std::string& id)
    {
        const auto* spec = findDrumModelSpec(id.c_str());
        if (spec == nullptr)
            return nullptr;

        auto& set = sets_[id];
        if (set == nullptr)
        {
            set = std::make_shared<DrumHitSet>();
            pool_.addJob([target = set, spec] { fillDrumHitSet(*target, *spec); });
        }
        return set;
    }

    /** Blocks until everything asked for is playable. For an export, which
        would otherwise render the first notes of a new kit as silence. */
    void waitUntilReady() const
    {
        for (const auto& entry : sets_)
            while (! entry.second->ready.load(std::memory_order_acquire))
                juce::Thread::sleep(2);
    }

private:
    std::map<std::string, std::shared_ptr<DrumHitSet>> sets_;
    juce::ThreadPool                                   pool_; // last: stops before the sets go

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DrumSoundBank)
};

} // namespace looper::engine
