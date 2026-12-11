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
#include "track/drums/drum_constants.h"
#include "track/drums/drum_track_generator.h"
#include "track/drums/kick_patterns.h"

namespace midisketch {

// Import drum submodule symbols for kick pattern cache
using drums::BD;
using drums::EIGHTH;
using drums::getKickPattern;
using drums::KickPattern;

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

  drums::generateDrumsTrackImpl(track, song, drum_params, rng,
                                drums::createMelodyDrivenCallback(vocal_analysis));
}

}  // namespace midisketch
