/**
 * @file post_processing_pipeline.cpp
 * @brief Implementation of post-processing pipeline for velocity/dynamics/expression.
 *
 * Extracted from generator.cpp. All methods operate on the Context struct
 * which provides access to Song, GeneratorParams, HarmonyCoordinator, etc.
 */

#include "core/post_processing_pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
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
#include "core/velocity_constants.h"
#include "core/velocity_helper.h"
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

  // Generate CC11 Expression curves for melodic tracks
  generateExpressionCurves(ctx);

  // Random velocity variation is humanization and stays behind that switch.
  if (ctx.params.humanize) {
    applyVelocityHumanization(ctx);
  }

  // Micro-timing is not: it is the pocket the drum style and drive_feel
  // describe, and drive is a control of its own. Gating it on humanize made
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
  // Exclude motif track when velocity_fixed=true to maintain consistent velocity
  std::vector<MidiTrack*> tracks = {&ctx.song.vocal(),    &ctx.song.chord(), &ctx.song.bass(),
                                    &ctx.song.arpeggio(), &ctx.song.aux(),   &ctx.song.guitar()};
  std::vector<TrackRole> track_roles = {TrackRole::Vocal,    TrackRole::Chord, TrackRole::Bass,
                                        TrackRole::Arpeggio, TrackRole::Aux,   TrackRole::Guitar};
  if (!ctx.params.motif.velocity_fixed) {
    tracks.push_back(&ctx.song.motif());
    track_roles.push_back(TrackRole::Motif);
  }

  // Velocity shaping.
  applyVelocityShaping(ctx, tracks);

  // Transition effects.
  applyTransitionEffects(ctx, tracks, track_roles);

  // Final adjustments.
  applyFinalAdjustments(ctx);
}

void PostProcessingPipeline::applyVelocityShaping(const Context& ctx,
                                                  std::vector<MidiTrack*>& tracks) {
  const auto& sections = ctx.song.arrangement().sections();

  // Most tracks carry their own section-aware velocity shape. The chord, bass,
  // arpeggio and guitar writers use the shared section multiplier, which is
  // replaced by explicit SectionEnergy here. Group them separately so tracks
  // such as vocal, motif and aux keep the section shape their writers created.
  std::vector<MidiTrack*> section_multiplier_tracks;
  std::vector<MidiTrack*> independent_velocity_tracks;
  for (MidiTrack* track : tracks) {
    if (track == &ctx.song.chord() || track == &ctx.song.bass() || track == &ctx.song.arpeggio() ||
        track == &ctx.song.guitar()) {
      section_multiplier_tracks.push_back(track);
    } else {
      independent_velocity_tracks.push_back(track);
    }
  }
  midisketch::applySectionDynamics(section_multiplier_tracks, sections,
                                   midisketch::getVelocityFloor(TrackRole::Chord), true);
  midisketch::applySectionDynamics(independent_velocity_tracks, sections,
                                   midisketch::getVelocityFloor(TrackRole::Chord));

  // The drum writer uses the same shared section multiplier. SE uses authored
  // call-pattern levels, so it keeps those levels while receiving the explicit
  // section controls.
  std::vector<MidiTrack*> kit_tracks = {&ctx.song.drums()};
  midisketch::applySectionDynamics(kit_tracks, sections,
                                   midisketch::getVelocityFloor(TrackRole::Drums), true);
  std::vector<MidiTrack*> se_tracks = {&ctx.song.se()};
  midisketch::applySectionDynamics(se_tracks, sections, midisketch::getVelocityFloor(TrackRole::SE),
                                   false);

  // Apply melody contour-following velocity to vocal track
  midisketch::applyMelodyContourVelocity(ctx.song.vocal(), sections);

  // Apply musical accent patterns (phrase-head, contour, agogic) to melodic tracks
  for (MidiTrack* track : tracks) {
    midisketch::applyAccentPatterns(*track, sections);
  }

  // Apply bar-level velocity curves (4-bar phrase dynamics)
  midisketch::applyAllBarVelocityCurves(tracks, sections);

  // Apply micro-dynamics for natural breathing
  // Beat-level subtle velocity curves for all melodic tracks
  // Note: Drums excluded - Beat 4 reduction (0.92x) would damage groove feel
  for (MidiTrack* track : tracks) {
    if (track != &ctx.song.drums()) {
      midisketch::applyBeatMicroDynamics(*track);
    }
  }

  // Phrase-end decay for vocal track to create natural exhale at phrase boundaries
  // drive_feel affects duration stretch: laid-back = longer endings, aggressive = shorter
  midisketch::applyPhraseEndDecay(ctx.song.vocal(), sections, ctx.params.drive_feel);
}

