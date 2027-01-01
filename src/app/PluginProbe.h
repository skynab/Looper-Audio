#pragma once

#include <functional>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "engine/PluginHost.h"

namespace looper::pluginprobe
{
/**
    Finding out what is in a plugin's file means loading it and running its code,
    and some crash or never come back. So it is done by another process: this
    same app, started with kArgument and no window. All that reaches the one with
    the user's song in it is a file of results, or the lack of one.
*/
inline const char* const kArgument = "--probe-plugin";

enum class Outcome
{
    Finished, // which includes finding nothing: not every file is a plugin
    Crashed,
    TimedOut,
    Cancelled,
    NotStarted // the other process couldn't be; no fault of the plugin's
};

struct Result
{
    Outcome                              outcome = Outcome::NotStarted;
    std::vector<juce::PluginDescription> found;
};

/** The command that starts a probe, given the file that says what to look at. */
using Command = std::function<juce::StringArray(const juce::File& request)>;

/** This app's own. */
juce::StringArray commandForThisApp(const juce::File& request);

/** Looks at one plugin in a process of its own, and waits for it. Not to be
    called on the message thread: it can take as long as @p timeoutMs. */
Result probe(const engine::PluginCandidate& plugin, const Command& command, int timeoutMs,
             const std::function<bool()>& shouldStop);

/** The other side: does what @p request asks, writes down what it found, and ends
    the process. */
[[noreturn]] void runAndExit(const juce::File& request);

/** Keeps the system from showing a message box if this process crashes, which
    would leave it waiting for someone to press OK. */
void crashQuietly();

/** Writes @p found where the process that sent @p request will look. For
    runAndExit, and for tests that play its part. */
bool answer(const juce::File& request, const std::vector<juce::PluginDescription>& found);
engine::PluginCandidate readRequest(const juce::File& request);

} // namespace looper::pluginprobe
