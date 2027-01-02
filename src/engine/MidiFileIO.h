#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "engine/ControlCurve.h"
#include "engine/GeneralMidiDrums.h"
#include "engine/MidiCapture.h"
#include "engine/Pattern.h"
#include "engine/PatternPlayback.h"
#include "engine/PerformanceControls.h"
#include "model/GuitarTonePresets.h"
#include "model/Song.h"

namespace looper::engine
{
/**
    Converts between model::Song and Standard MIDI Files (.mid), using JUCE's
    built-in juce::MidiFile — no new dependency. Lives in engine/, not model/,
    because model/ is deliberately JUCE-free (same reasoning that already puts
    OfflineRenderer.h here despite needing juce_audio_formats).

    The engine has one global song.bpm, not a tempo map over time, so a source
    file with tempo *changes* mid-song can't be represented exactly — see
    MidiImportResult::extraTempoEventsIgnored, which reports rather than
    silently drops them. SMPTE-based time formats (rare) aren't supported.
*/
struct MidiImportResult
{
    bool ok                        = false;
    int  tracksImported             = 0;
    int  tracksLeftOut              = 0; // the song had no room for them
    int  extraTempoEventsIgnored    = 0;
    int  tracksWithBendsLimited     = 0; // bent further than a pattern can hold
    int  tracksWithControlsDropped  = 0; // moved a control their instrument ignores

    /** Drums the kit has nothing like: each has an empty pad, by this name. */
    std::vector<std::string> drumsWithoutSounds;
};

/** What MIDI files say about instruments, and which of ours follow what. */
struct MidiFileRules
{
    /** Drums, in every MIDI file. */
    static constexpr int kDrumChannel = 10;

    static bool isExported(model::TrackType type) noexcept
    {
        return type == model::TrackType::Instrument || type == model::TrackType::Guitar
            || type == model::TrackType::Piano || type == model::TrackType::Theremin
            || type == model::TrackType::Sampler
            || type == model::TrackType::Drum;
    }

    static bool followsCurves(model::TrackType type) noexcept
    {
        return type == model::TrackType::Instrument || type == model::TrackType::Guitar
            || type == model::TrackType::Theremin || type == model::TrackType::Sampler;
    }

    static bool followsPedal(model::TrackType type) noexcept
    {
        return type == model::TrackType::Instrument || type == model::TrackType::Piano
            || type == model::TrackType::Sampler;
    }

    /** General MIDI's number for an instrument, or -1 where none is close. */
    static int programFor(const model::Track& track) noexcept
    {
        if (track.type == model::TrackType::Piano)
            return 0; // acoustic grand
        if (track.type != model::TrackType::Guitar)
            return -1;

        const auto& guitar   = track.guitarSettings;
        const bool  acoustic = ! guitar.magneticPickup && guitar.body > 0.0f;
        if (guitar.tuning[0] < 30) // below anything a guitar is tuned down to
            return acoustic ? 32 : guitar.slap > 0.0f ? 36 : guitar.pickHardness > 0.6f ? 34 : 33;
        if (acoustic)
            return guitar.pickHardness < 0.45f ? 24 : 25; // nylon, steel
        return 27;                                        // clean electric
    }

    /** What a guitar track should sound like for @p program, where it says more
        than "a guitar". For a bass it matters which notes there are, too: most
        of a bass part is below a guitar's lowest string. */
    static std::optional<GuitarTone> toneFor(int program) noexcept
    {
        switch (program)
        {
            case 24: return GuitarTone::NylonString;
            case 25: return GuitarTone::SteelString;
            case 32: return GuitarTone::UprightBass;
            case 33:
            case 35: return GuitarTone::FingerBass; // 35 is fretless
            case 34: return GuitarTone::PickBass;
            case 36:
            case 37: return GuitarTone::SlapBass;
            default: return {};
        }
    }

