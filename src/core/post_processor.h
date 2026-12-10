/**
 * @file post_processor.h
 * @brief Track post-processing for humanization and dynamics.
 */

#ifndef MIDISKETCH_CORE_POST_PROCESSOR_H
#define MIDISKETCH_CORE_POST_PROCESSOR_H

#include <functional>
#include <random>
#include <vector>

#include "core/melody_types.h"
#include "core/midi_track.h"
#include "core/preset_data.h"  // for DrumStyle
#include "core/section_types.h"
#include "core/types.h"

// Forward declarations
namespace midisketch {
class IChordLookup;
class ICollisionDetector;
class IHarmonyContext;
}  // namespace midisketch

namespace midisketch {

/// @brief Position within a 4-bar phrase for timing adjustments.
/// Used by applyMicroTimingOffsets to vary timing based on phrase position.
enum class PhrasePosition {
  Start,   ///< First bar of phrase (push ahead for energy)
  Middle,  ///< Middle bars (neutral timing)
  End      ///< Last bar of phrase (lay back for breath)
};

// Applies post-processing effects to generated tracks.
// Handles humanization (timing/velocity variation) and transition dynamics.
class PostProcessor {
 public:
  // Applies section-aware velocity humanization to all tracks.
  // Chorus sections get tighter variation (±6%) for consistent energy,
  // while Verse/Bridge sections get looser variation (±12%) for relaxed feel.
  // humanize_velocity caps the configured section variation (0.0-1.0).
  // @param tracks Vector of track pointers to process
  // @param sections Song sections for section-type lookup
  // @param rng Random number generator
  static void applySectionAwareVelocityHumanization(std::vector<MidiTrack*>& tracks,
                                                    const std::vector<Section>& sections,
                                                    float humanize_velocity, std::mt19937& rng);

  // Applies per-instrument micro-timing offsets for groove feel.
  // Offsets are added to start ticks: positive is later, negative is earlier.
  // HH is pushed slightly ahead (-8 ticks), Snare slightly behind (+8 ticks),
  // and Bass lays back slightly (+4 ticks).
  // These offsets create the "pocket" feel of a real rhythm section.
  //
  // When sections are provided, vocal timing varies by phrase position:
  // - Phrase start: +8 ticks (push ahead for energy)
  // - Phrase middle: +4 ticks (neutral)
  // - Phrase end: 0 ticks (lay back for breath)
  //
  // @param vocal Vocal track (push ahead)
  // @param bass Bass track (lay back)
  // @param drum_track Drums track (per-instrument offsets)
  // @param sections Sections of the arrangement; a note moved late ends by their end
  // @param drive_feel Drive feel value (0-100), scales timing offset intensity
  // @param vocal_style Vocal style preset for physics parameter scaling
  // @param drum_style Drum style for timing profile selection
  // @param humanize_timing Global humanization scaling (0.0-1.0, scales all timing offsets)
  // @param paradigm Generation paradigm (RhythmSync adds beat-strength vocal offsets)
  static void applyMicroTimingOffsets(
      MidiTrack& vocal, MidiTrack& bass, MidiTrack& drum_track,
      const std::vector<Section>* sections = nullptr, uint8_t drive_feel = 50,
      VocalStylePreset vocal_style = VocalStylePreset::Standard,
      DrumStyle drum_style = DrumStyle::Standard, float humanize_timing = 1.0f,
      GenerationParadigm paradigm = GenerationParadigm::Traditional);

  // Fixes vocal overlaps that may be introduced by humanization.
  // Singers can only sing one note at a time.
  // @param vocal_track Vocal track to fix
  static void fixVocalOverlaps(MidiTrack& vocal_track);

  // Applies exit patterns to tracks for all sections.
  // Processes each section's exit_pattern setting and applies
  // appropriate modifications (velocity, duration, truncation).
  // @param tracks Vector of track pointers to process
  // @param roles TrackRole for each track (parallel to tracks vector)
  // @param sections Arrangement sections with exit_pattern settings
  // @param vocal_supplied The vocal was handed in by the caller (Song::vocalSupplied());
  //        its durations are then left alone and only its level is shaped
  // @param harmony Harmony context for inter-track collision checking during sustain
  static void applyAllExitPatterns(std::vector<MidiTrack*>& tracks,
                                   const std::vector<Section>& sections,
                                   IHarmonyContext* harmony = nullptr);
  static void applyAllExitPatterns(std::vector<MidiTrack*>& tracks,
                                   const std::vector<TrackRole>& roles,
                                   const std::vector<Section>& sections, bool vocal_supplied,
                                   IHarmonyContext* harmony = nullptr);

  // Applies a single exit pattern to one track within a section.
  // @param track Track to modify (in-place)
  // @param section Section defining the exit pattern and time range
  // @param harmony Harmony context for inter-track collision checking
  // @param track_role TrackRole for collision checking
  static void applyExitPattern(MidiTrack& track, const Section& section,
                               IHarmonyContext* harmony = nullptr,
                               TrackRole track_role = TrackRole::Vocal);

