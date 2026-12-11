/**
 * @file velocity.h
 * @brief Section modifier query, syncopation weights and drive mapping.
 */

#ifndef MIDISKETCH_CORE_VELOCITY_H
#define MIDISKETCH_CORE_VELOCITY_H

#include "core/types.h"

namespace midisketch {

/// @brief Whether a section is a quiet "fallen" chorus (Ochisabi at half intensity or more).
///
/// Such a chorus is a deliberate step down: it is not entered with a crash or led into by a fill.
bool isOchisabiSection(const Section& section);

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
 * Drive controls the "forward motion" of the vocal line through its
 * syncopation; it does not move notes off the written grid:
 * - 0 = laid-back
 * - 50 = neutral (default)
 * - 100 = aggressive
 */
namespace DriveMapping {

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

}  // namespace DriveMapping

// ============================================================================
// Vocal Physics Parameters
// ============================================================================

/// @brief Forward declaration for VocalStylePreset.
enum class VocalStylePreset : uint8_t;

/// @brief Vocal physics scaling parameters.
///
/// How much a style breathes: human singers pause between phrases, and Vocaloid and
/// UltraVocaloid styles shorten or drop those pauses for a more mechanical sound.
struct VocalPhysicsParams {
  float breath_scale = 1.0f;    ///< Breath duration scale
  bool requires_breath = true;  ///< Whether breath gaps are meaningful
  uint8_t max_phrase_bars = 8;  ///< Maximum bars before forced breath
};

/// @brief Get vocal physics parameters for a given vocal style.
///
/// Returns the breathing of the vocal style:
/// - UltraVocaloid: no breath gaps, no forced breath
/// - Vocaloid: short breaths, phrases up to 12 bars
/// - Ballad: longer breaths, phrases up to 4 bars
/// - Idol, KPop: shorter breaths, phrases up to 6 bars
/// - Rock: standard phrase length, slightly shorter breaths
/// - Others (Standard, Auto, CityPop, Anime): standard breaths, phrases up to 8 bars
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
      return {0.0f, false, 255};
    case 2:  // Vocaloid - 50% human physics imitation
      return {0.3f, true, 12};
    case 5:  // Ballad - enhanced human expression
      return {1.3f, true, 4};
    case 4:  // Idol - slightly more agile
      return {0.8f, true, 6};
    case 6:  // Rock - standard phrase length, slightly shorter breaths
      return {0.9f, true, 8};
    case 13:  // KPop - agile, moderate expression
      return {0.7f, true, 6};
    default:  // Standard, Auto, CityPop, Anime, extended styles
      return {1.0f, true, 8};
  }
}

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_VELOCITY_H