    /** The reverse, by General MIDI's families of eight. */
    static model::TrackType typeFor(int program) noexcept
    {
        if (program >= 0 && program <= 7)   return model::TrackType::Piano;
        if (program >= 24 && program <= 37) return model::TrackType::Guitar; // 38 and 39 are synth basses
        return model::TrackType::Instrument;
    }
};

/**
    Everything one channel of one MIDI track does, gathered event by event.

    By channel, because that is what a wheel or a volume control acts on. The
    simplest kind of file keeps every part on one track, told apart only by
    channel, and read as a whole one part's fade would turn down all of them.
*/
class MidiChannelReader
{
public:
    void addNote(double startBeat, double endBeat, int noteNumber, float velocity)
    {
        const double length = std::max(1.0e-3, endBeat - startBeat);
        notes_.push_back({ startBeat, length, noteNumber, velocity });
        endBeat_ = std::max(endBeat_, startBeat + length);
    }

    void addOther(double beat, const juce::MidiMessage& message)
    {
        if (message.isProgramChange())
        {
            if (program_ < 0)
                program_ = message.getProgramChangeNumber();
        }
        else if (message.isPitchWheel())
        {
            const float asked = PerformanceControls::bendFromWheel(message.getPitchWheelValue())
                              * bendRange_ / PerformanceControls::kBendSemitones;
            bendLimited_ = bendLimited_ || std::abs(asked) > 1.001f;
            addMove(beat, CapturedControl::Bend, std::clamp(asked, -1.0f, 1.0f));
        }
        else if (message.isController())
        {
            addController(beat, message.getControllerNumber(), message.getControllerValue());
        }
    }

    bool hasNotes() const noexcept { return ! notes_.empty(); }

    /** Adds what was read, from channel @p channel, to @p song as a track of its
        own. */
    void addTo(model::Song& song, MidiImportResult& result, int channel)
    {
        // On the drum channel a program chooses a kit, not an instrument.
        const auto type = channel == MidiFileRules::kDrumChannel ? model::TrackType::Drum
                                                                 : MidiFileRules::typeFor(program_);

        Pattern pattern;
        pattern.notes = std::move(notes_);

        model::DrumKit kit;
        if (type == model::TrackType::Drum)
        {
            kit = GeneralMidiDrums::studioKit();
            for (auto& name : GeneralMidiDrums::placeOnKit(pattern.notes, kit))
                if (std::find(result.drumsWithoutSounds.begin(), result.drumsWithoutSounds.end(), name)
                    == result.drumsWithoutSounds.end())
                    result.drumsWithoutSounds.push_back(std::move(name));
        }

        // Long enough to let the pedal up where the file does, if that is after
        // the last note: until then the notes are still sounding.
        if (MidiFileRules::followsPedal(type))
        {
            bool   down = false;
            double lift = 0.0;
            for (const auto& move : moves_)
                if (move.isPedal && (down || move.beats <= endBeat_))
                {
                    if (down && ! move.pedalDown && move.beats > endBeat_)
                        lift = move.beats;
                    down = move.pedalDown;
                    if (lift > 0.0)
                        break;
                }
            if (lift > 0.0)
                endBeat_ = lift + 1.0 / 16.0;
        }
        pattern.lengthBeats = endBeat_;

        // Channel volume and expression multiply. One that is set and then left
        // alone is a mix level, so it goes to the track's fader rather than
        // drawing a flat line in every imported clip.
        const float fixed = fixedLevel(7) * fixedLevel(PerformanceControls::kVolumeCc);
        auto        volumeMoves = volumeCurveEvents();

        auto bend   = MidiCapture::curveFromEvents(moves_, CapturedControl::Bend, endBeat_, 0.0f);
        auto volume = MidiCapture::curveFromEvents(std::move(volumeMoves), CapturedControl::Volume, endBeat_, 1.0f);
        if (MidiFileRules::followsCurves(type))
        {
            result.tracksWithBendsLimited += bendLimited_ ? 1 : 0;
            pattern.bend   = std::move(bend);
            pattern.volume = std::move(volume);
        }
        else if (! bend.empty() || ! volume.empty())
        {
            ++result.tracksWithControlsDropped;
        }
        if (MidiFileRules::followsPedal(type))
            pattern.pedals = MidiCapture::pedalsFromEvents(moves_, endBeat_);

        const auto name  = "MIDI " + juce::String(result.tracksImported + 1);
        auto&      track = model::addTrack(song, type, name.toStdString());
        if (type == model::TrackType::Drum)
            track.drumKit = std::move(kit);
        if (const auto tone = MidiFileRules::toneFor(program_); tone && type == model::TrackType::Guitar)
        {
            auto preset          = model::presetForGuitarTone(*tone);
            track.guitarSettings = preset.guitar;
            track.effectChain    = std::move(preset.effectChain);
        }
        if (fixed < 1.0f)
            track.gainDb = std::max(-60.0f, 40.0f * std::log10(std::max(fixed, 1.0e-3f))); // MIDI's curve

        model::Clip clip;
        clip.id          = model::allocateId(song);
        clip.type        = model::ClipType::Instrument;
        clip.startBeats  = 0.0;
        clip.lengthBeats = pattern.lengthBeats;
        clip.pattern     = std::move(pattern);
        track.clips.push_back(std::move(clip));

        ++result.tracksImported;
    }

private:
    struct LevelMove
    {
        double beat  = 0.0;
        int    cc    = 0;
        float  value = 1.0f;
    };

