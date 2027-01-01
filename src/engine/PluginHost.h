#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "engine/PluginModule.h"

namespace looper::engine
{
/** One plugin the host knows about, in the plain terms the document and UI
    use — no juce::PluginDescription, for the same reason model::PluginRef
    isn't one: it keeps the boundary in one place. */
struct PluginEntry
{
    std::string format;      // "VST3", "AudioUnit"
    std::string identifier;  // what the format needs to find it again
    std::string name;
    bool        isInstrument = false;
    int         numInputs    = 0;
    int         numOutputs   = 0;
};

/** Something that may be a plugin and hasn't been looked into. */
struct PluginCandidate
{
    std::string format, identifier;

    bool operator==(const PluginCandidate&) const = default;
};

/** One that was looked into and is not to be loaded. */
struct PluginFailure
{
    PluginCandidate plugin;
    std::string     reason; // empty if it is simply not a plugin
    juce::int64     modified = 0; // the file's time then: a new version gets another chance
};

/**
    Finding and instantiating plugins. Message thread only — instantiating a
    plugin allocates, loads a binary, and runs third-party initialisation, none
    of which may happen on the audio thread. What reaches the audio thread is
    an already-constructed instance inside a PluginNode, handed over by the
    same chain swap everything else uses.

    **The app never loads a plugin just to see what it is.** That runs
    third-party code that can crash or hang, so it happens in another process
    (see app/PluginProbe.h), and what this class does is decide what needs
    looking at and remember what was found. scanFormat is the in-process way,
    for the bounce tool, which has nothing to lose.

    Note this deliberately keeps its own list of descriptions rather than using
    juce::KnownPluginList: that class (and PluginDirectoryScanner) live only in
    the GUI hosting module, and the headless bounce tool has to be able to scan
    and instantiate too — that's what makes it possible to verify hosting
    against a real plugin rather than a mock.
*/
class PluginHost
{
public:
    PluginHost()
    {
        // Adds whichever formats were compiled in — see the JUCE_PLUGINHOST_*
        // defines in the CMake files. JUCE 8 deleted the old
        // addDefaultFormats() member in favour of a free function per module;
        // PluginModule.h picks the one matching this target.
        LOOPER_ADD_PLUGIN_FORMATS(formatManager_);
    }

    /** Adds a format to those compiled in. */
    void addFormat(std::unique_ptr<juce::AudioPluginFormat> format) { formatManager_.addFormat(std::move(format)); }

    /** Formats actually available in this build, for the UI to offer. */
    std::vector<std::string> availableFormats() const
    {
        std::vector<std::string> names;
        for (auto* format : formatManager_.getFormats())
            names.push_back(format->getName().toStdString());
        return names;
    }

    /** What is installed and not yet known, or known in another version. Forgets
        plugins that have been removed. Those that failed are left out until
        their file changes, unless @p retryFailed. Loads nothing. */
    std::vector<PluginCandidate> pluginsToProbe(bool retryFailed = false)
    {
        if (retryFailed)
            failures_.clear();

        std::vector<PluginCandidate> candidates;
        for (auto* format : formatManager_.getFormats())
        {
            if (! format->canScanForPlugins())
                continue;

            const auto name = format->getName().toStdString();
            descriptions_.erase(std::remove_if(descriptions_.begin(), descriptions_.end(), [&](const auto& d)
            {
                return d.pluginFormatName == format->getName() && ! format->doesPluginStillExist(d);
            }), descriptions_.end());

            for (const auto& found : format->searchPathsForPlugins(format->getDefaultLocationsToSearch(), true, true))
            {
                const PluginCandidate candidate { name, found.toStdString() };
                const auto known = std::find_if(descriptions_.begin(), descriptions_.end(), [&](const auto& d)
                {
                    return d.pluginFormatName == format->getName() && d.fileOrIdentifier == found;
                });
                const bool upToDate = known != descriptions_.end() && ! format->pluginNeedsRescanning(*known);
                if (! upToDate && ! hasFailed(candidate))
                    candidates.push_back(candidate);
            }
        }
        return candidates;
    }

