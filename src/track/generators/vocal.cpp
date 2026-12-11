/**
 * @file vocal.cpp
 * @brief Vocal melody track generation with phrase caching and variation.
 *
 * Phrase-based approach: each section generates/reuses cached phrases with
 * subtle variations for varied repetition (scale degrees, singability, cadences).
 */

#include "track/generators/vocal.h"

#include <algorithm>
#include <optional>
#include <set>
#include <unordered_map>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/hook_utils.h"
#include "core/i_harmony_context.h"
#include "core/melody_embellishment.h"
#include "core/melody_evaluator.h"
#include "core/melody_templates.h"
#include "core/mood_utils.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/note_timeline_utils.h"
#include "core/pitch_bend_curves.h"
#include "core/pitch_utils.h"
#include "core/preset_data.h"
#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/song.h"
#include "core/structure.h"
#include "core/velocity.h"
#include "core/velocity_helper.h"
#include "track/generators/motif.h"
#include "track/melody/melody_utils.h"
#include "track/melody/motif_support.h"
#include "track/melody/rhythm_generator.h"
#include "track/motif/motif_rhythm.h"
#include "track/vocal/locked_rhythm_generator.h"
#include "track/vocal/melody_designer.h"
#include "track/vocal/phrase_cache.h"
#include "track/vocal/phrase_landing.h"
#include "track/vocal/phrase_pickup.h"
#include "track/vocal/phrase_planner.h"
#include "track/vocal/phrase_variation.h"
#include "track/vocal/rhythm_lock_evaluator.h"
#include "track/vocal/vocal_helpers.h"
#include "track/vocal/vocal_pitch_hints.h"
#include "track/vocal/vocal_post_process.h"
#include "track/vocal/vocal_range.h"
#include "track/vocal/vocal_recitation.h"

