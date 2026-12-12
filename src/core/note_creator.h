/**
 * @file note_creator.h
 * @brief Unified note creation API for all tracks (v2 Architecture).
 *
 * This is the single entry point for creating notes with harmony awareness.
 * All track generators should use createNote() instead of legacy APIs.
 * Exception: NoteEventBuilder is acceptable for Drums/SE/C API (no harmony needed).
 */

#ifndef MIDISKETCH_CORE_NOTE_CREATOR_H
#define MIDISKETCH_CORE_NOTE_CREATOR_H

#include <optional>
#include <vector>

#include "core/basic_types.h"
#include "core/note_source.h"

namespace midisketch {

class ICollisionDetector;
class IHarmonyContext;
class MidiTrack;

/// @brief Options for createNote().
///
/// All parameters for note creation are specified here. Tracks set
/// PitchPreference to control how pitch resolution behaves.
struct NoteOptions {
  // Required parameters
  Tick start = 0;                     ///< Start tick
  Tick duration = 0;                  ///< Duration in ticks
  uint8_t desired_pitch = 60;         ///< Desired MIDI pitch
  TrackRole role = TrackRole::Vocal;  ///< Track role; the note takes that track's velocity

  // Pitch selection strategy
  PitchPreference preference = PitchPreference::Default;

  // Pitch range constraints
  uint8_t range_low = 0;     ///< Minimum allowed pitch
  uint8_t range_high = 127;  ///< Maximum allowed pitch

  // Optional flags
  bool record_provenance = true;    ///< Record source/chord info
  bool register_to_harmony = true;  ///< Register with HarmonyContext

  // Provenance
  NoteSource source = NoteSource::Unknown;  ///< Generation phase
  uint8_t original_pitch = 0;               ///< Pre-adjustment pitch (0=use desired_pitch)

  // Chord boundary handling
  ChordBoundaryPolicy chord_boundary = ChordBoundaryPolicy::None;

  // Additional context (track-specific)
  int8_t contour_direction = 0;  ///< -1:descending, 0:none, +1:ascending (Motif)

  // Monotony avoidance (optional)
  uint8_t prev_pitch = 0;          ///< Previous note's pitch (0=ignore)
  int consecutive_same_count = 0;  ///< How many consecutive same-pitch notes (for penalty)
};

/// @brief Result of createNote() with detailed information.
struct CreateNoteResult {
  std::optional<NoteEvent> note;         ///< Created note (nullopt if skipped)
  uint8_t final_pitch = 0;               ///< Actual pitch used
  CollisionAvoidStrategy strategy_used;  ///< How collision was resolved
  bool was_adjusted = false;             ///< True if pitch was changed
  bool was_registered = false;           ///< True if registered to harmony
  Tick original_duration = 0;            ///< Duration before chord boundary clip
  bool was_chord_clipped = false;        ///< True if duration was clipped at chord boundary