    void addMove(double beat, CapturedControl control, float value)
    {
        TimedMidiEvent event;
        event.beats        = beat;
        event.control      = control;
        event.controlValue = value;
        moves_.push_back(event);
        if (control == CapturedControl::Bend)
            bend_ = value;
    }

    void addPedal(double beat, bool down)
    {
        TimedMidiEvent event;
        event.beats     = beat;
        event.isPedal   = true;
        event.pedalDown = down;
        moves_.push_back(event);
        pedalDown_ = down;
    }

    void addController(double beat, int cc, int value)
    {
        switch (cc)
        {
            case 7:
            case PerformanceControls::kVolumeCc:
                levels_.push_back({ beat, cc, PerformanceControls::volumeFromCc(value) });
                if (cc != 7)
                    expression_ = levels_.back().value;
                break;

            case PatternPlayback::kSustainPedalCc: addPedal(beat, value >= 64); break;

            // How far the wheel reaches is a "registered parameter": chosen by
            // 101 and 100, then set by 6 (semitones) and 38 (cents). 98 and 99
            // choose some other parameter, which 6 then no longer means this.
            case 101: parameterHigh_ = value; break;
            case 100: parameterLow_ = value; break;
            case 98:
            case 99:  parameterHigh_ = parameterLow_ = 127; break;
            case 6:
                if (settingBendRange())
                    bendRange_ = (float) value + (bendRange_ - std::floor(bendRange_));
                break;
            case 38:
                if (settingBendRange())
                    bendRange_ = std::floor(bendRange_) + (float) std::min(value, 99) / 100.0f;
                break;

            // Reset all controllers. Usually sent when nothing has moved.
            case 121:
                if (bend_ < 0.0f || bend_ > 0.0f)
                    addMove(beat, CapturedControl::Bend, 0.0f);
                if (expression_ < 1.0f)
                    addController(beat, PerformanceControls::kVolumeCc, 127);
                if (pedalDown_)
                    addPedal(beat, false);
                break;

            default: break;
        }
    }

    bool settingBendRange() const noexcept { return parameterHigh_ == 0 && parameterLow_ == 0; }

    bool neverMoves(int cc) const
    {
        const LevelMove* first = nullptr;
        for (const auto& move : levels_)
        {
            if (move.cc != cc)
                continue;
            if (first == nullptr)
                first = &move;
            else if (std::abs(move.value - first->value) > 1.0e-4f)
                return false;
        }
        return true;
    }

    float fixedLevel(int cc) const
    {
        if (neverMoves(cc))
            for (const auto& move : levels_)
                if (move.cc == cc)
                    return move.value;
        return 1.0f;
    }

    std::vector<TimedMidiEvent> volumeCurveEvents() const
    {
        const bool channelMoves = ! neverMoves(7), expressionMoves = ! neverMoves(PerformanceControls::kVolumeCc);
        float      channel = 1.0f, expression = 1.0f;

        std::vector<TimedMidiEvent> events;
        for (const auto& move : levels_)
        {
            if (! (move.cc == 7 ? channelMoves : expressionMoves))
                continue;
            (move.cc == 7 ? channel : expression) = move.value;

            TimedMidiEvent event;
            event.beats        = move.beat;
            event.control      = CapturedControl::Volume;
            event.controlValue = channel * expression;
            events.push_back(event);
        }
        return events;
    }

