/**
 * @file post_processing_pipeline.h
 * @brief Post-processing pipeline for section transitions and expression.
 *
 * Extracted from Generator to encapsulate post-processing phases:
 * 1. Phrase-end stretch
 * 2. Transition effects (exit patterns, chorus drop, final hit)
 * 3. Final adjustments (chord boundary clipping, panning, expression)
 * 4. Groove timing
 */

#ifndef MIDISKETCH_CORE_POST_PROCESSING_PIPELINE_H
#define MIDISKETCH_CORE_POST_PROCESSING_PIPELINE_H

#include <vector>

#include "core/i_harmony_context.h"
#include "core/i_harmony_coordinator.h"
#include "core/production_blueprint.h"
#include "core/section_types.h"
#include "core/song.h"
#include "core/types.h"

namespace midisketch {

/**
 * @brief Orchestrates post-processing phases for generated tracks.
 *
 * Handles phrase-end stretch, transition effects, final adjustments,
 * groove timing, and staggered entry.
 */
class PostProcessingPipeline {
 public:
  /**
   * @brief Context containing all external dependencies for post-processing.
   *
   * All references/pointers must remain valid for the duration of run().
   */
  struct Context {
    Song& song;
    const GeneratorParams& params;
    IHarmonyCoordinator& harmony;
    const ProductionBlueprint* blueprint;
  };

  /**
   * @brief Run the full post-processing pipeline.
   *
   * Executes in order:
   * 1. Staggered entry for intro sections
   * 2. Post-processing pipeline (phrase-end stretch, transitions, final adjustments)
   * 3. Groove timing (if requested)
   *
   * Note: applyLayerSchedule() and planTempoMap() are NOT included here;
   * they remain in Generator as they are structural.
   *
   * @param ctx Context with all required dependencies
   */
  void run(const Context& ctx);

 private:
  /// @name Pipeline Phases
  /// @{

  /** @brief Apply staggered entry to all qualifying intro sections. */
  void applyStaggeredEntryToSections(const Context& ctx);

  /** @brief Apply staggered entry to a single intro section. */
  void applyStaggeredEntry(const Context& ctx, const Section& section,
                           const StaggeredEntryConfig& config);

  /** @brief Orchestrate the post-processing phases. */
  void applyPostProcessingPipeline(const Context& ctx);

  /** @brief Transition effects (exit patterns, chorus drop, final hit). */
  void applyTransitionEffects(const Context& ctx, std::vector<MidiTrack*>& tracks,
                              const std::vector<TrackRole>& track_roles);

  /** @brief Final adjustments (chord boundary clipping, panning, expression). */
  void applyFinalAdjustments(const Context& ctx);

  /// @}
};

}  // namespace midisketch

#endif  // MIDISKETCH_CORE_POST_PROCESSING_PIPELINE_H
