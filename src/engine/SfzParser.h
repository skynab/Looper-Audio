#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace looper::engine
{
/** One recording in an instrument: when it plays, and how. */
struct SfzRegion
{
    enum class Loop { FromFile, None, OneShot, Continuous, Sustain };

    std::string sample; // as written, after default_path

    int   lowKey = 0, highKey = 127, lowVelocity = 0, highVelocity = 127;
    int   rootKey = 60;
    bool  rootFromFile = false; // pitch_keycenter=sample
    float cents = 0.0f, keyTrack = 100.0f; // cents per key
    float gainDb = 0.0f, pan = 0.0f, velocityTrack = 1.0f;

    // Recordings that fade into each other by velocity. Off while low == high == -1.
    int fadeInLow = -1, fadeInHigh = -1, fadeOutLow = -1, fadeOutHigh = -1;

    int64_t offset = 0, end = -1, loopStart = -1, loopEnd = -1; // samples; -1 is not given
    Loop    loop = Loop::FromFile;

    float delay = 0.0f, attack = 0.0f, hold = 0.0f, decay = 0.0f, sustain = 1.0f, release = 0.0f; // seconds; 0..1

    int   sequenceLength = 1, sequencePosition = 1; // takes that go round in turn
    float lowRandom = 0.0f, highRandom = 1.0f;      // ...or by chance
    int   group = 0, offBy = 0;                     // a note in group offBy stops this

    // A low-pass filter, from an SF2. 0 is none.
    float cutoffHz = 0.0f, resonanceDb = 0.0f;
};

struct SfzInstrument
{
    std::vector<SfzRegion> regions;
    int                    skipped = 0; // regions this player has no way to play
};

/**
    Reads an SFZ instrument: a text file saying which recording plays for which
    key and velocity.

    The format has hundreds of settings, and most instruments use a few dozen.
    What is read here is what decides which recording plays, its pitch, level,
    loop and envelope. What isn't is ignored, as the format asks players to do,
    so an instrument that wants a filter plays without one.

    Regions that only play on letting go of a key, or for a control that isn't
    where it starts out, are left out rather than played at the wrong time. Where
    keys at the end of the keyboard choose between ways of playing, the one the
    instrument starts with is used.

    JUCE-free: @p include is given a path and returns that file's text.
*/
class SfzParser
{
public:
    using Include = std::function<std::optional<std::string>(const std::string&)>;

    static SfzInstrument parse(const std::string& text, const Include& include = {})
    {
        SfzParser parser(include);
        parser.read(text, 0);
        parser.finishRegion();
        return std::move(parser.result_);
    }

    /** "60", "c4" or "F#3" as a MIDI note, c4 being 60. */
    static std::optional<int> noteFrom(const std::string& text)
    {
        if (text.empty())
            return {};
        if (std::isdigit((unsigned char) text[0]) != 0 || text[0] == '-')
            return (int) std::strtol(text.c_str(), nullptr, 10);

        static constexpr int kSemitones[] = { 9, 11, 0, 2, 4, 5, 7 }; // a to g
        const int letter = std::tolower((unsigned char) text[0]) - 'a';
        if (letter < 0 || letter > 6)
            return {};
        int    note = kSemitones[letter];
        size_t at   = 1;
        if (at < text.size() && (text[at] == '#' || text[at] == 'b'))
            note += text[at++] == '#' ? 1 : -1;
        if (at >= text.size() || (std::isdigit((unsigned char) text[at]) == 0 && text[at] != '-'))
            return {};
        return note + 12 * ((int) std::strtol(text.c_str() + at, nullptr, 10) + 1);
    }

private:
    using Opcodes = std::map<std::string, std::string>;

    static constexpr int    kMaxIncludes = 8; // deep
    static constexpr size_t kMaxRegions  = 20000;

    explicit SfzParser(const Include& include) : include_(include) {}

    void read(const std::string& source, int depth)
    {
        const auto text = withoutComments(source);
        for (size_t at = 0; at < text.size();)
        {
            auto end = text.find_first_of("\r\n", at);
            if (end == std::string::npos)
                end = text.size();
            readLine(text.substr(at, end - at), depth);
            at = end + 1;
        }
    }

    void readLine(std::string line, int depth)
    {
        const auto start = line.find_first_not_of(" \t");
        if (start == std::string::npos)
            return;

        if (line.compare(start, 8, "#include") == 0)
        {
            const auto open = line.find('"'), close = line.rfind('"');
            if (include_ && depth < kMaxIncludes && open != std::string::npos && close > open)
                if (const auto included = include_(expand(line.substr(open + 1, close - open - 1))))
                    read(*included, depth + 1);
            return;
        }
        if (line.compare(start, 7, "#define") == 0)
        {
            const auto name = line.find('$', start);
            if (name == std::string::npos)
                return;
            const auto nameEnd = line.find_first_of(" \t", name);
            const auto value   = nameEnd == std::string::npos ? nameEnd : line.find_first_not_of(" \t", nameEnd);
            if (value != std::string::npos)
                defines_[line.substr(name, nameEnd - name)] = trimmed(line.substr(value));
            return;
        }

        line = expand(std::move(line));
        for (size_t at = line.find_first_not_of(" \t"); at != std::string::npos && at < line.size();)
        {
            if (line[at] == '<')
            {
                const auto close = line.find('>', at);
                if (close == std::string::npos)
                    return;
                startHeader(line.substr(at + 1, close - at - 1));
                at = line.find_first_not_of(" \t", close + 1);
                continue;
            }

            const auto equals = line.find('=', at);
            if (equals == std::string::npos)
                return;
            const auto next = endOfValue(line, equals + 1);
            if (current_ != nullptr)
                (*current_)[trimmed(line.substr(at, equals - at))] = trimmed(line.substr(equals + 1, next - equals - 1));
            at = line.find_first_not_of(" \t", next);
        }
    }

    /** File names have spaces in them, so a value runs until the next "name=" or
        header and not the next space. */
    static size_t endOfValue(const std::string& line, size_t from)
    {
        for (size_t space = line.find_first_of(" \t", from); space != std::string::npos;
             space = line.find_first_of(" \t", space + 1))
        {
            const auto word = line.find_first_not_of(" \t", space);
            if (word == std::string::npos || line[word] == '<')
                return space;
            size_t end = word;
            while (end < line.size() && (std::isalnum((unsigned char) line[end]) != 0 || line[end] == '_'))
                ++end;
            if (end > word && end < line.size() && line[end] == '=')
                return space;
        }
        const auto header = line.find('<', from);
        return header == std::string::npos ? line.size() : header;
    }

    /** Each level begins afresh when its header comes round, and so do those
        beneath it. */
    void startHeader(const std::string& name)
    {
        finishRegion();
        current_ = nullptr; // one this doesn't know, such as <curve>

        if (name == "control") current_ = &control_;
        if (name == "global") { global_.clear(); master_.clear(); group_.clear(); current_ = &global_; }
        if (name == "master") { master_.clear(); group_.clear(); current_ = &master_; }
        if (name == "group")  { group_.clear(); current_ = &group_; }
        if (name == "region") { region_.clear(); current_ = &region_; inRegion_ = true; }
    }

    void finishRegion()
    {
        if (! inRegion_)
            return;
        inRegion_ = false;

        merged_ = global_;
        for (const auto* level : { &master_, &group_, &region_ })
            for (const auto& [name, value] : *level)
            {
                // "key" and the three it stands for each override the other.
                if (name == "key")
                    for (const char* part : { "lokey", "hikey", "pitch_keycenter" })
                        merged_.erase(part);
                merged_[name] = value;
            }

        if (result_.regions.size() >= kMaxRegions || ! plays())
        {
            ++result_.skipped;
            return;
        }
        result_.regions.push_back(makeRegion());
    }

    /** Whether an ordinary note can ever start the region at hand. */
    bool plays()
    {
        const auto sample = text("sample");
        if (sample.empty() || sample[0] == '*') // a waveform made by the player
            return false;
        const auto trigger = text("trigger");
        if (! trigger.empty() && trigger != "attack" && trigger != "first")
            return false;
        if (number("end", 0.0) < 0.0)
            return false;

        for (const auto& [name, value] : merged_)
            if (name.size() > 4 && (name.compare(0, 4, "locc") == 0 || name.compare(0, 4, "hicc") == 0))
            {
                const double at = controlStart(name.substr(4)), limit = std::strtod(value.c_str(), nullptr);
                if (name[0] == 'l' ? at < limit : at > limit)
                    return false;
            }

        if (const auto wanted = noteFrom(text("sw_last")))
        {
            if (const auto start = noteFrom(text("sw_default")))
                switch_ = start;
            if (! switch_)
                switch_ = wanted; // none is named, so the first there is
            if (*wanted != *switch_)
                return false;
        }
        return true;
    }

    /** Where a controller is before anyone moves it. */
    double controlStart(const std::string& controller) const
    {
        if (const auto set = control_.find("set_cc" + controller); set != control_.end())
            return std::strtod(set->second.c_str(), nullptr);
        return controller == "7" ? 100.0 : controller == "10" ? 64.0 : controller == "11" ? 127.0 : 0.0;
    }

    SfzRegion makeRegion()
    {
        SfzRegion r;
        const auto path = control_.find("default_path");
        r.sample        = (path != control_.end() ? path->second : std::string()) + text("sample");

        const int shift = (int) controlNumber("note_offset") + 12 * (int) controlNumber("octave_offset");
        const auto key  = [&](const char* name, int fallback)
        {
            const auto note = noteFrom(text(name));
            return note ? *note + shift : fallback;
        };
        const int only = key("key", -1000);
        r.lowKey       = key("lokey", only == -1000 ? 0 : only);
        r.highKey      = key("hikey", only == -1000 ? 127 : only);
        r.rootKey      = key("pitch_keycenter", only == -1000 ? 60 : only);
        r.rootFromFile = text("pitch_keycenter") == "sample";
        r.lowVelocity  = whole("lovel", 0);
        r.highVelocity = whole("hivel", 127);

        r.cents    = within(100.0 * number("transpose", 0.0) + number("tune", number("pitch", 0.0)), 12000.0);
        r.keyTrack = within(number("pitch_keytrack", 100.0), 1200.0);

        const double amplitude = std::clamp(number("amplitude", 100.0) / 100.0, 1.0e-4, 10.0);
        r.gainDb        = (float) std::clamp(number("volume", 0.0) + 20.0 * std::log10(amplitude), -144.0, 24.0);
        r.pan           = (float) std::clamp(number("pan", 0.0) / 100.0, -1.0, 1.0);
        r.velocityTrack = (float) std::clamp(number("amp_veltrack", 100.0) / 100.0, -1.0, 1.0);

        r.fadeInLow   = whole("xfin_lovel", -1);
        r.fadeInHigh  = whole("xfin_hivel", -1);
        r.fadeOutLow  = whole("xfout_lovel", -1);
        r.fadeOutHigh = whole("xfout_hivel", -1);

        r.offset    = (int64_t) std::clamp(number("offset", 0.0), 0.0, 1.0e12);
        r.end       = (int64_t) std::clamp(number("end", -1.0), -1.0, 1.0e12);
        r.loopStart = (int64_t) std::clamp(number("loop_start", number("loopstart", -1.0)), -1.0, 1.0e12);
        r.loopEnd   = (int64_t) std::clamp(number("loop_end", number("loopend", -1.0)), -1.0, 1.0e12);
        const auto mode = text("loop_mode").empty() ? text("loopmode") : text("loop_mode");
        r.loop = mode == "no_loop"         ? SfzRegion::Loop::None
               : mode == "one_shot"        ? SfzRegion::Loop::OneShot
               : mode == "loop_continuous" ? SfzRegion::Loop::Continuous
               : mode == "loop_sustain"    ? SfzRegion::Loop::Sustain
                                           : SfzRegion::Loop::FromFile;

        r.delay   = seconds("ampeg_delay", number("delay", 0.0));
        r.attack  = seconds("ampeg_attack", 0.0);
        r.hold    = seconds("ampeg_hold", 0.0);
        r.decay   = seconds("ampeg_decay", 0.0);
        r.sustain = (float) std::clamp(number("ampeg_sustain", 100.0) / 100.0, 0.0, 1.0);
        r.release = seconds("ampeg_release", 0.0);

        r.sequenceLength   = std::clamp(whole("seq_length", 1), 1, 1000);
        r.sequencePosition = whole("seq_position", 1);
        r.lowRandom        = (float) number("lorand", 0.0);
        r.highRandom       = (float) number("hirand", 1.0);
        r.group            = whole("group", 0);
        r.offBy            = whole("off_by", 0);
        return r;
    }

    std::string text(const char* name) const
    {
        const auto found = merged_.find(name);
        return found == merged_.end() ? std::string() : found->second;
    }

    static double parsed(const std::string& value, double fallback)
    {
        char*        end    = nullptr;
        const double result = std::strtod(value.c_str(), &end);
        return end == value.c_str() || ! std::isfinite(result) ? fallback : result;
    }

    double number(const char* name, double fallback) const { return parsed(text(name), fallback); }
    int    whole(const char* name, int fallback) const     { return (int) std::clamp(number(name, fallback), -1.0e9, 1.0e9); }
    float  seconds(const char* name, double fallback) const { return (float) std::clamp(number(name, fallback), 0.0, 100.0); }
    static float within(double value, double limit)        { return (float) std::clamp(value, -limit, limit); }

    double controlNumber(const char* name) const
    {
        const auto found = control_.find(name);
        return found == control_.end() ? 0.0 : std::clamp(parsed(found->second, 0.0), -127.0, 127.0);
    }

    static std::string trimmed(const std::string& s)
    {
        const auto from = s.find_first_not_of(" \t\r\n");
        return from == std::string::npos ? std::string() : s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1);
    }

    /** Puts in what #define said, the longest name first: $KEY is not the start
        of $KEYS. */
    std::string expand(std::string line) const
    {
        for (auto it = defines_.rbegin(); it != defines_.rend(); ++it)
            for (size_t at = line.find(it->first); at != std::string::npos; at = line.find(it->first, at + it->second.size()))
                line.replace(at, it->first.size(), it->second);
        return line;
    }

    static std::string withoutComments(const std::string& source)
    {
        std::string out;
        out.reserve(source.size());
        for (size_t i = 0; i < source.size(); ++i)
        {
            if (source.compare(i, 2, "//") == 0)
            {
                i = source.find_first_of("\r\n", i);
                if (i == std::string::npos)
                    break;
            }
            else if (source.compare(i, 2, "/*") == 0)
            {
                const auto close = source.find("*/", i + 2);
                if (close == std::string::npos)
                    break;
                i = close + 1;
                out += ' ';
                continue;
            }
            out += source[i];
        }
        return out;
    }

    Include                            include_;
    SfzInstrument                      result_;
    std::map<std::string, std::string> defines_;
    Opcodes                            control_, global_, master_, group_, region_, merged_;
    Opcodes*                           current_  = nullptr;
    bool                               inRegion_ = false;
    std::optional<int>                 switch_; // which way of playing it starts with
};

} // namespace looper::engine
