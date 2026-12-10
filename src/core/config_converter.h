/**
 * @file config_converter.h
 * @brief Converts SongConfig to GeneratorParams.
 */

#ifndef MIDISKETCH_CORE_CONFIG_CONVERTER_H
#define MIDISKETCH_CORE_CONFIG_CONVERTER_H

#include "core/types.h"

namespace midisketch {

/// @brief Converts SongConfig to GeneratorParams (internal representation).
class ConfigConverter {
 public:
  /**
   * @brief Convert SongConfig to GeneratorParams.
   *
   * All settings including call/SE and modulation are stored directly
   * in GeneratorParams for single source of truth.
   *
   * @param config Source configuration
   * @return Converted GeneratorParams
   */
  static GeneratorParams convert(const SongConfig& config);

  /**
   * @brief The mood whose harmonic vocabulary the chord extensions are resolved under.
   *
   * The style's mood, or, when the mood was not named and the blueprint rejects
   * it, the nearest compatible mood that carries a vocabulary.
   */
  static Mood extensionMood(Mood mood, uint8_t blueprint_id, bool mood_explicit);

  /**
   * @brief Resolve requested chord extensions against a mood's vocabulary.
   *
   * The one place a request becomes the extensions the harmony is planned with,
   * for the song config and for an accompaniment update alike: the requested
   * flags OR the mood's families, and the mood's probabilities unless the
   * caller's are explicit. Resolving a resolved value again leaves it unchanged.
   */
  static ChordExtensionParams resolveChordExtensions(const ChordExtensionParams& requested,
                                                     Mood extension_mood,
                                                     bool probabilities_explicit);

  /**
   * @brief Apply VocalStylePreset to melody parameters.
   * @param params Parameters to modify
   */
  static void applyVocalStylePreset(GeneratorParams& params);

  /**
   * @brief Apply MelodicComplexity to melody parameters.
   * @param params Parameters to modify
   */
  static void applyMelodicComplexity(GeneratorParams& params);
};

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_CONFIG_CONVERTER_H