    std::vector<Note>           notes_;
    std::vector<TimedMidiEvent> moves_; // bend and pedal
    std::vector<LevelMove>      levels_;
    double                      endBeat_ = 0.0;

    int   program_       = -1;
    float bendRange_     = 2.0f; // semitones: what a file means unless it says otherwise
    int   parameterHigh_ = 127, parameterLow_ = 127;
    bool  bendLimited_   = false, pedalDown_ = false;
    float bend_          = 0.0f, expression_ = 1.0f;
};

/** Imports @p file, appending one new track for each channel of each MIDI track
    that has notes: a drum track for the drum channel, a piano or guitar track
    where the file names one, a synth otherwise. Pitch bend, volume and the sustain pedal come with it. Each
    imported track gets one clip spanning its whole content, starting at beat
    0 — the same "single clip, unbounded window" convention already used
    elsewhere, not multi-clip splitting a single imported track doesn't need.
    song.bpm is set from the file's first tempo event, if it has one. */
/** @p maxTracks is how many tracks @p song may end up with. */
inline MidiImportResult importMidiFile(const juce::File& file, model::Song& song,
                                       int maxTracks = std::numeric_limits<int>::max())
{
    MidiImportResult result;

    juce::FileInputStream stream(file);
    if (! stream.openedOk())
        return result;

    juce::MidiFile midiFile;
    if (! midiFile.readFrom(stream)) // default createMatchingNoteOffs = true
        return result;

    const short timeFormat = midiFile.getTimeFormat();
    if (timeFormat <= 0)
        return result; // SMPTE-based time format — not supported in v1

    const double ticksPerQuarterNote = (double) timeFormat;

    // First *usable* tempo event found (scanning every track — Type 0 files
    // keep it alongside notes, Type 1 files usually put it on its own track
    // 0) sets song.bpm; every tempo event after that is counted rather than
    // silently dropped.
    bool foundTempo = false;
    for (int t = 0; t < midiFile.getNumTracks(); ++t)
    {
        const auto* track = midiFile.getTrack(t);
        if (track == nullptr)
            continue;

        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            const auto& msg = track->getEventPointer(i)->message;
            if (! msg.isTempoMetaEvent())
                continue;

            if (foundTempo)
            {
                ++result.extraTempoEventsIgnored;
                continue;
            }

            const double secondsPerQuarterNote = msg.getTempoSecondsPerQuarterNote();
            if (secondsPerQuarterNote > 0.0)
            {
                song.bpm    = 60.0 / secondsPerQuarterNote;
                foundTempo = true;
            }
        }
    }

    for (int t = 0; t < midiFile.getNumTracks(); ++t)
    {
        const auto* track = midiFile.getTrack(t);
        if (track == nullptr)
            continue;

        std::array<MidiChannelReader, 16> channels;

        for (int i = 0; i < track->getNumEvents(); ++i)
        {
            const auto* holder = track->getEventPointer(i);
            const auto& msg    = holder->message;
            if (msg.getChannel() < 1)
                continue; // about the file, not a part in it

            auto&        channel = channels[(size_t) (msg.getChannel() - 1)];
            const double beat    = msg.getTimeStamp() / ticksPerQuarterNote;
            if (! msg.isNoteOn())
            {
                channel.addOther(beat, msg);
                continue;
            }

            double endBeat = beat + 0.25; // fallback if somehow unmatched
            if (holder->noteOffObject != nullptr)
                endBeat = holder->noteOffObject->message.getTimeStamp() / ticksPerQuarterNote;
            channel.addNote(beat, endBeat, msg.getNoteNumber(), msg.getFloatVelocity());
        }

        for (int c = 0; c < (int) channels.size(); ++c)
        {
            if (! channels[(size_t) c].hasNotes())
                continue;
            if ((int) song.tracks.size() >= maxTracks)
                ++result.tracksLeftOut;
            else
                channels[(size_t) c].addTo(song, result, c + 1);
        }
    }

    result.ok = result.tracksImported > 0;
    return result;
}