void PostProcessingPipeline::applyTransitionEffects(const Context& ctx,
                                                    std::vector<MidiTrack*>& tracks,
                                                    const std::vector<TrackRole>& track_roles) {
  const auto& sections = ctx.song.arrangement().sections();

  // Apply transition dynamics (section endings)
  midisketch::applyAllTransitionDynamics(tracks, sections);

  // Apply entry pattern dynamics (section beginnings) to backing tracks only.
  // Lead vocal dynamics are shaped by melody/phrase processors; fading the
  // vocal entry to 60% makes GradualBuild sections sound unintentionally buried.
  std::vector<MidiTrack*> entry_tracks;
  entry_tracks.reserve(tracks.size());
  for (size_t idx = 0; idx < tracks.size(); ++idx) {
    bool is_vocal = idx < track_roles.size() && track_roles[idx] == TrackRole::Vocal;
    if (!is_vocal && tracks[idx] != &ctx.song.vocal()) {
      entry_tracks.push_back(tracks[idx]);
    }
  }
  midisketch::applyAllEntryPatternDynamics(entry_tracks, sections);

  // Apply exit patterns for musical section endings (boundary-aware sustain)
  PostProcessor::applyAllExitPatterns(tracks, track_roles, sections, &ctx.harmony);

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

  // Apply velocity decrescendo to outro sections
  PostProcessor::applyRitDecrescendo(tracks, sections);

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

  // Apply EmotionCurve-based velocity adjustments for section transitions
  if (ctx.emotion_curve.isPlanned()) {
    applyEmotionBasedDynamics(ctx, tracks, sections);
  }

  // Apply blueprint constraints (e.g., IdolKawaii max_velocity=80, max_pitch=86)
  if (ctx.blueprint != nullptr) {
    std::vector<MidiTrack*> all_tracks = {&ctx.song.vocal(),    &ctx.song.chord(), &ctx.song.bass(),
                                          &ctx.song.arpeggio(), &ctx.song.motif(), &ctx.song.aux(),
                                          &ctx.song.guitar()};

    // Bring every sounding track under the declared ceiling. A declared maximum
    // describes how hard the production hits, so the kit is bound by it too --
    // it was the loudest thing in the mix while being the only track exempt.
    // The percussion goes through its own entry point because a drum velocity
    // selects the sound rather than only its level: see
    // applyPercussionVelocityCeiling().
    if (ctx.blueprint->constraints.max_velocity < 127) {
      for (MidiTrack* track : all_tracks) {
        midisketch::clampTrackVelocity(*track, ctx.blueprint->constraints.max_velocity);
      }
      midisketch::applyPercussionVelocityCeiling(ctx.song.drums(),
                                                 ctx.blueprint->constraints.max_velocity);
      midisketch::applyPercussionVelocityCeiling(ctx.song.se(),
                                                 ctx.blueprint->constraints.max_velocity);
    }

    // Clamp vocal pitch (other tracks have different range requirements). Both sides
    // are internal C-major pitches; the writers add the key afterwards.
    if (ctx.blueprint->constraints.max_pitch < 127) {
      midisketch::clampTrackPitch(ctx.song.vocal(), ctx.blueprint->constraints.max_pitch);

      // Re-register vocal with updated pitches and fix motif clashes
      // (clamp may create new clashes with motif that was generated before clamping)
      ctx.harmony.clearNotesForTrack(TrackRole::Vocal);
      ctx.harmony.registerTrack(ctx.song.vocal(), TrackRole::Vocal);
      PostProcessor::fixMotifVocalClashes(ctx.song.motif(), ctx.song.vocal(), ctx.harmony,
                                          motifKeepsUnderVocal(ctx.params.paradigm));
    }
  }

  // Close the velocity pipeline by restoring the entry protection that the
  // passes above can undo. It runs last, and under the declared ceiling, so no
  // later pass can turn a chorus entry back into a dip.
  const uint8_t velocity_ceiling =
      (ctx.blueprint != nullptr) ? ctx.blueprint->constraints.max_velocity : 127;
  midisketch::enforceSectionEntryLift(tracks, sections, velocity_ceiling);
}

