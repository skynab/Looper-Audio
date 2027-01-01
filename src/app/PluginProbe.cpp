#include "app/PluginProbe.h"

#include <cstdlib>
#include <thread>

#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace looper::pluginprobe
{
namespace
{
    /** If the app that asked has gone, nobody else will stop a plugin that hangs. */
    constexpr int kGiveUpMs = 120000;

    juce::File answerFor(const juce::File& request) { return request.getSiblingFile(request.getFileName() + ".answer"); }

    /** Two files that are gone again when this is. */
    struct Exchange
    {
        juce::File request = juce::File::createTempFile(".probe");
        ~Exchange()
        {
            request.deleteFile();
            answerFor(request).deleteFile();
        }
    };
}

juce::StringArray commandForThisApp(const juce::File& request)
{
    return { juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName(),
             kArgument, request.getFullPathName() };
}

Result probe(const engine::PluginCandidate& plugin, const Command& command, int timeoutMs,
             const std::function<bool()>& shouldStop)
{
    const Exchange exchange;

    // A file rather than arguments: a plugin's identifier can hold anything.
    juce::XmlElement request("PROBE");
    request.setAttribute("format", juce::String::fromUTF8(plugin.format.c_str()));
    request.setAttribute("identifier", juce::String::fromUTF8(plugin.identifier.c_str()));
    if (! request.writeTo(exchange.request))
        return {};

    // Its output is not asked for: a plugin that prints a lot would fill the pipe
    // and wait forever for someone to read it.
    juce::ChildProcess process;
    if (! process.start(command(exchange.request), 0))
        return {};

    const auto started = juce::Time::getMillisecondCounter();
    while (! process.waitForProcessToFinish(50))
    {
        const bool stop = shouldStop != nullptr && shouldStop();
        const bool late = (int) (juce::Time::getMillisecondCounter() - started) > timeoutMs;
        if (stop || late)
        {
            process.kill();
            process.waitForProcessToFinish(2000);
            return { stop ? Outcome::Cancelled : Outcome::TimedOut, {} };
        }
    }

    // The answer and not the exit code: some plugins do their work and then crash
    // on the way out, and those are perfectly usable.
    const auto answered = juce::XmlDocument::parse(answerFor(exchange.request));
    if (answered == nullptr || ! answered->hasTagName("FOUND"))
        return { Outcome::Crashed, {} };

    Result result { Outcome::Finished, {} };
    for (auto* child : answered->getChildIterator())
    {
        juce::PluginDescription description;
        if (description.loadFromXml(*child))
            result.found.push_back(description);
    }
    return result;
}

engine::PluginCandidate readRequest(const juce::File& request)
{
    const auto xml = juce::XmlDocument::parse(request);
    if (xml == nullptr)
        return {};
    return { xml->getStringAttribute("format").toStdString(), xml->getStringAttribute("identifier").toStdString() };
}

bool answer(const juce::File& request, const std::vector<juce::PluginDescription>& found)
{
    juce::XmlElement root("FOUND");
    for (const auto& description : found)
        root.addChildElement(description.createXml().release());
    return root.writeTo(answerFor(request)); // which puts it in place whole
}

void crashQuietly()
{
   #if JUCE_WINDOWS
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    #if defined(_MSC_VER)
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    #endif
   #endif
}

void runAndExit(const juce::File& request)
{
    crashQuietly();
    std::thread([]
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(kGiveUpMs));
        std::_Exit(3);
    }).detach();

    const auto plugin = readRequest(request);
    if (plugin.identifier.empty())
        std::_Exit(2);

    engine::PluginHost host;
    const bool         written = answer(request, host.examine(plugin));

    // At once, without unloading: what is wanted is on disk, and unloading is
    // one more thing for a plugin to hang in.
    std::_Exit(written ? 0 : 2);
}

} // namespace looper::pluginprobe