  // ============================================================================
  // Section Transition Effects
  // ============================================================================

  /// @brief Apply chorus drop effect (moment of silence before chorus).
  ///
  /// A B section with no authored style takes default_style before a chorus.
  /// Continuous keeps the backing playing. Brief clears its final eighth note.
  /// Subtle, Dramatic and DrumHit clear the final quarter note.
  ///
  /// @param tracks Vector of melodic track pointers to process
  /// @param sections Song sections for B->Chorus detection (uses section.drop_style)
  /// @param drum_track Drum track. Brief and Subtle leave it untouched. Dramatic and DrumHit
  ///        erase every drum note starting in the pre-chorus's last beat. DrumHit then always
  ///        adds a crash at the chorus start; the other styles only restore a displaced entry
  ///        crash.
  /// @param default_style Default drop style if section.drop_style is None (default: Subtle)
  static void applyChorusDrop(std::vector<MidiTrack*>& tracks, const std::vector<Section>& sections,
                              MidiTrack* drum_track,
                              ChorusDropStyle default_style = ChorusDropStyle::Subtle);

  /// @brief Apply velocity decrescendo to outro section.
  ///
  /// For the last 4 bars of Outro:
  /// - Applies velocity decrescendo (1.0 → 0.75, minimum 30)
  /// - Tempo-based ritardando is handled separately via MIDI Set Tempo events
  ///
  /// @param tracks Vector of track pointers to process
  /// @param sections Song sections for Outro detection
  static void applyRitDecrescendo(std::vector<MidiTrack*>& tracks,
                                  const std::vector<Section>& sections);

  /// @brief Enhanced FinalHit for stronger ending impact.
  ///
  /// The hit is one tick per track: the written final beat, and for the bass and
  /// the kit the tick the grid plays it on. A strike later in the beat is a pickup.
  /// - Bass root and kick are struck on the hit where the track has none there;
  ///   a crash only where none sounds anywhere in the beat, since a crash rings
  /// - Strikes on the hit are raised to the hit's level; pickups keep their own
  /// - Chord track sustains final chord as whole note (with clash detection)
  ///
  /// @param bass_track Bass track pointer
  /// @param drum_track Drum track pointer
  /// @param chord_track Chord track pointer
  /// @param section The section with FinalHit exit pattern
  /// @param harmony Harmony context for clash detection and registration of the
  ///        bass note this may create
  /// @param rhythm_grid Played tick of a written tick on the grid the bass and
  ///        the kit are on
  static void applyEnhancedFinalHit(MidiTrack* bass_track, MidiTrack* drum_track,
                                    MidiTrack* chord_track, const Section& section,
                                    IHarmonyContext& harmony,
                                    const std::function<Tick(Tick)>& rhythm_grid);

  // ============================================================================
  // Motif-Vocal Clash Resolution
  // ============================================================================

  /// @brief Resolve motif notes that clash with the vocal, then fold the motif under it.
  ///
  /// A clashing motif note is trimmed when it only grazes the vocal note and
  /// re-pitched otherwise. The second step lowers every motif note that sounds
  /// above the overlapping vocal, and runs only when the motif accompanies:
  /// a coordinate-axis motif keeps the register it was written in.
  ///
  /// @param motif Motif track to adjust (in-place)
  /// @param vocal Vocal track (read-only reference)
  /// @param harmony Harmony context for chord tone lookup
  /// @param keep_under_vocal motifKeepsUnderVocal() of the song's paradigm
  static void fixMotifVocalClashes(MidiTrack& motif, const MidiTrack& vocal,
                                   const ICollisionDetector& harmony, bool keep_under_vocal);

  /// @brief Resolve late motif clashes against final accompaniment state.
  ///
  /// Late pitch rewrites can invalidate generation-time collision checks.
  /// Clashing notes are moved to a safe registered chord tone; an optional
  /// motif note is removed when no safe realization exists.
  static void fixMotifHarmonyClashes(MidiTrack& motif, const MidiTrack& vocal,
                                     const ICollisionDetector& harmony);

  /// @brief Break excessive repeated motif pitches after RhythmSync generation.
  ///
  /// Keeps the motif rhythm intact while replacing every note beyond the
  /// allowed same-pitch streak with a nearby safe chord tone.
  ///
  /// @param motif Motif track to adjust (in-place)
  /// @param vocal Vocal track (read-only reference for clash avoidance)
  /// @param harmony Harmony context for chord tone lookup
  /// @param max_consecutive Maximum allowed same pitch streak
  /// @param aux Optional aux track: alternatives that land a close second
  ///            (m2/M2) on an overlapping aux note are rejected. The generic
  ///            consonance check tolerates a brief stepwise overlap as a
  ///            passing tone, but the dissonance analyzer flags every close
  ///            second between motif and aux.
  static void fixMotifRepeatedPitches(MidiTrack& motif, const MidiTrack& vocal,
                                      const ICollisionDetector& harmony, int max_consecutive = 5,
                                      const MidiTrack* aux = nullptr);