void PostProcessingPipeline::applyFinalAdjustments(const Context& ctx) {
  // Clip vocal notes that sustain over chord changes with non-chord-tone pitches.
  // Must run AFTER all post-processing that may extend note durations
  // (applyExitSustain, etc.).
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

  // Arrangement holes (mute background at section boundaries) are now handled
  // by TrackBase::removeArrangementHoleNotes() during generation.

  // Apply stereo panning (CC#10) for spatial width
  PostProcessor::applyTrackPanning(ctx.song.vocal(), ctx.song.chord(), ctx.song.bass(),
                                   ctx.song.motif(), ctx.song.arpeggio(), ctx.song.aux(),
                                   ctx.song.guitar());
}

// ============================================================================
// Emotion-Based Dynamics
// ============================================================================

size_t PostProcessingPipeline::findSectionIndex(const std::vector<Section>& sections,
                                                Tick tick) const {
  for (size_t i = 0; i < sections.size(); ++i) {
    Tick section_start = sections[i].start_tick;
    Tick section_end = section_start + sections[i].bars * TICKS_PER_BAR;
    if (tick >= section_start && tick < section_end) {
      return i;
    }
  }
  return sections.size();  // Not found
}

uint8_t PostProcessingPipeline::applyEmotionToVelocity(const Context& ctx, uint8_t base_velocity,
                                                       const SectionEmotion& emotion, int floor,
                                                       bool has_explicit_section_energy) {
  (void)ctx;  // Context not currently needed but kept for API consistency

  // 1. Explicit section energy already sets the broad level, so EmotionCurve
  //    contributes only a small swell there. Legacy sections with Unset energy
  //    have no such control and retain the original emotion range.
  const float energy_factor = has_explicit_section_energy
                                  ? velocity::kEmotionEnergyVelocityBase +
                                        emotion.energy * velocity::kEmotionEnergyVelocityRange
                                  : 0.85f + emotion.energy * 0.30f;

  // 2. Ceiling: how loud a section is allowed to get. The curve's tension is
  //    harmonic unrest, and a pop chorus resolves it while being the loudest
  //    thing in the song -- reading the resolved chorus as a quiet passage
  //    capped the section the arrangement made the peak below the verse it is
  //    meant to rise above, and flattened its loudest tenth onto one value.
  //    Energy is the field that says how loud the section is, so it is the one
  //    the ceiling asks; a genuinely quiet section is still capped by it.
  uint8_t ceiling = calculateVelocityCeiling(127, emotion.energy);

  // 3. Apply the section's energy factor, then bound the result: a boost is folded into
  //    the remaining headroom, the ceiling and the floor fold rather than clip.
  int adjusted =
      foldBoostIntoHeadroom(base_velocity, static_cast<int>(base_velocity * energy_factor));
  adjusted = foldVelocityIntoCeiling(adjusted, ceiling);
  // The floor limits how far this pass lowers a note; a note authored under it
  // (a ghost, a soft grace) keeps its own level.
  if (adjusted < base_velocity) {
    adjusted = std::min<int>(base_velocity, foldVelocityIntoFloor(adjusted, floor));
  }

  return vel::clamp(adjusted, 1, 127);
}