/**
    Writes one clip as it plays into @p out, timed in beats: its pattern looped
    for as long as the clip lasts, and everything put back when it ends.

    At any one moment curves come first, then notes, then the pedal, which is the
    order PatternPlayback sends them in and matters for the same reasons.
*/
inline void appendClipAsMidi(std::vector<juce::MidiMessage>& out, const model::Clip& clip,
                             const model::Track& track, int channel)
{
    const auto   type    = track.type;
    const auto&  pattern = clip.pattern;
    const double loop    = std::max(1.0 / 16.0, pattern.lengthBeats);
    const double clipEnd = clip.startBeats + clip.lengthBeats;

    const auto add = [&out](juce::MidiMessage message, double beat)
    {
        message.setTimeStamp(beat);
        out.push_back(std::move(message));
    };

    /** @p body(start, span) for each time round, the last one cut short. */
    const auto eachPass = [&](auto&& body)
    {
        for (int pass = 0; pass * loop < clip.lengthBeats - 1.0e-6; ++pass)
        {
            const double start = clip.startBeats + pass * loop;
            body(start, std::min(loop, clipEnd - start));
        }
    };

    const auto addCurve = [&](const std::vector<ControlPoint>& curve, float neutral, auto&& make, auto&& quantise)
    {
        constexpr double kStepBeats = 1.0 / 64.0;

        // A steady grid, plus the points themselves so that a jump stays one.
        std::vector<double> beats;
        for (int i = 0; i * kStepBeats < loop; ++i)
            beats.push_back(i * kStepBeats);
        for (const auto& point : curve)
            if (point.beat >= 0.0 && point.beat < loop)
                beats.push_back(point.beat);
        std::sort(beats.begin(), beats.end());

        int last = -1;
        eachPass([&](double start, double span)
        {
            for (const double beat : beats)
            {
                if (beat >= span)
                    break;
                const float value = ControlCurve::valueAt(curve, beat, neutral);
                if (quantise(value) == last)
                    continue;
                last = quantise(value);
                add(make(value), start + beat);
            }
        });
    };

    const bool bends  = MidiFileRules::followsCurves(type) && ! pattern.bend.empty();
    const bool swells = MidiFileRules::followsCurves(type) && ! pattern.volume.empty();
    const auto bendMessage   = [channel](float v) { return juce::MidiMessage::pitchWheel(channel, PerformanceControls::wheelFromBend(v)); };
    const auto volumeMessage = [channel](float v)
    { return juce::MidiMessage::controllerEvent(channel, PerformanceControls::kVolumeCc, PerformanceControls::ccFromVolume(v)); };

    if (bends)
        addCurve(pattern.bend, 0.0f, bendMessage, [](float v) { return PerformanceControls::wheelFromBend(v); });
    if (swells)
        addCurve(pattern.volume, 1.0f, volumeMessage, [](float v) { return PerformanceControls::ccFromVolume(v); });

    // Earliest first, so a repeated note's end is written before its next start.
    auto notes = pattern.notes;
    std::stable_sort(notes.begin(), notes.end(),
                     [](const Note& a, const Note& b) { return a.startBeats < b.startBeats; });
    eachPass([&](double start, double span)
    {
        for (const auto& note : notes)
        {
            if (note.startBeats >= span)
                break;
            const int  number   = juce::jlimit(0, 127, type == model::TrackType::Drum
                                                           ? GeneralMidiDrums::toFile(note.noteNumber, track.drumKit)
                                                           : note.noteNumber);
            const auto velocity = (juce::uint8) juce::jlimit(1, 127, (int) std::lround(note.velocity * 127.0));
            add(juce::MidiMessage::noteOn(channel, number, velocity), start + note.startBeats);
            add(juce::MidiMessage::noteOff(channel, number), start + std::min(span, note.startBeats + note.lengthBeats));
        }
    });

    const auto pedalMessage = [channel](bool down)
    { return juce::MidiMessage::controllerEvent(channel, PatternPlayback::kSustainPedalCc, down ? 127 : 0); };
    bool pedalDown = false;
    if (MidiFileRules::followsPedal(type))
        eachPass([&](double start, double span)
        {
            for (const auto& pedal : pattern.pedals)
                if (pedal.beat >= 0.0 && pedal.beat < span)
                {
                    add(pedalMessage(pedal.down), start + pedal.beat);
                    pedalDown = pedal.down;
                }
        });

    if (bends)     add(bendMessage(0.0f), clipEnd);
    if (swells)    add(volumeMessage(1.0f), clipEnd);
    if (pedalDown) add(pedalMessage(false), clipEnd);
}