namespace midisketch {

// Note: enforceVocalPitchConstraints, breakConsecutiveSamePitch,
// breakSameDirectionLeapChains,
// decideVocalPitchBends and renderVocalPitchBends are in track/vocal/vocal_post_process.cpp

// ============================================================================
// Rhythm Lock Support
// ============================================================================

bool shouldLockVocalRhythm(const GeneratorParams& params) {
  // Rhythm lock is used for RhythmSync style:
  // - RhythmSync paradigm (vocal syncs to drum grid)
  // - Locked riff policy (same rhythm throughout)
  if (params.paradigm != GenerationParadigm::RhythmSync) {
    return false;
  }
  // RiffPolicy::Locked is an alias for LockedContour, so check the underlying values
  uint8_t policy_value = static_cast<uint8_t>(params.riff_policy);
  // LockedContour=1, LockedPitch=2, LockedAll=3
  return policy_value >= 1 && policy_value <= 3;
}

// Check if rhythm lock should be per-section-type (for UltraVocaloid)
// UltraVocaloid needs different rhythms per section type (ballad verse + machine-gun chorus)
// but still wants consistency within the same section type
static bool shouldUsePerSectionTypeRhythmLock(const GeneratorParams& params) {
  return params.vocal_style == VocalStylePreset::UltraVocaloid;
}

// End `line` with a breath before next_onset. A last note too close to carry the
// breath after it is the pickup into next_onset and the breath goes in front of
// it; a note that fits neither way is dropped rather than left as a stub.
static void breatheBefore(std::vector<NoteEvent>& line, Tick next_onset, Tick breath) {
  while (!line.empty()) {
    NoteEvent& last = line.back();
    if (enforceMinimumBreath(last.start_tick, last.duration, next_onset, breath,
                             kMinPhraseEndTicks)) {
      return;
    }
    if (line.size() >= 2 && last.start_tick < next_onset) {
      NoteEvent& prev = line[line.size() - 2];
      if (enforceMinimumBreath(prev.start_tick, prev.duration, last.start_tick, breath,
                               kMinPhraseEndTicks)) {
        last.duration = std::min(last.duration, next_onset - last.start_tick);
        return;
      }
    }
    line.pop_back();
  }
}

/// The vocal-free bridge a short refrain return sounds over, or nullptr.
static const Section* refrainBridgeOf(const GeneratorParams& params,
                                      const std::vector<Section>& sections) {
  if (!params.short_refrain_return || params.paradigm != GenerationParadigm::RhythmSync) {
    return nullptr;
  }
  const auto bridge = std::find_if(sections.begin(), sections.end(), [](const Section& s) {
    return s.type == SectionType::Bridge && s.drop_style == ChorusDropStyle::Continuous &&
           !hasTrack(s.track_mask, TrackMask::Vocal);
  });
  return bridge != sections.end() ? &*bridge : nullptr;
}

// =============================================================================
// Extracted sub-methods for doGenerateFullTrack decomposition
// =============================================================================

MelodyDesigner::SectionContext VocalGenerator::buildSectionContext(
    const Section& section, const GeneratorParams& params, const Song& song,
    const TessituraRange& tessitura, uint8_t vocal_low, uint8_t vocal_high, int8_t chord_degree,
    int occurrence, const DrumGrid* drum_grid, const MelodyDesigner& designer) const {
  MelodyDesigner::SectionContext sctx;
  sctx.section_type = section.type;
  sctx.section_start = section.start_tick;
  sctx.section_end = section.endTick();
  sctx.section_bars = section.bars;
  sctx.chord_degree = chord_degree;
  sctx.key_offset = 0;  // Always C major internally
  sctx.tessitura = tessitura;
  sctx.vocal_low = vocal_low;
  sctx.vocal_high = vocal_high;
  sctx.mood = params.mood;  // For harmonic rhythm alignment
  sctx.bpm = params.bpm;
  // Apply section's density_percent to density modifier (with SectionModifier)
  float base_density = getDensityModifier(section.type, params.melody_params);
  uint8_t effective_density = section.getModifiedDensity(section.density_percent);
  float density_factor = effective_density / 100.0f;
  sctx.density_modifier = base_density * density_factor;
  sctx.thirtysecond_ratio = getThirtysecondRatio(section.type, params.melody_params);
  sctx.consecutive_same_note_prob = getConsecutiveSameNoteProb(section.type, params.melody_params);
  sctx.disable_vowel_constraints = params.melody_params.disable_vowel_constraints;
  sctx.disable_breathing_gaps = params.melody_params.disable_breathing_gaps;
  // Wire StyleMelodyParams zombie parameters to SectionContext
  sctx.chorus_long_tones = params.melody_params.chorus_long_tones;
  sctx.allow_bar_crossing = params.melody_params.allow_bar_crossing;
  sctx.min_note_division = params.melody_params.min_note_division;
  // High-energy idol at fast BPM: allow 16th notes (enables run_window effect)
  // min_note_division: higher = finer allowed (8=eighth, 16=sixteenth, 32=thirty-second)
  if (params.bpm >= 145 && isHighEnergyVocalStyle(params.vocal_style) &&
      sctx.min_note_division > 0 && sctx.min_note_division < 16) {
    sctx.min_note_division = 16;
  }
  sctx.tension_usage = params.melody_params.tension_usage;
  sctx.syncopation_prob = params.melody_params.syncopation_prob;
  if (params.melody_long_note_ratio_override) {
    sctx.long_note_ratio_override = params.melody_params.long_note_ratio;
  }
  sctx.phrase_length_bars = params.melody_params.phrase_length_bars;
  // allow_unison_repeat: when false, hard-disable consecutive same notes
  if (!params.melody_params.allow_unison_repeat) {
    sctx.consecutive_same_note_prob = 0.0f;
  }
  // note_density: apply as additional multiplier to density_modifier
  sctx.density_modifier *= params.melody_params.note_density;
  sctx.vocal_attitude = params.vocal_attitude;
  sctx.hook_intensity = params.hook_intensity;  // For HookSkeleton selection
  sctx.hook_repetition = params.melody_params.hook_repetition;
  // RhythmSync support
  sctx.paradigm = params.paradigm;
  sctx.drum_grid = drum_grid;
  // Motif template for accent-linked velocity (RhythmSync)
  if (params.paradigm == GenerationParadigm::RhythmSync) {
    sctx.motif_params = &params.motif;
  }
  // Vocal groove feel for syncopation control
  sctx.vocal_groove = params.vocal_groove;
  // Syncopation enable flag
  sctx.enable_syncopation = params.enable_syncopation;
  // Drive feel for timing and syncopation modulation
  sctx.drive_feel = params.drive_feel;

  // Vocal style for physics parameters (breath, timing, pitch bend)
  sctx.vocal_style = params.vocal_style;

  // Syllabic subdivision parameters
  sctx.syllabic_sub_ratio = getSubdivisionRatio(section.type, params.melody_params);
  auto resolved_mora =
      melody::resolveMoraMode(params.melody_params.mora_rhythm_mode, params.vocal_style);
  sctx.is_mora_timed = (resolved_mora == MoraRhythmMode::MoraTimed);

  // Occurrence count for occurrence-dependent embellishment density
  sctx.section_occurrence = occurrence;

  // Apply melodic leap constraint: user override > blueprint > default
  sctx.max_leap_semitones = melody::resolveContextMaxLeap(params);
  if (params.blueprint_ref != nullptr) {
    sctx.prefer_stepwise = params.blueprint_ref->constraints.prefer_stepwise;
  }

  // Wire guide tone rate from section
  sctx.guide_tone_rate = section.guide_tone_rate;

  // Set anticipation rest mode based on groove feel and drive
  // Driving/Syncopated grooves benefit from anticipation rests for "tame" effect
  // Higher drive_feel increases anticipation intensity
  if (params.vocal_groove == VocalGrooveFeel::Driving16th) {
    sctx.anticipation_rest =
        (params.drive_feel >= 70) ? AnticipationRestMode::Moderate : AnticipationRestMode::Subtle;
  } else if (params.vocal_groove == VocalGrooveFeel::Syncopated) {
    sctx.anticipation_rest = AnticipationRestMode::Moderate;
  } else if (params.drive_feel >= 80) {
    // High drive with any groove gets subtle anticipation
    sctx.anticipation_rest = AnticipationRestMode::Subtle;
  }

  // Set phrase contour template based on section type
  // Common J-POP practice:
  // - Chorus: Peak (arch shape) for memorable hook contour
  // - A (Verse): Ascending for storytelling build
  // - B (Pre-chorus): Ascending to build tension before chorus
  // - Bridge: Descending for contrast
  switch (section.type) {
    case SectionType::Chorus:
      sctx.forced_contour = ContourType::Peak;
      break;
    case SectionType::A:
      sctx.forced_contour = ContourType::Ascending;
      break;
    case SectionType::B:
      sctx.forced_contour = ContourType::Ascending;
      break;
    case SectionType::Bridge:
      sctx.forced_contour = ContourType::Descending;
      break;
    default:
      sctx.forced_contour = std::nullopt;  // Use default section-aware bias
      break;
  }

  // Enable motif fragment enforcement for A/B sections after first chorus
  // This creates song-wide melodic unity by echoing chorus motif fragments
  if (designer.getCachedGlobalMotif().has_value() &&
      (section.type == SectionType::A || section.type == SectionType::B)) {
    sctx.enforce_motif_fragments = true;
  }

  // Set transition info for next section (if any). Matched by end tick: the
  // context may cover only the closing bars of an arrangement section.
  sctx.use_leading_tone = params.melody_params.use_leading_tone;
  const auto& sections = song.arrangement().sections();
  for (size_t idx = 0; idx < sections.size(); ++idx) {
    if (sections[idx].endTick() == section.endTick() && idx + 1 < sections.size()) {
      sctx.transition_to_next = getTransition(section.type, sections[idx + 1].type);
      break;
    }
  }

  return sctx;
}

CachedRhythmPattern* VocalGenerator::resolveRhythmLock(
    const Section& section, const GeneratorParams& params, const Song& song,
    const FullTrackContext& ctx, CachedRhythmPattern& motif_storage, bool use_per_section_type_lock,
    std::unordered_map<SectionType, CachedRhythmPattern>& section_type_locks,
    CachedRhythmPattern* active_rhythm_lock, Tick section_start, Tick section_end) const {
  CachedRhythmPattern* current_rhythm_lock = nullptr;

  // RhythmSync paradigm: extract rhythm from Motif track (coordinate axis).
  // The context is the one place the axis arrives from; a second channel on the
  // generator would be a way for the two to disagree about which motif is being
  // followed.
  const MidiTrack* motif_ref = ctx.motif_track;
  if (params.paradigm == GenerationParadigm::RhythmSync && motif_ref != nullptr &&
      !motif_ref->empty()) {
    // Extract Motif's rhythm pattern for this section
    motif_storage = extractRhythmPatternFromTrack(motif_ref->notes(), section_start, section_end);
    if (motif_storage.isValid()) {
      current_rhythm_lock = &motif_storage;
    }
  }

  // Fallback: use stored Motif base pattern (available even when Motif is muted)
  if (current_rhythm_lock == nullptr && params.paradigm == GenerationParadigm::RhythmSync) {
    const auto& base_pattern = song.motifPattern();
    if (!base_pattern.empty()) {
      uint8_t pattern_beats = static_cast<uint8_t>(
          (base_pattern.back().start_tick + base_pattern.back().duration + TICKS_PER_BEAT - 1) /
          TICKS_PER_BEAT);
      if (pattern_beats > 0) {
        motif_storage = extractRhythmPattern(base_pattern, 0, pattern_beats);
        if (motif_storage.isValid()) {
          current_rhythm_lock = &motif_storage;
        }
      }
    }
  }

  // Fallback: use cached Vocal rhythm if Motif pattern not available
  if (current_rhythm_lock == nullptr) {
    if (use_per_section_type_lock) {
      // Per-section-type lock: look up by section type
      auto iter = section_type_locks.find(section.type);
      if (iter != section_type_locks.end() && iter->second.isValid()) {
        current_rhythm_lock = &iter->second;
      }
    } else if (active_rhythm_lock->isValid()) {
      // Global lock: use single rhythm pattern
      current_rhythm_lock = active_rhythm_lock;
    }
  }

  return current_rhythm_lock;
}

void VocalGenerator::postProcessVocalNotes(std::vector<NoteEvent>& all_notes, MidiTrack& track,
                                           const Song& song, const GeneratorParams& params,
                                           IHarmonyContext& harmony, std::mt19937& rng,
                                           float velocity_scale, uint8_t effective_vocal_low,
                                           uint8_t effective_vocal_high,
                                           const std::vector<SectionCeiling>& section_ceilings,
                                           std::vector<PhraseStart> phrase_starts,
                                           const MidiTrack* rhythm_axis) const {
  // Apply section-end sustain - extend final notes of each section
  applySectionEndSustain(all_notes, song.arrangement().sections(), harmony);

  // Apply groove feel timing adjustments
  applyGrooveFeel(all_notes, params.vocal_groove, phrase_starts);

  // Remove overlapping notes
  // UltraVocaloid allows 32nd notes (60 ticks), standard vocals need 16th notes (120 ticks)
  Tick min_note_duration =
      (params.vocal_style == VocalStylePreset::UltraVocaloid) ? TICK_32ND : TICK_SIXTEENTH;
  NoteTimeline::fixOverlapsWithMinDuration(all_notes, min_note_duration);

  // Safety net: enforce maximum phrase duration for very long sections.
  // Inter-section breaths are handled during generation; this catches edge cases
  // (e.g. RhythmSync seeds whose onsets do not align with planned phrase
  // boundaries) where notes run on for a whole section without a breath.
  // The cap is tightened to 6 bars so the continuous-singing span stays within
  // the breathability budget (the analyzer flags spans over ~24 beats / 6 bars),
  // while never exceeding the style's physical max_phrase_bars.
  VocalPhysicsParams physics = getVocalPhysicsParams(params.vocal_style);
  if (physics.requires_breath && physics.max_phrase_bars < 255) {
    constexpr uint8_t kBreathabilityMaxBars = 6;
    uint8_t safety_bars = std::min(physics.max_phrase_bars, kBreathabilityMaxBars);
    melody::enforceMaxPhraseDuration(all_notes, safety_bars, TICK_EIGHTH);
  }

  // Same-pitch neighbours in the vocal are left as separate notes.
  //
  // Tying them was described as vocal-friendly, and it is for an instrument;
  // for a sung line each note is a syllable, and the reference vocals
  // rearticulate a repeated pitch rather than holding it. Every reference
  // category sits above the density the tie produced -- the RhythmSync
  // exemption this replaces recorded the same effect for one paradigm, where
  // merging "collapsed the lead to ~2 notes/bar". Removing it for the rest
  // raises the vocal from 2.95-3.00 notes per bar to 3.63-3.74 and brings the
  // pop category inside its reference band.
  //
  // What the tie was collapsing is mostly not a repeat the melody wrote: the
  // pitches arrive equal because later passes resolve neighbouring notes onto
  // the same safe pitch. Keeping the onsets keeps the rhythm the phrase was
  // written with; the convergence itself is a separate question.

  // NOTE: resolveIsolatedShortNotes() removed - short notes are often
  // intentional articulation (staccato bursts, rhythmic motifs).

  // Apply velocity scale
  applyVelocityBalance(all_notes, velocity_scale);

  // Enforce pitch constraints (interval limits and scale enforcement)
  enforceVocalPitchConstraints(all_notes, params, harmony, &song.arrangement().sections());

  // Break up excessive consecutive same-pitch notes (RhythmSync compatibility)
  // This addresses monotonous melody issues in RhythmSync paradigm where
  // collision avoidance can cause long runs of the same pitch.
  //
  // The cap is a limit on monotony, not a target: the reference vocals repeat
  // a pitch 5 to 48 times in a row (median 6.5 for idol, 12 for ballad), so a
  // cap of three was cutting the chanted figure itself. Breaking a run also
  // costs a direction change at every alternation, which is why the generated
  // melodies turned more often than any reference category. See
  // kVocalMaxSamePitchRun, which the later song-wide guard shares.
  uint8_t post_process_max_leap = melody::resolveContextMaxLeap(params);
  breakConsecutiveSamePitch(all_notes, harmony, effective_vocal_low, effective_vocal_high,
                            kVocalMaxSamePitchRun, &song.arrangement().sections(),
                            post_process_max_leap);
  breakSameDirectionLeapChains(all_notes, harmony, effective_vocal_low, effective_vocal_high);

  // Re-enforce per-section ceilings AFTER all song-wide pitch passes. Earlier
  // passes (enforceVocalPitchConstraints, breakConsecutiveSamePitch) operate on
  // the global effective range and can lift non-Chorus notes back above their
  // section ceiling, which would let the global melodic peak escape the Chorus.
  // This pass is the final authority on non-Chorus ceilings, and on a Chorus
  // that sets its own range span: it clamps each note in place using its owning
  // section's bounds (no reordering, no aliasing).
  for (auto& note : all_notes) {
    for (const auto& sc : section_ceilings) {
      if (sc.ceiling_exempt) continue;
      if (note.start_tick < sc.start_tick || note.start_tick >= sc.end_tick) continue;
      if (note.note <= sc.high) break;
      // Single-note slice keeps enforceSectionCeiling's octave-drop + scale-snap
      // + collision-safety logic as the single source of truth for the clamp.
      std::vector<NoteEvent> one{note};
      enforceSectionCeiling(one, harmony, sc.low, sc.high, &all_notes);
      // The whole note comes back, so the clamp's transform record comes with the pitch.
      note = one.front();
      break;
    }
  }

  // Guarantee the global melodic peak lands in a Chorus.
  capNonChorusBelowChorusPeak(all_notes, harmony, song.arrangement().sections(), phrase_starts,
                              effective_vocal_low);

  // Develop repeated Chorus heads after the global constraint passes. Cached
  // and rhythm-locked material can otherwise absorb its occurrence register
  // shift through range clamping, leaving a later climax at the same or even a
  // lower average pitch. Raise the lowest safe scale tones in the first 12
  // onsets until each later Chorus has an audible (> 0.5 semitone) head lift.
  // The lift is heard in the sounding key, so a chorus after the key change
  // counts the modulation toward it, and a chant note is never lifted out of
  // its run. The hook head (kSabiHeadNotes) is what repeats verbatim, so only
  // the onsets after it are lifted.
  std::vector<const Section*> choruses;
  for (const auto& section : song.arrangement().sections()) {
    if (section.type == SectionType::Chorus) choruses.push_back(&section);
  }
  auto headIndices = [&all_notes](const Section& section) {
    std::vector<size_t> indices;
    for (size_t idx = 0; idx < all_notes.size(); ++idx) {
      if (all_notes[idx].start_tick >= section.start_tick &&
          all_notes[idx].start_tick < section.endTick()) {
        indices.push_back(idx);
        if (indices.size() == 12) break;
      }
    }
    return indices;
  };
  auto pitchAverage = [&all_notes](const std::vector<size_t>& indices) {
    if (indices.empty()) return 0.0;
    int sum = 0;
    for (size_t idx : indices) sum += all_notes[idx].note;
    return static_cast<double>(sum) / static_cast<double>(indices.size());
  };
  auto modulationOffset = [&song](const Section& section) {
    return static_cast<double>(song.modulationAt(section.start_tick));
  };
  if (choruses.size() > 1) {
    const auto first_head = headIndices(*choruses.front());
    const double first_average = pitchAverage(first_head) + modulationOffset(*choruses.front());
    for (size_t occurrence = 1; occurrence < choruses.size(); ++occurrence) {
      auto head = headIndices(*choruses[occurrence]);
      if (head.empty()) continue;
      const double sounding_offset = modulationOffset(*choruses[occurrence]);
      uint8_t lift_ceiling = effective_vocal_high;
      for (const auto& sc : section_ceilings) {
        if (sc.start_tick == choruses[occurrence]->start_tick) lift_ceiling = sc.high;
      }
      constexpr double kMinimumHeadLift = 0.5;
      for (size_t attempt = 0; attempt < head.size() * 2 && pitchAverage(head) + sounding_offset <=
                                                                first_average + kMinimumHeadLift;
           ++attempt) {
        size_t best_idx = all_notes.size();
        uint8_t best_pitch = 127;
        uint8_t best_candidate = 0;
        // A phrase's closing note is lifted only when no other head note can be.
        size_t closing_idx = all_notes.size();
        uint8_t closing_pitch = 127;
        uint8_t closing_candidate = 0;
        for (size_t head_pos = kSabiHeadNotes; head_pos < head.size(); ++head_pos) {
          const size_t note_idx = head[head_pos];
          const auto& note = all_notes[note_idx];
          if (note.is_syllabic_subdivision) continue;
          const int candidate = headLiftPitch(all_notes, note_idx, lift_ceiling);
          if (candidate < 0) continue;
          if (head_pos > 0 &&
              std::abs(candidate - static_cast<int>(all_notes[head[head_pos - 1]].note)) >
                  post_process_max_leap) {
            continue;
          }
          if (head_pos + 1 < head.size() &&
              std::abs(candidate - static_cast<int>(all_notes[head[head_pos + 1]].note)) >
                  post_process_max_leap) {
            continue;
          }
          if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(candidate), note.start_tick,
                                                  note.duration, TrackRole::Vocal)) {
            continue;
          }
          // Clearing the other tracks is not the same as singing over this
          // chord. The lift exists to make a later chorus sound higher, and a
          // pitch the chord rejects buys that at the cost of the harmony the
          // chorus is being lifted inside of.
          const melody::MelodicNeighborhood neighborhood =
              melody::neighborhoodAt(all_notes, note_idx);
          if (melody::classifyVocalTone(harmony, candidate, neighborhood) ==
              melody::ToneLegality::Illegal) {
            continue;
          }
          if (note.phrase_close != PhraseClose::None) {
            // Lifted, it still has to land, and still above where it was.
            const int landing =
                relandMovedPitch(note, candidate, harmony, note.note + 1, lift_ceiling);
            if (landing >= 0 && note.note < closing_pitch) {
              closing_idx = note_idx;
              closing_pitch = note.note;
              closing_candidate = static_cast<uint8_t>(landing);
            }
            continue;
          }
          if (note.note < best_pitch) {
            best_idx = note_idx;
            best_pitch = note.note;
            best_candidate = static_cast<uint8_t>(candidate);
          }
        }
        if (best_idx == all_notes.size()) {
          best_idx = closing_idx;
          best_candidate = closing_candidate;
        }
        if (best_idx == all_notes.size()) break;
#ifdef MIDISKETCH_NOTE_PROVENANCE
        const uint8_t original = all_notes[best_idx].note;
        all_notes[best_idx].prov_original_pitch = original;
        all_notes[best_idx].addTransformStep(TransformStepType::RegisterLift, original,
                                             best_candidate, 0, 0);
#endif
        all_notes[best_idx].note = best_candidate;
      }
    }
  }

  // Backstop for the range contract, not the thing that enforces it.
  //
  // Nothing the generator emits may fall outside [vocal_low, vocal_high]: the
  // piano-roll safety API reports the same bound, and a note outside it makes
  // the two surfaces contradict each other for the same handle and the same
  // params. The bound is applied where the pitches are chosen -- see
  // effective_high in vocal_range.cpp -- and over a sweep of every blueprint
  // these two statements move nothing. They are kept because the contract is
  // shared with a separate surface and is worth asserting on the notes that
  // are actually emitted; do not read them as the place the range is decided.
  enforceSectionCeiling(all_notes, harmony, effective_vocal_low, effective_vocal_high);
  for (auto& note : all_notes) {
    if (note.note >= effective_vocal_low) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    const uint8_t below_range = note.note;
#endif
    int lifted = note.note;
    while (lifted < static_cast<int>(effective_vocal_low)) lifted += 12;
    note.note = static_cast<uint8_t>(std::min(lifted, static_cast<int>(effective_vocal_high)));
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (below_range != note.note) {
      note.prov_original_pitch = below_range;
      note.addTransformStep(TransformStepType::RangeClamp, below_range, note.note, 0, 0);
    }
#endif
  }

  // FINAL INTERVAL AUTHORITY.
  //
  // enforceVocalPitchConstraints above is not the last word: the section-ceiling
  // passes, the chorus-peak cap and the chorus-head lift all move pitches after
  // it, and lowering one note widens the leap into the next. The invariant has
  // to hold on the notes that are actually emitted, so it is re-established
  // here, after every pass that can move a pitch.
  //
  // The replacement is bounded by the note's OWN section range rather than the
  // song-wide one, so this sweep cannot undo a ceiling the passes above just
  // enforced; the two constraints therefore cannot fight each other. A note with
  // no admissible pitch keeps the one it has -- a ceiling and a consonant pitch
  // both outrank a singable interval.
  //
  // The replacement is chosen by melody::resolveLeapWithinBound, which searches
  // every diatonic pitch the bound allows and admits it on the same terms as
  // every other vocal pass. Searching only the chord tones left the sweep with
  // as few as two candidates under a secondary dominant, and a bound it could
  // not close stayed open. A leap into a chant or recitation run moves the whole
  // run, or nothing.
  {
    const uint8_t final_ctx_max_leap = melody::resolveContextMaxLeap(params);
    for (size_t i = 1; i < all_notes.size(); ++i) {
      const SectionCeiling* owner = nullptr;
      for (const auto& sc : section_ceilings) {
        if (all_notes[i].start_tick >= sc.start_tick && all_notes[i].start_tick < sc.end_tick) {
          owner = &sc;
          break;
        }
      }
      SectionType owner_type = SectionType::A;
      for (const auto& section : song.arrangement().sections()) {
        if (all_notes[i].start_tick >= section.start_tick &&
            all_notes[i].start_tick < section.endTick()) {
          owner_type = section.type;
          break;
        }
      }
      const int max_interval = melody::getEffectiveMaxInterval(owner_type, final_ctx_max_leap);
      const int prev_pitch = all_notes[i - 1].note;
      const int curr_pitch = all_notes[i].note;
      if (std::abs(curr_pitch - prev_pitch) <= max_interval) continue;

      const uint8_t bound_low = owner != nullptr ? owner->low : effective_vocal_low;
      const uint8_t bound_high = owner != nullptr ? owner->high : effective_vocal_high;

      if (all_notes[i].is_syllabic_subdivision) {
        moveHeldRun(all_notes, heldRunStart(all_notes, i), prev_pitch, max_interval, bound_low,
                    bound_high, harmony, TransformStepType::IntervalFix);
        continue;
      }

      melody::MelodicNeighborhood neighborhood;
      neighborhood.start = all_notes[i].start_tick;
      neighborhood.duration = all_notes[i].duration;
      neighborhood.prev_pitch = prev_pitch;
      if (i + 1 < all_notes.size()) {
        const Tick cur_end = all_notes[i].start_tick + all_notes[i].duration;
        neighborhood.next_pitch = all_notes[i + 1].note;
        neighborhood.next_start = all_notes[i + 1].start_tick;
        neighborhood.gap_to_next =
            all_notes[i + 1].start_tick > cur_end ? all_notes[i + 1].start_tick - cur_end : 0;
      }

      const int fixed = melody::resolveLeapWithinBound(harmony, neighborhood, curr_pitch,
                                                       max_interval, bound_low, bound_high);
      if (fixed == curr_pitch) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      const uint8_t before = all_notes[i].note;
#endif
      all_notes[i].note = static_cast<uint8_t>(fixed);
#ifdef MIDISKETCH_NOTE_PROVENANCE
      if (before != all_notes[i].note) {
        all_notes[i].prov_original_pitch = before;
        all_notes[i].addTransformStep(TransformStepType::IntervalFix, before, all_notes[i].note, 0,
                                      0);
      }
#endif
    }
  }

  // Last word on harmony. Everything above judges a note against the chord at
  // the tick it was written for; this asks about the chord it ends up sounding
  // over, which is not the same question for a pitch the line carries across a
  // chord change.
  resolveNotesTheChordRefuses(all_notes, harmony, effective_vocal_low,
                              &song.arrangement().sections(), post_process_max_leap);

  // Final overlap check - ensures no overlaps after all processing
  NoteTimeline::fixOverlapsWithMinDuration(all_notes, min_note_duration);

  // Add notes to track
  // Note: Registration with HarmonyContext is handled by Coordinator after generateFullTrack()
  // to avoid double registration and ensure MidiTrack and HarmonyContext are in sync
  // The gestures are drawn here; the generator renders them from the finished notes.
  decideVocalPitchBends(all_notes, params, rng);

  // The chorus returns to its hook at the midpoint. Nothing after this writes a
  // vocal pitch, so what the head sings here is what the return sings.
  // The entry pickup of a short refrain return is laid on the returned line, so
  // the return never repeats it.
  const std::vector<NoteEvent>* locked_to = params.paradigm == GenerationParadigm::RhythmSync &&
                                                    rhythm_axis != nullptr && !rhythm_axis->empty()
                                                ? &rhythm_axis->notes()
                                                : nullptr;
  const int max_leap =
      melody::getEffectiveMaxInterval(SectionType::Chorus, melody::resolveContextMaxLeap(params));
  const Section* refrain_bridge = refrainBridgeOf(params, song.arrangement().sections());
  for (const auto& section : song.arrangement().sections()) {
    if (section.type != SectionType::Chorus) continue;
    uint8_t low = effective_vocal_low;
    uint8_t high = effective_vocal_high;
    for (const auto& sc : section_ceilings) {
      if (sc.start_tick == section.start_tick) {
        low = sc.low;
        high = sc.high;
      }
    }
    if (params.hook_intensity != HookIntensity::Off) {
      returnChorusHead(all_notes, section.start_tick, section.bars, harmony, locked_to, max_leap,
                       low, high);
    }
    if (refrain_bridge && params.melody_params.use_leading_tone &&
        section.start_tick == refrain_bridge->endTick()) {
      addRefrainReturnPickup(all_notes, section.start_tick, harmony, low, high, max_leap);
    }
  }
  for (const auto& note : all_notes) {
    track.addNote(note);
  }
}

