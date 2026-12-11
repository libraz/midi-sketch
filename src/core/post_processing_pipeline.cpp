/**
 * @file post_processing_pipeline.cpp
 * @brief Implementation of the post-processing pipeline for section transitions and expression.
 *
 * Extracted from generator.cpp. All methods operate on the Context struct
 * which provides access to Song, GeneratorParams, HarmonyCoordinator, etc.
 */

#include "core/post_processing_pipeline.h"

#include <algorithm>
#include <random>

#include "core/midi_track.h"
#include "core/mood_utils.h"
#include "core/note_creator.h"
#include "core/pitch_utils.h"
#include "core/post_processor.h"
#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/timing_constants.h"
#include "core/velocity.h"
#include "track/drums/groove_grid.h"

namespace midisketch {

namespace {

DrumStyle resolveDrumStyle(Mood mood, const ProductionBlueprint* blueprint) {
  if (blueprint != nullptr && blueprint->constraints.drum_style_hint > 0) {
    uint8_t style_index = blueprint->constraints.drum_style_hint - 1;
    if (style_index <= static_cast<uint8_t>(DrumStyle::Latin)) {
      return static_cast<DrumStyle>(style_index);
    }
  }
  return getMoodDrumStyle(mood);
}

}  // namespace

// ============================================================================
// Pipeline Entry Point
// ============================================================================

void PostProcessingPipeline::run(const Context& ctx) {
  // Apply staggered entry for intro sections
  applyStaggeredEntryToSections(ctx);

  // Apply post-processing pipeline to melodic tracks
  applyPostProcessingPipeline(ctx);

  // Micro-timing is not gated on humanize: it is the pocket the drum style and
  // drive_feel describe, and drive is a control of its own. Gating it on humanize made
  // --drive silently do nothing to the kit unless --humanize came with it.
  // The amount is whatever the caller actually asked for, and asking for
  // neither leaves every note on the grid, so a song that sets no timing
  // options is unchanged. Exactly one call either way: the humanize path
  // supplies its own amount instead of adding a second pass.
  const float groove_timing = ctx.params.humanize
                                  ? ctx.params.humanize_timing
                                  : DriveMapping::getGrooveTimingAmount(ctx.params.drive_feel);
  if (groove_timing > 0.0f) {
    applyGrooveTiming(ctx, groove_timing);
  }
}

// ============================================================================
// Post-Processing Pipeline (3 phases)
// ============================================================================

void PostProcessingPipeline::applyPostProcessingPipeline(const Context& ctx) {
  // Build track lists (not SE or Drums)
  // The motif joins only when velocity_fixed is false; a fixed motif keeps clear of the
  // exit patterns.
  std::vector<MidiTrack*> tracks = {&ctx.song.vocal(),    &ctx.song.chord(), &ctx.song.bass(),
                                    &ctx.song.arpeggio(), &ctx.song.aux(),   &ctx.song.guitar()};
  std::vector<TrackRole> track_roles = {TrackRole::Vocal,    TrackRole::Chord, TrackRole::Bass,
                                        TrackRole::Arpeggio, TrackRole::Aux,   TrackRole::Guitar};
  if (!ctx.params.motif.velocity_fixed) {
    tracks.push_back(&ctx.song.motif());
    track_roles.push_back(TrackRole::Motif);
  }

  // Phrase-end stretch for the vocal track to create natural exhale at phrase boundaries
  // drive_feel affects duration stretch: laid-back = longer endings, aggressive = shorter
  // A supplied vocal keeps its durations.
  if (!ctx.song.vocalSupplied()) {
    midisketch::applyPhraseEndStretch(ctx.song.vocal(), ctx.song.arrangement().sections(),
                                      ctx.params.drive_feel);
  }

  // Transition effects.
  applyTransitionEffects(ctx, tracks, track_roles);

  // Final adjustments.
  applyFinalAdjustments(ctx);
}

void PostProcessingPipeline::applyTransitionEffects(const Context& ctx,
                                                    std::vector<MidiTrack*>& tracks,
                                                    const std::vector<TrackRole>& track_roles) {
  const auto& sections = ctx.song.arrangement().sections();

  // Apply exit patterns for musical section endings (boundary-aware sustain)
  PostProcessor::applyAllExitPatterns(tracks, track_roles, sections, ctx.song.vocalSupplied(),
                                      &ctx.harmony);

  // Apply chorus drop (moment of silence before chorus)
  // Note: Vocal is excluded - it's the main melody and should continue through
  // Only backing tracks (chord, bass, etc.) are truncated for dramatic effect
  std::vector<MidiTrack*> backing_tracks = {&ctx.song.chord(), &ctx.song.bass(), &ctx.song.motif(),
                                            &ctx.song.arpeggio(), &ctx.song.aux()};
  if (ctx.params.guitar_enabled) {
    backing_tracks.push_back(&ctx.song.guitar());
  }
  MidiTrack* drum_track = ctx.params.drums_enabled ? &ctx.song.drums() : nullptr;
  PostProcessor::applyChorusDrop(backing_tracks, sections, drum_track);

  // Fix motif-vocal clashes for RhythmSync mode.
  // When motif is generated as "coordinate axis" before vocal,
  // minor 2nd and major 7th clashes need post-hoc resolution.
  if (ctx.params.paradigm == GenerationParadigm::RhythmSync) {
    PostProcessor::fixMotifVocalClashes(ctx.song.motif(), ctx.song.vocal(), ctx.harmony,
                                        motifKeepsUnderVocal(ctx.params.paradigm));
  }

  // Apply enhanced FinalHit for sections with that exit pattern
  const auto rhythm_grid = [&](Tick written) {
    return drums::rhythmSectionTick(sections, ctx.params, ctx.song.bpm(), written);
  };
  for (const auto& section : sections) {
    if (section.exit_pattern == ExitPattern::FinalHit) {
      PostProcessor::applyEnhancedFinalHit(&ctx.song.bass(), drum_track, &ctx.song.chord(), section,
                                           ctx.harmony, rhythm_grid);
    }
  }

  // Apply blueprint constraints (e.g., IdolKawaii max_pitch=86)
  if (ctx.blueprint != nullptr) {
    // Clamp vocal pitch (other tracks have different range requirements). Both sides
    // are internal C-major pitches; the writers add the key afterwards.
    // A supplied vocal's pitches are the caller's, ceiling included.
    if (ctx.blueprint->constraints.max_pitch < 127 && !ctx.song.vocalSupplied()) {
      midisketch::clampTrackPitch(ctx.song.vocal(), ctx.blueprint->constraints.max_pitch);

      // Re-register vocal with updated pitches and fix motif clashes
      // (clamp may create new clashes with motif that was generated before clamping)
      ctx.harmony.clearNotesForTrack(TrackRole::Vocal);
      ctx.harmony.registerTrack(ctx.song.vocal(), TrackRole::Vocal);
      PostProcessor::fixMotifVocalClashes(ctx.song.motif(), ctx.song.vocal(), ctx.harmony,
                                          motifKeepsUnderVocal(ctx.params.paradigm));
    }
  }
}

void PostProcessingPipeline::applyFinalAdjustments(const Context& ctx) {
  // Clip vocal notes that sustain over chord changes with non-chord-tone pitches.
  // Must run AFTER all post-processing that may extend note durations
  // (applyExitSustain, etc.). A supplied vocal is held as the caller wrote it.
  if (!ctx.song.vocalSupplied()) {
    for (auto& note : ctx.song.vocal().notes()) {
      auto boundary_info =
          ctx.harmony.analyzeChordBoundary(note.note, note.start_tick, note.duration);
      constexpr Tick kMinOverlap = 20;
      if (boundary_info.boundary_tick > 0 && boundary_info.overlap_ticks >= kMinOverlap &&
          (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
           boundary_info.safety == CrossBoundarySafety::AvoidNote)) {
        // Clip to safe duration, falling back to exact boundary if needed
        Tick clipped = boundary_info.safe_duration;
        if (clipped < TICK_SIXTEENTH && boundary_info.boundary_tick > note.start_tick) {
          clipped = boundary_info.boundary_tick - note.start_tick;
        }
        if (clipped >= TICK_SIXTEENTH) {
          note.duration = clipped;
        }
        // If clipped < TICK_SIXTEENTH, note starts too close to boundary -- keep as-is
      }
    }
  }

  // Arrangement holes (mute background at section boundaries) are now handled
  // by TrackBase::removeArrangementHoleNotes() during generation.

  // Apply stereo panning (CC#10) for spatial width
  PostProcessor::applyTrackPanning(ctx.song.vocal(), ctx.song.chord(), ctx.song.bass(),
                                   ctx.song.motif(), ctx.song.arpeggio(), ctx.song.aux(),
                                   ctx.song.guitar());
}

// ============================================================================
// Groove Timing
// ============================================================================

void PostProcessingPipeline::applyGrooveTiming(const Context& ctx, float timing_amount) {
  // Apply per-instrument micro-timing offsets for groove pocket
  // Pass sections for phrase-aware vocal timing (Start: +8, Middle: +4, End: 0)
  // drive_feel scales timing offsets: laid-back = reduced, aggressive = increased
  // vocal_style affects human timing physics (UltraVocaloid=mechanical, Human=natural)
  // timing_amount globally scales all timing offsets (0.0 = grid, 1.0 = full variation)
  const auto& sections = ctx.song.arrangement().sections();
  DrumStyle drum_style = resolveDrumStyle(ctx.params.mood, ctx.blueprint);
  PostProcessor::applyMicroTimingOffsets(ctx.song.vocal(), ctx.song.bass(), ctx.song.drums(),
                                         &sections, ctx.params.drive_feel, ctx.params.vocal_style,
                                         drum_style, timing_amount, ctx.params.paradigm);

  // Synchronize bass-kick timing for tighter groove pocket. It repairs the
  // alignment the offsets above just disturbed, so it belongs to the same pass.
  PostProcessor::synchronizeBassKick(ctx.song.bass(), ctx.song.drums(),
                                     ctx.song.arrangement().totalTicks(), drum_style);
}

// ============================================================================
// Staggered Entry
// ============================================================================

void PostProcessingPipeline::applyStaggeredEntry(const Context& ctx, const Section& section,
                                                 const StaggeredEntryConfig& config) {
  if (section.type != SectionType::Intro || config.isEmpty()) {
    return;
  }

  Tick section_start = section.start_tick;

  // Process each track entry configuration
  for (size_t i = 0; i < config.entry_count; ++i) {
    const TrackEntry& entry = config.entries[i];
    Tick entry_tick = section_start + entry.entry_bar * TICKS_PER_BAR;

    // Map TrackMask → TrackRole for stagger-eligible tracks
    // Note: Drums and Vocal are excluded (drums establish beat, vocal enters with A melody)
    static constexpr struct {
      TrackMask mask;
      TrackRole role;
    } kStaggerTracks[] = {
        {TrackMask::Bass, TrackRole::Bass},   {TrackMask::Chord, TrackRole::Chord},
        {TrackMask::Motif, TrackRole::Motif}, {TrackMask::Arpeggio, TrackRole::Arpeggio},
        {TrackMask::Aux, TrackRole::Aux},     {TrackMask::Guitar, TrackRole::Guitar},
    };

    Tick section_end = section_start + section.bars * TICKS_PER_BAR;

    // An entry may name several tracks at once, and every bit it sets enters
    // together. Stopping at the first match left the remaining tracks playing
    // from bar 0 at full level.
    for (const auto& [mask, role] : kStaggerTracks) {
      if (!hasTrack(entry.track, mask)) continue;
      MidiTrack* track = &ctx.song.track(role);
      auto& notes = track->notes();

      // Remove notes before entry_tick within this section
      notes.erase(std::remove_if(notes.begin(), notes.end(),
                                 [section_start, section_end, entry_tick](const NoteEvent& note) {
                                   return note.start_tick >= section_start &&
                                          note.start_tick < entry_tick &&
                                          note.start_tick < section_end;
                                 }),
                  notes.end());
    }
  }
}

void PostProcessingPipeline::applyStaggeredEntryToSections(const Context& ctx) {
  const auto& sections = ctx.song.arrangement().sections();
  std::mt19937 rng(rng_util::saltedSeed(ctx.params.seed, rng_util::stream_salt::kIntroStagger));

  for (const auto& section : sections) {
    if (section.type != SectionType::Intro || section.bars < 4) {
      continue;
    }
    // The staged instrumental opening starts with chords alone. Staggering
    // its sole part would turn the opening bars into silence.
    if (section.entry_pattern == EntryPattern::Immediate &&
        section.track_mask == TrackMask::Chord) {
      continue;
    }

    // Determine if staggered entry should be applied
    bool apply_stagger = false;

    if (section.entry_pattern == EntryPattern::Stagger) {
      // Explicit Stagger pattern: always apply
      apply_stagger = true;
    } else if (ctx.blueprint != nullptr && ctx.blueprint->intro_stagger_percent > 0) {
      // Probabilistic application based on blueprint setting
      apply_stagger = rng_util::rollRange(rng, 0, 99) < ctx.blueprint->intro_stagger_percent;
    }

    if (apply_stagger) {
      auto config = StaggeredEntryConfig::defaultIntro(section.bars);
      applyStaggeredEntry(ctx, section, config);
    }
  }
}

}  // namespace midisketch