void PostProcessingPipeline::applyEmotionBasedDynamics(const Context& ctx,
                                                       std::vector<MidiTrack*>& tracks,
                                                       const std::vector<Section>& sections) {
  // Each track is bounded below by the floor of its own role.
  auto floorFor = [&ctx](const MidiTrack* track) {
    for (size_t role = 0; role < kTrackCount; ++role) {
      if (&ctx.song.track(static_cast<TrackRole>(role)) == track) {
        return getVelocityFloor(static_cast<TrackRole>(role));
      }
    }
    return getVelocityFloor(TrackRole::Chord);
  };

  // Section-wide velocity adjustment based on emotion.
  for (auto* track : tracks) {
    const int floor = floorFor(track);
    for (auto& note : track->notes()) {
      // 1. Find which section this note belongs to
      size_t section_idx = findSectionIndex(sections, note.start_tick);
      if (section_idx >= sections.size()) continue;

      // 2. Get the emotion for this section
      const auto& emotion = ctx.emotion_curve.getEmotion(section_idx);
      const bool has_explicit_section_energy = sections[section_idx].energy != SectionEnergy::Unset;

      // 3. Apply energy/tension-based velocity adjustment
      note.velocity =
          applyEmotionToVelocity(ctx, note.velocity, emotion, floor, has_explicit_section_energy);
    }
  }

  // Transition velocity ramp.
  for (size_t i = 0; i + 1 < sections.size(); ++i) {
    const auto& current_section = sections[i];
    auto hint = ctx.emotion_curve.getTransitionHint(i);

    // Skip if no significant velocity change
    if (std::abs(hint.velocity_ramp - 1.0f) < kMinTransitionRampDeparture) {
      continue;
    }

    // Calculate the transition zone (last 2 beats of current section)
    Tick section_end = current_section.endTick();
    Tick transition_start = section_end - TICKS_PER_BEAT * 2;

    // Apply velocity ramp to notes in the transition zone
    for (auto* track : tracks) {
      const int floor = floorFor(track);
      for (auto& note : track->notes()) {
        if (note.start_tick >= transition_start && note.start_tick < section_end) {
          // Calculate position within transition zone (0.0 to 1.0)
          float progress = static_cast<float>(note.start_tick - transition_start) /
                           static_cast<float>(section_end - transition_start);

          // Apply velocity ramp progressively. A ramp down stops at the floor
          // (or where the note already was, if that is quieter); a ramp up folds
          // into the headroom.
          float velocity_factor = 1.0f + (hint.velocity_ramp - 1.0f) * progress;
          int new_velocity = static_cast<int>(note.velocity * velocity_factor);
          if (new_velocity > note.velocity) {
            new_velocity = foldBoostIntoHeadroom(note.velocity, new_velocity);
          }
          note.velocity = vel::clamp(new_velocity, std::min<int>(floor, note.velocity), 127);
        }
      }
    }
  }
}

// ============================================================================
// Humanization
// ============================================================================

void PostProcessingPipeline::applyVelocityHumanization(const Context& ctx) {
  std::vector<MidiTrack*> tracks = {&ctx.song.vocal(), &ctx.song.chord(),    &ctx.song.bass(),
                                    &ctx.song.motif(), &ctx.song.arpeggio(), &ctx.song.aux(),
                                    &ctx.song.guitar()};

  // Apply exactly one section-aware velocity humanization pass.
  const auto& sections = ctx.song.arrangement().sections();
  std::mt19937 rng(rng_util::saltedSeed(ctx.params.seed, rng_util::stream_salt::kVelocityHumanize));
  PostProcessor::applySectionAwareVelocityHumanization(tracks, sections,
                                                       ctx.params.humanize_velocity, rng);
}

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

      // Apply fade-in if configured
      // A fixed-velocity motif is a metronomic pulse.  It may enter late, but
      // its attack velocity must not be faded with the other backing layers.
      const bool preserve_fixed_motif_velocity =
          role == TrackRole::Motif && ctx.params.motif.velocity_fixed;
      if (entry.fade_in_bars == 0 || preserve_fixed_motif_velocity) continue;

      Tick fade_end = entry_tick + entry.fade_in_bars * TICKS_PER_BAR;
      Tick fade_duration = fade_end - entry_tick;

      for (auto& note : notes) {
        if (note.start_tick >= entry_tick && note.start_tick < fade_end &&
            note.start_tick < section_end) {
          float progress =
              static_cast<float>(note.start_tick - entry_tick) / static_cast<float>(fade_duration);
          note.velocity = midisketch::getEntryFadeVelocity(note.velocity, progress);
        }
      }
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

// ============================================================================
// Expression Curve Generation (CC11)
// ============================================================================

