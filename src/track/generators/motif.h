/**
 * @file motif.h
 * @brief Motif track generator implementing ITrackBase.
 *
 * Background motif track generation with RhythmSync/RhythmLock coordination support.
 * Motif can act as "coordinate axis" in RhythmSync paradigm with Locked policy.
 */

#ifndef MIDISKETCH_TRACK_GENERATORS_MOTIF_H
#define MIDISKETCH_TRACK_GENERATORS_MOTIF_H

#include <optional>
#include <random>
#include <vector>

#include "core/track_base.h"
#include "core/types.h"

namespace midisketch {

class Song;
struct MotifContext;
struct GeneratorParams;

/// @brief Motif track generator implementing ITrackBase interface.
///
/// Generates background motif patterns following chord progressions.
/// Supports RhythmSync paradigm where Motif acts as "coordinate axis".
class MotifGenerator : public TrackBase {
 public:
  MotifGenerator() = default;
  ~MotifGenerator() override = default;

  // =========================================================================
  // ITrackBase interface
  // =========================================================================

  TrackRole getRole() const override { return TrackRole::Motif; }

  TrackPriority getDefaultPriority() const override { return TrackPriority::Medium; }

  PhysicalModel getPhysicalModel() const override { return PhysicalModels::kMotifSynth; }

  /// The riff's shape outranks the boundary while the pitch still belongs to
  /// the chord it lands in.
  static constexpr ChordBoundaryPolicy kChordBoundary = ChordBoundaryPolicy::ClipIfUnsafe;
  ChordBoundaryPolicy getChordBoundaryPolicy() const override { return kChordBoundary; }

  /// The riff stops halfway through the phrase's last bar so the phrase is
  /// heard to end. shouldSkipOnset() cuts at the same offset while writing.
  static constexpr Tick kPhraseTailSilence = TICKS_PER_BAR / 2;

  /// @brief Generate full motif track using FullTrackContext.
  void doGenerateFullTrack(MidiTrack& track, const FullTrackContext& ctx) override;
};

// =============================================================================
// Standalone helper functions
// =============================================================================

/// @brief Generates a single motif pattern (one cycle).
/// @param params Generation parameters
/// @param rng Random number generator
/// @returns Vector of NoteEvents for one motif cycle
std::vector<NoteEvent> generateMotifPattern(const GeneratorParams& params, std::mt19937& rng);

class IHarmonyCoordinator;

namespace motif_detail {

/// @brief Whether a motif pitch may sound over the chord at a tick.
///
/// A tone of the sounding chord, or a tone of the key that the chord neither
/// avoids nor has altered away.
bool chordAcceptsMotifPitch(uint8_t pitch, const IHarmonyCoordinator& harmony, Tick tick);

/// @brief A motif pitch and how long it may sound.
struct MotifResolution {
  uint8_t pitch = 0;
  Tick duration = 0;
};

/// @brief The pitch to ask for when the motif's own pitch clashes with another track.
///
/// The collision search ranks by safety, so its way out of a clash can be the
/// very pitch the avoid-note screen rejected -- a major seventh over IV, which
/// the bass voiced after the motif can then no longer put its root under -- or,
/// in a range the vocal has pinched, a pitch outside the key. The way out is
/// chosen here under the screen every other motif pitch passes, over every safe
/// pitch of the range.
///
/// A note that crosses a chord change is decided once, by where it sounds. When
/// the chord at its onset holds at least half of it and the pitch is clear until
/// the change, the pitch stays and the note ends at the change. Otherwise the
/// replacement has to be accepted by every chord it sounds under for longer than
/// a passing tone; when none is, the onset chord's choice stands and its tail is
/// left to the chord-boundary clip.
///
/// @param duration Written length of the note, the span the clash is asked over
/// @return A safe pitch and its length, or nothing when the range holds no pitch
///         the onset chord accepts
std::optional<MotifResolution> resolveClashOffAvoidNotes(const IHarmonyCoordinator& harmony,
                                                         uint8_t pitch, Tick tick, Tick duration,
                                                         uint8_t range_low, uint8_t range_high,
                                                         uint8_t prev_pitch, int consecutive_same);

/// @brief The previous motif pitch and how many onsets in a row have sounded it.
struct MotifRepetition {
  uint8_t prev_pitch = 0;
  int consecutive_same = 0;
};

/// @brief Emit one motif note of the standard (non-locked) path.
///
/// The clash question is asked over the note's written length. A note that is not
/// a tone of the chord it crosses into ends at the change; any other note keeps
/// the length the resolver gives it. Adds the octave layer when asked and updates
/// the repetition count.
///
/// @return true if the note was emitted, false if it was skipped
bool emitMotifNoteStandard(MidiTrack& track, IHarmonyCoordinator& harmony, const NoteEvent& note,
                           Tick absolute_tick, uint8_t final_pitch, bool add_octave,
                           uint8_t motif_range_low, uint8_t motif_range_high,
                           MotifRepetition& repetition);

}  // namespace motif_detail

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_GENERATORS_MOTIF_H
