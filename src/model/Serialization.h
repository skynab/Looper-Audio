#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "model/Song.h"

namespace looper::model
{
/**
    A small, line-based text format for the project document. Deliberately
    JUCE-free so the round-trip can be unit-tested headless.

    Layout is flat and count-prefixed so it parses deterministically. Numbers use
    %.17g (exact IEEE double round-trip); string fields (track name, audio file)
    are the rest of their line, so they may contain spaces.

    **Versioning.** `serialize` always writes kFormatVersion; there is no
    "save as an older version", so there's one write path to reason about and
    test. `deserialize` is the tolerant side: records introduced after a given
    version are read only *if present*, so an older file simply leaves those
    fields at their struct defaults (which are chosen to be behaviour-
    preserving). Where a record's own shape changed rather than a new record
    being added — only DPAD so far — the version decides how to read it.

    A file written by a *newer* build is refused outright rather than
    part-parsed: silently dropping records the user can't see would be worse
    than declining to open it.
*/

/** Bumped whenever the format changes. History worth knowing:
      11  the format before per-track synths
      12  + SYNTH (per-track model::SynthSettings)
      13  DPAD carries per-pad gain/pan/pitch/mute/solo before its sample path
      14  + TFX (per-track insert filter/delay/reverb)
      15  TRACK carries pan before its (rest-of-line) name
      16  TAUTO (one gain lane) -> TAUTOS/TLANE (a lane per parameter)
      17  + SCENES/SCENE and per-track SESSION/SSLOT (the session grid)
      18  TFX (a fixed filter/delay/reverb trio) -> FXCHAIN/FXSLOT (an
          ordered chain whose slots may be built-ins or hosted plugins)
      19  + GUITAR (per-track model::GuitarSettings)
      20  FXSLOT gains five drive fields (the guitar pedal). A file written
          before this simply stops short of them, and the reader keeps the
          defaults it started with.
      21  + seven more on the same line: compressor and tremolo pedals,
          read the same tolerant way.
      22  TRACK carries its colour before the rest-of-line name, the same
          way pan joined in v15.
      23  + three more FXSLOT fields: the chorus pedal, read the same
          tolerant way as 20's and 21's.
      24  + five more FXSLOT fields: the wobble pedal, read the same
          tolerant way as 20's, 21's, and 23's.
      26  SYNTH gains nine more fields: the filter envelope (amount +
          its own ADSR), the sub-oscillator, and unison — read the same
          tolerant way as every prior SYNTH/FXSLOT extension.
      27  + five more FXSLOT fields: the gate pedal, read the same
          tolerant way as 20's, 21's, 23's, and 24's.
      28  + CLIPGAIN, a per-clip trim. Its own record rather than another
          CLIP field, because CLIP ends in the rest-of-line audioFile and
          nothing can follow that; absent in older files, where 0dB is the
          right answer anyway.
      29  + MASTERING, the master-bus mastering rack. Read the same tolerant
          way as EQ in v25: absent in older files, where every field's
          default is a no-op, so an old project sounds identical.
      30  GUITAR gains the pickup resonance (frequency + Q), and FXSLOT gains
          nine more fields appended at the end of its line: two for the drive
          (asymmetry, oversampling) and seven for the new EQ pedal. All read
          the tolerant way, and every default is the behaviour that existed
          before them. Appended rather than grouped with the other drive
          fields because the line is positional.
      34  + CLIPWARP, a clip's source tempo and whether it follows the
          project's. Its own optional record for exactly the reason CLIPGAIN
          is one - CLIP ends in a rest-of-line audioFile, so nothing can
          follow it there. Absent in older files, where "not warped, tempo
          unknown" is the behaviour those files already had.
      35  FXSLOT gains one more field at the end of its line: a compressor's
          sidechain source track id. Appended, like v30's, because the line is
          positional. -1 in older files, which is "no sidechain" - exactly how
          every compressor written before this behaved.
      36  + TRACKBUS, a track's output bus id (-1 = master), and TrackType
          gains Bus. Its own optional record rather than another TRACK field,
          because TRACK ends in the rest-of-line name and nothing can follow
          it there - the same shape as CLIPGAIN and CLIPWARP. Absent in older
          files, where "straight to the master" is what they already did.
      37  GUITAR gains three more fields at the end of its line: velocity
          sensitivity, string coupling and stereo width. Appended, like v30's,
          because the line is positional - and seeded from the defaults on the
          way in, so an older file gets the improved instrument rather than a
          silent, mono, uncoupled one.
      38  GUITAR gains string stiffness, appended for the same reason and
          seeded from the default the same way.
      39  FXSLOT gains the drive's gain-stage count, appended at the end of
          its positional line like v30's and v35's. 1 in older files, which is
          the single-clipper behaviour they already had.
      40  + the drive's cabinet-IR flag, appended the same way; 0 in older
          files, which is the filter-chain cabinet they already had.
      41  + PEDALS/PEDAL after a clip's notes: sustain-pedal movements, the
          first performance data here that is not a note. Absent in older
          files, which had no way to express one.
      42  + PIANO (per-track model::PianoSettings), and TrackType gains
          Piano. Absent in older files, which keep the defaults.
      43  + THEREMIN (per-track model::ThereminSettings), and TrackType gains
          Theremin. Absent in older files, which keep the defaults.
      44  DPAD gains the pad's built-in sound before its path ("-" for none,
          which is every older pad), and its label is now escaped. Before that
          a pad added by hand ("Pad 5") wrote its space unescaped, shifting
          every field after it; those are recognised and read correctly.
      45  + BENDS/BEND and VOLUMES/VOLUME after a clip's pedals: its pitch-bend
          and volume curves. Absent in older files, which had neither.
      46  + a piano's resonance, at the end of PIANO.
      47  + a synth's unison width, analog, filter key tracking and steep
          filter, at the end of SYNTH.
      48  + which reverb, at the end of REVERB, SENDBUS and FXSLOT. Older files
          keep the Classic one they were made with.
      49  + a delay's tone, ping-pong and time in beats, at the end of FXSLOT.
      50  + the same three at the end of DELAY and SENDBUS, and which reverb at
          the end of MASTERING. Older files keep plain repeats and Classic.
      51  + how a guitar's notes start, at the end of GUITAR. Older files keep
          the noise burst they were made with.
      52  + a guitar's bloom, after that. Older files have none.
      53  + LOOPRANGE, the section looping repeats, and TAKES after a clip's
          notes: the other passes of a loop recording, each written as a clip of
          its own. Absent in older files, which loop everything and have none.
          And FXPLUGINST after a hosted plugin that is the track's instrument, and
          FXAUTO after an effect with automated settings. And MIDIMAPS, what a
          MIDI controller's knobs move.
      54  A file beneath the project's own folder is written relative to it.
          No record changes, but an older build would look for it in the wrong
          place. Older files hold full paths, which are still read.
      55  SYNTH gains velocity to filter, vibrato, wobble and slide. Older files
          have none of them, so their synths sound as they did.
      56  SYNTH gains pulse width, noise, a second oscillator and FM, silent in
          older files.
      57  A note's articulation can be a slide, vibrato, harmonic, dead note or
          bend. No record changes, but an older build would play them plain.
      58  A pad can name one of the newer drum strokes. No record changes, but an
          older build would leave that pad silent.
      59  + a guitar's body, which body, whether it has a magnetic pickup, and
          slap, at the end of GUITAR. Older files have a pickup and none of the
          rest.
      60  + SAMPLER (per-track model::SamplerSettings), and TrackType gains
          Sampler. Absent in older files, which keep the defaults.
      61  + which of an SF2's instruments, before the file in SAMPLER. */
inline constexpr int kFormatVersion = 61;
namespace detail
{
    /** @p text as one space-free token, never empty. */
    inline std::string escapeToken(const std::string& text)
    {
        if (text.empty())
            return "%";
        std::string out;
        for (char c : text)
        {
            if (c == '%')                     out += "%25";
            else if (c == ' ')                out += "%20";
            else if (c != '\n' && c != '\r') out += c;
        }
        return out;
    }

    inline std::string unescapeToken(const std::string& token)
    {
        if (token == "%")
            return {};
        std::string out;
        for (size_t i = 0; i < token.size(); ++i)
        {
            if (token.compare(i, 3, "%20") == 0)      { out += ' '; i += 2; }
            else if (token.compare(i, 3, "%25") == 0) { out += '%'; i += 2; }
            else                                      out += token[i];
        }
        return out;
    }

    inline std::string num(double v)
    {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.17g", v);
        return buffer;
    }

    /** A curve as "<tag>S <count>" and then one "<tag> <beat> <value>" each. */
    inline void writeCurve(std::ostringstream& out, const std::string& tag,
                           const std::vector<engine::ControlPoint>& curve)
    {
        out << tag << "S " << curve.size() << "\n";
        for (const auto& point : curve)
            out << tag << " " << num(point.beat) << " " << num((double) point.value) << "\n";
    }