/** Exports every synth, guitar, piano, theremin, sampler and drum track's clips to @p file
    as a Type-1 Standard MIDI File: one MidiMessageSequence per track, each on a
    channel of its own so that one track's bends don't reach another (drums all
    share theirs, and have none), with the whole arrangement laid out as it
    plays. Audio tracks are skipped.
    Plus one tempo meta-event from song.bpm. Returns false if there was nothing
    to write or the file couldn't be opened. */
inline bool exportMidiFile(const juce::File& file, const model::Song& song)
{
    constexpr int ticksPerQuarterNote = 960;

    juce::MidiFile midiFile;
    midiFile.setTicksPerQuarterNote(ticksPerQuarterNote);

    juce::MidiMessageSequence tempoTrack;
    const int microsecondsPerQuarterNote =
        (int) std::llround(60.0e6 / std::max(1.0, song.bpm));
    tempoTrack.addEvent(juce::MidiMessage::tempoMetaEvent(microsecondsPerQuarterNote));
    midiFile.addTrack(tempoTrack);

    int exportedTracks = 0, melodicTracks = 0;
    for (const auto& track : song.tracks)
    {
        if (! MidiFileRules::isExported(track.type))
            continue;

        // Sixteen channels, less the drums'.
        const bool isDrums = track.type == model::TrackType::Drum;
        int        channel = 1 + melodicTracks % 15;
        if (channel >= MidiFileRules::kDrumChannel)
            ++channel;
        if (isDrums)
            channel = MidiFileRules::kDrumChannel;

        std::vector<const model::Clip*> clips;
        for (const auto& clip : track.clips)
            if (clip.type == model::ClipType::Instrument)
                clips.push_back(&clip);
        std::stable_sort(clips.begin(), clips.end(), [](const model::Clip* a, const model::Clip* b)
                         { return a->startBeats < b->startBeats; });

        std::vector<juce::MidiMessage> messages;
        for (const auto* clip : clips)
            appendClipAsMidi(messages, *clip, track, channel);

        if (std::none_of(messages.begin(), messages.end(),
                         [](const juce::MidiMessage& m) { return m.isNoteOn(); }))
            continue; // a track with no notes at all

        std::stable_sort(messages.begin(), messages.end(),
                         [](const juce::MidiMessage& a, const juce::MidiMessage& b)
                         { return a.getTimeStamp() < b.getTimeStamp(); });

        juce::MidiMessageSequence seq;
        if (const int program = MidiFileRules::programFor(track); program >= 0)
            seq.addEvent(juce::MidiMessage::programChange(channel, program));

        // How far the wheel reaches. Two semitones is what a file means if it
        // doesn't say, but not everything that opens one assumes so.
        if (std::any_of(messages.begin(), messages.end(), [](const juce::MidiMessage& m) { return m.isPitchWheel(); }))
            for (const auto& [cc, value] : { std::pair { 101, 0 }, std::pair { 100, 0 },
                                             std::pair { 6, (int) PerformanceControls::kBendSemitones },
                                             std::pair { 38, 0 }, std::pair { 101, 127 }, std::pair { 100, 127 } })
                seq.addEvent(juce::MidiMessage::controllerEvent(channel, cc, value));

        for (auto& message : messages)
        {
            message.setTimeStamp((double) std::llround(message.getTimeStamp() * ticksPerQuarterNote));
            seq.addEvent(message);
        }

        seq.updateMatchedPairs();
        midiFile.addTrack(seq);
        ++exportedTracks;
        melodicTracks += isDrums ? 0 : 1;
    }

    if (exportedTracks == 0)
        return false;

    file.deleteFile();
    std::unique_ptr<juce::FileOutputStream> stream(file.createOutputStream());
    if (stream == nullptr)
        return false;

    return midiFile.writeTo(*stream, 1);
}

} // namespace looper::engine