  /// @brief Fix track-vocal clashes that may occur after post-processing.
  ///
  /// Post-processing (humanization, duration extension) can create track-vocal
  /// clashes that weren't detected during generation. This function removes
  /// clashing notes to resolve minor 2nd, major 7th, and (for non-bass tracks)
  /// close major 2nd intervals.
  ///
  /// Bass tracks skip close major 2nd detection because octave separation
  /// makes the interval acceptable.
  ///
  /// @param track Track to adjust (in-place)
  /// @param vocal Vocal track (read-only reference)
  /// @param role TrackRole of the track being adjusted (Bass skips close major 2nd)
  /// @param chord_lookup Exact registered harmony timeline (optional). With it,
  ///   a pair in which both voices are tones of the chord being sounded is the
  ///   chord rather than a clash and is left alone.
  static void fixTrackVocalClashes(MidiTrack& track, const MidiTrack& vocal, TrackRole role,
                                   const IChordLookup* chord_lookup = nullptr);

  /// @brief Fix support-track clashes against a protected reference track.
  ///
  /// Removes non-essential support notes that form close dissonances with the
  /// reference track after humanization and duration edits.
  ///
  /// @param track Support track to adjust (in-place)
  /// @param reference Reference track (read-only)
  /// @param role TrackRole of the support track
  /// @param chord_lookup Exact registered harmony timeline (optional). With it,
  ///   a pair in which both voices are tones of the chord being sounded is the
  ///   chord rather than a clash and is left alone.
  static void fixTrackReferenceClashes(MidiTrack& track, const MidiTrack& reference, TrackRole role,
                                       const IChordLookup* chord_lookup = nullptr);

  /// @brief Fix inter-track clashes between non-vocal tracks after humanization.
  ///
  /// Removes dissonant notes from chord track that clash with bass or motif
  /// tracks. Registered structural chord-tone intervals are preserved when an
  /// exact chord lookup is supplied.
  ///
  /// @param chord Chord track to adjust (in-place)
  /// @param bass Bass track (read-only reference)
  /// @param motif Motif track (read-only reference)
  /// @param chord_lookup Exact registered harmony timeline (optional)
  static void fixInterTrackClashes(MidiTrack& chord, const MidiTrack& bass, const MidiTrack& motif,
                                   const IChordLookup* chord_lookup = nullptr);

  /// @brief Synchronize bass note onsets with kick drum hits for tighter groove.
  ///
  /// Adjusts bass note timing to align with nearby kick drum hits.
  /// Only affects bass notes within tolerance distance of a kick.
  ///
  /// @param bass Bass track to modify (in-place)
  /// @param drums Drums track (read-only, used to extract kick positions)
  /// @param arrangement_end Tick no moved note may end after
  /// @param drum_style Drum style for tolerance calculation
  static void synchronizeBassKick(MidiTrack& bass, const MidiTrack& drums, Tick arrangement_end,
                                  DrumStyle drum_style = DrumStyle::Standard);

  /// @brief Apply stereo panning to tracks via CC#10.
  /// Sets initial pan position for each track role at tick=0.
  /// @param vocal Vocal track (center)
  /// @param chord Chord track (slight left)
  /// @param bass Bass track (center)
  /// @param motif Motif track (left)
  /// @param arpeggio Arpeggio track (slight right)
  /// @param aux Aux track (right)
  static void applyTrackPanning(MidiTrack& vocal, MidiTrack& chord, MidiTrack& bass,
                                MidiTrack& motif, MidiTrack& arpeggio, MidiTrack& aux,
                                MidiTrack& guitar);

  /// @brief Remove notes that create large melodic leaps (> max_semitones).
  ///
  /// After all post-processing (clash removal, arrangement holes, etc.)
  /// new note adjacencies may appear that produce jarring pitch jumps.
  /// This pass removes the offending notes to keep the line smooth.
  /// Intended for non-essential melodic tracks like Aux.
  ///
  /// @param track Track to smooth (in-place)
  /// @param max_semitones Maximum allowed leap between consecutive notes
  static void smoothLargeLeaps(MidiTrack& track, int max_semitones = 12);

 private:
  // Returns true if the tick position is on a strong beat (beats 1 or 3 in 4/4).
  static bool isStrongBeat(Tick tick);

  // Returns the section type for a given tick position.
  static SectionType getSectionTypeAtTick(Tick tick, const std::vector<Section>& sections);

  // Exit pattern helper functions
  static void applyExitFadeout(std::vector<NoteEvent>& notes, Tick section_end,
                               uint8_t section_bars);
  static void applyExitCutOff(std::vector<NoteEvent>& notes, Tick section_start, Tick section_end);
  static void applyExitSustain(std::vector<NoteEvent>& notes, Tick section_start, Tick section_end,
                               const IChordLookup* chord_lookup = nullptr,
                               const IHarmonyContext* harmony = nullptr,
                               TrackRole track_role = TrackRole::Vocal);
};

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_POST_PROCESSOR_H