    /** One clip record: its header plus its note list. */
    inline void writeClipContent(std::ostringstream& out, const Clip& clip)
    {
        out << "CLIP " << clip.id << " " << (int) clip.type << " "
            << num(clip.startBeats) << " " << num(clip.lengthBeats) << " "
            << num(clip.pattern.lengthBeats) << " " << clip.audioFile << "\n";

        // Its own record rather than another field on CLIP: audioFile is a
        // rest-of-line field (a path may contain spaces), so nothing can
        // follow it on that line. A separate optional record is also what
        // makes an older file readable unchanged — readTagged leaves the
        // cursor alone when the tag isn't there, and the default stands.
        out << "CLIPGAIN " << num((double) clip.gainDb) << "\n";
        out << "CLIPWARP " << (clip.warpEnabled ? 1 : 0) << " " << num(clip.sourceBpm) << "\n";
        out << "PEDALS " << clip.pattern.pedals.size() << "\n";
        for (const auto& pedal : clip.pattern.pedals)
            out << "PEDAL " << num(pedal.beat) << " " << (pedal.down ? 1 : 0) << "\n";

        writeCurve(out, "BEND", clip.pattern.bend);
        writeCurve(out, "VOLUME", clip.pattern.volume);

        out << "NOTES " << clip.pattern.notes.size() << "\n";

        for (const auto& note : clip.pattern.notes)
            out << "NOTE " << num(note.startBeats) << " " << num(note.lengthBeats)
                << " " << note.noteNumber << " " << num((double) note.velocity)
                << " " << (int) note.articulation << "\n";
    }

    /** A clip and its takes. Shared by the arrangement's clips and the session
        grid's, so the two can't drift. */
    inline void writeClip(std::ostringstream& out, const Clip& clip)
    {
        writeClipContent(out, clip);

        if (clip.takes.empty())
            return;
        out << "TAKES " << clip.takes.size() << " " << clip.activeTake << "\n";
        for (const auto& take : clip.takes)
        {
            Clip holder;
            holder.type      = clip.type;
            holder.audioFile = take.audioFile;
            holder.pattern   = take.pattern;
            writeClipContent(out, holder);
        }
    }

