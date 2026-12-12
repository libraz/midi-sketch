/**
 * @file syllabic_subdivision.h
 * @brief Syllabic subdivision of held vocal notes into same-pitch re-articulations.
 *
 * Defined in melody_designer.cpp, which is their only production caller.
 */

#ifndef MIDISKETCH_TRACK_VOCAL_SYLLABIC_SUBDIVISION_H
#define MIDISKETCH_TRACK_VOCAL_SYLLABIC_SUBDIVISION_H

#include <cstdint>
#include <random>
#include <vector>

#include "core/basic_types.h"

namespace midisketch {

/// Calculate effective subdivision ratio considering BPM and mora mode.
///
/// BPM scaling:
///   - Low BPM (<=80): long notes are natural → ×0.5
///   - Mid BPM (80-120): linear interpolation → 0.5→1.0
///   - High BPM (120-160): remaining long notes stand out → 1.0→1.3
///   - Very high (>160): cap → ×1.3
///
/// MoraTimed phrases already use their own word-group rhythm generator; they
/// need no post-hoc density scaling here.
float calcEffectiveSubRatio(float base_ratio, uint16_t bpm, bool is_mora_timed);

/// Syllabic subdivision: split long notes into repeated same-pitch notes.
/// @param notes      Input melody notes
/// @param ratio      Probability of subdividing each eligible note (0.0-0.5)
/// @param bpm        Beats per minute (for singability check)
/// @param min_ms     Minimum singable note duration in milliseconds
/// @param rng        Random number generator
std::vector<NoteEvent> subdivideSyllabic(const std::vector<NoteEvent>& notes, float ratio,
                                         uint16_t bpm, float min_ms, std::mt19937& rng);

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_VOCAL_SYLLABIC_SUBDIVISION_H
