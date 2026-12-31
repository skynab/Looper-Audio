#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AutomationGeometry.h"
#include "app/TimelineGeometry.h"
#include "app/TrackColours.h"
#include "model/AutomationLane.h"
#include "model/Track.h"

namespace looper
{
/**
    Draws and edits one track's automation curve.

    Automation has been real in the engine for a long time — recorded by
    touching a fader with Rec Auto armed, exported sample-accurately — but it
    was **write-only and invisible**: nothing drew a curve, nothing could move
    a breakpoint, and the only way to fix a bad move was to clear the lane and
    perform it again. This is the missing half.

    Its own pane rather than a row in the arrangement, deliberately. The
    arrangement already carries three drag protocols (clips, files from the
    browser, dock panels) whose separation is load-bearing enough to be
    documented; adding a fourth that shares a coordinate space with clip
    dragging is how you get a click that moves a clip when it meant to add a
    breakpoint. A pane has its own coordinate space and its own gestures, and
    the dockable workspace exists precisely so it can be on screen next to the
    arrangement rather than instead of it.

    The x axis comes from the same TimelineGeometry the arrangement uses, so a
    curve lines up with the bars above it rather than approximately with them.
*/
class AutomationPane final : public juce::Component
{
public:
    /** A gesture finished and the lane should be committed as one undo step.
        The lane is passed whole rather than as a delta: the edits here are
        add/move/remove on a sorted list, and replaying those against the
        document would mean implementing the same sort twice. */
    std::function<void(const AutomationTarget&, const model::AutomationLane&)> onLaneEdited;

    /** The control shown is to be moved by a MIDI controller. */
    std::function<void(const AutomationTarget&)> onLearnRequested;

    /** Something the picker offers. Those in a group are listed under it. */
    struct Choice
    {
        AutomationTarget target;
        juce::String     group, name;
    };

    /** Asked as the picker opens, rather than kept up to date: a hosted plugin
        can have thousands of parameters. */
    std::function<std::vector<Choice>()> onChoicesWanted;

    /** A drag is starting/ending. Used to make a whole drag one undo step, the
        same technique the mixer faders use. */
    std::function<void()> onEditGestureStart;
    std::function<void()> onEditGestureEnd;

    AutomationPane()
    {
        paramBox_.beforePopup = [this] { fillPicker(); };
        paramBox_.onChange = [this]
        {
            const int index = paramBox_.getSelectedId() - 1;
            if (index < 0 || index >= (int) choices_.size())
                return;
            setTarget(choices_[(size_t) index].target);
            if (onParamChanged)
                onParamChanged(target_);
        };
        setTarget({});
        addAndMakeVisible(paramBox_);

        clearButton_.setButtonText("Clear");
        clearButton_.setTooltip("Remove every point on this lane");
        clearButton_.onClick = [this]
        {
            if (! hasTrack_)
                return;
            lane_.clear();
            commit();
        };
        addAndMakeVisible(clearButton_);

        learnButton_.setButtonText("MIDI Learn");
        learnButton_.setTooltip("Move this with a knob or fader on a MIDI controller");
        learnButton_.onClick = [this]
        {
            if (hasTrack_ && onLearnRequested)
                onLearnRequested(target_);
        };
        addAndMakeVisible(learnButton_);

        hintLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
        hintLabel_.setInterceptsMouseClicks(false, false);
        hintLabel_.setText("Click to add a point - drag to move - right-click to remove",
                           juce::dontSendNotification);
        addAndMakeVisible(hintLabel_);

        // Which track this is editing. The same complaint the arrangement's
        // track-identity headers answered: a curve with no name on it is a
        // curve you cannot be sure belongs to the track you think it does.
        nameLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        nameLabel_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(nameLabel_);
    }

    /** Fired when the parameter picker changes, so the owner can hand over
        that parameter's lane. */
    std::function<void(const AutomationTarget&)> onParamChanged;

    const AutomationTarget& target() const noexcept { return target_; }

    /** Shows a different control. @p name and @p range describe an effect's
        setting; the track's own controls have theirs already. */
    void setTarget(const AutomationTarget& target, const juce::String& name = {}, const AutomationRange& range = {})
    {
        if (! (target_ == target))
            dragging_ = -1; // the point being dragged was on the other lane
        target_ = target;
        range_  = target.isEffect() ? range : automationRangeFor(target.param);
        paramBox_.setText(target.isEffect() ? name : trackControlName(target.param), juce::dontSendNotification);
        repaint();
    }