    /** Records what a probe of @p plugin found, in place of anything known of it. */
    void addProbed(const PluginCandidate& plugin, const std::vector<juce::PluginDescription>& found)
    {
        forget(plugin);
        if (found.empty())
            failures_.push_back({ plugin, {}, modificationTime(plugin) });
        descriptions_.insert(descriptions_.end(), found.begin(), found.end());
    }

    void addFailure(const PluginCandidate& plugin, const std::string& reason)
    {
        forget(plugin);
        failures_.push_back({ plugin, reason, modificationTime(plugin) });
    }

    /** Those that crashed or hung, and not the files that weren't plugins. */
    std::vector<PluginFailure> failedPlugins() const
    {
        std::vector<PluginFailure> failed;
        for (const auto& failure : failures_)
            if (! failure.reason.empty())
                failed.push_back(failure);
        return failed;
    }

    /** Loads @p plugin's file and returns what is in it. Runs its code: only for a
        process that can afford to be brought down. */
    std::vector<juce::PluginDescription> examine(const PluginCandidate& plugin)
    {
        std::vector<juce::PluginDescription> descriptions;
        if (auto* format = findFormat(plugin.format))
        {
            juce::OwnedArray<juce::PluginDescription> found;
            format->findAllTypesForFile(found, juce::String::fromUTF8(plugin.identifier.c_str()));
            for (auto* description : found)
                descriptions.push_back(*description);
        }
        return descriptions;
    }

    /** Probes plugins of @p formatName, adding what it finds to the known
        list.

        @p maxToProbe caps how many candidates are examined in one call, since
        probing instantiates each plugin and a machine with a large collection
        can take minutes. Returns how many were probed, so a caller can resume.
        @p deadMansPedal records the plugin being probed so a crash doesn't
        repeat it. */
    int scanFormat(const std::string& formatName, const juce::File& deadMansPedal, int maxToProbe = 64)
    {
        auto* format = findFormat(formatName);
        if (format == nullptr)
            return 0;

        // Whatever was mid-probe when we last died is assumed to be what killed
        // us, and is skipped.
        const auto lastProbed = deadMansPedal.existsAsFile() ? deadMansPedal.loadFileAsString().trim()
                                                             : juce::String();

        const auto identifiers = format->searchPathsForPlugins(format->getDefaultLocationsToSearch(), true, true);

        int probed = 0;
        for (const auto& identifier : identifiers)
        {
            if (probed >= maxToProbe)
                break;
            if (identifier == lastProbed || isKnown(formatName, identifier.toStdString()))
                continue;

            // Written *before* probing: if the probe never returns, this is the
            // record of which plugin to blame.
            deadMansPedal.replaceWithText(identifier);

            juce::OwnedArray<juce::PluginDescription> found;
            format->findAllTypesForFile(found, identifier);
            for (auto* description : found)
                descriptions_.push_back(*description);

            ++probed;
        }

        deadMansPedal.deleteFile(); // got through the batch alive
        return probed;
    }

    /** Everything scanned so far. */
    std::vector<PluginEntry> knownPlugins() const
    {
        std::vector<PluginEntry> entries;
        for (const auto& description : descriptions_)
            entries.push_back(toEntry(description));
        return entries;
    }

    /** Restores a previously saved scan so startup doesn't re-probe
        everything, and saves it back out. The blob is JUCE's own XML. */
    void restoreScanCache(const std::string& xml)
    {
        auto parsed = juce::XmlDocument::parse(juce::String(xml));
        if (parsed == nullptr)
            return;

        descriptions_.clear();
        failures_.clear();
        for (auto* child : parsed->getChildIterator())
        {
            if (child->hasTagName("FAILED"))
            {
                failures_.push_back({ { child->getStringAttribute("format").toStdString(),
                                        child->getStringAttribute("identifier").toStdString() },
                                      child->getStringAttribute("reason").toStdString(),
                                      child->getStringAttribute("modified").getLargeIntValue() });
                continue;
            }

            juce::PluginDescription description;
            if (description.loadFromXml(*child))
                descriptions_.push_back(description);
        }
    }

