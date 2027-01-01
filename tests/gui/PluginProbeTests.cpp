#include <catch2/catch_test_macros.hpp>

#include <app/PluginProbe.h>

#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Looking into plugins that misbehave. The other process is this program again,
// running one of the hidden tests below, so the crashes and hangs are real ones.

using namespace looper;
using pluginprobe::Outcome;

namespace
{
    constexpr const char* kRequestVariable = "LOOPER_TEST_PROBE_REQUEST";

    void setVariable(const juce::String& value)
    {
       #if JUCE_WINDOWS
        _putenv_s(kRequestVariable, value.toRawUTF8());
       #else
        setenv(kRequestVariable, value.toRawUTF8(), 1);
       #endif
    }

    juce::File requestForThisProcess()
    {
        return juce::File(juce::SystemStats::getEnvironmentVariable(kRequestVariable, {}));
    }

    /** Starts this program as hidden test @p name. */
    pluginprobe::Command as(const juce::String& name)
    {
        return [name](const juce::File& request) -> juce::StringArray
        {
            setVariable(request.getFullPathName());
            return { juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName(), name };
        };
    }

    juce::PluginDescription describe(const juce::String& format, const juce::String& identifier, const juce::String& name)
    {
        juce::PluginDescription d;
        d.pluginFormatName = format;
        d.fileOrIdentifier = identifier;
        d.name             = name;
        return d;
    }

    const engine::PluginCandidate kPlugin { "VST3", "/a folder/Gr\xc3\xb6\xc3\x9f" "e & \"Co\".vst3" };
    constexpr int                 kPlenty = 30000;
}

// ---- the other process ----

TEST_CASE("probe child answers", "[.]")
{
    const auto request = requestForThisProcess();
    const auto plugin  = pluginprobe::readRequest(request);
    const auto id      = juce::String::fromUTF8(plugin.identifier.c_str());
    pluginprobe::answer(request, { describe("VST3", id, "One"), describe("VST3", id, "Two") });
}

TEST_CASE("probe child crashes", "[.]")
{
    pluginprobe::crashQuietly();
    volatile int* nowhere = nullptr;
    *nowhere = 1;
}

TEST_CASE("probe child answers and then crashes", "[.]")
{
    pluginprobe::crashQuietly();
    pluginprobe::answer(requestForThisProcess(), { describe("VST3", "x", "Good") });
    std::abort();
}

TEST_CASE("probe child hangs", "[.]")
{
    juce::Thread::sleep(60000);
}

// ---- this one ----

TEST_CASE("What another process finds in a plugin comes back", "[gui][plugin][probe]")
{
    const auto result = pluginprobe::probe(kPlugin, as("probe child answers"), kPlenty, {});
    REQUIRE(result.outcome == Outcome::Finished);
    REQUIRE(result.found.size() == 2);
    CHECK(result.found[0].name == "One");
    CHECK(result.found[1].fileOrIdentifier == juce::String::fromUTF8(kPlugin.identifier.c_str()));
}

TEST_CASE("A plugin that crashes is only a failed result", "[gui][plugin][probe]")
{
    CHECK(pluginprobe::probe(kPlugin, as("probe child crashes"), kPlenty, {}).outcome == Outcome::Crashed);

    // One that has already done what was asked is good enough to use.
    const auto late = pluginprobe::probe(kPlugin, as("probe child answers and then crashes"), kPlenty, {});
    CHECK(late.outcome == Outcome::Finished);
    CHECK(late.found.size() == 1);
}

TEST_CASE("A plugin that hangs is given up on", "[gui][plugin][probe]")
{
    const auto started = juce::Time::getMillisecondCounter();
    CHECK(pluginprobe::probe(kPlugin, as("probe child hangs"), 1000, {}).outcome == Outcome::TimedOut);
    CHECK(pluginprobe::probe(kPlugin, as("probe child hangs"), kPlenty, [] { return true; }).outcome == Outcome::Cancelled);
    CHECK(juce::Time::getMillisecondCounter() - started < 15000);
}

TEST_CASE("Not being able to look isn't held against the plugin", "[gui][plugin][probe]")
{
    const auto nothing = [](const juce::File&) -> juce::StringArray { return { "/no/such/program" }; };
    const auto outcome = pluginprobe::probe(kPlugin, nothing, kPlenty, {}).outcome;
   #if JUCE_WINDOWS
    CHECK(outcome == Outcome::NotStarted);
   #else
    CHECK(outcome != Outcome::Finished); // there, starting it seems to work and then doesn't
   #endif
}