namespace {

/// @brief Section-type-indexed start/mid/end values for a two-phase CC curve.
struct CcCurveData {
  uint8_t start;  ///< Value at section start
  uint8_t mid;    ///< Value at section midpoint
  uint8_t end;    ///< Value at section end
};

/// @brief CC11 Expression curve values per section type.
/// Indexed by SectionType: Intro=0, A=1, B=2, Chorus=3, Bridge=4,
/// Interlude=5, Outro=6, Chant=7, MixBreak=8, Drop=9.
/// Chant/MixBreak/Drop use the default moderate-sustained curve (90/95/90),
/// matching the original switch's default branch.
constexpr std::array<CcCurveData, 10> kExpressionCurves = {{
    /* Intro     */ {64, 82, 100},
    /* A         */ {90, 100, 90},
    /* B         */ {90, 105, 95},
    /* Chorus    */ {100, 110, 100},
    /* Bridge    */ {80, 100, 90},
    /* Interlude */ {80, 90, 80},
    /* Outro     */ {100, 82, 64},
    /* Chant     */ {90, 95, 90},
    /* MixBreak  */ {90, 95, 90},
    /* Drop      */ {90, 95, 90},
}};

/// @brief CC74 Brightness curve values per section type.
/// Chant/MixBreak use the default moderate curve (60/70/60),
/// matching the original switch's default branch.
constexpr std::array<CcCurveData, 10> kBrightnessCurves = {{
    /* Intro     */ {40, 60, 70},
    /* A         */ {55, 65, 55},
    /* B         */ {60, 80, 85},
    /* Chorus    */ {80, 100, 80},
    /* Bridge    */ {50, 70, 60},
    /* Interlude */ {50, 60, 50},
    /* Outro     */ {70, 55, 40},
    /* Chant     */ {60, 70, 60},
    /* MixBreak  */ {60, 70, 60},
    /* Drop      */ {80, 100, 80},
}};

/// @brief CC1 Modulation peak value per section type.
/// Chorus/MixBreak/Drop=80, B=70, Bridge=60, Intro/Outro=50,
/// default (A/Interlude/Chant)=64, matching the original switch.
constexpr std::array<uint8_t, 10> kModulationPeaks = {{
    /* Intro     */ 50,
    /* A         */ 64,
    /* B         */ 70,
    /* Chorus    */ 80,
    /* Bridge    */ 60,
    /* Interlude */ 64,
    /* Outro     */ 50,
    /* Chant     */ 64,
    /* MixBreak  */ 80,
    /* Drop      */ 80,
}};

/// @brief Look up a two-phase CC curve for a section type, with a default
/// for any out-of-range value (defensive; all SectionType values are in-range).
const CcCurveData& lookupCcCurve(const std::array<CcCurveData, 10>& table, SectionType type,
                                 const CcCurveData& fallback) {
  auto idx = static_cast<size_t>(type);
  if (idx >= table.size()) return fallback;
  return table[idx];
}

/// @brief Look up the modulation peak value for a section type, with a default.
uint8_t lookupModulationPeak(SectionType type, uint8_t fallback) {
  auto idx = static_cast<size_t>(type);
  if (idx >= kModulationPeaks.size()) return fallback;
  return kModulationPeaks[idx];
}

/// @brief Emit a two-phase (start->mid, mid->end) CC curve over a section.
///
/// Shared by Expression (CC11) and Brightness (CC74) generation: both used an
/// identical interpolation loop with per-event clamp to the valid MIDI range.
///
/// @param track Target track to add CC events to
/// @param section_start Tick at section start
/// @param section_length Section length in ticks (must be > 0)
/// @param curve Start/mid/end values
/// @param resolution Tick interval between CC events
/// @param cc MIDI CC number to emit
void emitTwoPhaseCcCurve(MidiTrack& track, Tick section_start, Tick section_length,
                         const CcCurveData& curve, Tick resolution, uint8_t cc) {
  Tick half_length = section_length / 2;

  for (Tick offset = 0; offset < section_length; offset += resolution) {
    Tick current_tick = section_start + offset;
    uint8_t value;

    if (offset < half_length) {
      // First half: interpolate start -> mid
      float phase_progress = static_cast<float>(offset) / static_cast<float>(half_length);
      value = static_cast<uint8_t>(curve.start + (curve.mid - curve.start) * phase_progress);
    } else {
      // Second half: interpolate mid -> end
      float phase_progress = static_cast<float>(offset - half_length) /
                             static_cast<float>(section_length - half_length);
      value = static_cast<uint8_t>(curve.mid + (curve.end - curve.mid) * phase_progress);
    }

    // Clamp to valid MIDI CC range
    value = std::min(value, static_cast<uint8_t>(127));

    track.addCC(current_tick, cc, value);
  }
}

/// @brief Generate CC11 Expression events for a section on one track.
/// @param track Target track to add CC events to
/// @param section Section defining time range and type
/// @param resolution Tick interval between CC events (default: one per beat)
void generateSectionExpression(MidiTrack& track, const Section& section,
                               Tick resolution = TICKS_PER_BEAT) {
  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;
  Tick section_length = section_end - section_start;

  if (section_length == 0) return;

  // Default (Chant, MixBreak): moderate sustained
  constexpr CcCurveData kDefault = {90, 95, 90};
  emitTwoPhaseCcCurve(track, section_start, section_length,
                      lookupCcCurve(kExpressionCurves, section.type, kDefault), resolution,
                      MidiCC::kExpression);
}

/// @brief Generate CC1 Modulation curve for a section on synth tracks.
/// Creates a gentle curve peaking at section midpoint for vibrato/filter sweep.
/// @param track Target track to add CC events to
/// @param section Section defining time range and type
void generateModulationCurve(MidiTrack& track, const Section& section) {
  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;
  Tick section_length = section_end - section_start;

  if (section_length == 0) return;

  // Resolution: one CC event per beat
  constexpr Tick resolution = TICKS_PER_BEAT;

  // Modulation intensity varies by section type
  // Chorus/Climactic sections have stronger modulation
  uint8_t peak_value = lookupModulationPeak(section.type, 64);

  // Generate bell curve: 0 -> peak -> 0
  // Use sine-based curve for smooth modulation
  for (Tick offset = 0; offset < section_length; offset += resolution) {
    Tick current_tick = section_start + offset;

    // Calculate position as 0.0 to 1.0 within section
    float position = static_cast<float>(offset) / static_cast<float>(section_length);

    // Sine curve: sin(pi * position) peaks at 0.5
    float curve = std::sin(position * 3.14159265f);
    uint8_t value = static_cast<uint8_t>(curve * peak_value);

    track.addCC(current_tick, MidiCC::kModulation, value);
  }

  // Ensure we end at 0
  track.addCC(section_end - 1, MidiCC::kModulation, 0);
}

/// @brief Generate CC7 Volume curve for fade-in (Intro) or fade-out (Outro).
/// @param track Target track to add CC events to
/// @param section Section defining time range and type (must be Intro or Outro)
void generateVolumeCurve(MidiTrack& track, const Section& section) {
  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;
  Tick section_length = section_end - section_start;

  if (section_length == 0) return;

  // Resolution: one CC event per half-beat for smoother fades
  constexpr Tick resolution = TICKS_PER_BEAT / 2;

  // Volume range for fades
  constexpr uint8_t kVolumeMin = 40;   // Starting volume for fade-in
  constexpr uint8_t kVolumeMax = 100;  // Target volume

  bool is_fade_in = (section.type == SectionType::Intro);
  bool is_fade_out = (section.type == SectionType::Outro);

  if (!is_fade_in && !is_fade_out) return;

  for (Tick offset = 0; offset < section_length; offset += resolution) {
    Tick current_tick = section_start + offset;

    // Calculate position as 0.0 to 1.0 within section
    float position = static_cast<float>(offset) / static_cast<float>(section_length);

    uint8_t value;
    if (is_fade_in) {
      // Fade-in: kVolumeMin -> kVolumeMax
      // Use ease-out curve (faster start, slower end) for natural feel
      float curve = 1.0f - (1.0f - position) * (1.0f - position);
      value = static_cast<uint8_t>(kVolumeMin + (kVolumeMax - kVolumeMin) * curve);
    } else {
      // Fade-out: kVolumeMax -> kVolumeMin
      // Use ease-in curve (slower start, faster end) for natural fade
      float curve = position * position;
      value = static_cast<uint8_t>(kVolumeMax - (kVolumeMax - kVolumeMin) * curve);
    }

    track.addCC(current_tick, MidiCC::kVolume, value);
  }

  // Ensure final value
  if (is_fade_in) {
    track.addCC(section_end - 1, MidiCC::kVolume, kVolumeMax);
  } else {
    track.addCC(section_end - 1, MidiCC::kVolume, kVolumeMin);
  }
}

/// @brief Generate CC74 Brightness curve for a section on synth tracks.
/// Creates section-appropriate filter cutoff automation.
/// Chorus: bright (80-100), Verse: darker (50-70), with smooth transitions.
/// @param track Target track to add CC events to
/// @param section Section defining time range and type
void generateBrightnessCurve(MidiTrack& track, const Section& section) {
  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;
  Tick section_length = section_end - section_start;

  if (section_length == 0) return;

  // Resolution: one CC event per beat
  constexpr Tick resolution = TICKS_PER_BEAT;

  // Brightness ranges by section type. Default (Chant, MixBreak): moderate.
  constexpr CcCurveData kDefault = {60, 70, 60};
  emitTwoPhaseCcCurve(track, section_start, section_length,
                      lookupCcCurve(kBrightnessCurves, section.type, kDefault), resolution,
                      MidiCC::kBrightness);
}

/// @brief Generate sustain pedal (CC64) for ballad-style chord accompaniment.
/// Uses bar-length pedaling for verses, half-bar pedaling for chorus/bridge.
/// @param track Target track to add CC events to
/// @param sections Song sections defining time ranges and types
void generateSustainPedal(MidiTrack& track, const std::vector<Section>& sections) {
  for (const auto& section : sections) {
    bool use_half_bar =
        (section.type == SectionType::Chorus || section.type == SectionType::Bridge);

    for (int bar = 0; bar < section.bars; ++bar) {
      Tick bar_start = section.start_tick + bar * TICKS_PER_BAR;

      if (use_half_bar) {
        // Half-bar pedaling: 2 pedal cycles per bar
        // First half
        track.addCC(bar_start, MidiCC::kSustain, 127);
        track.addCC(bar_start + 2 * TICKS_PER_BEAT - TICKS_PER_BEAT / 4, MidiCC::kSustain, 0);
        // Second half
        track.addCC(bar_start + 2 * TICKS_PER_BEAT, MidiCC::kSustain, 127);
        track.addCC(bar_start + 4 * TICKS_PER_BEAT - TICKS_PER_BEAT / 4, MidiCC::kSustain, 0);
      } else {
        // Full-bar pedaling
        track.addCC(bar_start, MidiCC::kSustain, 127);
        track.addCC(bar_start + 4 * TICKS_PER_BEAT - TICKS_PER_BEAT / 4, MidiCC::kSustain, 0);
      }
    }
  }
}

}  // anonymous namespace