    static juce::String trackControlName(model::TrackParam param)
    {
        switch (param)
        {
            case model::TrackParam::Gain:      return "Volume";
            case model::TrackParam::Pan:       return "Pan";
            case model::TrackParam::SendLevel: return "Send";
        }
        return {};
    }

    /** Shows @p lane for @p trackName. @p totalBeats sizes the view. */
    void setLane(const juce::String& trackName, model::TrackType type,
                 const model::AutomationLane& lane, double totalBeats)
    {
        trackName_  = trackName;
        trackType_  = type;
        nameLabel_.setText(juce::String(trackTypeTag(type)) + "  " + trackName,
                           juce::dontSendNotification);
        lane_       = lane;
        totalBeats_ = juce::jmax(4.0, totalBeats);
        hasTrack_   = true;
        repaint();
    }

    void setNoTrackSelected()
    {
        nameLabel_.setText({}, juce::dontSendNotification);
        hasTrack_ = false;
        lane_.clear();
        repaint();
    }

    /** Keeps the horizontal scale in step with the arrangement. */
    void setZoom(float zoom)
    {
        timeline_.zoom = juce::jlimit(0.1f, 16.0f, zoom);
        repaint();
    }

    /** The playhead, in beats, so the curve can be read against what is
        currently sounding. */
    void setPlayheadBeat(double beat)
    {
        if (std::abs(beat - playheadBeat_) < 1.0e-9)
            return;
        playheadBeat_ = beat;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds();
        g.fillAll(juce::Colour(0xff1b1b1f));

        bounds.removeFromTop(kToolbarHeight);

        if (! hasTrack_)
        {
            g.setColour(juce::Colours::grey);
            g.drawText("Select a track to edit its automation", bounds,
                       juce::Justification::centred);
            return;
        }

        const auto lane  = laneBounds();
        const auto& range = range_;

        g.setColour(juce::Colour(0xff141417));
        g.fillRect(lane);

        drawGrid(g, lane, range);
        drawCurve(g, lane, range);
        drawPlayhead(g, lane);

        g.setColour(juce::Colours::white.withAlpha(0.5f));
        g.setFont(juce::Font(juce::FontOptions(11.0f)));
        g.drawText(range.topLabel, lane.getX() + 4, lane.getY() + 2, 60, 14,
                   juce::Justification::centredLeft);
        g.drawText(range.bottomLabel, lane.getX() + 4, lane.getBottom() - 16, 60, 14,
                   juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto toolbar = getLocalBounds().removeFromTop(kToolbarHeight).reduced(4, 3);
        paramBox_.setBounds(toolbar.removeFromLeft(juce::jlimit(110, 220, toolbar.getWidth() / 4)));
        toolbar.removeFromLeft(6);
        clearButton_.setBounds(toolbar.removeFromLeft(60));
        toolbar.removeFromLeft(6);
        learnButton_.setBounds(toolbar.removeFromLeft(90));
        toolbar.removeFromLeft(10);
        nameLabel_.setBounds(toolbar.removeFromLeft(140));
        hintLabel_.setBounds(toolbar);
    }

    // ---- editing ----
    void mouseDown(const juce::MouseEvent& event) override
    {
        if (! hasTrack_ || ! laneBounds().contains(event.getPosition()))
            return;

        const auto& range = range_;
        const auto lane  = laneBounds();

        const double beat  = beatForX((float) event.position.x);
        const int    index = pointUnder(event.position, lane, range);

        // Right-click (or a modifier) removes. Checked before the add path so
        // a right-click on a point can't add one on top of it.
        if (event.mods.isPopupMenu() || event.mods.isAltDown())
        {
            if (index >= 0)
            {
                lane_.removePointAt(index);
                commit();
            }
            return;
        }

        if (onEditGestureStart)
            onEditGestureStart();

        if (index >= 0)
        {
            dragging_ = index;
        }
        else
        {
            // A click on empty space adds a point where the cursor is, and
            // leaves it grabbed — so the common gesture (click, then drag to
            // the value you wanted) is one movement rather than two.
            const float value = automation_.valueForY((float) event.position.y, range,
                                                      (float) lane.getY(),
                                                      (float) lane.getHeight());

            lane_.addPoint(beat, value);
            dragging_ = lane_.indexNear(beat, 1.0e-6);
            repaint();
        }
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (dragging_ < 0)
            return;

        const auto& range = range_;
        const auto lane  = laneBounds();

        const double beat  = juce::jmax(0.0, beatForX((float) event.position.x));
        const float  value = automation_.valueForY((float) event.position.y, range,
                                                 (float) lane.getY(), (float) lane.getHeight());

        // The point may have been reordered past a neighbour, so the index it
        // moved to is what the rest of the drag has to follow.
        dragging_ = lane_.movePoint(dragging_, beat, value);
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging_ < 0)
            return;

        dragging_ = -1;
        commit();

        if (onEditGestureEnd)
            onEditGestureEnd();
    }

