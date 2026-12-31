#pragma once

#include <algorithm>
#include <cmath>

#include <juce_audio_basics/juce_audio_basics.h>

namespace looper::engine
{
/**
    Pitch bend and volume as MIDI, in one place so that what is recorded, what
    is played back and what the instruments hear cannot disagree.

    Bend is -1..1, the wheel's full travel, over the standard two semitones.
    Volume is 0..1 and is sent as expression (CC11). Channel volume (CC7) is
    accepted too, since that is what many faders send.
*/
struct PerformanceControls
{
    static constexpr float kBendSemitones = 2.0f;
    static constexpr int   kVolumeCc      = 11;

    static bool isVolume(const juce::MidiMessage& m) noexcept
    {
        return m.isControllerOfType(kVolumeCc) || m.isControllerOfType(7);
    }

    static int   wheelFromBend(float bend) noexcept   { return 8192 + (int) std::lround(std::clamp(bend, -1.0f, 1.0f) * 8191.0f); }
    static float bendFromWheel(int wheel) noexcept    { return std::clamp((float) (wheel - 8192) / 8191.0f, -1.0f, 1.0f); }
    static int   ccFromVolume(float volume) noexcept  { return (int) std::lround(std::clamp(volume, 0.0f, 1.0f) * 127.0f); }
    static float volumeFromCc(int value) noexcept     { return std::clamp((float) value / 127.0f, 0.0f, 1.0f); }

    static juce::MidiMessage bendMessage(float bend)     { return juce::MidiMessage::pitchWheel(1, wheelFromBend(bend)); }
    static juce::MidiMessage volumeMessage(float volume) { return juce::MidiMessage::controllerEvent(1, kVolumeCc, ccFromVolume(volume)); }
};

} // namespace looper::engine