void PostProcessingPipeline::generateExpressionCurves(const Context& ctx) {
  const auto& sections = ctx.song.arrangement().sections();
  if (sections.empty()) return;

  // Apply expression curves to melodic tracks (not drums or SE)
  std::vector<MidiTrack*> melodic_tracks = {&ctx.song.vocal(), &ctx.song.bass(), &ctx.song.chord(),
                                            &ctx.song.aux(), &ctx.song.guitar()};

  for (auto* track : melodic_tracks) {
    if (track->notes().empty()) continue;

    for (const auto& section : sections) {
      generateSectionExpression(*track, section);
    }
  }

  // Generate CC1 (Modulation) and CC74 (Brightness) for synth tracks (Motif, Arpeggio)
  // Modulation adds vibrato/filter sweep for expressive synth sounds
  // Brightness adds filter cutoff automation for timbral variation
  std::vector<MidiTrack*> synth_tracks = {&ctx.song.motif(), &ctx.song.arpeggio()};
  for (auto* track : synth_tracks) {
    if (track->notes().empty()) continue;
    for (const auto& section : sections) {
      generateModulationCurve(*track, section);
      generateBrightnessCurve(*track, section);
    }
  }

  // Generate CC7 (Volume) for fade-in/fade-out in Intro/Outro
  // Apply to all melodic tracks for smooth overall dynamics
  std::vector<MidiTrack*> all_melodic = {&ctx.song.vocal(), &ctx.song.bass(),     &ctx.song.chord(),
                                         &ctx.song.motif(), &ctx.song.arpeggio(), &ctx.song.aux(),
                                         &ctx.song.guitar()};
  for (const auto& section : sections) {
    if (isBookendSection(section.type)) {
      for (auto* track : all_melodic) {
        if (track->notes().empty()) continue;
        generateVolumeCurve(*track, section);
      }
    }
  }

  // Generate CC64 (Sustain Pedal) for Chord track in ballad-type moods
  if (MoodClassification::isBallad(ctx.params.mood) && !ctx.song.chord().notes().empty()) {
    generateSustainPedal(ctx.song.chord(), sections);
  }
}

}  // namespace midisketch
