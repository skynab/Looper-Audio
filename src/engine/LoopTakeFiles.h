#pragma once

#include <memory>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/LoopTakes.h"

namespace looper::engine
{
/** Writes one pass of @p recording to @p destination as a WAV exactly
    @p loopLength samples long, silent wherever the pass has nothing. Every take
    of a loop is then the same length and starts at the same place, so one can
    stand in for another. Message thread. */
inline bool writeLoopTake(juce::AudioFormatReader& recording, const juce::File& destination,
                          const LoopPass& pass, int64_t loopLength)
{
    destination.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(destination.createOutputStream());
    if (stream == nullptr || loopLength <= 0)
        return false;

    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                     .withSampleRate(recording.sampleRate)
                                                     .withNumChannels((int) recording.numChannels)
                                                     .withBitsPerSample(24));
    if (writer == nullptr)
        return false;

    constexpr int            kChunk = 65536;
    juce::AudioBuffer<float> chunk((int) recording.numChannels, kChunk);

    for (int64_t at = 0; at < loopLength; at += kChunk)
    {
        const int count = (int) juce::jmin((int64_t) kChunk, loopLength - at);
        chunk.clear();

        const int64_t from = juce::jmax(at, pass.loopOffset);
        const int64_t to   = juce::jmin(at + count, pass.loopOffset + pass.length);
        if (to > from && ! recording.read(&chunk, (int) (from - at), (int) (to - from),
                                          pass.recordingOffset + (from - pass.loopOffset), true, true))
            return false;

        if (! writer->writeFromAudioSampleBuffer(chunk, 0, count))
            return false;
    }
    return true;
}

} // namespace looper::engine
