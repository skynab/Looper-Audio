#pragma once

#include <array>
#include <cmath>
#include <cstddef>

#include <juce_gui_basics/juce_gui_basics.h>

namespace looper
{
/** The note lengths a delay can keep to, wherever one is offered. */
namespace delaytimes
{
    struct Length { const char* name; float beats; };
    inline constexpr std::array<Length, 9> kLengths {{
        { "Free time", 0.0f }, { "1/16", 0.25f }, { "1/8 triplet", 1.0f / 3.0f }, { "1/8", 0.5f },
        { "1/4 triplet", 2.0f / 3.0f }, { "1/8 dotted", 0.75f }, { "1/4", 1.0f }, { "1/4 dotted", 1.5f },
        { "1/2", 2.0f } }};

    /** The menu's id for the nearest length; anything unset is free time. */
    inline int idFor(float beats)
    {
        int best = 0;
        for (int i = 1; beats > 0.0f && i < (int) kLengths.size(); ++i)
            if (best == 0 || std::abs(kLengths[(size_t) i].beats - beats)
                                 < std::abs(kLengths[(size_t) best].beats - beats))
                best = i;
        return best + 1;
    }

    inline float beatsFor(int id)
    {
        return kLengths[(size_t) juce::jlimit(0, (int) kLengths.size() - 1, id - 1)].beats;
    }

    inline void fill(juce::ComboBox& box)
    {
        for (int i = 0; i < (int) kLengths.size(); ++i)
            box.addItem(kLengths[(size_t) i].name, i + 1);
        box.setSelectedId(1, juce::dontSendNotification);
        box.setTooltip("A note length keeps the echoes in time when the tempo changes");
    }
}

/**
    The second row of the master and send-bus delays: a note length to keep
    to, how much the repeats wear down, and ping-pong. The controls are public
    for the owner to listen to, like the sliders on the row above.
*/
class DelayOptionsRow final : public juce::Component
{
public:
    DelayOptionsRow()
    {
        delaytimes::fill(length);
        addAndMakeVisible(length);

        tone.setRange(0.0, 100.0, 1.0);
        tone.setTextValueSuffix(" % tone");
        tone.setTooltip("How much each repeat wears down, like tape - 0 repeats exactly");
        addAndMakeVisible(tone);

        pingPong.setTooltip("Echoes bounce from side to side");
        addAndMakeVisible(pingPong);
    }

    /** Shows these settings without reporting them as a change. */
    void show(float beats, float toneAmount, bool bouncing)
    {
        length.setSelectedId(delaytimes::idFor(beats), juce::dontSendNotification);
        tone.setValue(toneAmount * 100.0, juce::dontSendNotification);
        pingPong.setToggleState(bouncing, juce::dontSendNotification);
    }

    float beats() const      { return delaytimes::beatsFor(length.getSelectedId()); }
    float toneAmount() const { return (float) (tone.getValue() / 100.0); }

    void resized() override
    {
        auto area = getLocalBounds();
        length.setBounds(area.removeFromLeft(juce::jmin(104, area.getWidth() / 3)));
        area.removeFromLeft(8);
        pingPong.setBounds(area.removeFromRight(juce::jmin(92, area.getWidth() / 2)));
        area.removeFromRight(8);
        tone.setBounds(area);
    }

    juce::ComboBox     length;
    juce::Slider       tone;
    juce::ToggleButton pingPong { "Ping-pong" };
};

} // namespace looper
