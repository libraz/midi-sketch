/**
 * @file drums.cpp
 * @brief Implementation of drum track generation.
 *
 * This file now serves as a thin wrapper around the unified implementation
 * in drum_track_generator.cpp. The public API functions delegate to the
 * unified generateDrumsTrackImpl() with appropriate parameters.
 */

#include "track/drums.h"

#include "core/euclidean_rhythm.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/swing_quantize.h"
#include "core/timing_constants.h"
#include "track/drums/drum_constants.h"
#include "track/drums/drum_track_generator.h"
#include "track/drums/kick_patterns.h"

namespace midisketch {

// Import drum submodule symbols for kick pattern cache
using drums::BD;
using drums::EIGHTH;
using drums::getKickPattern;
using drums::KickPattern;

// ============================================================================
// Swing Control API Implementation
// ============================================================================

float calculateSwingAmount(SectionType section, int bar_in_section, int total_bars,
                           float swing_override) {
  // If a specific swing amount is overridden via ProductionBlueprint, use it
  if (swing_override >= 0.0f) {
    return std::clamp(swing_override, 0.0f, 0.7f);
  }

  // Default section-based swing calculation. Keep the swing amount stable
  // within normal song sections; bar-to-bar drift makes grooves feel unstable.
  float base_swing = 0.0f;
  float progress = (total_bars > 1) ? static_cast<float>(bar_in_section) / (total_bars - 1) : 0.0f;

  switch (section) {
    case SectionType::A:
      // A section: steady light-medium swing
      base_swing = 0.35f;
      break;
    case SectionType::B:
      // B section: steady moderate swing
      base_swing = 0.4f;
      break;
    case SectionType::Chorus:
      // Chorus: full, consistent swing
      base_swing = 0.5f;
      break;
    case SectionType::Bridge:
      // Bridge: lighter than Chorus without abruptly resetting the groove
      base_swing = 0.35f;
      break;
    case SectionType::Intro:
      base_swing = 0.25f;
      break;
    case SectionType::Interlude:
      base_swing = 0.35f;
      break;
    case SectionType::Outro:
      // Outro: gradually reduce swing with quadratic curve (0.4 -> 0.2)
      // Quadratic decay provides smoother, more natural landing
      base_swing = 0.4f - 0.2f * progress * progress;
      break;
    case SectionType::MixBreak:
      // MixBreak: energetic, medium swing
      base_swing = 0.35f;
      break;
    default:
      base_swing = 0.33f;  // Default triplet swing
  }

  return std::clamp(base_swing, 0.0f, 0.7f);
}

Tick getSwingOffsetContinuous(DrumGrooveFeel groove, Tick subdivision, SectionType section,
                              int bar_in_section, int total_bars, float swing_override) {
  if (groove == DrumGrooveFeel::Straight) {
    return 0;
  }

  // Get continuous swing amount (with optional override from ProductionBlueprint)
  float swing_amount = calculateSwingAmount(section, bar_in_section, total_bars, swing_override);

  // For Shuffle, amplify the swing amount (clamped to 1.0 for triplet grid blend)
  if (groove == DrumGrooveFeel::Shuffle) {
    swing_amount = std::min(1.0f, swing_amount * 1.5f);
  }

  // Use triplet-grid quantization offset instead of simple linear offset.
  // For 8th-note subdivision: offset = 80 * swing_amount (max 80 ticks at full triplet)
  // For 16th-note subdivision: offset = 40 * swing_amount (max 40 ticks at full triplet)
  if (subdivision <= TICK_SIXTEENTH) {
    return swingOffsetFor16th(swing_amount);
  }
  return swingOffsetForEighth(swing_amount);
}

void generateDrumsTrack(MidiTrack& track, const Song& song, const GeneratorParams& params,
                        std::mt19937& rng) {
  // Delegate to unified implementation without vocal sync
  drums::DrumGenerationParams drum_params;
  drum_params.mood = params.mood;
  drum_params.bpm = params.bpm;
  drum_params.blueprint_id = params.blueprint_id;
  drum_params.composition_style = params.composition_style;
  drum_params.paradigm = params.paradigm;
  drum_params.motif_drum = params.motif_drum;
  const auto& blueprint = params.blueprint_ref != nullptr
                              ? *params.blueprint_ref
                              : getProductionBlueprint(params.blueprint_id);
  drum_params.blueprint = &blueprint;
  drum_params.drum_style_hint = blueprint.constraints.drum_style_hint;
  drum_params.humanize = params.humanize;
  drum_params.humanize_timing = params.humanize_timing;

  drums::generateDrumsTrackImpl(track, song, drum_params, rng, nullptr);
}

void generateDrumsTrackWithVocal(MidiTrack& track, const Song& song, const GeneratorParams& params,
                                 std::mt19937& rng, const VocalAnalysis& vocal_analysis) {
  // Delegate to unified implementation with vocal sync callback
  drums::DrumGenerationParams drum_params;
  drum_params.mood = params.mood;
  drum_params.bpm = params.bpm;
  drum_params.blueprint_id = params.blueprint_id;
  drum_params.composition_style = params.composition_style;
  drum_params.paradigm = params.paradigm;
  drum_params.motif_drum = params.motif_drum;
  const auto& blueprint = params.blueprint_ref != nullptr
                              ? *params.blueprint_ref
                              : getProductionBlueprint(params.blueprint_id);
  drum_params.blueprint = &blueprint;
  drum_params.drum_style_hint = blueprint.constraints.drum_style_hint;
  drum_params.humanize = params.humanize;
  drum_params.humanize_timing = params.humanize_timing;

  drums::generateDrumsTrackImpl(track, song, drum_params, rng,
                                drums::createVocalSyncCallback(vocal_analysis, params.bpm));
}

void generateDrumsTrackMelodyDriven(MidiTrack& track, const Song& song,
                                    const GeneratorParams& params, std::mt19937& rng,
                                    const VocalAnalysis& vocal_analysis) {
  // Delegate to unified implementation with MelodyDriven callback
  drums::DrumGenerationParams drum_params;
  drum_params.mood = params.mood;
  drum_params.bpm = params.bpm;
  drum_params.blueprint_id = params.blueprint_id;
  drum_params.composition_style = params.composition_style;
  drum_params.paradigm = params.paradigm;
  drum_params.motif_drum = params.motif_drum;
  const auto& blueprint = params.blueprint_ref != nullptr
                              ? *params.blueprint_ref
                              : getProductionBlueprint(params.blueprint_id);
  drum_params.blueprint = &blueprint;
  drum_params.drum_style_hint = blueprint.constraints.drum_style_hint;
  drum_params.humanize = params.humanize;
  drum_params.humanize_timing = params.humanize_timing;

  drums::generateDrumsTrackImpl(track, song, drum_params, rng,
                                drums::createMelodyDrivenCallback(vocal_analysis));
}

}  // namespace midisketch
