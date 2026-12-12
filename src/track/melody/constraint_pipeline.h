/**
 * @file constraint_pipeline.h
 * @brief Composable constraint pipeline for melody generation.
 *
 * Consolidates common constraint application patterns from melody_designer.cpp
 * including chord boundary clamping and pitch constraints.
 */

#ifndef MIDISKETCH_TRACK_MELODY_CONSTRAINT_PIPELINE_H
#define MIDISKETCH_TRACK_MELODY_CONSTRAINT_PIPELINE_H

#include <cstdint>
#include <optional>
#include <vector>

#include "core/basic_types.h"

namespace midisketch {

class IHarmonyContext;

namespace melody {

/**
 * @brief Clamp note duration at chord boundary if pitch is unsafe in next chord.
 *
 * Uses analyzeChordBoundary() to determine if the pitch is a chord tone
 * in the next chord. If it is (ChordTone/Tension/NoBoundary), the note
 * sustains naturally. If NonChordTone or AvoidNote, clips to boundary.
 *
 * @param note_start Note start tick
 * @param note_duration Current note duration
 * @param harmony Harmony context for chord boundary analysis
 * @param pitch MIDI pitch to check against next chord (0 = no check, returns unchanged)
 * @param min_duration Minimum allowed duration
 * @return Clamped duration
 */
Tick clampToChordBoundary(Tick note_start, Tick note_duration, const IHarmonyContext& harmony,
                          uint8_t pitch, Tick min_duration = 0);

/**
 * @brief End a phrase on its previous note when its final note is shorter than a quarter.
 *
 * The final note is absorbed only when the previous note, clamped at the chord
 * boundary, reaches the final note's end; a previous note that can be extended
 * only part way leaves both notes as written. A previous note that cannot be
 * extended at all drops the final note.
 *
 * @param notes Phrase notes in onset order
 * @param harmony Harmony context for the chord-boundary clamp
 * @return True when the final note was removed
 */
bool absorbShortFinalNote(std::vector<NoteEvent>& notes, const IHarmonyContext& harmony);

/**
 * @brief Clamp note duration to phrase boundary.
 *
 * @param note_start Note start tick
 * @param note_duration Current note duration
 * @param phrase_end Phrase end tick
 * @param min_duration Minimum allowed duration
 * @return Clamped duration
 */
Tick clampToPhraseBoundary(Tick note_start, Tick note_duration, Tick phrase_end,
                           Tick min_duration = 0);

/**
 * @brief Find chord tone in a given direction from the current pitch.
 *
 * Searches for a chord tone that moves in the specified direction
 * while staying within the vocal range.
 *
 * @param current_pitch Current MIDI pitch
 * @param chord_degree Current chord degree
 * @param direction +1 for ascending, -1 for descending, 0 for nearest
 * @param vocal_low Minimum allowed pitch
 * @param vocal_high Maximum allowed pitch
 * @param max_interval Maximum allowed interval (0 = unlimited)
 * @return Found chord tone pitch, or current pitch if none found
 */
int findChordToneInDirection(int current_pitch, int8_t chord_degree, int direction,
                             uint8_t vocal_low, uint8_t vocal_high, int max_interval = 0);

/**
 * @brief Combined duration constraint application.
 *
 * Applies the chord boundary and phrase boundary constraints in sequence
 * for a complete note duration adjustment.
 *
 * @param note_start Note start tick
 * @param note_duration Original duration
 * @param harmony Harmony context
 * @param phrase_end Phrase end tick
 * @return Final constrained duration
 */
Tick applyAllDurationConstraints(Tick note_start, Tick note_duration,
                                 const IHarmonyContext& harmony, Tick phrase_end,
                                 uint8_t pitch = 0);

}  // namespace melody
}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_MELODY_CONSTRAINT_PIPELINE_H