    // ---- testing seams ----
    void chooseForTesting(int index)
    {
        fillPicker();
        paramBox_.setSelectedId(index + 1, juce::sendNotificationSync);
    }
    const std::vector<Choice>& choicesForTesting() const noexcept { return choices_; }
    const model::AutomationLane& laneForTesting() const noexcept { return lane_; }
    juce::Rectangle<int>         laneBoundsForTesting() const { return laneBounds(); }
    float                        xForBeatForTesting(double beat) const
    {
        return timeline_.xForBeat(beat);
    }

private:
    static constexpr int kToolbarHeight = 28;

    juce::Rectangle<int> laneBounds() const
    {
        return getLocalBounds().withTrimmedTop(kToolbarHeight).reduced(2);
    }

    double beatForX(float x) const { return timeline_.beatForX(x); }

    int pointUnder(juce::Point<float> position, juce::Rectangle<int> lane,
                   const AutomationRange& range) const
    {
        const auto& points = lane_.points();

        for (int i = 0; i < (int) points.size(); ++i)
        {
            const float px = timeline_.xForBeat(points[(size_t) i].beat);
            const float py = automation_.yForValue(points[(size_t) i].value, range,
                                                 (float) lane.getY(), (float) lane.getHeight());

            if (automation_.hitsPoint(position.x, position.y, px, py))
                return i;
        }

        return -1;
    }

    void commit()
    {
        repaint();
        if (onLaneEdited)
            onLaneEdited(target_, lane_);
    }

    void drawGrid(juce::Graphics& g, juce::Rectangle<int> lane, const AutomationRange& range) const
    {
        // The value the parameter has with no automation at all: the line a
        // flat lane sits on, and the one a curve is read as departing from.
        const float defaultY = automation_.yForValue(range.defaultValue, range,
                                                   (float) lane.getY(), (float) lane.getHeight());
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.drawHorizontalLine((int) defaultY, (float) lane.getX(), (float) lane.getRight());

        // Bar lines, matching the arrangement's.
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        for (int bar = 0; ; ++bar)
        {
            const float x = timeline_.xForBeat((double) bar * 4.0);
            if (x > (float) lane.getRight())
                break;
            if (x >= (float) lane.getX())
                g.drawVerticalLine((int) x, (float) lane.getY(), (float) lane.getBottom());
        }
    }

    void drawCurve(juce::Graphics& g, juce::Rectangle<int> lane, const AutomationRange& range) const
    {
        const auto& points = lane_.points();
        const auto  colour = juce::Colour(0xffffa726);

        if (points.empty())
        {
            // A flat line at the default, so an empty lane reads as "no
            // automation, sitting here" rather than as an empty panel that
            // might be broken.
            const float y = automation_.yForValue(range.defaultValue, range,
                                                (float) lane.getY(), (float) lane.getHeight());
            g.setColour(colour.withAlpha(0.35f));
            g.drawHorizontalLine((int) y, (float) lane.getX(), (float) lane.getRight());
            return;
        }

        juce::Path path;
        bool       started = false;

        const auto yFor = [&](float value)
        {
            return automation_.yForValue(value, range, (float) lane.getY(), (float) lane.getHeight());
        };

        // Before the first point the lane holds the first value, and after the
        // last it holds the last — drawn, because that hold is what actually
        // plays and a curve that started at the first point would misrepresent
        // the whole span before it.
        path.startNewSubPath((float) lane.getX(), yFor(points.front().value));
        started = true;

        for (const auto& point : points)
            path.lineTo(timeline_.xForBeat(point.beat), yFor(point.value));

        path.lineTo((float) lane.getRight(), yFor(points.back().value));

        if (started)
        {
            g.setColour(colour);
            g.strokePath(path, juce::PathStrokeType(1.5f));
        }

        for (int i = 0; i < (int) points.size(); ++i)
        {
            const float px = timeline_.xForBeat(points[(size_t) i].beat);
            const float py = yFor(points[(size_t) i].value);

            g.setColour(i == dragging_ ? juce::Colours::white : colour);
            g.fillEllipse(px - 3.5f, py - 3.5f, 7.0f, 7.0f);
        }
    }