void VocalGenerator::doGenerateFullTrack(MidiTrack& track, const FullTrackContext& ctx) {
  Song& song = *ctx.song;
  const GeneratorParams& params = *ctx.params;
  std::mt19937& rng = *ctx.rng;
  IHarmonyContext& harmony = *ctx.harmony;
  const DrumGrid* drum_grid = ctx.drum_grid;

  // Calculate effective vocal range (extracted helper)
  VocalRangeResult range = calculateEffectiveVocalRange(params, song);
  uint8_t effective_vocal_low = range.effective_low;
  uint8_t effective_vocal_high = range.effective_high;
  float velocity_scale = range.velocity_scale;

  // Create MelodyDesigner
  MelodyDesigner designer;

  // Collect all notes
  std::vector<NoteEvent> all_notes;

  // Collect per-section pitch ceilings for the final, song-wide ceiling pass.
  std::vector<SectionCeiling> section_ceilings;

  // Where each planned phrase is entered, in tick order, for the same pass.
  // A phrase is entered over its pickup, so that is where it starts.
  std::vector<PhraseStart> phrase_starts;
  std::vector<PhraseStart> planned;  ///< Bar-line starts of the plan last built
  std::vector<PhraseStart> entered;  ///< Phrase entries of the section being composed
  auto enterPhrase = [&](Tick bar_line, Tick pickup, bool soft) {
    entered.push_back({bar_line - std::min(bar_line, pickup), soft});
  };

  // First occurrence of each section type, restated by every later one
  std::unordered_map<SectionType, CachedPhrase> phrase_cache;
  const bool cache_native_idol_hyper_flow =
      resolveBuiltForm(params).flow == &getProductionBlueprint(5);

  // Check if rhythm lock should be used
  bool use_rhythm_lock = shouldLockVocalRhythm(params);
  bool use_per_section_type_lock = shouldUsePerSectionTypeRhythmLock(params);
  // Local rhythm lock cache if none provided externally
  CachedRhythmPattern local_rhythm_lock;
  CachedRhythmPattern* active_rhythm_lock = &local_rhythm_lock;
  // Per-section-type rhythm lock map (for UltraVocaloid)
  std::unordered_map<SectionType, CachedRhythmPattern> section_type_rhythm_locks;

  // Clear existing phrase boundaries for fresh generation
  song.clearPhraseBoundaries();

  // Track section type occurrences for progressive tessitura shift
  // J-POP practice: later choruses are often sung higher for emotional build-up
  std::unordered_map<SectionType, int> section_occurrence_count;

  // Track whether previous section had vocal notes (for inter-section breath)
  bool has_prev_vocal_section = false;
  SectionType prev_vocal_section_type = SectionType::Intro;

  const auto& arrangement = song.arrangement().sections();
  const Section* refrain_bridge = refrainBridgeOf(params, arrangement);

  // How each section type's phrases enter, and the room the section before keeps for it.
  auto entryOf = [&](SectionType type) {
    return makePhraseEntry(params.seed, static_cast<uint32_t>(params.mood), type);
  };
  auto leadOutAt = [&](Tick end_tick) -> Tick {
    for (const auto& next : arrangement) {
      if (next.start_tick != end_tick) continue;
      const bool sung = sectionHasVocals(next.type) && !shouldSkipSection(next);
      return sung ? entryOf(next.type).pickupTicks() : 0;
    }
    return 0;
  };

  // A section composes from its own seed, so what one section draws moves no other.
  const std::vector<uint32_t> section_seeds = rng_util::drawSectionSeeds(rng, arrangement.size());

  /// A section's melody before it is joined to the line.
  struct ComposedSection {
    std::vector<NoteEvent> notes;
    SectionCeiling window;                   ///< The range it was written and resolved in
    std::vector<PhraseStart> phrase_starts;  ///< Where its phrases are entered
    bool first_occurrence;                   ///< Written rather than restated
  };

  // Writes or restates one section. Reads nothing of the line joined so far.
  // `led_into`: the hook this section leads into, as composed; null when it leads into none.
  auto composeSection = [&](const Section& section,
                            const std::vector<NoteEvent>* led_into) -> ComposedSection {
    std::mt19937 section_rng(section_seeds[static_cast<size_t>(&section - arrangement.data())]);
    entered.clear();

    // Get template: use explicit template if specified, otherwise auto-select by style/section
    MelodyTemplateId section_template_id =
        (params.melody_template != MelodyTemplateId::Auto)
            ? params.melody_template
            : getDefaultTemplateForStyle(params.vocal_style, section.type);
    const MelodyTemplate& section_tmpl = getTemplate(section_template_id);

    // Calculate section boundaries
    Tick section_start = section.start_tick;
    Tick section_end = section.endTick();

    // Track occurrence count for this section type (1-based)
    int occurrence = ++section_occurrence_count[section.type];

    // Apply register shift for section (clamped to original range)
    // Includes progressive tessitura shift for later occurrences
    int8_t register_shift = getRegisterShift(section.type, params.melody_params, occurrence);

    // ========================================================================
    // Section ceiling.
    //
    // effective_vocal_high is a hard bound, not a soft target. It is derived
    // from the configured vocal_high (a singer's real top note) and is the same
    // bound the piano-roll safety API reports against, so a Chorus given
    // headroom ABOVE it produces notes the engine's own safety surface calls
    // out of range for the same handle and the same params.
    //
    // The global melodic peak is kept inside a Chorus by the realized-peak cap
    // in postProcessVocalNotes, which measures what the Chorus actually sang;
    // an anticipatory ceiling excursion is neither necessary for that nor
    // permitted by the configured range.
    // ========================================================================
    int section_ceiling = static_cast<int>(effective_vocal_high);
    // A section leading into a hook is written under that hook's peak.
    if (led_into != nullptr) {
      section_ceiling =
          vocalCeilingAt(section_start, arrangement, realizedChorusPeaks(*led_into, arrangement),
                         effective_vocal_high);
    }

    // Register shift adjusts the preferred center but must not exceed the
    // section's ceiling.
    int low_lift = 0;
    // Leaves at least 6 semitones where the range has them; a narrower range keeps its own floor.
    const int low_floor = static_cast<int>(effective_vocal_low);
    uint8_t section_vocal_low = static_cast<uint8_t>(
        std::clamp(low_floor + register_shift + low_lift, low_floor,
                   std::max(low_floor, static_cast<int>(effective_vocal_high) - 6)));
    uint8_t section_vocal_high =
        static_cast<uint8_t>(std::clamp(section_ceiling + register_shift,
                                        std::min(low_floor + 6, section_ceiling), section_ceiling));
    // A ceiling under the shifted floor leaves a single pitch, never an inverted window.
    section_vocal_low = std::min(section_vocal_low, section_vocal_high);

    // Apply vocal_range_span constraint
    if (section.vocal_range_span > 0) {
      int span = section.vocal_range_span;
      if (static_cast<int>(section_vocal_high) - static_cast<int>(section_vocal_low) > span) {
        section_vocal_high = static_cast<uint8_t>(section_vocal_low + span);
      }
    }

    // This section's ceiling for the final song-wide ceiling pass.
    SectionCeiling window{
        section_start, section_end, section_vocal_low, section_vocal_high,
        (section.type == SectionType::Chorus || section.type == SectionType::Drop) &&
            section.vocal_range_span == 0};

    // Recalculate tessitura for section
    TessituraRange section_tessitura = calculateTessitura(section_vocal_low, section_vocal_high);

    // The melody written over `part` -- the whole section, or the bars of it
    // that run past a shorter restated phrase -- before the passes it takes
    // from its own context.
    auto writeMelody = [&](const Section& part, uint8_t part_low, uint8_t part_high,
                           bool& rhythm_locked) {
      const Tick part_start = part.start_tick;
      const Tick part_end = part.endTick();
      std::vector<NoteEvent> notes;
      MelodyDesigner::SectionContext sctx = buildSectionContext(
          part, params, song, section_tessitura, part_low, part_high,
          harmony.getChordDegreeAt(part_start), occurrence, drum_grid, designer);

      // Resolve rhythm lock for this section
      CachedRhythmPattern motif_rhythm_pattern;  // Local storage for Motif-derived pattern
      CachedRhythmPattern* current_rhythm_lock = nullptr;
      if (use_rhythm_lock) {
        current_rhythm_lock = resolveRhythmLock(
            part, params, song, ctx, motif_rhythm_pattern, use_per_section_type_lock,
            section_type_rhythm_locks, active_rhythm_lock, part_start, part_end);
      }

      // Build phrase plan for this section (uses rhythm lock if available)
      PhrasePlan phrase_plan = PhrasePlanner::buildPlan(
          part.type, part_start, part_end, part.bars, params.mood, params.vocal_style,
          current_rhythm_lock, params.bpm, params.melody_params.phrase_length_bars,
          sctx.anticipation_rest, entryOf(part.type), leadOutAt(part_end));

      // A Chorus entered straight out of a Pre-chorus bursts from that section's
      // hold, which PhrasePlanner cannot see: it plans one section at a time.
      if (part.type == SectionType::Chorus && !phrase_plan.phrases.empty()) {
        const auto& sections = song.arrangement().sections();
        for (size_t si = 0; si < sections.size(); ++si) {
          if (&sections[si] == &part && si > 0 && sections[si - 1].type == SectionType::B) {
            PhrasePlanner::markHoldBurstEntry(phrase_plan.phrases[0], part.type);
            break;
          }
        }
      }

      // Hand the plan to the designer so the rhythm-lock reconciliation and the
      // density surge above reach generation instead of being re-derived there.
      sctx.phrase_plan = &phrase_plan;
      planned.clear();
      for (const PlannedPhrase& phrase : phrase_plan.phrases) {
        planned.push_back({phrase.start_tick, phrase.soft_boundary});
        enterPhrase(phrase.start_tick, phrase_plan.entry.pickupTicks(), phrase.soft_boundary);
      }

      // Run-based onset selection for RhythmSync (skip for UltraVocaloid)
      CachedRhythmPattern run_filtered_pattern;
      if (current_rhythm_lock != nullptr && params.paradigm == GenerationParadigm::RhythmSync &&
          params.motif.rhythm_template != MotifRhythmTemplate::None &&
          params.vocal_style != VocalStylePreset::UltraVocaloid) {
        const auto& tmpl = motif_detail::getTemplateConfig(params.motif.rhythm_template);
        run_filtered_pattern = buildRunBasedOnsetMap(*current_rhythm_lock, phrase_plan, tmpl,
                                                     params.bpm, part_start, params.seed);
        current_rhythm_lock = &run_filtered_pattern;
      }

      if (current_rhythm_lock != nullptr) {
        // Use locked rhythm pattern with evaluation-based pitch selection
        notes = generateLockedRhythmWithEvaluation(*current_rhythm_lock, part, designer, harmony,
                                                   sctx, section_rng, &phrase_plan);
      } else {
        // Generate melody with evaluation (candidate count varies by section importance)
        int candidate_count = MelodyDesigner::getCandidateCountForSection(part.type);
        notes = designer.generateSectionWithEvaluation(section_tmpl, sctx, harmony, section_rng,
                                                       params.vocal_style,
                                                       params.melodic_complexity, candidate_count);

        // Cache rhythm pattern for subsequent sections
        // Validate density before locking to prevent sparse patterns from propagating
        constexpr float kMinRhythmLockDensity = 3.0f;  // Minimum notes per bar
        if (use_rhythm_lock && !notes.empty()) {
          CachedRhythmPattern candidate = extractRhythmPattern(notes, part_start, part.bars * 4);
          float density = calculatePatternDensity(candidate);

          if (density >= kMinRhythmLockDensity) {
            if (use_per_section_type_lock) {
              // Cache per section type
              section_type_rhythm_locks[part.type] = std::move(candidate);
            } else if (!active_rhythm_lock->isValid()) {
              // Cache globally
              *active_rhythm_lock = std::move(candidate);
            }
          }
          // If density is too low, don't lock - let subsequent sections generate fresh
        }
      }
      rhythm_locked = current_rhythm_lock != nullptr;

      // The chant goes in before the head is restated, so the midpoint and every
      // replayed chorus carry it. A locked-rhythm chorus never reaches the hook
      // writer, so its skeleton is drawn here from a stream of its own. With
      // HookIntensity::Off the chorus repeats no hook within itself; restating
      // the whole chorus later is song form and stays.
      if (part.type == SectionType::Chorus && params.hook_intensity != HookIntensity::Off) {
        std::optional<HookSkeleton> skeleton = designer.cachedHookSkeleton();
        if (!skeleton) {
          std::mt19937 chant_rng(
              rng_util::saltedSeed(params.seed, rng_util::stream_salt::kVocalChant));
          skeleton =
              selectHookSkeleton(SectionType::Chorus, chant_rng,
                                 getPositionAwareIntensity(sctx.hook_intensity, 0, part.bars));
        }
        placeHookChant(notes, part_start, part_end, hookChantBeats(*skeleton), harmony);
        restateChorusHead(notes, part_start, part.bars, harmony);
      }
      return notes;
    };

    // Collision avoidance and the ceiling in the part's own range. A restatement
    // runs these again over the resolved notes it restates, for the chords and
    // range it meets.
    auto resolvePart = [&](std::vector<NoteEvent>& notes, const Section& part, uint8_t part_low,
                           uint8_t part_high) {
      // Apply HarmonyContext collision avoidance with interval constraint
      applyCollisionAvoidanceWithIntervalConstraint(notes, harmony, part_low, part_high, part.type,
                                                    melody::resolveContextMaxLeap(params));

      // Enforce non-Chorus ceiling AFTER all pitch transforms. Earlier pitch
      // resolution (collision avoidance, interval fixes) can push individual
      // notes above part_high; left unchecked, the global melodic peak
      // can land in a Verse/Pre-chorus/Bridge instead of the Chorus. Any note
      // above the ceiling is dropped an octave and snapped to a safe scale tone
      // so the Chorus remains the clear melodic climax.
      if (part.type != SectionType::Chorus && part.type != SectionType::Drop) {
        enforceSectionCeiling(notes, harmony, part_low, part_high);
      }
    };

    // Recitation is decided once, before the phrase is cached, so every
    // restatement of the section carries the same run. Its own stream keeps
    // the decision from shifting the main generator's draws.
    auto recitePart = [&](std::vector<NoteEvent>& notes, const Section& part, uint8_t part_low,
                          uint8_t part_high, bool rhythm_locked) {
      const Tick part_start = part.start_tick;
      const Tick part_end = part.endTick();
      RecitationSpec recitation;
      recitation.section_type = part.type;
      const auto& sections = song.arrangement().sections();
      for (size_t idx = 0; idx + 1 < sections.size(); ++idx) {
        if (sections[idx].endTick() == part_end) {
          recitation.leads_into_chorus = sections[idx + 1].type == SectionType::Chorus;
          break;
        }
      }
      recitation.style_rate = getVocalStylePresetData(params.vocal_style).recitation_rate;
      recitation.step = recitationStepTicks(params.vocal_style, params.bpm);
      recitation.bpm = params.bpm;
      recitation.keep_onsets = rhythm_locked;
      recitation.vocal_low = part_low;
      recitation.vocal_high = part_high;
      std::mt19937 recitation_rng(
          rng_util::saltedSeed(params.seed ^ part_start, rng_util::stream_salt::kVocalRecitation));
      placeRecitation(notes, part_start, part_end, recitation, harmony, recitation_rng);
    };

    // The approach into the section that actually follows the part. It is the
    // one pass a restatement cannot inherit, so it runs last and is never
    // cached. Run notes keep their pitch and velocity: the approach shapes the
    // line around a chant or recitation, not the run itself.
    auto approachNext = [&](std::vector<NoteEvent>& notes, const Section& part, uint8_t part_low,
                            uint8_t part_high) {
      const MelodyDesigner::SectionContext sctx = buildSectionContext(
          part, params, song, section_tessitura, part_low, part_high,
          harmony.getChordDegreeAt(part.start_tick), occurrence, drum_grid, designer);
      if (!sctx.transition_to_next) return;
      std::vector<std::pair<size_t, NoteEvent>> runs;
      for (size_t idx = 0; idx < notes.size(); ++idx) {
        if (notes[idx].is_syllabic_subdivision) runs.emplace_back(idx, notes[idx]);
      }
      designer.applyTransitionApproach(notes, sctx, harmony);
      for (const auto& [idx, note] : runs) notes[idx] = note;
    };

    std::vector<NoteEvent> section_notes;
    const uint8_t section_density = section.getModifiedDensity(section.density_percent);

    const auto cache_it = phrase_cache.find(section.type);
    CachedPhrase* restated = cache_it != phrase_cache.end() ? &cache_it->second : nullptr;
    if (restated != nullptr) {
      // Restate the first occurrence. Only the bars both sections share are
      // restated; a shorter section ends on the cached head, a longer one
      // continues with freshly written bars.
      const uint8_t head_bars = std::min(section.bars, restated->bars);
      const Tick head_end = section_start + head_bars * TICKS_PER_BAR;

      // Later restatements get progressively more variation
      const bool opens_on_hook =
          section.type == SectionType::Chorus || section.type == SectionType::Drop;
      PhraseVariation variation = selectPhraseVariation(
          restated->reuse_count + 1, restated->exact_run, opens_on_hook, section_rng);
      restated->reuse_count++;
      restated->exact_run = variation == PhraseVariation::Exact ? restated->exact_run + 1 : 0;

      for (const PhraseStart& start : restated->phrase_starts) {
        if (section_start + start.tick < head_end) {
          enterPhrase(section_start + start.tick, entryOf(section.type).pickupTicks(), start.soft);
        }
      }
      for (NoteEvent note : shiftTiming(restated->notes, harmony, section_start)) {
        if (note.start_tick >= head_end) continue;
        note.duration = std::min(note.duration, head_end - note.start_tick);
        section_notes.push_back(note);
      }

      // Apply subtle variation for interest while maintaining recognizability
      applyPhraseVariation(section_notes, variation, section_rng, head_end);

      // The restatement keeps the register it was written in. A later chorus's
      // occurrence lift is the head-lift pass's job; moving the whole phrase to
      // a lifted range and snapping each note back to the scale rewrote its
      // intervals, and the collision pass then re-chose most of its pitches. A
      // section that sets its own span is held to it from the register the
      // phrase was written in, folding by octaves only what the span cannot hold.
      const uint8_t fresh_vocal_low = section_vocal_low;
      const uint8_t fresh_vocal_high = section_vocal_high;
      section_vocal_low = std::min(section_vocal_low, restated->vocal_low);
      section_vocal_high = std::max(section_vocal_high, restated->vocal_high);
      if (section.vocal_range_span > 0) {
        section_vocal_high = static_cast<uint8_t>(
            std::min<int>(section_vocal_high, section_vocal_low + section.vocal_range_span));
      }
      foldPitchesIntoRange(section_notes, section_vocal_low, section_vocal_high);

      // A replayed hook is still a hook the listener hears, so it counts toward
      // the template's betrayal threshold. Counting only generated hooks left
      // the counter below every threshold in exactly the songs the mechanism
      // exists for -- the ones whose choruses repeat.
      if (restated->contains_hook) {
        designer.replayHookOccurrence(section_tmpl, section_notes, harmony, section_rng,
                                      section_vocal_low, section_vocal_high);
      }

      // A section asking for fewer notes (an ochisabi chorus) sings the same
      // tune thinner, past the hook that opens a chorus. Nothing is added for a
      // denser one, and the guide-tone rate, which shapes how a melody is
      // written, does not re-pitch a restatement: either would replace the
      // tune being restated.
      // The compact middle refrain keeps its hook, then ties weak syllables while
      // the band continues at full density. The cached first chorus stays intact.
      uint8_t sung_density = section_density;
      if (refrain_bridge && section.type == SectionType::Chorus &&
          section_end == refrain_bridge->start_tick) {
        sung_density = std::min<uint8_t>(sung_density, restated->density * 55 / 100);
      }
      thinToDensity(
          section_notes, sung_density, restated->density,
          opens_on_hook ? section_start + kChorusHookBars * TICKS_PER_BAR : section_start);

      Section head = section;
      head.bars = head_bars;
      resolvePart(section_notes, head, section_vocal_low, section_vocal_high);
      approachNext(section_notes, head, section_vocal_low, section_vocal_high);

      if (section.bars > restated->bars) {
        Section tail = section;
        tail.start_tick = head_end;
        tail.start_bar = section.start_bar + restated->bars;
        tail.bars = static_cast<uint8_t>(section.bars - restated->bars);
        bool tail_locked = false;
        std::vector<NoteEvent> tail_notes =
            writeMelody(tail, fresh_vocal_low, fresh_vocal_high, tail_locked);
        resolvePart(tail_notes, tail, fresh_vocal_low, fresh_vocal_high);
        recitePart(tail_notes, tail, fresh_vocal_low, fresh_vocal_high, tail_locked);
        if (cache_native_idol_hyper_flow && section.type == SectionType::Chorus &&
            restated->bars == 4 && section.bars == 8 && !tail_notes.empty()) {
          // Freeze the first full chorus's resolved extension, before its
          // transition approach, so later full refrains repeat both phrases.
          const auto relative_tail = toRelativeTiming(tail_notes, section_start);
          restated->notes.insert(restated->notes.end(), relative_tail.begin(), relative_tail.end());
          restated->bars = section.bars;
        }
        approachNext(tail_notes, tail, fresh_vocal_low, fresh_vocal_high);
        // The restated head and the fresh tail are two phrases.
        if (!tail_notes.empty()) {
          breatheBefore(section_notes, tail_notes.front().start_tick,
                        melody::getPlannedBreathDuration(section.type, params.mood,
                                                         params.vocal_style, params.bpm));
        }
        section_notes.insert(section_notes.end(), tail_notes.begin(), tail_notes.end());
      }
      window.low = section_vocal_low;
      window.high = section_vocal_high;
    } else {
      // First occurrence: write the melody
      const uint8_t hook_count_before_section = designer.hookRepetitionCount();
      bool rhythm_locked = false;
      section_notes = writeMelody(section, section_vocal_low, section_vocal_high, rhythm_locked);
      resolvePart(section_notes, section, section_vocal_low, section_vocal_high);
      recitePart(section_notes, section, section_vocal_low, section_vocal_high, rhythm_locked);
      const std::vector<NoteEvent> resolved = section_notes;
      approachNext(section_notes, section, section_vocal_low, section_vocal_high);

      // Cache the resolved melody, before its approach (with relative timing)
      CachedPhrase cache_entry;
      cache_entry.notes = toRelativeTiming(resolved, section_start);
      cache_entry.bars = section.bars;
      cache_entry.vocal_low = section_vocal_low;
      cache_entry.vocal_high = section_vocal_high;
      cache_entry.density = section_density;
      cache_entry.contains_hook = designer.hookRepetitionCount() > hook_count_before_section;
      for (const PhraseStart& start : planned) {
        cache_entry.phrase_starts.push_back({start.tick - section_start, start.soft});
      }
      phrase_cache[section.type] = std::move(cache_entry);
    }
    return ComposedSection{std::move(section_notes), window, std::move(entered),
                           restated == nullptr};
  };

  // The sung hook a section runs straight into, if any.
  auto hookLedInto = [&](const Section& section) -> const Section* {
    if (section.type == SectionType::Chorus || section.type == SectionType::Drop) return nullptr;
    for (const auto& next : arrangement) {
      if (next.start_tick != section.endTick()) continue;
      const bool hook = next.type == SectionType::Chorus || next.type == SectionType::Drop;
      return hook && sectionHasVocals(next.type) && !shouldSkipSection(next) ? &next : nullptr;
    }
    return nullptr;
  };
  // A hook is composed ahead of the section that leads into it, which is written under its peak.
  std::optional<ComposedSection> ahead;
  const Section* ahead_of = nullptr;
  bool composed_any = false;

  // Process each section
  for (const auto& section : arrangement) {
    // Skip sections without vocals (by type)
    if (!sectionHasVocals(section.type)) {
      continue;
    }
    // Skip sections where vocal is disabled by track_mask
    if (shouldSkipSection(section)) {
      continue;
    }

    std::optional<ComposedSection> held;
    if (ahead_of == &section) {
      held = std::move(ahead);
      ahead_of = nullptr;
    } else {
      // The song's first section is written first: its rhythm is the one the rest may lock to.
      const Section* hook = composed_any ? hookLedInto(section) : nullptr;
      if (hook != nullptr) {
        ahead = composeSection(*hook, nullptr);
        ahead_of = hook;
        held = composeSection(section, &ahead->notes);
      } else {
        held = composeSection(section, nullptr);
      }
    }
    composed_any = true;
    ComposedSection& composed = *held;
    std::vector<NoteEvent>& section_notes = composed.notes;
    const Tick section_start = section.start_tick;
    const Tick section_end = section.endTick();
    const uint8_t section_vocal_low = composed.window.low;
    const uint8_t section_vocal_high = composed.window.high;
    section_ceilings.push_back(composed.window);
    phrase_starts.insert(phrase_starts.end(), composed.phrase_starts.begin(),
                         composed.phrase_starts.end());

    // Extract GlobalMotif from first Chorus for song-wide melodic unity
    // Subsequent sections will receive bonus for similar contour/intervals
    if (composed.first_occurrence && section.type == SectionType::Chorus &&
        !designer.getCachedGlobalMotif().has_value()) {
      GlobalMotif motif = melody::extractGlobalMotif(section_notes);
      if (motif.isValid()) {
        designer.setGlobalMotif(motif);
      }
    }

    // Apply hook intensity effects at the section's hook points
    applyHookIntensity(section_notes, section.type, params.hook_intensity, section_start,
                       section.bars);

    // A bar the section's layer schedule keeps the vocal out of stays unsung.
    if (section.hasLayerSchedule()) {
      section_notes.erase(
          std::remove_if(section_notes.begin(), section_notes.end(),
                         [&](const NoteEvent& note) {
                           if (note.start_tick < section_start || note.start_tick >= section_end) {
                             return false;
                           }
                           const auto bar =
                               static_cast<uint8_t>(tickToBar(note.start_tick - section_start));
                           return !hasTrack(section.activeTracksAtBar(bar), TrackMask::Vocal);
                         }),
          section_notes.end());
    }

    // V5: Generate phrase boundary at section end
    if (!section_notes.empty()) {
      CadenceType cadence = detectCadenceType(
          section_notes, harmony.getChordDegreeAt(section_notes.back().start_tick));
      bool is_section_end = true;
      bool is_breath = true;  // Breath at every section end

      PhraseBoundary boundary;
      boundary.tick = section_end;
      boundary.is_breath = is_breath;
      boundary.is_section_end = is_section_end;
      boundary.cadence = cadence;
      song.addPhraseBoundary(boundary);
    }

    // The section's entry leads into its first phrase as well, over the tail of
    // what came before. A call section stays vocal-free, and the bridge return
    // has a pickup of its own.
    const PhraseEntry entry = entryOf(section.type);
    const bool bridge_return = refrain_bridge && section_start == refrain_bridge->endTick();
    if (entry.pickup_eighths > 0 && !bridge_return && !section_notes.empty() &&
        section_notes.front().start_tick == section_start) {
      Tick earliest = section_start;
      uint8_t pickup_high = section_vocal_high;
      for (const auto& before : arrangement) {
        if (before.endTick() != section_start) continue;
        if (before.type != SectionType::Chant && before.type != SectionType::MixBreak) {
          earliest = before.start_tick;
        }
      }
      // The pickup is sung in the section before and is held to that section's ceiling.
      for (const auto& ceiling : section_ceilings) {
        if (ceiling.end_tick == section_start) pickup_high = std::min(pickup_high, ceiling.high);
      }
      // A leading tone already on the last sixteenth gives way to the pickup when it fits.
      const bool leading_tone =
          !all_notes.empty() && all_notes.back().start_tick + TICK_SIXTEENTH >= section_start;
      NoteEvent* before = nullptr;
      if (all_notes.size() > (leading_tone ? 1u : 0u)) {
        before = &all_notes[all_notes.size() - (leading_tone ? 2 : 1)];
      }
      const std::vector<NoteEvent> pickup =
          writePickup(before, section_notes.front(), entry.pickup_eighths, TICK_EIGHTH, entry.side,
                      earliest, harmony, section_vocal_low, pickup_high);
      if (leading_tone && !pickup.empty()) all_notes.pop_back();
      section_notes.insert(section_notes.begin(), pickup.begin(), pickup.end());
    }

    // Ensure inter-section breath gap by shortening previous section's last note
    if (has_prev_vocal_section && !all_notes.empty() && !section_notes.empty()) {
      Tick next_start = section_notes.front().start_tick;

      // Calculate desired breath using existing BreathContext
      BreathContext breath_ctx;
      breath_ctx.is_section_boundary = true;
      breath_ctx.next_section = section.type;
      // Compute prev_phrase_high from last ~8 notes in all_notes
      uint8_t prev_high = 60;
      for (int k = static_cast<int>(all_notes.size()) - 1;
           k >= 0 && k >= static_cast<int>(all_notes.size()) - 8; --k) {
        prev_high = std::max(prev_high, all_notes[k].note);
      }
      breath_ctx.prev_phrase_high = prev_high;

      Tick desired_breath =
          melody::getBreathDuration(prev_vocal_section_type, params.mood, 0.5f, prev_high,
                                    &breath_ctx, params.vocal_style, params.bpm);
      // Measured from the onset, so a last note that overshoots it is pulled back
      // by the overshoot too and leaves fixOverlaps nothing to flatten.
      breatheBefore(all_notes, next_start, desired_breath);
    }

    // Add to collected notes
    // Check interval between last note of previous section and first note of this section
    if (!all_notes.empty() && !section_notes.empty()) {
      // The bound belongs to the section being entered: a Chorus is allowed the
      // octave that makes its entry a hook, and this is the very note that
      // carries it. Using the standing major 6th here silently flattened every
      // section entry in the song.
      const int boundary_max_interval =
          melody::getEffectiveMaxInterval(section.type, melody::resolveContextMaxLeap(params));
      int prev_note = all_notes.back().note;
      int first_note = section_notes.front().note;
      int interval = std::abs(first_note - prev_note);
      // A chant or recitation run moves as one or not at all.
      if (interval > boundary_max_interval && section_notes.front().is_syllabic_subdivision) {
        moveHeldRun(section_notes, 0, prev_note, boundary_max_interval, section_vocal_low,
                    section_vocal_high, harmony, TransformStepType::IntervalFix);
      } else if (interval > boundary_max_interval) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t old_pitch = section_notes.front().note;
#endif
        // Pull the boundary leap back onto a tone of the chord sounding there
        int new_pitch = melody::nearestPitchInSetWithinInterval(
            melody::vocalSnapTonesAt(harmony, section_notes.front().start_tick), first_note,
            prev_note, boundary_max_interval, section_vocal_low, section_vocal_high);
        // Re-verify collision safety after interval fix
        if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(new_pitch),
                                                section_notes.front().start_tick,
                                                section_notes.front().duration, TrackRole::Vocal)) {
          new_pitch = first_note;  // Keep original if fix introduces collision
        }
        section_notes.front().note = static_cast<uint8_t>(new_pitch);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (old_pitch != section_notes.front().note) {
          section_notes.front().prov_original_pitch = old_pitch;
          section_notes.front().addTransformStep(TransformStepType::IntervalFix, old_pitch,
                                                 section_notes.front().note, 0, 0);
        }
#endif
      }
    }
    // Determine if chromatic approach is enabled for this mood
    EmbellishmentConfig emb_config = MelodicEmbellisher::getConfigForMood(params.mood);
    bool allow_chromatic = emb_config.chromatic_approach;

    for (size_t ni = 0; ni < section_notes.size(); ++ni) {
      auto& note = section_notes[ni];

      // Check if this note qualifies as a chromatic passing tone that should be preserved
      bool preserve_chromatic = false;
      if (allow_chromatic) {
        int snapped_check = snapToNearestScaleTone(note.note, 0);
        bool is_chromatic = (snapped_check != note.note);

        if (is_chromatic) {
          // Preserve if on a weak beat (not beats 1 or 3) and resolves by half-step
          // to the next note (which should be a scale tone)
          Tick pos_in_bar = positionInBar(note.start_tick);
          bool is_weak = (pos_in_bar >= TICKS_PER_BEAT / 2) &&
                         !(pos_in_bar >= 2 * TICKS_PER_BEAT &&
                           pos_in_bar < 2 * TICKS_PER_BEAT + TICKS_PER_BEAT / 2);

          if (is_weak && ni + 1 < section_notes.size()) {
            int next_pitch = section_notes[ni + 1].note;
            int interval = std::abs(static_cast<int>(note.note) - next_pitch);
            // Half-step resolution to a diatonic note
            if (interval <= 2 && snapToNearestScaleTone(next_pitch, 0) == next_pitch) {
              preserve_chromatic = true;
            }
          }
        }
      }

      if (note.is_syllabic_subdivision) {
        // A run note is not snapped alone; enforceVocalPitchConstraints moves
        // its run as one.
      } else if (!preserve_chromatic) {
        // A chromatic pitch moves into the key unless the sounding chord owns it.
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t old_pitch = note.note;
#endif
        int snapped = snapToScaleUnlessChordOwns(note.note, 0, note.start_tick, harmony);
        uint8_t snapped_clamped = static_cast<uint8_t>(std::clamp(
            snapped, static_cast<int>(section_vocal_low), static_cast<int>(section_vocal_high)));
        // Re-verify collision safety after scale snap
        if (snapped_clamped != note.note &&
            !harmony.isConsonantWithOtherTracks(snapped_clamped, note.start_tick, note.duration,
                                                TrackRole::Vocal)) {
          // Scale snap would introduce collision - keep original pitch
          snapped_clamped = note.note;
        }
        note.note = snapped_clamped;
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (old_pitch != note.note) {
          note.prov_original_pitch = old_pitch;
          note.addTransformStep(TransformStepType::ScaleSnap, old_pitch, note.note, 0, 0);
        }
#endif
      } else {
        // Clamp to range even for chromatic tones
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t old_pitch = note.note;
#endif
        uint8_t clamped = static_cast<uint8_t>(std::clamp(static_cast<int>(note.note),
                                                          static_cast<int>(section_vocal_low),
                                                          static_cast<int>(section_vocal_high)));
        // Re-verify collision safety after range clamp
        if (clamped != note.note &&
            !harmony.isConsonantWithOtherTracks(clamped, note.start_tick, note.duration,
                                                TrackRole::Vocal)) {
          // Clamp would introduce collision - keep original pitch
          clamped = note.note;
        }
        note.note = clamped;
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (old_pitch != note.note) {
          note.prov_original_pitch = old_pitch;
          note.addTransformStep(TransformStepType::RangeClamp, old_pitch, note.note,
                                static_cast<int8_t>(section_vocal_low),
                                static_cast<int8_t>(section_vocal_high));
        }
#endif
      }
      // Section boundary invariant: a vocal note must start inside its own
      // section. Phrase windows can overshoot the section end (uneven bar
      // splits, transition pickups), and a note starting at section_end lands
      // in the NEXT section — including call sections (Chant/MixBreak) that
      // must stay vocal-free.
      if (note.start_tick >= section_end) {
        continue;
      }
      all_notes.push_back(note);
    }

    // Update inter-section breath tracking
    if (!section_notes.empty()) {
      has_prev_vocal_section = true;
      prev_vocal_section_type = section.type;
    }
  }

  // NOTE: Modulation is NOT applied internally.
  // MidiWriter applies modulation to all tracks when generating MIDI bytes.
  // This ensures consistent behavior and avoids double-modulation.

  // Final post-processing: sustain, groove, overlaps, breath, merge, velocity,
  // pitch constraints, same-pitch breaks, and pitch bend expressions
  postProcessVocalNotes(all_notes, track, song, params, harmony, rng, velocity_scale,
                        effective_vocal_low, effective_vocal_high, section_ceilings,
                        std::move(phrase_starts), ctx.motif_track);
}

}  // namespace midisketch