namespace
{
    /** Plugins that are only names, and a record of whether any was loaded. */
    struct Installed
    {
        juce::StringArray            files;
        std::map<juce::String, bool> outOfDate;
        int                          loaded = 0;
    };

    class PretendFormat final : public juce::AudioPluginFormat
    {
    public:
        explicit PretendFormat(Installed& installed) : installed_(installed) {}

        juce::String getName() const override { return "Pretend"; }
        void findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>& found, const juce::String& file) override
        {
            ++installed_.loaded;
            found.add(new juce::PluginDescription(describe("Pretend", file, "Loaded")));
        }
        bool fileMightContainThisPluginType(const juce::String&) override { return true; }
        juce::String getNameOfPluginFromIdentifier(const juce::String& id) override { return id; }
        bool pluginNeedsRescanning(const juce::PluginDescription& d) override { return installed_.outOfDate[d.fileOrIdentifier]; }
        bool doesPluginStillExist(const juce::PluginDescription& d) override { return installed_.files.contains(d.fileOrIdentifier); }
        bool canScanForPlugins() const override { return true; }
        bool isTrivialToScan() const override { return true; }
        juce::StringArray searchPathsForPlugins(const juce::FileSearchPath&, bool, bool) override { return installed_.files; }
        juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
        bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }

    protected:
        void createPluginInstance(const juce::PluginDescription&, double, int, PluginCreationCallback done) override { done(nullptr, "no"); }

    private:
        Installed& installed_;
    };

    /** Only ours: whatever this machine really has installed is beside the point. */
    std::vector<engine::PluginCandidate> pretendOnes(std::vector<engine::PluginCandidate> all)
    {
        std::erase_if(all, [](const auto& c) { return c.format != "Pretend"; });
        return all;
    }
}

TEST_CASE("A scan covers what is new or changed, and loads nothing itself", "[gui][plugin][probe]")
{
    Installed          installed;
    engine::PluginHost host;
    host.addFormat(std::make_unique<PretendFormat>(installed));

    for (int i = 0; i < 100; ++i)
        installed.files.add("plugin " + juce::String(i));
    const auto all = pretendOnes(host.pluginsToProbe());
    REQUIRE(all.size() == 100); // however many there are
    for (const auto& c : all)
        host.addProbed(c, { describe("Pretend", c.identifier, "First") });
    CHECK(pretendOnes(host.pluginsToProbe()).empty());
    CHECK(host.knownPlugins().size() == 100);

    installed.outOfDate["plugin 7"] = true;
    const auto changed = pretendOnes(host.pluginsToProbe());
    REQUIRE(changed.size() == 1);
    host.addProbed(changed[0], { describe("Pretend", "plugin 7", "Second") });
    CHECK(host.knownPlugins().size() == 100); // replaced, not added to

    installed.files.removeString("plugin 3");
    CHECK(pretendOnes(host.pluginsToProbe()).size() == 1); // number 7, still said to be out of date
    CHECK(host.knownPlugins().size() == 99);
    CHECK(installed.loaded == 0);
}

TEST_CASE("Plugins that failed are left alone until there is a reason to try again", "[gui][plugin][probe]")
{
    const juce::TemporaryFile file(".plugin");
    file.getFile().replaceWithText("version 1");
    file.getFile().setLastModificationTime(juce::Time(2020, 1, 1, 12, 0));
    const auto path = file.getFile().getFullPathName();

    Installed installed;
    installed.files = { path, "not a plugin" };
    engine::PluginHost first;
    first.addFormat(std::make_unique<PretendFormat>(installed));
    first.addFailure({ "Pretend", path.toStdString() }, "crashed");
    first.addProbed({ "Pretend", "not a plugin" }, {});
    CHECK(pretendOnes(first.pluginsToProbe()).empty());
    REQUIRE(first.failedPlugins().size() == 1); // a file that isn't one is nothing to report
    CHECK(first.failedPlugins()[0].reason == "crashed");

    // It is remembered from one launch to the next.
    engine::PluginHost next;
    next.addFormat(std::make_unique<PretendFormat>(installed));
    next.restoreScanCache(first.saveScanCache());
    CHECK(pretendOnes(next.pluginsToProbe()).empty());
    CHECK(next.failedPlugins().size() == 1);

    file.getFile().setLastModificationTime(juce::Time(2021, 1, 1, 12, 0)); // a new version
    const auto again = pretendOnes(next.pluginsToProbe());
    REQUIRE(again.size() == 1);
    next.addProbed(again[0], { describe("Pretend", path, "Fixed") });
    CHECK(next.failedPlugins().empty());
    CHECK(next.knownPlugins().size() == 1);

    CHECK(pretendOnes(first.pluginsToProbe(true)).size() == 2); // asked to
}
