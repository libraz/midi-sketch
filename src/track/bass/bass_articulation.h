/**
 * @file bass_articulation.h
 * @brief How long each bass note sounds inside the space the pattern gave it.
 *
 * A pattern decides where the notes are; this pass decides whether a note is
 * held to the next onset (a legato step) or leaves a short release before it.
 *
 * This pass only shortens notes that already exist. No articulation holds a
 * note past its written end, so nothing here can run a note into the one that
 * follows it.
 */

#ifndef MIDISKETCH_TRACK_BASS_BASS_ARTICULATION_H
#define MIDISKETCH_TRACK_BASS_BASS_ARTICULATION_H

#include <cstdint>
#include <vector>

#include "core/timing_constants.h"
#include "track/generators/bass.h"

namespace midisketch {

class MidiTrack;

/// @brief Bass articulation style affecting the sounding length.
enum class BassArticulation : uint8_t {
  Normal,  ///< written length less the release (default sustain)
  Legato,  ///< the full written length, no release
  Accent   ///< Normal's length, beat head emphasis
};

/// Silence a held note leaves before the next onset. Ten reference basses keep
/// one gap at every note value: 0-1 ticks in five, 8-13 in three. None lets it
/// grow with the note, which a share of the length does.
constexpr Tick kBassRelease = TICK_SIXTEENTH / 12;

/// @brief Get the release an articulation takes off the written length.
/// @param art Articulation type
/// @return Ticks of release; zero for a legato note
inline Tick getArticulationRelease(BassArticulation art) {
  switch (art) {
    case BassArticulation::Accent:
    case BassArticulation::Normal:
      return kBassRelease;
    default:
      return 0;
  }
}

/// @brief Apply articulation to bass notes for human-like performance.
///
/// Pattern-specific articulations:
/// - Walking: legato when step interval is 2nd
/// - WholeNote + Ballad: legato throughout
/// - All patterns: accent on beat 1
///
/// @param track Bass track to modify (in-place)
/// @param pattern Current bass pattern (affects articulation choices)
/// @param mood Current mood (affects articulation for WholeNote)
void applyBassArticulation(MidiTrack& track, BassPattern pattern, Mood mood);

/// @brief Articulate a whole track from the patterns its sections generated.
///
/// A track built from several patterns cannot be articulated as one of them.
/// The record says which pattern covers each note; a note outside every record
/// falls back to the pattern given here.
void applyBassArticulationBySection(MidiTrack& track,
                                    const std::vector<BassSectionPattern>& section_patterns,
                                    BassPattern fallback_pattern, Mood mood);

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_BASS_BASS_ARTICULATION_H