    inline std::string trimLeadingSpace(std::string s)
    {
        if (! s.empty() && s.front() == ' ')
            s.erase(0, 1);
        return s;
    }
}

inline std::string serialize(const Song& song)
{
    std::ostringstream out;
    out << "LOOPER " << kFormatVersion << "\n";
    out << "BPM " << detail::num(song.bpm) << "\n";

    // Only the changes *after* the start: BPM already carries beat 0, and
    // writing it twice would give two sources of truth for the same number.
    out << "TEMPOS " << song.tempoChanges.size() << "\n";
    for (const auto& change : song.tempoChanges)
        out << "TEMPOAT " << detail::num(change.beat) << " " << detail::num(change.bpm)
            << " " << (change.ramp ? 1 : 0) << "\n";
    out << "LOOPRANGE " << detail::num(song.loopStartBeats) << " " << detail::num(song.loopEndBeats) << "\n";
    out << "TSNUM " << song.timeSigNumerator << "\n";
    out << "TSDEN " << song.timeSigDenominator << "\n";
    out << "NEXTID " << song.nextId << "\n";
    out << "FILTER " << (song.filter.enabled ? 1 : 0) << " " << song.filter.mode << " "
        << detail::num((double) song.filter.cutoff) << " "
        << detail::num((double) song.filter.resonance) << "\n";
    out << "DELAY " << (song.delay.enabled ? 1 : 0) << " "
        << detail::num((double) song.delay.timeMs) << " "
        << detail::num((double) song.delay.feedback) << " "
        << detail::num((double) song.delay.mix) << " "
        << detail::num((double) song.delay.tone) << " " << (song.delay.pingPong ? 1 : 0) << " "
        << detail::num((double) song.delay.timeBeats) << "\n";
    out << "REVERB " << (song.reverb.enabled ? 1 : 0) << " "
        << detail::num((double) song.reverb.roomSize) << " "
        << detail::num((double) song.reverb.damping) << " "
        << detail::num((double) song.reverb.mix) << " " << (int) song.reverb.style << "\n";
    out << "SENDBUS " << (song.sendBus.enabled ? 1 : 0) << " "
        << (int) song.sendBus.effectType << " "
        << detail::num((double) song.sendBus.roomSize) << " "
        << detail::num((double) song.sendBus.damping) << " "
        << detail::num((double) song.sendBus.delayTimeMs) << " "
        << detail::num((double) song.sendBus.delayFeedback) << " "
        << detail::num((double) song.sendBus.returnLevel) << " " << (int) song.sendBus.reverbStyle << " "
        << detail::num((double) song.sendBus.delayTone) << " " << (song.sendBus.delayPingPong ? 1 : 0) << " "
        << detail::num((double) song.sendBus.delayTimeBeats) << "\n";
    out << "EQ " << (song.eq.enabled ? 1 : 0) << " "
        << detail::num((double) song.eq.bassDb) << " "
        << detail::num((double) song.eq.midDb) << " "
        << detail::num((double) song.eq.trebleDb) << "\n";
    {
        const auto& m = song.mastering;
        out << "MASTERING " << (m.enabled ? 1 : 0) << " "
            << detail::num((double) m.lowShelfHz) << " " << detail::num((double) m.lowShelfDb) << " "
            << detail::num((double) m.peakHz) << " " << detail::num((double) m.peakDb) << " "
            << detail::num((double) m.peakQ) << " "
            << detail::num((double) m.highShelfHz) << " " << detail::num((double) m.highShelfDb) << " "
            << detail::num((double) m.exciterAmount) << " " << detail::num((double) m.exciterCrossoverHz) << " "
            << detail::num((double) m.width) << " "
            << detail::num((double) m.reverbAmount) << " " << detail::num((double) m.reverbRoomSize) << " "
            << detail::num((double) m.maximizerInputDb) << " " << detail::num((double) m.maximizerCeilingDb) << " "
            << detail::num((double) m.maximizerReleaseMs) << " "
            << detail::num((double) m.outputGainDb) << " " << (int) m.reverbStyle << "\n";
    }
    out << "PROJECTROOT " << song.projectRootFolder << "\n";
    out << "AUTO " << song.masterGainDb.points().size() << "\n";
    for (const auto& p : song.masterGainDb.points())
        out << "APT " << detail::num(p.beat) << " " << detail::num((double) p.value) << "\n";
    if (! song.midiMappings.empty())
    {
        out << "MIDIMAPS " << song.midiMappings.size() << "\n";
        for (const auto& m : song.midiMappings)
            out << "MIDIMAP " << m.channel << " " << m.controller << " " << m.trackId << " " << (int) m.param
                << " " << m.slot << " " << detail::escapeToken(m.key) << "\n";
    }
    out << "SCENES " << song.scenes.size() << "\n";
    for (const auto& scene : song.scenes)
        out << "SCENE " << scene.name << "\n"; // name is rest-of-line, so it may contain spaces

    out << "TRACKS " << song.tracks.size() << "\n";

    for (const auto& track : song.tracks)
    {
        out << "TRACK " << track.id << " " << (int) track.type << " "
            << detail::num((double) track.gainDb) << " " << (track.muted ? 1 : 0)
            << " " << (track.solo ? 1 : 0) << " " << detail::num((double) track.sendLevel)
            << " " << detail::num((double) track.pan)
            << " " << track.colour
            << " " << track.name << "\n";

        // Its own record for the reason CLIPGAIN has one: TRACK's name takes
        // the rest of its line, so nothing can follow it there.
        out << "TRACKBUS " << track.outputBusId << "\n";
        // Only non-empty lanes are written, so an unautomated track costs one
        // "TAUTOS 0" line rather than one empty record per automatable
        // parameter (a list that will only grow).
        size_t laneCount = 0;
        for (const auto& [param, lane] : track.automation)
            if (! lane.empty())
                ++laneCount;

        out << "TAUTOS " << laneCount << "\n";
        for (const auto& [param, lane] : track.automation)
        {
            if (lane.empty())
                continue;
            out << "TLANE " << param << " " << lane.points().size() << "\n";
            for (const auto& pt : lane.points())
                out << "TAPT " << detail::num(pt.beat) << " " << detail::num((double) pt.value) << "\n";
        }
        out << "DRUMKIT " << track.drumKit.pads.size() << "\n";
        for (const auto& pad : track.drumKit.pads)
            // label is escaped into a space-free token; samplePath is the
            // rest of the line, like clip.audioFile/track.name, since a real
            // file path can have spaces — so every other field precedes it.
            out << "DPAD " << pad.noteNumber << " " << detail::escapeToken(pad.label) << " "
                << detail::num((double) pad.gainDb) << " "
                << detail::num((double) pad.pan) << " "
                << detail::num((double) pad.pitchSemitones) << " "
                << (pad.muted ? 1 : 0) << " " << (pad.solo ? 1 : 0) << " "
                << (pad.sound.empty() ? "-" : pad.sound) << " "
                << pad.samplePath << "\n";

        const auto& synth = track.synthSettings;
        out << "SYNTH " << synth.waveform << " "
            << detail::num((double) synth.attackMs) << " " << detail::num((double) synth.decayMs) << " "
            << detail::num((double) synth.sustain) << " " << detail::num((double) synth.releaseMs) << " "
            << (synth.filterEnabled ? 1 : 0) << " " << synth.filterMode << " "
            << detail::num((double) synth.filterCutoff) << " " << detail::num((double) synth.filterResonance) << " "
            << detail::num((double) synth.gainDb) << " "
            << detail::num((double) synth.filterEnvAmount) << " "
            << detail::num((double) synth.filterEnvAttackMs) << " "
            << detail::num((double) synth.filterEnvDecayMs) << " "
            << detail::num((double) synth.filterEnvSustain) << " "
            << detail::num((double) synth.filterEnvReleaseMs) << " "
            << (synth.subOscEnabled ? 1 : 0) << " "
            << detail::num((double) synth.subOscLevel) << " "
            << synth.unisonVoices << " "
            << detail::num((double) synth.unisonDetuneCents) << " "
            << detail::num((double) synth.unisonWidth) << " "
            << detail::num((double) synth.analog) << " "
            << detail::num((double) synth.filterKeyTrack) << " "
            << (synth.filterSteep ? 1 : 0) << " "
            << detail::num((double) synth.filterVelocity) << " "
            << detail::num((double) synth.vibratoCents) << " "
            << detail::num((double) synth.vibratoHz) << " "
            << detail::num((double) synth.wobble) << " "
            << detail::num((double) synth.wobbleHz) << " "
            << detail::num((double) synth.slideMs) << " "
            << detail::num((double) synth.pulseWidth) << " "
            << detail::num((double) synth.noise) << " "
            << synth.osc2Waveform << " "
            << detail::num((double) synth.osc2Level) << " "
            << detail::num((double) synth.osc2Semitones) << " "
            << detail::num((double) synth.osc2Cents) << " "
            << detail::num((double) synth.fmAmount) << " "
            << detail::num((double) synth.fmRatio) << " "
            << detail::num((double) synth.fmDecayMs) << "\n";

        const auto& guitar = track.guitarSettings;
        out << "GUITAR";
        for (int note : guitar.tuning)
            out << " " << note;
        out << " " << detail::num((double) guitar.decaySeconds)
            << " " << detail::num((double) guitar.brightness)
            << " " << detail::num((double) guitar.pickPosition)
            << " " << detail::num((double) guitar.pickHardness)
            << " " << detail::num((double) guitar.muteOnNoteOff)
            << " " << detail::num((double) guitar.pickupResonanceHz)
            << " " << detail::num((double) guitar.pickupQ)
            << " " << detail::num((double) guitar.palmMuteDecaySeconds)
            << " " << detail::num((double) guitar.palmMuteBrightness)
            // Appended for the reason v30's fields were: the line is
            // positional, so anything inserted mid-line would make every older
            // file read its values into the wrong slots.
            << " " << detail::num((double) guitar.velocitySensitivity)
            << " " << detail::num((double) guitar.stringCoupling)
            << " " << detail::num((double) guitar.stereoWidth)
            << " " << detail::num((double) guitar.stiffness)
            << " " << (guitar.naturalPick ? 1 : 0)
            << " " << detail::num((double) guitar.bloom)
            << " " << detail::num((double) guitar.body)
            << " " << guitar.bodyKind
            << " " << (guitar.magneticPickup ? 1 : 0)
            << " " << detail::num((double) guitar.slap) << "\n";

        const auto& piano = track.pianoSettings;
        out << "PIANO " << detail::num((double) piano.decaySeconds)
            << " " << detail::num((double) piano.brightness)
            << " " << detail::num((double) piano.hammerHardness)
            << " " << detail::num((double) piano.strikePosition)
            << " " << detail::num((double) piano.detuneCents)
            << " " << detail::num((double) piano.coupling)
            << " " << detail::num((double) piano.stiffness)
            << " " << detail::num((double) piano.soundboard)
            << " " << detail::num((double) piano.stereoWidth)
            << " " << detail::num((double) piano.damperStrength)
            << " " << detail::num((double) piano.resonance) << "\n";

        const auto& theremin = track.thereminSettings;
        out << "THEREMIN " << detail::num((double) theremin.glideMs)
            << " " << detail::num((double) theremin.brightness)
            << " " << detail::num((double) theremin.vibratoHz)
            << " " << detail::num((double) theremin.vibratoCents)
            << " " << detail::num((double) theremin.reverbMix)
            << " " << detail::num((double) theremin.reverbSeconds) << "\n";

        // The file is last, to the end of the line: paths have spaces in them.
        const auto& sampler = track.samplerSettings;
        out << "SAMPLER " << detail::num((double) sampler.gainDb)
            << " " << detail::num((double) sampler.transpose)
            << " " << detail::num((double) sampler.attackMs)
            << " " << detail::num((double) sampler.releaseMs)
            << " " << detail::num((double) sampler.dynamics)
            << " " << sampler.preset
            << " " << sampler.file << "\n";

        // The effect chain, in order. A slot carries every built-in's settings
        // regardless of its kind, so switching kind doesn't lose the others.
        out << "FXCHAIN " << track.effectChain.size() << "\n";
        for (const auto& slot : track.effectChain)
        {
            out << "FXSLOT " << (int) slot.kind << " " << (slot.enabled ? 1 : 0) << " "
                << slot.filter.mode << " "
                << detail::num((double) slot.filter.cutoff) << " "
                << detail::num((double) slot.filter.resonance) << " "
                << detail::num((double) slot.delay.timeMs) << " "
                << detail::num((double) slot.delay.feedback) << " "
                << detail::num((double) slot.delay.mix) << " "
                << detail::num((double) slot.reverb.roomSize) << " "
                << detail::num((double) slot.reverb.damping) << " "
                << detail::num((double) slot.reverb.mix) << " "
                << detail::num((double) slot.drive.drive) << " "
                << detail::num((double) slot.drive.tone) << " "
                << detail::num((double) slot.drive.level) << " "
                << (slot.drive.hardClip ? 1 : 0) << " "
                << (slot.drive.cabinet ? 1 : 0) << " "
                << detail::num((double) slot.compressor.thresholdDb) << " "
                << detail::num((double) slot.compressor.ratio) << " "
                << detail::num((double) slot.compressor.attackMs) << " "
                << detail::num((double) slot.compressor.releaseMs) << " "
                << detail::num((double) slot.compressor.makeUpDb) << " "
                << detail::num((double) slot.tremolo.rateHz) << " "
                << detail::num((double) slot.tremolo.depth) << " "
                << detail::num((double) slot.chorus.rateHz) << " "
                << detail::num((double) slot.chorus.depth) << " "
                << detail::num((double) slot.chorus.mix) << " "
                << detail::num((double) slot.wobble.rateBeats) << " "
                << detail::num((double) slot.wobble.depth) << " "
                << detail::num((double) slot.wobble.baseCutoffHz) << " "
                << detail::num((double) slot.wobble.resonance) << " "
                << detail::num((double) slot.wobble.mix) << " "
                << detail::num((double) slot.gate.thresholdDb) << " "
                << detail::num((double) slot.gate.rangeDb) << " "
                << detail::num((double) slot.gate.attackMs) << " "
                << detail::num((double) slot.gate.holdMs) << " "
                << detail::num((double) slot.gate.releaseMs) << " "
                // Appended rather than written next to the other drive fields:
                // the line is positional, so inserting mid-line would make
                // every older file read its own values into the wrong slots.
                << detail::num((double) slot.drive.asymmetry) << " "
                << (slot.drive.oversample ? 1 : 0) << " "
                << detail::num((double) slot.eqPedal.lowShelfHz) << " "
                << detail::num((double) slot.eqPedal.lowShelfDb) << " "
                << detail::num((double) slot.eqPedal.midHz) << " "
                << detail::num((double) slot.eqPedal.midDb) << " "
                << detail::num((double) slot.eqPedal.midQ) << " "
                << detail::num((double) slot.eqPedal.highShelfHz) << " "
                << detail::num((double) slot.eqPedal.highShelfDb) << " "
                // Appended for the same reason v30's fields were: the line is
                // positional, so anything inserted mid-line would make every
                // older file read its values into the wrong slots.
                << slot.compressor.sidechainTrackId
                << " " << slot.drive.stages
                << " " << (slot.drive.cabinetIr ? 1 : 0)
                << " " << (int) slot.reverb.style << " "
                << detail::num((double) slot.delay.tone) << " "
                << (slot.delay.pingPong ? 1 : 0) << " "
                << detail::num((double) slot.delay.timeBeats) << "\n";

            if (slot.kind == EffectKind::Plugin)
            {
                // Split across lines because identifier, name and state are all
                // free-form: each takes the rest of its own line rather than
                // needing escaping.
                out << "FXPLUGFMT " << (int) slot.plugin.format << "\n";
                out << "FXPLUGID " << slot.plugin.identifier << "\n";
                out << "FXPLUGNAME " << slot.plugin.name << "\n";
                out << "FXPLUGSTATE " << slot.plugin.state << "\n";
                if (slot.plugin.isInstrument)
                    out << "FXPLUGINST 1\n";
            }

            if (! slot.automation.empty())
            {
                out << "FXAUTO " << slot.automation.size() << "\n";
                for (const auto& [key, lane] : slot.automation)
                {
                    out << "FXLANE " << detail::escapeToken(key) << " " << lane.points().size() << "\n";
                    for (const auto& pt : lane.points())
                        out << "FXAPT " << detail::num(pt.beat) << " " << detail::num((double) pt.value) << "\n";
                }
            }
        }

        // The session grid's column for this track. Slots are written by index
        // including the empty ones, since the index is the scene.
        out << "SESSION " << track.sessionSlots.size() << "\n";
        for (const auto& slot : track.sessionSlots)
        {
            out << "SSLOT " << (slot.hasClip ? 1 : 0) << "\n";
            if (slot.hasClip)
                detail::writeClip(out, slot.clip);
        }

        out << "CLIPS " << track.clips.size() << "\n";

        for (const auto& clip : track.clips)
            detail::writeClip(out, clip);
    }

    return out.str();
}

/** Reads a project. @p errorOut, if given, receives a short human-readable
    reason on failure (the caller shows it — see MainComponent::openProject);
    @p out is left untouched unless the whole parse succeeds. */
inline bool deserialize(const std::string& text, Song& out, std::string* errorOut = nullptr)
{
    auto fail = [&](const char* why)
    {
        if (errorOut != nullptr)
            *errorOut = why;
        return false;
    };

    // Buffered into lines with a cursor, rather than streamed, so a record can
    // be *offered* and declined without being consumed — which is what lets an
    // older file skip records added in later versions (see readTagged below).
    std::vector<std::string> lines;
    {
        std::istringstream in(text);
        std::string        line;
        while (std::getline(in, line))
            lines.push_back(line);
    }

    size_t cursor = 0;

    /** Consumes the next line and returns its remainder *only* if it carries
        @p expectedTag; otherwise leaves the cursor alone and returns false.
        Required records treat false as an error; records added in a later
        format version simply let their defaults stand. */
    auto readTagged = [&](const char* expectedTag, std::string& rest) -> bool
    {
        if (cursor >= lines.size())
            return false;

        std::istringstream ls(lines[cursor]);
        std::string        tag;
        ls >> tag;
        if (tag != expectedTag)
            return false;

        std::getline(ls, rest);
        rest = detail::trimLeadingSpace(std::move(rest));
        ++cursor;
        return true;
    };

    std::string rest;

    /** One clip record, the mirror of detail::writeClipContent. Returns false
        if the record is missing or truncated. */
    auto readClipContent = [&](Clip& clip) -> bool
    {
        if (! readTagged("CLIP", rest))
            return false;
        {
            std::istringstream cs(rest);
            int typeInt = 0;
            cs >> clip.id >> typeInt >> clip.startBeats >> clip.lengthBeats >> clip.pattern.lengthBeats;
            clip.type = (ClipType) typeInt;
            std::string audio;
            std::getline(cs, audio);
            clip.audioFile = detail::trimLeadingSpace(std::move(audio));
        }

        // Optional: absent in files written before v28, where 0 dB is right.
        if (readTagged("CLIPGAIN", rest))
            clip.gainDb = (float) std::strtod(rest.c_str(), nullptr);

        // Optional: absent before v34, where "not warped, tempo unknown" is
        // exactly how those files already played.
        if (readTagged("CLIPWARP", rest))
        {
            std::istringstream ws(rest);
            int warp = 0;
            ws >> warp >> clip.sourceBpm;
            clip.warpEnabled = warp != 0;
        }

        // Optional: absent before v41, where a clip had no way to hold one.
        if (readTagged("PEDALS", rest))
        {
            const int pedalCount = std::atoi(rest.c_str());
            for (int i = 0; i < pedalCount; ++i)
            {
                if (! readTagged("PEDAL", rest))
                    return false;

                std::istringstream ps(rest);
                engine::PedalEvent pedal;
                int down = 0;
                ps >> pedal.beat >> down;
                pedal.down = down != 0;
                clip.pattern.pedals.push_back(pedal);
            }
        }

        // Optional: absent before v45. Sorted because playback searches them.
        const auto readCurve = [&](const std::string& tag, std::vector<engine::ControlPoint>& curve)
        {
            if (! readTagged((tag + "S").c_str(), rest))
                return true;
            const int count = std::atoi(rest.c_str());
            for (int i = 0; i < count; ++i)
            {
                if (! readTagged(tag.c_str(), rest))
                    return false;
                std::istringstream cs(rest);
                double beat = 0.0, value = 0.0;
                cs >> beat >> value;
                curve.push_back({ beat, (float) value });
            }
            std::stable_sort(curve.begin(), curve.end(),
                             [](const engine::ControlPoint& a, const engine::ControlPoint& b)
                             { return a.beat < b.beat; });
            return true;
        };
        if (! readCurve("BEND", clip.pattern.bend) || ! readCurve("VOLUME", clip.pattern.volume))
            return false;

        if (! readTagged("NOTES", rest))
            return false;
        const int noteCount = std::atoi(rest.c_str());

        for (int k = 0; k < noteCount; ++k)
        {
            if (! readTagged("NOTE", rest))
                return false;
            std::istringstream ns(rest);
            engine::Note note;
            double velocity = 0.0;

            // Seeded with the default: a file written before v31 stops after
            // the velocity, the extraction fails, and every note keeps the
            // articulation it always had.
            int articulation = (int) engine::Articulation::Normal;

            ns >> note.startBeats >> note.lengthBeats >> note.noteNumber >> velocity
               >> articulation;

            note.velocity = (float) velocity;

            // Clamped rather than cast blindly: a newer file could carry an
            // articulation this build has never heard of, and playing such a
            // note normally is better than playing it as whatever that integer
            // happens to alias to.
            note.articulation = engine::articulationFrom(articulation);

            clip.pattern.notes.push_back(note);
        }
        return true;
    };

    /** The mirror of detail::writeClip — used for both the arrangement's clips
        and the session grid's, so the two can't drift apart. */
    auto readClip = [&](Clip& clip) -> bool
    {
        if (! readClipContent(clip))
            return false;

        // Optional: absent before v53, and from any clip without takes.
        if (readTagged("TAKES", rest))
        {
            std::istringstream ts(rest);
            int count = 0, active = 0;
            ts >> count >> active;
            for (int i = 0; i < count; ++i)
            {
                Clip holder;
                if (! readClipContent(holder))
                    return false;
                clip.takes.push_back({ std::move(holder.audioFile), std::move(holder.pattern) });
            }
            clip.activeTake = active >= 0 && active < count ? active : 0;
        }
        return true;
    };

    if (! readTagged("LOOPER", rest))
        return fail("not a Looper project file");

    const int version = std::atoi(rest.c_str());
    if (version <= 0)
        return fail("unrecognised project format version");
    if (version > kFormatVersion)
        return fail("saved by a newer version of Looper-Audio");

    Song song;

    if (! readTagged("BPM", rest))    return fail("missing tempo"); song.bpm = std::strtod(rest.c_str(), nullptr);

    // Read only if present: a file written before v32 has no tempo changes,
    // which is exactly what one tempo for the whole song means.
    if (readTagged("TEMPOS", rest))
    {
        const int count = std::atoi(rest.c_str());
        for (int i = 0; i < count; ++i)
        {
            if (! readTagged("TEMPOAT", rest))
                return fail("truncated tempo map");

            std::istringstream ts(rest);
            engine::TempoChange change;

            // Seeded false: a v32 line stops after the tempo, and every change
            // written before ramps existed was a step.
            int ramp = 0;
            ts >> change.beat >> change.bpm >> ramp;
            change.ramp = ramp != 0;

            // Dropped rather than trusted: a zero or negative tempo divides by
            // zero deep inside playback, and beat 0 is BPM's job.
            if (change.bpm > 0.0 && change.beat > 0.0)
                song.tempoChanges.push_back(change);
        }
    }
    if (readTagged("LOOPRANGE", rest)) // absent before v53
    {
        std::istringstream ls(rest);
        ls >> song.loopStartBeats >> song.loopEndBeats;
    }

    if (! readTagged("TSNUM", rest))  return fail("missing time signature"); song.timeSigNumerator = std::atoi(rest.c_str());
    if (! readTagged("TSDEN", rest))  return fail("missing time signature"); song.timeSigDenominator = std::atoi(rest.c_str());
    if (! readTagged("NEXTID", rest)) return fail("missing id counter"); song.nextId = std::atoi(rest.c_str());

    // Everything from here to TRACKS is read only if present: each of these
    // records joined the format at some point, so an older file just leaves
    // the corresponding defaults in place.
    if (readTagged("FILTER", rest))
    {
        std::istringstream fs(rest);
        int    enabled = 0, mode = 0;
        double cutoff = 0.0, resonance = 0.0;
        fs >> enabled >> mode >> cutoff >> resonance;
        song.filter.enabled   = enabled != 0;
        song.filter.mode      = mode;
        song.filter.cutoff    = (float) cutoff;
        song.filter.resonance = (float) resonance;
    }

    // Not the default for a new song: a file that doesn't say had exact repeats.
    song.delay.tone        = 0.0f;
    song.sendBus.delayTone = 0.0f;

    if (readTagged("DELAY", rest))
    {
        std::istringstream ds(rest);
        int    enabled = 0, pingPong = 0;
        double timeMs = 0.0, feedback = 0.0, mix = 0.0;
        double tone = 0.0, beats = 0.0; // these and ping-pong are absent before v50
        ds >> enabled >> timeMs >> feedback >> mix >> tone >> pingPong >> beats;
        song.delay.tone      = (float) tone;
        song.delay.pingPong  = pingPong != 0;
        song.delay.timeBeats = (float) beats;
        song.delay.enabled  = enabled != 0;
        song.delay.timeMs   = (float) timeMs;
        song.delay.feedback = (float) feedback;
        song.delay.mix      = (float) mix;
    }

    // Not the default: a file that doesn't say was made with the only one there was.
    song.reverb.style        = ReverbStyle::Classic;
    song.sendBus.reverbStyle = ReverbStyle::Classic;
    song.mastering.reverbStyle = ReverbStyle::Classic;

    if (readTagged("REVERB", rest))
    {
        std::istringstream rs(rest);
        int    enabled = 0, style = 0;
        double roomSize = 0.0, damping = 0.0, mix = 0.0;
        rs >> enabled >> roomSize >> damping >> mix >> style;
        song.reverb.style    = reverbStyleFromFile(style);
        song.reverb.enabled  = enabled != 0;
        song.reverb.roomSize = (float) roomSize;
        song.reverb.damping  = (float) damping;
        song.reverb.mix      = (float) mix;
    }

    if (readTagged("SENDBUS", rest))
    {
        std::istringstream sb(rest);
        int    enabled = 0, effectType = 0, style = 0, pingPong = 0;
        double tone = 0.0, beats = 0.0; // these and ping-pong are absent before v50
        double roomSize = 0.0, damping = 0.0, delayTimeMs = 0.0, delayFeedback = 0.0, returnLevel = 0.0;
        sb >> enabled >> effectType >> roomSize >> damping >> delayTimeMs >> delayFeedback >> returnLevel >> style
           >> tone >> pingPong >> beats;
        song.sendBus.delayTone      = (float) tone;
        song.sendBus.delayPingPong  = pingPong != 0;
        song.sendBus.delayTimeBeats = (float) beats;
        song.sendBus.reverbStyle   = reverbStyleFromFile(style);
        song.sendBus.enabled       = enabled != 0;
        song.sendBus.effectType    = (SendBusEffectType) effectType;
        song.sendBus.roomSize      = (float) roomSize;
        song.sendBus.damping       = (float) damping;
        song.sendBus.delayTimeMs   = (float) delayTimeMs;
        song.sendBus.delayFeedback = (float) delayFeedback;
        song.sendBus.returnLevel   = (float) returnLevel;
    }

    if (readTagged("EQ", rest)) // added in v25; older files keep the defaults (flat)
    {
        std::istringstream eq(rest);
        int    enabled = 0;
        double bassDb = 0.0, midDb = 0.0, trebleDb = 0.0;
        eq >> enabled >> bassDb >> midDb >> trebleDb;
        song.eq.enabled  = enabled != 0;
        song.eq.bassDb   = (float) bassDb;
        song.eq.midDb    = (float) midDb;
        song.eq.trebleDb = (float) trebleDb;
    }

    if (readTagged("MASTERING", rest)) // added in v29; older files keep the defaults (every stage a no-op)
    {
        std::istringstream ms(rest);
        auto&              m = song.mastering;

        // Pre-set to the struct's own defaults before extraction, so a
        // record truncated by a future/older writer leaves sane values
        // rather than zeros — a zero lowShelfHz or peakQ would be a broken
        // filter, not a neutral one.
        int    enabled = 0;
        double lowHz = m.lowShelfHz, lowDb = m.lowShelfDb;
        double peakHz = m.peakHz, peakDb = m.peakDb, peakQ = m.peakQ;
        double highHz = m.highShelfHz, highDb = m.highShelfDb;
        double excAmount = m.exciterAmount, excHz = m.exciterCrossoverHz;
        double width = m.width;
        double revAmount = m.reverbAmount, revRoom = m.reverbRoomSize;
        double maxIn = m.maximizerInputDb, maxCeil = m.maximizerCeilingDb, maxRel = m.maximizerReleaseMs;
        double outDb = m.outputGainDb;
        int    style = 0; // absent before v50: Classic

        ms >> enabled >> lowHz >> lowDb >> peakHz >> peakDb >> peakQ >> highHz >> highDb
           >> excAmount >> excHz >> width >> revAmount >> revRoom
           >> maxIn >> maxCeil >> maxRel >> outDb >> style;

        m.enabled            = enabled != 0;
        m.lowShelfHz         = (float) lowHz;
        m.lowShelfDb         = (float) lowDb;
        m.peakHz             = (float) peakHz;
        m.peakDb             = (float) peakDb;
        m.peakQ              = (float) peakQ;
        m.highShelfHz        = (float) highHz;
        m.highShelfDb        = (float) highDb;
        m.exciterAmount      = (float) excAmount;
        m.exciterCrossoverHz = (float) excHz;
        m.width              = (float) width;
        m.reverbAmount       = (float) revAmount;
        m.reverbRoomSize     = (float) revRoom;
        m.reverbStyle        = reverbStyleFromFile(style);
        m.maximizerInputDb   = (float) maxIn;
        m.maximizerCeilingDb = (float) maxCeil;
        m.maximizerReleaseMs = (float) maxRel;
        m.outputGainDb       = (float) outDb;
    }

    if (readTagged("PROJECTROOT", rest))
        song.projectRootFolder = rest;

    if (readTagged("AUTO", rest))
    {
        const int pointCount = std::atoi(rest.c_str());
        song.masterGainDb.clear();
        for (int i = 0; i < pointCount; ++i)
        {
            // Once a count-prefixed record is present its points are not
            // optional — a short list means the file is damaged, not old.
            if (! readTagged("APT", rest)) return fail("truncated master automation");
            std::istringstream ps(rest);
            double beat = 0.0, value = 0.0;
            ps >> beat >> value;
            song.masterGainDb.addPoint(beat, (float) value);
        }
    }

    if (readTagged("MIDIMAPS", rest)) // absent before v53
    {
        const int count = std::atoi(rest.c_str());
        for (int m = 0; m < count; ++m)
        {
            if (! readTagged("MIDIMAP", rest)) return fail("truncated controller list");
            std::istringstream ms(rest);
            MidiMapping mapping;
            int         param = 0;
            std::string key;
            ms >> mapping.channel >> mapping.controller >> mapping.trackId >> param >> mapping.slot >> key;
            mapping.param = (TrackParam) param;
            mapping.key   = detail::unescapeToken(key);
            song.midiMappings.push_back(std::move(mapping));
        }
    }

    if (readTagged("SCENES", rest)) // added in v17; older files have no session grid
    {
        const int sceneCount = std::atoi(rest.c_str());
        for (int s = 0; s < sceneCount; ++s)
        {
            if (! readTagged("SCENE", rest)) return fail("truncated scene list");
            song.scenes.push_back(Scene { rest });
        }
    }

    if (! readTagged("TRACKS", rest)) return fail("missing track list");
    const int trackCount = std::atoi(rest.c_str());

    for (int i = 0; i < trackCount; ++i)
    {
        if (! readTagged("TRACK", rest))
            return fail("truncated track list");

        Track track;
        {
            std::istringstream ts(rest);
            int typeInt = 0, muteInt = 0, soloInt = 0;
            double gain = 0.0, sendLevel = 0.0;
            ts >> track.id >> typeInt >> gain >> muteInt >> soloInt >> sendLevel;
            track.type      = (TrackType) typeInt;
            track.gainDb    = (float) gain;
            track.muted     = muteInt != 0;
            track.solo      = soloInt != 0;
            track.sendLevel = (float) sendLevel;

            // Pan joined this record in v15, ahead of the rest-of-line name.
            // Like DPAD, the field count can't be used to detect it, so the
            // version decides.
            if (version >= 15)
            {
                double pan = 0.0;
                ts >> pan;
                track.pan = (float) pan;
            }

            // Colour joined in v22, also ahead of the name. As with pan, the
            // field count can't tell — a name beginning with digits would be
            // read as one — so the version decides.
            if (version >= 22)
            {
                unsigned int colour = 0;
                ts >> colour;
                track.colour = colour;
            }

            std::string name;
            std::getline(ts, name);
            track.name = detail::trimLeadingSpace(std::move(name));
        }

        // Optional: absent before v36, where every track fed the master.
        if (readTagged("TRACKBUS", rest))
            track.outputBusId = std::atoi(rest.c_str());

        // Before v16 a track had exactly one lane, always gain, written as a
        // bare TAUTO point list. Read it straight into the Gain lane so an
        // older project keeps its automation rather than silently losing it.
        if (readTagged("TAUTO", rest))
        {
            const int pointCount = std::atoi(rest.c_str());
            auto&     gainLane   = track.laneFor(TrackParam::Gain);
            for (int p = 0; p < pointCount; ++p)
            {
                if (! readTagged("TAPT", rest)) return fail("truncated track automation");
                std::istringstream ps(rest);
                double beat = 0.0, value = 0.0;
                ps >> beat >> value;
                gainLane.addPoint(beat, (float) value);
            }
        }
        else if (readTagged("TAUTOS", rest))
        {
            const int laneCount = std::atoi(rest.c_str());
            for (int l = 0; l < laneCount; ++l)
            {
                if (! readTagged("TLANE", rest)) return fail("truncated automation lane list");
                std::istringstream ls(rest);
                int paramId = 0, pointCount = 0;
                ls >> paramId >> pointCount;

                auto& lane = track.automation[paramId];
                for (int p = 0; p < pointCount; ++p)
                {
                    if (! readTagged("TAPT", rest)) return fail("truncated track automation");
                    std::istringstream ps(rest);
                    double beat = 0.0, value = 0.0;
                    ps >> beat >> value;
                    lane.addPoint(beat, (float) value);
                }
            }
        }

        if (readTagged("DRUMKIT", rest))
        {
            const int padCount = std::atoi(rest.c_str());
            for (int p = 0; p < padCount; ++p)
            {
                if (! readTagged("DPAD", rest)) return fail("truncated drum kit");
                std::istringstream ps(rest);
                DrumPad pad;
                ps >> pad.noteNumber >> pad.label;
                if (version >= 44)
                    pad.label = detail::unescapeToken(pad.label);
                else if (version >= 13 && pad.label == "Pad")
                {
                    // Only "Pad <number>" ever produced this; see v44 above.
                    std::string number;
                    ps >> number;
                    pad.label += " " + number;
                }

                // The one record whose *shape* changed rather than being
                // added wholesale: before v13 a pad was just note/label/path,
                // and the mix fields didn't exist. They can't be detected by
                // token count because the path is rest-of-line and may
                // contain spaces, so the version decides.
                if (version >= 13)
                {
                    double gainDb = 0.0, pan = 0.0, pitchSemitones = 0.0;
                    int    muted = 0, solo = 0;
                    ps >> gainDb >> pan >> pitchSemitones >> muted >> solo;
                    pad.gainDb         = (float) gainDb;
                    pad.pan            = (float) pan;
                    pad.pitchSemitones = (float) pitchSemitones;
                    pad.muted          = muted != 0;
                    pad.solo           = solo != 0;
                }
                if (version >= 44)
                {
                    ps >> pad.sound;
                    if (pad.sound == "-")
                        pad.sound.clear();
                }

                std::string samplePath;
                std::getline(ps, samplePath);
                pad.samplePath = detail::trimLeadingSpace(std::move(samplePath));
                track.drumKit.pads.push_back(pad);
            }
        }

        if (readTagged("SYNTH", rest)) // added in v12; older files keep the defaults
        {
            std::istringstream ss(rest);
            int    waveform = 0, filterEnabled = 0, filterMode = 0;
            double attackMs = 0.0, decayMs = 0.0, sustain = 0.0, releaseMs = 0.0;
            double filterCutoff = 0.0, filterResonance = 0.0, gainDb = 0.0;
            // Pre-set to model::SynthSettings' real defaults (not 0), since a
            // file written before v26 has no tokens for these at all - the
            // stream simply stops filling them in, same tolerant-read
            // mechanism the whole SYNTH line already relies on.
            double filterEnvAmount = 0.0, filterEnvAttackMs = 0.0, filterEnvDecayMs = 0.0;
            double filterEnvSustain = 1.0, filterEnvReleaseMs = 0.0;
            int    subOscEnabled = 0;
            double subOscLevel = 0.3;
            int    unisonVoices = 1;
            double unisonDetuneCents = 12.0;
            double unisonWidth = 0.0, analog = 0.0, filterKeyTrack = 0.0; // absent before these existed
            int    filterSteep = 0;
            double filterVelocity = 0.0, vibratoCents = 0.0, vibratoHz = 5.5; // nor these
            double wobble = 0.0, wobbleHz = 2.0, slideMs = 0.0;
            int    osc2Waveform = 0;
            double pulseWidth = 0.5, noise = 0.0, osc2Level = 0.0, osc2Semitones = 0.0, osc2Cents = 0.0;
            double fmAmount = 0.0, fmRatio = 1.0, fmDecayMs = 0.0;
            ss >> waveform >> attackMs >> decayMs >> sustain >> releaseMs
               >> filterEnabled >> filterMode >> filterCutoff >> filterResonance >> gainDb
               >> filterEnvAmount >> filterEnvAttackMs >> filterEnvDecayMs >> filterEnvSustain >> filterEnvReleaseMs
               >> subOscEnabled >> subOscLevel >> unisonVoices >> unisonDetuneCents
               >> unisonWidth >> analog >> filterKeyTrack >> filterSteep
               >> filterVelocity >> vibratoCents >> vibratoHz >> wobble >> wobbleHz >> slideMs
               >> pulseWidth >> noise >> osc2Waveform >> osc2Level >> osc2Semitones >> osc2Cents
               >> fmAmount >> fmRatio >> fmDecayMs;
            track.synthSettings.waveform        = waveform;
            track.synthSettings.attackMs        = (float) attackMs;
            track.synthSettings.decayMs         = (float) decayMs;
            track.synthSettings.sustain         = (float) sustain;
            track.synthSettings.releaseMs       = (float) releaseMs;
            track.synthSettings.filterEnabled   = filterEnabled != 0;
            track.synthSettings.filterMode      = filterMode;
            track.synthSettings.filterCutoff    = (float) filterCutoff;
            track.synthSettings.filterResonance = (float) filterResonance;
            track.synthSettings.gainDb          = (float) gainDb;
            track.synthSettings.filterEnvAmount    = (float) filterEnvAmount;
            track.synthSettings.filterEnvAttackMs  = (float) filterEnvAttackMs;
            track.synthSettings.filterEnvDecayMs   = (float) filterEnvDecayMs;
            track.synthSettings.filterEnvSustain   = (float) filterEnvSustain;
            track.synthSettings.filterEnvReleaseMs = (float) filterEnvReleaseMs;
            track.synthSettings.subOscEnabled      = subOscEnabled != 0;
            track.synthSettings.subOscLevel        = (float) subOscLevel;
            track.synthSettings.unisonVoices       = unisonVoices;
            track.synthSettings.unisonDetuneCents  = (float) unisonDetuneCents;
            track.synthSettings.unisonWidth = (float) unisonWidth;
            track.synthSettings.analog = (float) analog;
            track.synthSettings.filterKeyTrack = (float) filterKeyTrack;
            track.synthSettings.filterSteep = filterSteep != 0;
            track.synthSettings.filterVelocity = (float) filterVelocity;
            track.synthSettings.vibratoCents = (float) vibratoCents;
            track.synthSettings.vibratoHz = (float) vibratoHz;
            track.synthSettings.wobble = (float) wobble;
            track.synthSettings.wobbleHz = (float) wobbleHz;
            track.synthSettings.slideMs = (float) slideMs;
            track.synthSettings.pulseWidth = (float) pulseWidth;
            track.synthSettings.noise = (float) noise;
            track.synthSettings.osc2Waveform = osc2Waveform;
            track.synthSettings.osc2Level = (float) osc2Level;
            track.synthSettings.osc2Semitones = (float) osc2Semitones;
            track.synthSettings.osc2Cents = (float) osc2Cents;
            track.synthSettings.fmAmount = (float) fmAmount;
            track.synthSettings.fmRatio = (float) fmRatio;
            track.synthSettings.fmDecayMs = (float) fmDecayMs;
        }

        if (readTagged("GUITAR", rest)) // added in v19; older files keep the defaults
        {
            std::istringstream gs(rest);
            for (int s = 0; s < kNumGuitarStrings; ++s)
                gs >> track.guitarSettings.tuning[(size_t) s];

            double decay = 0.0, brightness = 0.0, position = 0.0, hardness = 0.0, mute = 0.0;

            // Seeded with the defaults rather than 0, so a v29-or-older GUITAR
            // line - which ends after `mute` - leaves a sensible pickup rather
            // than a 0Hz one. Added in v30.
            const GuitarSettings fallback;
            double resonanceHz = (double) fallback.pickupResonanceHz;
            double pickupQ     = (double) fallback.pickupQ;
            double palmDecay   = (double) fallback.palmMuteDecaySeconds;
            double palmBright  = (double) fallback.palmMuteBrightness;

            // Seeded from the defaults for the same reason, and this time it
            // decides something audible: a v36-or-older GUITAR line ends after
            // palmBright, and reading 0 into these would give an older project
            // the *old* instrument - identical notes, no sympathetic ringing,
            // dead centre - rather than the improved one. Added in v37.
            double velocitySense = (double) fallback.velocitySensitivity;
            double coupling      = (double) fallback.stringCoupling;
            double width         = (double) fallback.stereoWidth;
            double stiffness     = (double) fallback.stiffness;
            int    naturalPick   = 0; // not the default: absent before v51, which had only the burst
            double bloom         = 0.0; // likewise, before v52
            double body          = 0.0; // the next four are since v59
            int    bodyKind      = 0;
            int    magnetic      = 1;
            double slap          = 0.0;

            gs >> decay >> brightness >> position >> hardness >> mute
               >> resonanceHz >> pickupQ >> palmDecay >> palmBright
               >> velocitySense >> coupling >> width >> stiffness >> naturalPick >> bloom;

            // All or none: an older line ends before these, and a read that
            // finds nothing leaves a zero, which would take its pickup away.
            if (gs >> body >> bodyKind >> magnetic >> slap)
            {
                track.guitarSettings.body           = (float) body;
                track.guitarSettings.bodyKind       = bodyKind == 1 ? 1 : 0;
                track.guitarSettings.magneticPickup = magnetic != 0;
                track.guitarSettings.slap           = (float) slap;
            }

            track.guitarSettings.bloom       = (float) bloom;
            track.guitarSettings.naturalPick = naturalPick != 0;

            track.guitarSettings.stiffness = (float) stiffness;

            track.guitarSettings.velocitySensitivity = (float) velocitySense;
            track.guitarSettings.stringCoupling      = (float) coupling;
            track.guitarSettings.stereoWidth         = (float) width;
            track.guitarSettings.decaySeconds      = (float) decay;
            track.guitarSettings.brightness        = (float) brightness;
            track.guitarSettings.pickPosition      = (float) position;
            track.guitarSettings.pickHardness      = (float) hardness;
            track.guitarSettings.muteOnNoteOff     = (float) mute;
            track.guitarSettings.pickupResonanceHz = (float) resonanceHz;
            track.guitarSettings.pickupQ           = (float) pickupQ;
            track.guitarSettings.palmMuteDecaySeconds = (float) palmDecay;
            track.guitarSettings.palmMuteBrightness   = (float) palmBright;
        }

        if (readTagged("PIANO", rest)) // added in v42; older files keep the defaults
        {
            std::istringstream ps(rest);
            auto& piano = track.pianoSettings;

            // Each field keeps its default if the line stops short of it, so
            // settings can be appended here later. Resonance is the exception:
            // a piano saved before v46 had none, and should sound as it did.
            piano.resonance = 0.0f;
            for (float* field : { &piano.decaySeconds, &piano.brightness, &piano.hammerHardness,
                                  &piano.strikePosition, &piano.detuneCents, &piano.coupling,
                                  &piano.stiffness, &piano.soundboard, &piano.stereoWidth,
                                  &piano.damperStrength, &piano.resonance })
            {
                double value = 0.0;
                if (! (ps >> value))
                    break;
                *field = (float) value;
            }
        }

        if (readTagged("THEREMIN", rest)) // added in v43; older files keep the defaults
        {
            std::istringstream ts(rest);
            auto& theremin = track.thereminSettings;

            for (float* field : { &theremin.glideMs, &theremin.brightness, &theremin.vibratoHz,
                                  &theremin.vibratoCents, &theremin.reverbMix, &theremin.reverbSeconds })
            {
                double value = 0.0;
                if (! (ts >> value))
                    break;
                *field = (float) value;
            }
        }

        if (readTagged("SAMPLER", rest)) // added in v60; older files keep the defaults
        {
            std::istringstream ss(rest);
            double gainDb = 0.0, transpose = 0.0, attackMs = 0.0, releaseMs = 0.0, dynamics = 0.0;
            int    preset = -1;
            ss >> gainDb >> transpose >> attackMs >> releaseMs >> dynamics;
            if (version >= 61)
                ss >> preset;
            if (ss)
            {
                std::string file;
                std::getline(ss, file);
                track.samplerSettings = { detail::trimLeadingSpace(std::move(file)), preset, (float) gainDb, (float) transpose,
                                          (float) attackMs, (float) releaseMs, (float) dynamics };
            }
        }

        // v14..v17 stored a fixed filter/delay/reverb trio. Migrate it into
        // three chain slots in that same order, so an old project comes back
        // with its effects in the order it had them and sounding the same.
        if (readTagged("TFX", rest))
        {
            std::istringstream fs(rest);
            int    filterOn = 0, filterMode = 0, delayOn = 0, reverbOn = 0;
            double cutoff = 0.0, resonance = 0.0;
            double delayTime = 0.0, delayFeedback = 0.0, delayMix = 0.0;
            double room = 0.0, damping = 0.0, reverbMix = 0.0;
            fs >> filterOn >> filterMode >> cutoff >> resonance
               >> delayOn >> delayTime >> delayFeedback >> delayMix
               >> reverbOn >> room >> damping >> reverbMix;

            EffectSlot filterSlot;
            filterSlot.kind             = EffectKind::Filter;
            filterSlot.enabled          = filterOn != 0;
            filterSlot.filter.enabled   = filterOn != 0;
            filterSlot.filter.mode      = filterMode;
            filterSlot.filter.cutoff    = (float) cutoff;
            filterSlot.filter.resonance = (float) resonance;

            EffectSlot delaySlot;
            delaySlot.kind           = EffectKind::Delay;
            delaySlot.enabled        = delayOn != 0;
            delaySlot.delay.enabled  = delayOn != 0;
            delaySlot.delay.timeMs   = (float) delayTime;
            delaySlot.delay.feedback = (float) delayFeedback;
            delaySlot.delay.mix      = (float) delayMix;

            EffectSlot reverbSlot;
            reverbSlot.kind            = EffectKind::Reverb;
            reverbSlot.enabled         = reverbOn != 0;
            reverbSlot.reverb.enabled  = reverbOn != 0;
            reverbSlot.reverb.roomSize = (float) room;
            reverbSlot.reverb.damping  = (float) damping;
            reverbSlot.reverb.mix      = (float) reverbMix;
            reverbSlot.reverb.style    = ReverbStyle::Classic;

            track.effectChain.push_back(filterSlot);
            track.effectChain.push_back(delaySlot);
            track.effectChain.push_back(reverbSlot);
        }
        else if (readTagged("FXCHAIN", rest)) // v18 onward
        {
            const int slotCount = std::atoi(rest.c_str());
            for (int s = 0; s < slotCount; ++s)
            {
                if (! readTagged("FXSLOT", rest)) return fail("truncated effect chain");

                std::istringstream ss(rest);
                int    kind = 0, enabled = 0, filterMode = 0;
                double cutoff = 0.0, resonance = 0.0;
                double delayTime = 0.0, delayFeedback = 0.0, delayMix = 0.0;
                double delayTone = 0.0, delayBeats = 0.0; // both absent before v49
                int    delayPingPong = 0;
                double room = 0.0, damping = 0.0, reverbMix = 0.0;

                // Defaults matter: a file written before version 20 has no
                // drive fields, the extractions below simply fail, and these
                // values are what the slot keeps.
                double driveAmount = 4.0, driveTone = 0.5, driveLevel = 0.7;
                int    driveHard = 0, driveCab = 1;
                double compThreshold = -18.0, compRatio = 4.0, compAttack = 10.0;
                double compRelease = 120.0, compMakeUp = 0.0;
                double tremRate = 5.0, tremDepth = 0.5;
                double chorusRate = 0.6, chorusDepth = 0.5, chorusMix = 0.5;
                double wobbleRateBeats = 0.25, wobbleDepth = 0.7, wobbleBaseCutoffHz = 200.0;
                double wobbleResonance = 0.9, wobbleMix = 1.0;
                double gateThreshold = -40.0, gateRange = 60.0, gateAttack = 2.0;
                double gateHold = 20.0, gateRelease = 150.0;
                double driveAsymmetry = 0.0;
                int    driveOversample = 0;
                double eqLowHz = 100.0, eqLowDb = 0.0;
                double eqMidHz = 800.0, eqMidDb = 0.0, eqMidQ = 1.0;
                double eqHighHz = 4000.0, eqHighDb = 0.0;
                int    compSidechainTrackId = -1; // absent before v35: no sidechain
                int    driveStages          = 1;  // absent before v39: one clipper
                int    driveCabinetIr       = 0;  // absent before v40: filtered cabinet
                int    reverbStyle          = 0;  // absent before v48: Classic

                ss >> kind >> enabled >> filterMode >> cutoff >> resonance
                   >> delayTime >> delayFeedback >> delayMix >> room >> damping >> reverbMix
                   >> driveAmount >> driveTone >> driveLevel >> driveHard >> driveCab
                   >> compThreshold >> compRatio >> compAttack >> compRelease >> compMakeUp
                   >> tremRate >> tremDepth
                   >> chorusRate >> chorusDepth >> chorusMix
                   >> wobbleRateBeats >> wobbleDepth >> wobbleBaseCutoffHz >> wobbleResonance >> wobbleMix
                   >> gateThreshold >> gateRange >> gateAttack >> gateHold >> gateRelease
                   >> driveAsymmetry >> driveOversample
                   >> eqLowHz >> eqLowDb >> eqMidHz >> eqMidDb >> eqMidQ >> eqHighHz >> eqHighDb
                   >> compSidechainTrackId >> driveStages >> driveCabinetIr >> reverbStyle
                   >> delayTone >> delayPingPong >> delayBeats;

                EffectSlot slot;
                slot.kind              = (EffectKind) kind;
                slot.enabled           = enabled != 0;
                slot.filter.enabled    = slot.enabled && slot.kind == EffectKind::Filter;
                slot.filter.mode       = filterMode;
                slot.filter.cutoff     = (float) cutoff;
                slot.filter.resonance  = (float) resonance;
                slot.delay.enabled     = slot.enabled && slot.kind == EffectKind::Delay;
                slot.delay.timeMs      = (float) delayTime;
                slot.delay.feedback    = (float) delayFeedback;
                slot.delay.mix         = (float) delayMix;
                slot.delay.tone        = (float) delayTone;
                slot.delay.pingPong    = delayPingPong != 0;
                slot.delay.timeBeats   = (float) delayBeats;
                slot.reverb.enabled    = slot.enabled && slot.kind == EffectKind::Reverb;
                slot.reverb.roomSize   = (float) room;
                slot.reverb.damping    = (float) damping;
                slot.reverb.mix        = (float) reverbMix;
                slot.reverb.style      = reverbStyleFromFile(reverbStyle);
                slot.drive.enabled     = slot.enabled && slot.kind == EffectKind::Drive;
                slot.drive.drive       = (float) driveAmount;
                slot.drive.tone        = (float) driveTone;
                slot.drive.level       = (float) driveLevel;
                slot.drive.hardClip    = driveHard != 0;
                slot.drive.cabinet     = driveCab != 0;
                slot.drive.asymmetry   = (float) driveAsymmetry;
                slot.drive.oversample  = driveOversample != 0;
                slot.drive.stages      = driveStages > 0 ? driveStages : 1;
                slot.drive.cabinetIr   = driveCabinetIr != 0;
                slot.compressor.enabled     = slot.enabled && slot.kind == EffectKind::Compressor;
                slot.compressor.thresholdDb = (float) compThreshold;
                slot.compressor.ratio       = (float) compRatio;
                slot.compressor.attackMs    = (float) compAttack;
                slot.compressor.releaseMs   = (float) compRelease;
                slot.compressor.makeUpDb    = (float) compMakeUp;
                slot.compressor.sidechainTrackId = compSidechainTrackId;
                slot.tremolo.enabled        = slot.enabled && slot.kind == EffectKind::Tremolo;
                slot.tremolo.rateHz         = (float) tremRate;
                slot.tremolo.depth          = (float) tremDepth;
                slot.chorus.enabled         = slot.enabled && slot.kind == EffectKind::Chorus;
                slot.chorus.rateHz          = (float) chorusRate;
                slot.chorus.depth           = (float) chorusDepth;
                slot.chorus.mix             = (float) chorusMix;
                slot.wobble.enabled         = slot.enabled && slot.kind == EffectKind::Wobble;
                slot.wobble.rateBeats       = (float) wobbleRateBeats;
                slot.wobble.depth           = (float) wobbleDepth;
                slot.wobble.baseCutoffHz    = (float) wobbleBaseCutoffHz;
                slot.wobble.resonance       = (float) wobbleResonance;
                slot.wobble.mix             = (float) wobbleMix;
                slot.eqPedal.enabled     = slot.enabled && slot.kind == EffectKind::Eq;
                slot.eqPedal.lowShelfHz  = (float) eqLowHz;
                slot.eqPedal.lowShelfDb  = (float) eqLowDb;
                slot.eqPedal.midHz       = (float) eqMidHz;
                slot.eqPedal.midDb       = (float) eqMidDb;
                slot.eqPedal.midQ        = (float) eqMidQ;
                slot.eqPedal.highShelfHz = (float) eqHighHz;
                slot.eqPedal.highShelfDb = (float) eqHighDb;
                slot.gate.enabled           = slot.enabled && slot.kind == EffectKind::Gate;
                slot.gate.thresholdDb       = (float) gateThreshold;
                slot.gate.rangeDb           = (float) gateRange;
                slot.gate.attackMs          = (float) gateAttack;
                slot.gate.holdMs            = (float) gateHold;
                slot.gate.releaseMs         = (float) gateRelease;

                if (slot.kind == EffectKind::Plugin)
                {
                    if (! readTagged("FXPLUGFMT", rest))   return fail("truncated plugin slot");
                    slot.plugin.format = (PluginFormat) std::atoi(rest.c_str());
                    if (! readTagged("FXPLUGID", rest))    return fail("truncated plugin slot");
                    slot.plugin.identifier = rest;
                    if (! readTagged("FXPLUGNAME", rest))  return fail("truncated plugin slot");
                    slot.plugin.name = rest;
                    if (! readTagged("FXPLUGSTATE", rest)) return fail("truncated plugin slot");
                    slot.plugin.state = rest;
                    if (readTagged("FXPLUGINST", rest)) // absent before v53
                        slot.plugin.isInstrument = std::atoi(rest.c_str()) != 0;
                }

                if (readTagged("FXAUTO", rest)) // absent before v53
                {
                    const int laneCount = std::atoi(rest.c_str());
                    for (int l = 0; l < laneCount; ++l)
                    {
                        if (! readTagged("FXLANE", rest)) return fail("truncated effect automation");
                        std::istringstream ls(rest);
                        std::string key;
                        int         pointCount = 0;
                        ls >> key >> pointCount;
                        auto& lane = slot.automation[detail::unescapeToken(key)];
                        for (int p = 0; p < pointCount; ++p)
                        {
                            if (! readTagged("FXAPT", rest)) return fail("truncated effect automation");
                            std::istringstream ps(rest);
                            double beat = 0.0, value = 0.0;
                            ps >> beat >> value;
                            lane.addPoint(beat, (float) value);
                        }
                    }
                }

                track.effectChain.push_back(std::move(slot));
            }
        }

        if (readTagged("SESSION", rest)) // added in v17
        {
            const int slotCount = std::atoi(rest.c_str());
            for (int s = 0; s < slotCount; ++s)
            {
                if (! readTagged("SSLOT", rest)) return fail("truncated session grid");

                SessionSlot slot;
                slot.hasClip = std::atoi(rest.c_str()) != 0;
                if (slot.hasClip && ! readClip(slot.clip))
                    return fail("truncated session clip");
                track.sessionSlots.push_back(std::move(slot));
            }
        }

        if (! readTagged("CLIPS", rest))
            return fail("missing clip list");
        const int clipCount = std::atoi(rest.c_str());

        for (int j = 0; j < clipCount; ++j)
        {
            Clip clip;
            if (! readClip(clip))
                return fail("truncated clip list");
            track.clips.push_back(std::move(clip));
        }

        song.tracks.push_back(std::move(track));
    }

    out = std::move(song);
    return true;
}

} // namespace looper::model
