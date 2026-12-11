/**
 * @file velocity.h
 * @brief Section modifier query, phrase-end stretch, syncopation weights and drive mapping.
 */

#ifndef MIDISKETCH_CORE_VELOCITY_H
#define MIDISKETCH_CORE_VELOCITY_H

#include <algorithm>
#include <vector>

#include "core/types.h"

namespace midisketch {

// Forward declaration
class MidiTrack;

/// @brief Whether a section is a quiet "fallen" chorus (Ochisabi at half intensity or more).
///
/// Such a chorus is a deliberate step down: it is not entered with a crash or led into by a fill.
bool isOchisabiSection(const Section& section);

/**
 * @brief Stretch the notes of the last beat of each 4-bar phrase.
 *
 * Extends duration in the last beat of 4-bar phrases for natural breathing.
 *
 * Duration stretch is section-dependent:
 * - Bridge/Outro: 1.08x (stronger expression for emotional sections)
 * - Other sections: 1.05x (subtle stretch)
 *
 * @param track Track to modify (in-place)
 * @param sections Sections for phrase boundary detection
 * @param drive_feel Drive feel value (0-100), affects phrase-end duration stretch
 */
void applyPhraseEndStretch(MidiTrack& track, const std::vector<Section>& sections,
                           uint8_t drive_feel = 50);

// ============================================================================
// Syncopation Weight
// ============================================================================

/**
 * @brief Get syncopation weight based on vocal groove feel and section type.
 *
 * Combines VocalGrooveFeel with section-aware adjustments for natural
 * rhythmic variation across the song.
 *
 * @param feel Vocal groove feel setting
 * @param section Section type (B sections suppress syncopation for buildup)
 * @param drive_feel Drive feel value (0-100), boosts syncopation at higher values
 * @return Syncopation weight (0.0-0.35)
 */
float getSyncopationWeight(VocalGrooveFeel feel, SectionType section, uint8_t drive_feel = 50);

/**
 * @brief Get context-aware syncopation weight for natural drive feel.
 *
 * Adjusts syncopation weight based on phrase position and beat position
 * within the bar. Creates more natural rhythmic variation:
 * - Phrase latter half (>0.5): Up to 1.3x boost for building momentum
 * - Beats 2/4 backbeat positions: 1.15x boost for groove emphasis
 *
 * @param base_weight Base syncopation weight from getSyncopationWeight()
 * @param phrase_progress Phrase progress (0.0-1.0)
 * @param beat_in_bar Beat position within bar (0-3)
 * @param section Section type for context
 * @return Adjusted syncopation weight (clamped to 0.40 max)
 */
float getContextualSyncopationWeight(float base_weight, float phrase_progress, int beat_in_bar,
                                     SectionType section);

// ============================================================================
// Drive Feel Mapping
// ============================================================================

/**
 * @brief Utility functions to map drive_feel (0-100) to various parameters.
 *
 * Drive controls the "forward motion" of the music:
 * - 0 = laid-back (relaxed, behind the beat)
 * - 50 = neutral (default)
 * - 100 = aggressive (driving, ahead of the beat)
 */
namespace DriveMapping {

/**
 * @brief Get timing offset multiplier based on drive feel.
 * @param drive Drive feel value (0-100)
 * @return Multiplier for timing offsets (0.5-1.5)
 *         - drive=0: 0.5 (half the push, more laid-back)
 *         - drive=50: 1.0 (neutral)
 *         - drive=100: 1.5 (stronger push, more driving)
 */
inline float getTimingMultiplier(uint8_t drive) {
  return 0.5f + drive * 0.01f;  // 0.5 to 1.5
}

/**
 * @brief How much of the style's groove pocket an explicit drive setting asks for.
 *
 * getTimingMultiplier() only scales a pocket that something else decided to
 * apply, so it cannot answer "did the caller ask for micro-timing at all" -- it
 * never returns 0. This does: drive is documented as 50 = neutral, and neutral
 * asks for no push and no lay-back, so a song that sets no timing options is
 * left exactly on the grid. Moving the control toward either end asks for the
 * pocket in proportion to the distance travelled.
 *
 * @param drive Drive feel value (0-100)
 * @return Amount of groove timing requested (0.0 at neutral, 1.0 at either end)
 */
inline float getGrooveTimingAmount(uint8_t drive) {
  int distance = drive > 50 ? drive - 50 : 50 - drive;
  return std::min(1.0f, static_cast<float>(distance) / 50.0f);
}

/**
 * @brief Get syncopation boost based on drive feel.
 * @param drive Drive feel value (0-100)
 * @return Multiplier for syncopation weight (0.8-1.2)
 *         - drive=0: 0.8 (less syncopation, more on-beat)
 *         - drive=50: 1.0 (neutral)
 *         - drive=100: 1.2 (more syncopation, more groove)
 */
inline float getSyncopationBoost(uint8_t drive) {
  return 0.8f + drive * 0.004f;  // 0.8 to 1.2
}

/**
 * @brief Get phrase-end duration stretch based on drive feel.
 * @param drive Drive feel value (0-100)
 * @return Duration stretch multiplier (1.08-1.02)
 *         - drive=0: 1.08 (longer phrase endings, more breath)
 *         - drive=50: 1.05 (neutral)
 *         - drive=100: 1.02 (shorter phrase endings, more urgent)
 */
inline float getPhraseEndStretch(uint8_t drive) {
  return 1.08f - drive * 0.0006f;  // 1.08 to 1.02
}

/// @brief High pitch delay (high notes need preparation -> slightly late).
///
/// Singers naturally take slightly longer to hit high notes because they
/// require more breath control and preparation. This adds realism to
/// vocal melody generation.
///
/// @param pitch MIDI note number
/// @param tessitura_center Tessitura center note (typical vocal range center)
/// @return Delay in ticks (0-12)
inline int getHighPitchDelay(uint8_t pitch, uint8_t tessitura_center) {
  if (pitch <= tessitura_center) return 0;
  int diff = pitch - tessitura_center;
  return std::min(diff, 12);  // Max 12 ticks (~6ms @120BPM)
}

/// @brief Leap landing delay (after large leap, slight delay for stability).
///
/// Large melodic intervals require more time to execute accurately.
/// Singers instinctively take a moment to stabilize pitch after
/// jumping a significant interval.
///
/// @param interval_semitones Absolute interval from previous note
/// @return Delay in ticks (0-8)
inline int getLeapLandingDelay(int interval_semitones) {
  if (interval_semitones < 5) return 0;  // Under perfect 4th: ignore
  if (interval_semitones < 7) return 4;  // 5-6 semitones: 4 ticks
  return 8;                              // 7+ semitones: 8 ticks
}

/// @brief Post-breath soft start (slight delay after breathing).
///
/// After taking a breath, singers need a moment to begin phonation.
/// This applies a subtle delay to notes that follow a breath gap.
///
/// @param is_post_breath Whether there was a breath before this note
/// @return Delay in ticks (0-6)
inline int getPostBreathDelay(bool is_post_breath) { return is_post_breath ? 6 : 0; }

}  // namespace DriveMapping

// ============================================================================
// Vocal Physics Parameters
// ============================================================================

/// @brief Forward declaration for VocalStylePreset.
enum class VocalStylePreset : uint8_t;

/// @brief Vocal physics scaling parameters.
///
/// Controls how much human singing physics are applied to vocal generation.
/// Human singers have natural timing delays for high notes and breath pauses.
/// Vocaloid and UltraVocaloid styles reduce these
/// effects for a more mechanical, precise sound.
struct VocalPhysicsParams {
  float timing_scale = 1.0f;    ///< Timing delay scale (0=mechanical, 1=human)
  float breath_scale = 1.0f;    ///< Breath duration scale
  bool requires_breath = true;  ///< Whether breath gaps are meaningful
  uint8_t max_phrase_bars = 8;  ///< Maximum bars before forced breath
};

/// @brief Get vocal physics parameters for a given vocal style.
///
/// Returns appropriate physics scaling for the vocal style:
/// - UltraVocaloid: No human physics (completely mechanical)
/// - Vocaloid: 50% human physics (imitation level)
/// - Ballad: Enhanced human physics (more expressive)
/// - Idol: Slightly reduced physics (more agile)
/// - Rock: Standard physics with stronger attack
/// - Others (Standard, Auto, CityPop, Anime): Full human physics
///
/// @param style Vocal style preset
/// @return VocalPhysicsParams with appropriate scales
inline VocalPhysicsParams getVocalPhysicsParams(VocalStylePreset style) {
  // Use underlying value to avoid circular dependency with melody_types.h
  // VocalStylePreset values: Auto=0, Standard=1, Vocaloid=2, UltraVocaloid=3,
  //                          Idol=4, Ballad=5, Rock=6, CityPop=7, Anime=8
  uint8_t style_val = static_cast<uint8_t>(style);

  switch (style_val) {
    case 3:  // UltraVocaloid - completely mechanical, no human physics
      return {0.0f, 0.0f, false, 255};
    case 2:  // Vocaloid - 50% human physics imitation
      return {0.5f, 0.3f, true, 12};
    case 5:  // Ballad - enhanced human expression
      return {1.2f, 1.3f, true, 4};
    case 4:  // Idol - slightly more agile
      return {0.8f, 0.8f, true, 6};
    case 6:  // Rock - standard with stronger dynamics
      return {1.0f, 0.9f, true, 8};
    case 13:  // KPop - agile, moderate expression
      return {0.9f, 0.7f, true, 6};
    default:  // Standard, Auto, CityPop, Anime, extended styles
      return {1.0f, 1.0f, true, 8};
  }
}

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_VELOCITY_H