  CreateNoteResult() : strategy_used(CollisionAvoidStrategy::None) {}
};

// ============================================================================
// Main API: createNote()
// ============================================================================

/**
 * @brief Create a note with full harmony awareness.
 *
 * This is the primary note creation function. It handles:
 * - Collision detection with other tracks
 * - Pitch resolution based on PitchPreference
 * - Provenance recording
 * - Registration with HarmonyContext
 *
 * @param harmony Harmony context for collision detection and registration
 * @param opts Note creation options
 * @return Created note, or nullopt if SkipIfUnsafe and unsafe
 */
std::optional<NoteEvent> createNote(IHarmonyContext& harmony, const NoteOptions& opts);

/**
 * @brief Create a note and add it to a track.
 *
 * Convenience function that creates a note and adds it to the track.
 *
 * @param track Target track to add the note to
 * @param harmony Harmony context
 * @param opts Note creation options
 * @return Created note, or nullopt if skipped
 */
std::optional<NoteEvent> createNoteAndAdd(MidiTrack& track, IHarmonyContext& harmony,
                                          const NoteOptions& opts);

/**
 * @brief Create a note with detailed result information.
 *
 * Use this when you need to know exactly what happened during creation
 * (e.g., for debugging or conditional logic based on resolution strategy).
 *
 * @param harmony Harmony context
 * @param opts Note creation options
 * @return CreateNoteResult with full details
 */
CreateNoteResult createNoteWithResult(IHarmonyContext& harmony, const NoteOptions& opts);

// ============================================================================
// Drums/SE API: createNoteWithoutHarmony()
// ============================================================================

/**
 * @brief Create a note without harmony context.
 *
 * Use for Drums and SE tracks where no collision checking is needed.
 * Does not record provenance or register with harmony context.
 *
 * @param start Start tick
 * @param duration Duration in ticks
 * @param pitch MIDI pitch
 * @param velocity MIDI velocity
 * @return Created note
 */
NoteEvent createNoteWithoutHarmony(Tick start, Tick duration, uint8_t pitch, uint8_t velocity);

/**
 * @brief Create a note without harmony and add to track.
 *
 * @param track Target track
 * @param start Start tick
 * @param duration Duration in ticks
 * @param pitch MIDI pitch
 * @param velocity MIDI velocity
 * @return Created note
 */
NoteEvent createNoteWithoutHarmonyAndAdd(MidiTrack& track, Tick start, Tick duration, uint8_t pitch,
                                         uint8_t velocity);

// ============================================================================
// Candidate-based API (for advanced usage)
// ============================================================================

/**
 * @brief Whether a bass pitch sounds a vocal pitch class closer than two octaves.
 *
 * Below two octaves a shared pitch class reads as the bass doubling the vocal
 * rather than supporting it, and the low end goes hollow. The vocal is scanned
 * over the whole span the note sounds rather than sampled at its onset: a vocal
 * note entering halfway through doubles it just as audibly.
 *
 * This is a question about the bass note's role, so it is asked of the note
 * that owns the vocal entry: one at or after the next bass onset belongs to
 * that note. Whether two notes clash is a different question and stays the
 * collision detector's, which counts any overlap.
 *
 * Exposed because the rule has to hold at two points that cannot see each
 * other: the bass writers clear it on the pitch they ask for, and the candidate
 * search has to keep it when it returns a different pitch than the one asked.
 *
 * @param harmony Collision detector, queried for the vocal's register
 * @param pitch Candidate MIDI pitch
 * @param start Note start tick
 * @param duration Note duration in ticks
 * @param next_onset Tick of the bass onset that follows this note
 */
bool doublesVocalPitchClass(const ICollisionDetector& harmony, uint8_t pitch, Tick start,
                            Tick duration, Tick next_onset);

/**
 * @brief Latest end up to @p proposed_end at which a lengthened note still does
 * not double the vocal (see doublesVocalPitchClass).
 *
 * A note that already doubles at its own end keeps that end: the extension is
 * refused, the note is never shortened. Once a vocal note carrying the pitch
 * class enters the span it stays in it as the span grows, so the answer is
 * found by bisection.
 *
 * @param harmony Collision detector, queried for the vocal's register
 * @param pitch MIDI pitch of the note being lengthened
 * @param start Note start tick
 * @param own_end The note's end before the extension
 * @param proposed_end The end the extension asks for
 */
Tick undoubledEnd(const ICollisionDetector& harmony, uint8_t pitch, Tick start, Tick own_end,
                  Tick proposed_end);

/**
 * @brief Get safe pitch candidates for a desired pitch.
 *
 * Returns multiple candidate pitches ranked by preference. Tracks can
 * use this for custom selection logic (e.g., preferring specific intervals).
 *
 * @param harmony Harmony context
 * @param desired_pitch Desired MIDI pitch
 * @param start Start tick
 * @param duration Duration in ticks
 * @param role Track role (for collision exclusion)
 * @param range_low Minimum pitch
 * @param range_high Maximum pitch
 * @param preference How to rank candidates
 * @param max_candidates Maximum candidates to return (default: 5)
 * @return Vector of PitchCandidate sorted by preference
 */
std::vector<PitchCandidate> getSafePitchCandidates(
    const ICollisionDetector& harmony, uint8_t desired_pitch, Tick start, Tick duration,
    TrackRole role, uint8_t range_low, uint8_t range_high,
    PitchPreference preference = PitchPreference::Default, size_t max_candidates = 5,
    uint8_t prev_pitch = 0, int consecutive_same_count = 0);

// ============================================================================
// Musical candidate selection (for melody generation)
// ============================================================================

/// @brief Hints for selecting the best candidate based on musical context.
///
/// All candidates from getSafePitchCandidates are already collision-safe and
/// boundary-annotated. This struct controls purely musical selection criteria.
struct PitchSelectionHints {
  int8_t prev_pitch = -1;         ///< Previous pitch (-1 = none)
  int8_t contour_direction = 0;   ///< -1:descending, 0:any, +1:ascending
  Tick note_duration = 0;         ///< Note duration (rhythm-interval coupling)
  float phrase_position = -1.0f;  ///< Position in phrase 0.0-1.0 (-1 = unknown)
  uint8_t tessitura_center = 67;  ///< Tessitura center (default G4)
  int8_t section_type = -1;       ///< SectionType as int (-1 = unknown)
  int8_t sub_phrase_index = -1;   ///< Sub-phrase position 0-3 (-1 = unknown)
  int8_t same_pitch_streak = 0;   ///< Consecutive same pitch count (0=first note)
};

/**
 * @brief Select the best candidate based on musical context.
 *
 * This function provides musically-aware selection from a list of safe pitch
 * candidates. Use this instead of blindly selecting candidates[0] when:
 * - You have context about the previous pitch
 * - You want to maintain melodic contour
 * - You prefer chord tones for harmonic stability
 *
 * @param candidates List of safe pitch candidates (from getSafePitchCandidates)
 * @param fallback_pitch Pitch to return if candidates is empty
 * @param hints Musical context hints for selection
 * @return Best candidate pitch based on hints, or fallback if none available
 */
uint8_t selectBestCandidate(const std::vector<PitchCandidate>& candidates, uint8_t fallback_pitch,
                            const PitchSelectionHints& hints = {});

/**
 * @brief Annotate pitch candidates with cross-boundary safety information.
 *
 * For each candidate, checks if its pitch is safe across the next chord
 * boundary. Sets cross_boundary_safety and is_safe_across_boundary fields.
 *
 * @param candidates Candidates to annotate (modified in-place)
 * @param harmony Harmony context for chord boundary analysis
 * @param start Note start tick
 * @param duration Note duration in ticks
 */
void annotateBoundarySafety(std::vector<PitchCandidate>& candidates,
                            const ICollisionDetector& harmony, Tick start, Tick duration);

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_NOTE_CREATOR_H
