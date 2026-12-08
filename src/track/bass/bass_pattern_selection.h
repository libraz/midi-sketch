/**
 * @file bass_pattern_selection.h
 * @brief Choosing which figure the bass plays in a section, before a note exists.
 *
 * A section's pattern is not one decision but a chain of them: a genre table
 * proposes, an explicit style hint overrides, the riff policy either accepts
 * the proposal or replays what an earlier section of the same role already
 * chose, the paradigm adjusts for tempo, and a peak section promotes the result
 * to something thicker. Each link only narrows what the one before it left
 * open, and the order is what keeps a locked riff locked while still letting it
 * gain weight in a last chorus.
 *
 * The vocal reaches this chain as a density rather than as pitches: a dense
 * line asks for a sparse bass, a sparse one leaves room for a walking figure.
 * That is the whole of the melody's influence here -- its pitches are answered
 * later, when the notes are placed.
 *
 * Nothing in this file writes a note. It returns a pattern, and the bar
 * writers turn a pattern into bars.
 */

#ifndef MIDISKETCH_TRACK_BASS_BASS_PATTERN_SELECTION_H
#define MIDISKETCH_TRACK_BASS_BASS_PATTERN_SELECTION_H

#include <array>
#include <cstddef>
#include <random>

#include "core/preset_data.h"
#include "track/generators/bass.h"

namespace midisketch {

/// @brief The figure each section role holds under a riff policy that repeats one.
///
/// A riff is held per role (a row of the genre table), not per song: the verse
/// figure returns in every verse and the chorus figure in every chorus, each
/// drawn from its own row. The caller owns one per track.
///
/// | Policy | What a section gets |
/// |---|---|
/// | `Free` | a fresh draw from its role's row |
/// | `LockedContour`, `LockedPitch`, `LockedAll` | the first draw made for its role |
/// | `Evolving` | the role's held figure; every second section may redraw it (30%) |
struct BassRiffCache {
  static constexpr size_t kRoles = static_cast<size_t>(BassSection::COUNT);
  std::array<BassPattern, kRoles> pattern{};
  std::array<bool, kRoles> cached{};
};

/// @brief Select a section's pattern through the riff policy and peak promotion.
///
/// @param cache Riff cache to store/retrieve cached pattern
/// @param section Current section info
/// @param sec_idx Current section index
/// @param params Generator parameters (contains riff_policy)
/// @param rng Random number generator
/// @param generated_tracks Tracks the song generates at all; the PedalTone veto
///        counts an arpeggio only where one is generated and sounding
/// @return Selected bass pattern
BassPattern selectPatternWithPolicy(BassRiffCache& cache, const Section& section, size_t sec_idx,
                                    const GeneratorParams& params, std::mt19937& rng,
                                    TrackMask generated_tracks = TrackMask::All);

/// @brief The same chain, with the vocal's density deciding the proposal.
BassPattern selectPatternWithPolicyForVocal(BassRiffCache& cache, const Section& section,
                                            size_t sec_idx, const GeneratorParams& params,
                                            float vocal_density, std::mt19937& rng,
                                            TrackMask generated_tracks = TrackMask::All);

/// @brief Select a vocal-aware bass pattern before riff-policy and peak-level adjustments.
BassPattern selectPatternForVocalDensity(float vocal_density, const Section& section,
                                         const GeneratorParams& params, std::mt19937& rng);

/// @brief Promote a bass pattern for peak sections.
BassPattern promoteBassPatternForPeakLevel(BassPattern pattern, PeakLevel peak_level);

/// @brief Whether a pattern's identity includes its eighth-note pulse.
///
/// A subdivided bar re-enters generation as two halves, and a half bar has
/// room for fewer notes than a whole one. Deciding what to drop by position
/// alone quietly turns every driving figure into quarter notes; these are the
/// patterns for which that is a different pattern rather than a sparser one.
bool isDenseBassPattern(BassPattern pattern);

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_BASS_BASS_PATTERN_SELECTION_H