    void drawPlayhead(juce::Graphics& g, juce::Rectangle<int> lane) const
    {
        const float x = timeline_.xForBeat(playheadBeat_);
        if (x < (float) lane.getX() || x > (float) lane.getRight())
            return;

        g.setColour(juce::Colours::white.withAlpha(0.5f));
        g.drawVerticalLine((int) x, (float) lane.getY(), (float) lane.getBottom());
    }

    /** Fills the picker with what the track has now. A long list is split up:
        a menu taller than the screen is no way to find anything. */
    void fillPicker()
    {
        constexpr int kPerMenu = 40;

        choices_.clear();
        for (auto param : { model::TrackParam::Gain, model::TrackParam::Pan, model::TrackParam::SendLevel })
            choices_.push_back({ { param, -1, {} }, {}, trackControlName(param) });
        if (hasTrack_ && onChoicesWanted)
            for (auto& choice : onChoicesWanted())
                choices_.push_back(std::move(choice));

        const auto shown = paramBox_.getText();
        paramBox_.clear(juce::dontSendNotification);
        auto& menu = *paramBox_.getRootMenu();

        for (size_t from = 0; from < choices_.size();)
        {
            size_t to = from;
            while (to < choices_.size() && choices_[to].group == choices_[from].group
                   && choices_[to].target.slot == choices_[from].target.slot)
                ++to;

            const auto add = [&](juce::PopupMenu& into, size_t a, size_t b)
            {
                for (size_t i = a; i < b; ++i)
                    into.addItem((int) i + 1, choices_[i].name, true, choices_[i].target == target_);
            };

            if (choices_[from].group.isEmpty())
            {
                add(menu, from, to);
            }
            else
            {
                juce::PopupMenu group;
                if (to - from <= (size_t) kPerMenu)
                    add(group, from, to);
                else
                    for (size_t a = from; a < to; a += (size_t) kPerMenu)
                    {
                        const size_t    b = juce::jmin(to, a + (size_t) kPerMenu);
                        juce::PopupMenu part;
                        add(part, a, b);
                        group.addSubMenu(juce::String((int) (a - from) + 1) + " - " + juce::String((int) (b - from)), part);
                    }
                menu.addSubMenu(choices_[from].group, group);
            }
            from = to;
        }
        paramBox_.setText(shown, juce::dontSendNotification);
    }

    struct Picker final : juce::ComboBox
    {
        std::function<void()> beforePopup;
        void showPopup() override
        {
            if (beforePopup)
                beforePopup();
            juce::ComboBox::showPopup();
        }
    };

    Picker              paramBox_;
    std::vector<Choice> choices_; // an item's id is its place here, from 1
    juce::TextButton clearButton_;
    juce::TextButton learnButton_;
    juce::Label      hintLabel_;
    juce::Label      nameLabel_;

    // One geometry per axis: beats-to-pixels is the arrangement's (so a curve
    // lines up with the bars above it), value-to-pixels is this pane's own.
    TimelineGeometry   timeline_;
    AutomationGeometry automation_;

    AutomationTarget     target_;
    AutomationRange      range_;
    model::AutomationLane lane_;
    juce::String         trackName_;
    model::TrackType     trackType_ = model::TrackType::Instrument;
    double               totalBeats_   = 64.0;
    double               playheadBeat_ = 0.0;
    bool                 hasTrack_     = false;
    int                  dragging_     = -1;
};

} // namespace looper
