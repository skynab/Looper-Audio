#pragma once

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "engine/Pattern.h"

namespace looper::engine
{
/**
    The arithmetic of a Pattern's bend and volume curves, and of its pedalling:
    reading them, drawing on them, and thinning a recorded one.

    A curve is points in beat order with straight lines between, holding its
    first value before the first point and its last after the last. Two points on
    the same beat are a jump, and the later one is the value there. An empty
    curve means the control is not used at all.

    JUCE-free, so all of it is tested headless.
*/
struct ControlCurve
{
    using Points = std::vector<ControlPoint>;

    static float valueAt(const Points& points, double beat, float neutral) noexcept
    {
        if (points.empty())
            return neutral;

        const auto next = std::upper_bound(points.begin(), points.end(), beat,
                                           [](double b, const ControlPoint& p) { return b < p.beat; });
        if (next == points.begin())
            return next->value;

        const auto& from = *(next - 1);
        if (next == points.end() || next->beat <= from.beat)
            return from.value;

        const double t = (beat - from.beat) / (next->beat - from.beat);
        return (float) (from.value + (next->value - from.value) * t);
    }

    /** @p original with the stretch @p stroke covers replaced by it, and
        everything outside that stretch left as it was — including across the
        joins, where lines would otherwise slope from the new part to the old. */
    static Points withStroke(const Points& original, const Points& stroke, double lengthBeats, float neutral)
    {
        if (stroke.empty())
            return original;

        const double from = stroke.front().beat, to = stroke.back().beat;

        Points out;
        for (const auto& p : original)
            if (p.beat < from)
                out.push_back(p);
        if (from > 0.0)
            out.push_back({ from, valueBefore(original, from, neutral) });
        out.insert(out.end(), stroke.begin(), stroke.end());
        if (to < lengthBeats)
            out.push_back({ to, valueAt(original, to, neutral) });
        for (const auto& p : original)
            if (p.beat > to)
                out.push_back(p);

        return tidy(std::move(out), neutral);
    }

    /** Drops points that make no visible difference, and the whole curve if it
        never leaves @p neutral. */
    static Points tidy(Points points, float neutral)
    {
        points = simplify(points, 0.004f);
        const bool used = std::any_of(points.begin(), points.end(), [neutral](const ControlPoint& p)
                                      { return std::abs(p.value - neutral) > 1.0e-4f; });
        return used ? points : Points {};
    }

    /** The fewest of @p points that stay within @p tolerance of all of them
        (Douglas-Peucker, measured in value). A wheel sends hundreds of steps
        for one movement. */
    static Points simplify(const Points& points, float tolerance)
    {
        if (points.size() < 3)
            return points;

        std::vector<bool> keep(points.size(), false);
        keep.front() = keep.back() = true;

        std::vector<std::pair<size_t, size_t>> spans { { 0, points.size() - 1 } };
        while (! spans.empty())
        {
            const auto [first, last] = spans.back();
            spans.pop_back();

            const double width = points[last].beat - points[first].beat;
            size_t       worst = first;
            double       error = (double) tolerance;
            for (size_t i = first + 1; i < last; ++i)
            {
                const double t    = width > 0.0 ? (points[i].beat - points[first].beat) / width : 0.0;
                const double line = points[first].value + (points[last].value - points[first].value) * t;
                const double off  = std::abs(points[i].value - line);
                if (off > error)
                {
                    error = off;
                    worst = i;
                }
            }
            if (worst != first)
            {
                keep[worst] = true;
                spans.push_back({ first, worst });
                spans.push_back({ worst, last });
            }
        }

        Points out;
        for (size_t i = 0; i < points.size(); ++i)
            if (keep[i])
                out.push_back(points[i]);
        return out;
    }

    /** Cuts @p points to a pattern @p lengthBeats long. */
    static Points trimmed(const Points& points, double lengthBeats, float neutral)
    {
        if (points.empty() || points.back().beat < lengthBeats)
            return points;

        Points out;
        for (const auto& p : points)
            if (p.beat < lengthBeats)
                out.push_back(p);
        out.push_back({ lengthBeats, valueBefore(points, lengthBeats, neutral) });
        return tidy(std::move(out), neutral);
    }

    // ---- pedalling ----

    /** Whether the pedal is down at @p beat. */
    static bool pedalDownAt(const std::vector<PedalEvent>& pedals, double beat) noexcept
    {
        bool down = false;
        for (const auto& p : pedals)
        {
            if (p.beat > beat)
                break;
            down = p.down;
        }
        return down;
    }

    /** @p pedals with the pedal held, or lifted, from @p from to @p to.

        Never leaves it down at the end of the pattern: a lift there is pulled
        just inside, since one on the very end would never be reached and the
        loop would ring forever. */
    static std::vector<PedalEvent> withPedal(const std::vector<PedalEvent>& pedals, double from, double to,
                                             bool down, double lengthBeats)
    {
        from = std::clamp(from, 0.0, lengthBeats);
        to   = std::clamp(to, from, lengthBeats);
        if (to <= from)
            return pedals;

        std::vector<PedalEvent> wanted;
        for (const auto& p : pedals)
            if (p.beat < from)
                wanted.push_back(p);
        wanted.push_back({ from, down });
        wanted.push_back({ to, pedalDownAt(pedals, to) });
        for (const auto& p : pedals)
            if (p.beat > to)
                wanted.push_back(p);

        return tidyPedals(wanted, lengthBeats);
    }

    /** Keeps only real changes inside the pattern, ending with the pedal up. */
    static std::vector<PedalEvent> tidyPedals(const std::vector<PedalEvent>& pedals, double lengthBeats)
    {
        const double            lastLift = std::max(0.0, lengthBeats - kPedalLiftBeats);
        std::vector<PedalEvent> out;
        bool                    down = false;

        for (const auto& p : pedals)
        {
            if (p.down == down || p.beat >= lengthBeats || (p.down && p.beat >= lastLift))
                continue;
            out.push_back(p);
            down = p.down;
        }
        if (down)
            out.push_back({ std::max(out.back().beat, lastLift), false });
        return out;
    }

private:
    static constexpr double kPedalLiftBeats = 1.0 / 16.0;

    /** The value arriving at @p beat, before any jump on it. */
    static float valueBefore(const Points& points, double beat, float neutral) noexcept
    {
        const auto at = std::lower_bound(points.begin(), points.end(), beat,
                                         [](const ControlPoint& p, double b) { return p.beat < b; });
        if (at == points.end() || at == points.begin())
            return valueAt(points, beat, neutral);
        const auto& from = *(at - 1);
        const double t   = (beat - from.beat) / (at->beat - from.beat);
        return (float) (from.value + (at->value - from.value) * t);
    }
};

} // namespace looper::engine
