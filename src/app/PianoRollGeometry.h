#pragma once

#include <algorithm>
#include <cmath>

namespace looper
{
/**
    Pure geometry for the piano roll: converts between grid rows/steps and
    pixel coordinates, and locates a cell from a point. JUCE-free so the
    conversion math is unit-tested headless — mirrors TimelineGeometry, which
    does the same job for the arrangement's beat/track axes.
*/
struct PianoRollGeometry
{
    float gutterWidth  = 40.0f; // fixed left column for pitch/pad names
    int   numRows       = 24;   // 2 octaves
    int   lowPitch      = 48;   // C3
    int   numSteps      = 16;
    double stepBeats    = 0.25; // one step = a 16th note

    // Bounds on the visible pitch window. Fewer rows = taller rows = zoomed
    // in; the limits keep a row from becoming unclickably thin at one end or
    // the grid from showing more than the 128 MIDI pitches at the other.
    static constexpr int kMinRows = 6;
    static constexpr int kMaxRows = 48;

    int pitchForRow(int row) const noexcept { return lowPitch + (numRows - 1 - row); }
    int rowForPitch(int pitch) const noexcept { return (numRows - 1) - (pitch - lowPitch); }

    /** Sets the visible pitch window, clamped so it always sits inside 0..127
        and shows a sane number of rows. Row count is clamped first, since it
        decides how far down lowPitch is allowed to go. */
    void setPitchRange(int newLowPitch, int newNumRows) noexcept
    {
        numRows  = std::clamp(newNumRows, kMinRows, kMaxRows);
        lowPitch = std::clamp(newLowPitch, 0, 128 - numRows);
    }

    /** Moves the window up or down without changing the zoom. */
    void scrollPitchBy(int semitones) noexcept { setPitchRange(lowPitch + semitones, numRows); }

    /** Changes how many rows are visible, keeping the window in range —
        zooming out near the top of the range pushes lowPitch down to fit. */
    void zoomBy(int rowDelta) noexcept { setPitchRange(lowPitch, numRows + rowDelta); }

    /** The highest pitch currently visible (the top row). */
    int highestPitch() const noexcept { return lowPitch + numRows - 1; }

    /** Width of the scrollable grid area alone (total component width minus the gutter). */
    float gridWidth(float totalWidth) const { return totalWidth - gutterWidth; }

    float colWidth(float totalWidth) const { return gridWidth(totalWidth) / (float) numSteps; }
    float rowHeight(float totalHeight) const { return totalHeight / (float) numRows; }

    /** x-coordinate of a step's left edge, in the whole component (gutter included). */
    float xForStep(int step, float totalWidth) const
    {
        return gutterWidth + (float) step * colWidth(totalWidth);
    }

    /** How late in its step a note may start before it counts as the next one. */
    static constexpr double kLatestOffBeat = 0.75;

    /** The step a note starting at @p beat belongs to, which is the column it
        is drawn in and the one a click finds it by.

        The nearest, except that every other step keeps notes up to three
        quarters of the way through: Swing delays those by up to two thirds (see
        NoteOps::gridPosition), and they are still that step's notes.

        Anything that sounds gets a column. One played just ahead of the loop's
        end is nearest to a step past it, so it goes in the last. */
    int stepForBeat(double beat, double patternLengthBeats) const noexcept
    {
        const double position = beat / stepBeats;
        const double whole    = std::floor(position);
        const bool   offBeat  = std::fmod(std::abs(whole), 2.0) == 1.0;
        const int    step     = (int) whole + (position - whole >= (offBeat ? kLatestOffBeat : 0.5) ? 1 : 0);

        const int last = (int) std::llround(patternLengthBeats / stepBeats) - 1;
        return beat < patternLengthBeats && last >= 0 ? std::min(step, last) : step;
    }

    /** x-coordinate a note starting at @p beat is drawn from: where it really
        starts if it is late, but never outside its own column, so that what is
        drawn is always what a click there finds. */
    float xForNote(double beat, int step, float totalWidth) const
    {
        const double late = std::clamp(beat / stepBeats - step, 0.0, kLatestOffBeat);
        return xForStep(step, totalWidth) + (float) late * colWidth(totalWidth);
    }

    /** y-coordinate of a row's top edge. */
    float yForRow(int row, float totalHeight) const { return (float) row * rowHeight(totalHeight); }

    /** Locates the (row, step) under a point; false if it falls in the gutter
        or outside the grid (mirrors ArrangementView's gutter-click handling). */
    bool cellAt(float x, float y, float totalWidth, float totalHeight, int& rowOut, int& stepOut) const
    {
        if (x < gutterWidth || totalWidth <= gutterWidth || totalHeight <= 0.0f)
            return false;

        const int step = (int) ((x - gutterWidth) / colWidth(totalWidth));
        const int row  = (int) (y / rowHeight(totalHeight));
        if (step < 0 || step >= numSteps || row < 0 || row >= numRows)
            return false;

        rowOut  = row;
        stepOut = step;
        return true;
    }
};

} // namespace looper