    std::string saveScanCache() const
    {
        juce::XmlElement root("KNOWNPLUGINS");
        for (const auto& description : descriptions_)
            root.addChildElement(description.createXml().release());
        for (const auto& failure : failures_)
        {
            auto* xml = root.createNewChildElement("FAILED");
            xml->setAttribute("format", juce::String::fromUTF8(failure.plugin.format.c_str()));
            xml->setAttribute("identifier", juce::String::fromUTF8(failure.plugin.identifier.c_str()));
            xml->setAttribute("reason", juce::String::fromUTF8(failure.reason.c_str()));
            xml->setAttribute("modified", juce::String(failure.modified));
        }
        return root.toString().toStdString();
    }

    /** Instantiates a plugin previously scanned, prepared for the given rate
        and block size. Returns nullptr (with a reason in @p errorOut) if it
        isn't known or won't load — a project referencing a plugin this machine
        doesn't have must degrade, not crash. */
    std::unique_ptr<juce::AudioPluginInstance> createInstance(const std::string& format,
                                                              const std::string& identifier,
                                                              double sampleRate, int blockSize,
                                                              std::string* errorOut = nullptr)
    {
        const auto* description = findDescription(format, identifier);
        if (description == nullptr)
        {
            if (errorOut != nullptr)
                *errorOut = "plugin not found: " + identifier;
            return nullptr;
        }

        juce::String error;
        auto instance = formatManager_.createPluginInstance(*description, sampleRate, blockSize, error);
        if (instance == nullptr && errorOut != nullptr)
            *errorOut = error.toStdString();
        return instance;
    }

private:
    /** When a plugin's file was last changed, or 0 for one that isn't a file. */
    static juce::int64 modificationTime(const PluginCandidate& plugin)
    {
        const auto path = juce::String::fromUTF8(plugin.identifier.c_str());
        return juce::File::isAbsolutePath(path) ? juce::File(path).getLastModificationTime().toMilliseconds() : 0;
    }

    bool hasFailed(const PluginCandidate& plugin) const
    {
        for (const auto& failure : failures_)
            if (failure.plugin == plugin)
                return failure.modified == modificationTime(plugin);
        return false;
    }

    void forget(const PluginCandidate& plugin)
    {
        failures_.erase(std::remove_if(failures_.begin(), failures_.end(),
                                       [&](const PluginFailure& f) { return f.plugin == plugin; }), failures_.end());
        descriptions_.erase(std::remove_if(descriptions_.begin(), descriptions_.end(), [&](const auto& d)
        {
            return d.pluginFormatName.toStdString() == plugin.format && d.fileOrIdentifier.toStdString() == plugin.identifier;
        }), descriptions_.end());
    }

    juce::AudioPluginFormat* findFormat(const std::string& name) const
    {
        for (auto* format : formatManager_.getFormats())
            if (format->getName() == juce::String(name))
                return format;
        return nullptr;
    }

    const juce::PluginDescription* findDescription(const std::string& format,
                                                   const std::string& identifier) const
    {
        for (const auto& description : descriptions_)
            if (description.pluginFormatName == juce::String(format)
                && description.fileOrIdentifier == juce::String(identifier))
                return &description;
        return nullptr;
    }

    bool isKnown(const std::string& format, const std::string& identifier) const
    {
        return findDescription(format, identifier) != nullptr;
    }

    static PluginEntry toEntry(const juce::PluginDescription& description)
    {
        PluginEntry entry;
        entry.format       = description.pluginFormatName.toStdString();
        entry.identifier   = description.fileOrIdentifier.toStdString();
        entry.name         = description.name.toStdString();
        entry.isInstrument = description.isInstrument;
        entry.numInputs    = description.numInputChannels;
        entry.numOutputs   = description.numOutputChannels;
        return entry;
    }

    juce::AudioPluginFormatManager        formatManager_;
    std::vector<juce::PluginDescription>  descriptions_;
    std::vector<PluginFailure>            failures_;
};

} // namespace looper::engine
