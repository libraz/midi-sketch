/**
 * @file aux.cpp
 * @brief Implementation of aux track generation.
 */

#include "track/generators/aux.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/melody_templates.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/note_timeline_utils.h"
#include "core/pitch_monotony_tracker.h"
#include "core/pitch_utils.h"
#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/song.h"
#include "core/timing_constants.h"
#include "core/track_collision_detector.h"
#include "core/velocity_helper.h"
#include "track/aux/aux_pitch.h"

namespace midisketch {

// ============================================================================
// A1: AuxFunction Meta Information
// ============================================================================

namespace {

// Meta information table for each AuxFunction.
// Index matches AuxFunction enum value.
constexpr std::array<AuxFunctionMeta, 9> kAuxFunctionMetaTable = {{
    {0.7f, 0.1f},  // PulseLoop
    {0.5f, 0.2f},  // TargetHint
    {0.6f, 0.0f},  // GrooveAccent
    {0.5f, 0.3f},  // PhraseTail
    {1.0f, 0.4f},  // EmotionalPad
    {1.0f, 0.0f},  // Unison
    {1.0f, 0.1f},  // MelodicHook
    {0.8f, 0.2f},  // MotifCounter
    {0.8f, 0.3f},  // SustainPad
}};

// ============================================================================
// Timing Constants for Suspension/Anticipation Handling
// ============================================================================

/// Minimum note length after trimming or splitting
constexpr Tick kMinNoteDuration = 120;

/// Unison deliberately doubles a vocal note with only a 5--10 tick timing
/// offset.  Preserve that relationship through the full-song Aux post-process
/// path: a chord-tone resolver must not turn a vocal passing tone into a
/// different harmony note.
bool isVocalUnisonDouble(const NoteEvent& note, const MidiTrack& vocal_track) {
  for (const auto& vocal_note : vocal_track.notes()) {
    if (note.note != vocal_note.note || note.duration != vocal_note.duration) {
      continue;
    }
    if (std::abs(static_cast<int>(note.start_tick) - static_cast<int>(vocal_note.start_tick)) <=
        10) {
      return true;
    }
  }
  return false;
}

// ============================================================================
// Helper Functions
// ============================================================================

/// Maximum leap in semitones before constraining (used by final leap guard)
constexpr int kMaxLeapSemitones = kDefaultMaxLeapSemitones;

// Smooth motif rhythm for Intro aux (extend short notes to minimum 8th note)
// This prevents machine-gun style from UltraVocaloid bleeding into Intro
Motif smoothMotifRhythm(const Motif& motif) {
  Motif result = motif;
  constexpr float kMinEighths = 1.0f;  // Minimum 8th note duration

  for (auto& rn : result.rhythm) {
    if (rn.eighths < kMinEighths) {
      rn.eighths = kMinEighths;
    }
  }

  return result;
}

}  // namespace

const AuxFunctionMeta& getAuxFunctionMeta(AuxFunction func) {
  size_t idx = static_cast<size_t>(func);
  if (idx < kAuxFunctionMetaTable.size()) {
    return kAuxFunctionMetaTable[idx];
  }
  // Default to PulseLoop meta if out of range
  return kAuxFunctionMetaTable[0];
}

namespace {

// Density a section role gives its aux function, before the blueprint's scale.
constexpr float kIntroAuxDensity = 1.0f;
constexpr float kVerseAuxDensity = 0.8f;
constexpr float kChorusRhythmicAuxDensity = 0.95f;
constexpr float kFullDensityChorusGrooveDensity = 0.8f;

/// Density a song-level loop mask is rolled with: that of the section role the
/// blueprint gives @p function to, the verse first because a loop is set up
/// there, then the style template's, so no section's mask bit can change it.
float loopMaskDensity(AuxFunction function, const AuxProfile& profile, const AuxConfig* templates,
                      uint8_t template_count) {
  float ratio = kFullDensityChorusGrooveDensity;
  if (profile.verse_function == function) {
    ratio = kVerseAuxDensity;
  } else if (profile.chorus_function == function) {
    ratio = kChorusRhythmicAuxDensity;
  } else if (profile.intro_function == function) {
    ratio = kIntroAuxDensity;
  } else if (template_count > 0 && templates[0].function == function) {
    ratio = templates[0].density_ratio;
  }
  return ratio * profile.density_scale * getAuxFunctionMeta(function).base_density;
}

}  // namespace

// ============================================================================
// ITrackBase Interface Implementation
// ============================================================================

void AuxGenerator::doGenerateFullTrack(MidiTrack& track, const FullTrackContext& ctx) {
  // Build SongContext from FullTrackContext
  const auto& progression = getChordProgression(*ctx.params);
  const auto& sections = ctx.song->arrangement().sections();

  SongContext song_ctx;
  song_ctx.sections = &sections;
  song_ctx.vocal_track = &ctx.song->vocal();
  song_ctx.progression = &progression;
  song_ctx.phrase_boundaries = &ctx.song->phraseBoundaries();
  song_ctx.vocal_style = ctx.params->vocal_style;
  song_ctx.vocal_low = ctx.params->vocal_low;
  song_ctx.vocal_high = ctx.params->vocal_high;
  // The caller's blueprint entity wins. Resolving the id here is only for a
  // caller that never attached one; every value the aux profile carries is read
  // from the entity below, so this is the one place the two can diverge.
  song_ctx.blueprint = ctx.params->blueprint_ref != nullptr
                           ? ctx.params->blueprint_ref
                           : &getProductionBlueprint(ctx.params->blueprint_id);

  generateFromSongContext(track, song_ctx, *ctx.harmony, *ctx.rng);
}

// ============================================================================
// Single Section Generation
// ============================================================================

MidiTrack AuxGenerator::generate(const AuxConfig& config, const AuxContext& ctx,
                                 IHarmonyContext& harmony, std::mt19937& rng,
                                 bool register_to_harmony) {
  MidiTrack track;
  std::vector<NoteEvent> notes;

  switch (config.function) {
    case AuxFunction::PulseLoop:
      notes = generatePulseLoop(ctx, config, harmony, rng);
      break;
    case AuxFunction::TargetHint:
      notes = generateTargetHint(ctx, config, harmony, rng);
      break;
    case AuxFunction::GrooveAccent:
      notes = generateGrooveAccent(ctx, config, harmony, rng);
      break;
    case AuxFunction::PhraseTail:
      notes = generatePhraseTail(ctx, config, harmony, rng);
      break;
    case AuxFunction::EmotionalPad:
      notes = generateEmotionalPad(ctx, config, harmony, rng);
      break;
    case AuxFunction::Unison:
      notes = generateUnison(ctx, config, harmony, rng);
      break;
    case AuxFunction::MelodicHook:
      notes = generateMelodicHook(ctx, config, harmony, rng);
      break;
    case AuxFunction::MotifCounter:
      // MotifCounter requires VocalAnalysis, must be called directly
      // with generateMotifCounter() instead of through generate()
      break;
    case AuxFunction::SustainPad:
      notes = generateSustainPad(ctx, config, harmony, rng);
      break;
  }

  for (const auto& note : notes) {
    NoteOptions opts;
    opts.start = note.start_tick;
    opts.duration = note.duration;
    opts.desired_pitch = note.note;
    opts.velocity = note.velocity;
    opts.role = TrackRole::Aux;
    opts.preference = PitchPreference::Default;
    opts.range_low = AUX_LOW;
    opts.range_high = AUX_HIGH;
    opts.source = NoteSource::Aux;
    opts.chord_boundary = AuxGenerator::kChordBoundary;
    opts.register_to_harmony = register_to_harmony;

    createNoteAndAdd(track, harmony, opts);
  }

  return track;
}

// ============================================================================
// Full Song Aux Generation
// ============================================================================

void AuxGenerator::generateFromSongContext(MidiTrack& track, const SongContext& song_ctx,
                                           IHarmonyContext& harmony, std::mt19937& rng) {
  if (!song_ctx.sections || !song_ctx.vocal_track || !song_ctx.progression || !song_ctx.blueprint) {
    return;
  }

  const MidiTrack& vocal_track = *song_ctx.vocal_track;

  // Analyze vocal for MotifCounter generation
  VocalAnalysis vocal_analysis = analyzeVocal(vocal_track);

  // The aux profile comes from the blueprint the caller passed, not from a
  // second lookup by id: the two are the same object for a shipped blueprint
  // and different objects for anything the caller adjusted.
  const auto& aux_profile = song_ctx.blueprint->aux_profile;

  // Vocal ceiling: restrict aux range_high using blueprint's range_ceiling offset.
  // range_ceiling is relative to vocal's highest pitch (e.g. -2 = 2 semitones below vocal high).
  uint8_t aux_vocal_ceiling = AUX_HIGH;  // Default aux high
  if (vocal_analysis.highest_pitch > 0) {
    int ceiling = static_cast<int>(vocal_analysis.highest_pitch) + aux_profile.range_ceiling;
    aux_vocal_ceiling = static_cast<uint8_t>(
        std::clamp(ceiling, static_cast<int>(AUX_LOW), static_cast<int>(AUX_HIGH)));
  }

  // Extract motif from first chorus for intro placement
  cached_chorus_motif_.reset();
  for (const auto& section : *song_ctx.sections) {
    if (section.type == SectionType::Chorus) {
      std::vector<NoteEvent> chorus_notes;
      Tick section_end = section.endTick();
      for (const auto& note : vocal_track.notes()) {
        if (note.start_tick >= section.start_tick && note.start_tick < section_end) {
          chorus_notes.push_back(note);
        }
      }
      if (!chorus_notes.empty()) {
        cached_chorus_motif_ = extractMotifFromChorus(chorus_notes);
        break;  // Only first chorus
      }
    }
  }

  // Get vocal tessitura for aux range calculation; an empty vocal (BackgroundMotif)
  // reports an inverted range, so the configured range stands in.
  auto [vocal_low, vocal_high] = vocal_track.analyzeRange();
  if (vocal_track.empty() || vocal_low > vocal_high) {
    vocal_low = song_ctx.vocal_low;
    vocal_high = song_ctx.vocal_high;
  }
  TessituraRange main_tessitura = calculateTessitura(vocal_low, vocal_high);

  // Determine which aux configurations to use based on vocal style
  MelodyTemplateId template_id =
      getDefaultTemplateForStyle(song_ctx.vocal_style, SectionType::Chorus);

  AuxConfig aux_configs[3];
  uint8_t aux_count = 0;
  getAuxConfigsForTemplate(template_id, aux_configs, &aux_count);

  // The loop masks belong to the song, so they are rolled from the track
  // stream before any section's: a section that goes silent re-rolls neither.
  pulse_loop_mask_ = rollPulseLoopMask(
      rng, loopMaskDensity(AuxFunction::PulseLoop, aux_profile, aux_configs, aux_count));
  groove_accent_mask_ = rollGrooveAccentMask(
      rng, loopMaskDensity(AuxFunction::GrooveAccent, aux_profile, aux_configs, aux_count));
  const std::vector<uint32_t> section_seeds =
      rng_util::drawSectionSeeds(rng, song_ctx.sections->size());

  // Collect all generated notes for post-processing
  std::vector<NoteEvent> all_notes;

  // Process each section
  for (size_t section_idx = 0; section_idx < song_ctx.sections->size(); ++section_idx) {
    const auto& section = (*song_ctx.sections)[section_idx];
    rng.seed(section_seeds[section_idx]);
    // The track mask is the whole eligibility rule, as it is for every other
    // track. A second filter by section type overrides the blueprint author:
    // a flow that puts Aux in an Interlude has asked for it there, and a
    // blueprint that wants no Aux has already cleared the bit.
    if (!hasTrack(section.track_mask, TrackMask::Aux)) {
      continue;
    }

    Tick section_end = patternEndTick(section);
    // The coordinator owns the effective chord timeline, including planned
    // reharmonizations. Do not reconstruct it from section bar numbers.
    int8_t chord_degree = harmony.getChordDegreeAt(section.start_tick);

    // Create context for aux generation
    AuxContext ctx;
    ctx.section_start = section.start_tick;
    ctx.section_end = section_end;
    ctx.chord_degree = chord_degree;
    ctx.key_offset = 0;  // Always C major internally
    // The section modifier is applied once, for every track, by
    // applySectionDynamics() after generation; applying it here as well scaled
    // aux twice while leaving the other tracks unscaled.
    ctx.base_velocity = 80;
    ctx.main_tessitura = main_tessitura;
    ctx.main_melody = &vocal_track.notes();
    ctx.phrase_boundaries = song_ctx.phrase_boundaries;
    ctx.section_type = section.type;
    // Provide rest positions for call-and-response patterns
    ctx.rest_positions = &vocal_analysis.rest_positions;

    // Select aux configuration based on blueprint profile and section type
    AuxConfig config;

    if (section.type == SectionType::Intro) {
      // Intro: Use cached chorus motif if available, otherwise blueprint intro_function
      if (cached_chorus_motif_.has_value()) {
        // Apply hook-appropriate variation (80% Exact, 20% Fragmented)
        MotifVariation variation = selectHookVariation(rng);
        Motif varied_motif = applyVariation(*cached_chorus_motif_, variation, 0, rng);

        // Smooth rhythm for Intro (prevents machine-gun style from UltraVocaloid)
        // Intro should be calm foreshadowing, not aggressive machine-gun
        varied_motif = smoothMotifRhythm(varied_motif);

        // Place chorus motif in intro (foreshadowing the hook)
        // Center of vocal range, snapped to scale
        int center = (song_ctx.vocal_low + song_ctx.vocal_high) / 2;
        uint8_t base_pitch = static_cast<uint8_t>(snapToNearestScaleTone(center, 0));
        uint8_t velocity = vel::scale(ctx.base_velocity, 0.8f * aux_profile.velocity_scale);
        auto motif_notes =
            placeMotifInIntro(varied_motif, section.start_tick, section_end, base_pitch, velocity);
        for (auto note : motif_notes) {
          // Snap pitch to chord tone at this tick to avoid dissonance
          int snapped_pitch = harmony.snapToNearestChordTone(note.note, note.start_tick);
#ifdef MIDISKETCH_NOTE_PROVENANCE
          uint8_t old_pitch = note.note;
#endif
          note.note = static_cast<uint8_t>(
              std::clamp(snapped_pitch, static_cast<int>(AUX_LOW), static_cast<int>(AUX_HIGH)));
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (old_pitch != note.note) {
            note.prov_original_pitch = old_pitch;
            note.addTransformStep(TransformStepType::ChordToneSnap, old_pitch, note.note, 0, 0);
          }
#endif
          all_notes.push_back(note);
        }
        continue;  // Skip aux generator for this section
      }
      // Fallback: Use blueprint intro function
      config.function = aux_profile.intro_function;
      config.range_offset = 0;
      config.range_width = 6;
      config.velocity_ratio = 0.8f * aux_profile.velocity_scale;
      config.density_ratio = kIntroAuxDensity * aux_profile.density_scale;
    } else if (section.type == SectionType::A || section.type == SectionType::B ||
               section.type == SectionType::Bridge) {
      // A/B/Bridge: Use blueprint verse function
      config.function = aux_profile.verse_function;
      config.range_offset = -12;  // Below vocal
      config.range_width = 12;
      config.velocity_ratio = 0.7f * aux_profile.velocity_scale;
      config.density_ratio = kVerseAuxDensity * aux_profile.density_scale;

      // MotifCounter requires VocalAnalysis - generate directly
      if (config.function == AuxFunction::MotifCounter) {
        auto counter_notes = generateMotifCounter(ctx, config, harmony, vocal_analysis, rng);
        for (const auto& note : counter_notes) {
          all_notes.push_back(note);
        }
        continue;  // Skip normal generation for this section
      }
    } else if (section.type == SectionType::Chorus) {
      // Safety: UltraVocaloid Full density always uses GrooveAccent
      if (section.vocal_density == VocalDensity::Full &&
          song_ctx.vocal_style == VocalStylePreset::UltraVocaloid) {
        config.function = AuxFunction::GrooveAccent;
        config.range_offset = -6;
        config.range_width = 12;
        config.velocity_ratio = 0.75f * aux_profile.velocity_scale;
        config.density_ratio = kFullDensityChorusGrooveDensity * aux_profile.density_scale;

        MidiTrack section_aux = generate(config, ctx, harmony, rng, /*register_to_harmony=*/false);
        for (const auto& note : section_aux.notes()) {
          all_notes.push_back(note);
        }
        continue;
      }

      // Use blueprint chorus function
      config.function = aux_profile.chorus_function;

      if (config.function == AuxFunction::Unison) {
        // Unison: check derivability first
        DerivabilityScore score = analyzeDerivability(*ctx.main_melody);
        if (score.rhythm_stability >= 0.5f) {
          config.range_offset = 0;
          config.range_width = 12;
          config.velocity_ratio = 0.75f * aux_profile.velocity_scale;
          config.density_ratio = 1.0f * aux_profile.density_scale;

          auto unison_notes = generateUnison(ctx, config, harmony, rng);
          for (const auto& note : unison_notes) {
            all_notes.push_back(note);
          }
          continue;
        }
        // Rhythm unstable: fall back to MelodicHook (keeps a rhythmic aux
        // presence; EmotionalPad here left choruses at ~1 note/bar vs the
        // 3+ notes/bar aux lines in idol references)
        config.function = AuxFunction::MelodicHook;
      }

      if (config.function == AuxFunction::EmotionalPad ||
          config.function == AuxFunction::SustainPad) {
        config.range_offset = -12;
        config.range_width = 12;
        config.velocity_ratio = 0.6f * aux_profile.velocity_scale;
        config.density_ratio = 0.8f * aux_profile.density_scale;
      } else {
        // Rhythmic chorus functions (GrooveAccent, PulseLoop, MelodicHook, etc.)
        // Choruses are the energy peak: push aux density up toward the 3-4
        // notes/bar of reference idol counter-melodies.
        config.range_offset = -6;
        config.range_width = 12;
        config.velocity_ratio = 0.75f * aux_profile.velocity_scale;
        config.density_ratio = kChorusRhythmicAuxDensity * aux_profile.density_scale;
      }
    } else if (section.type == SectionType::Interlude &&
               !hasTrack(section.activeTracksAtBar(0), TrackMask::Aux)) {
      // A scheduled instrumental entrance needs a line that can play before
      // the singer enters. Vocal doubles and phrase answers can be silent here.
      uint8_t bar = 1;
      while (bar < section.bars && !hasTrack(section.activeTracksAtBar(bar), TrackMask::Aux)) {
        ++bar;
      }
      if (bar == section.bars) continue;
      ctx.section_start += bar * TICKS_PER_BAR;
      ctx.chord_degree = harmony.getChordDegreeAt(ctx.section_start);
      config.function = AuxFunction::MelodicHook;
      config.velocity_ratio *= aux_profile.velocity_scale;
      config.density_ratio *= aux_profile.density_scale;
    } else if (aux_count > 0) {
      // Other sections: Use default aux config with blueprint scaling
      config = aux_configs[0];
      config.velocity_ratio *= aux_profile.velocity_scale;
      config.density_ratio *= aux_profile.density_scale;
    } else {
      // No aux config available, skip
      continue;
    }

    // Generate aux for this section
    MidiTrack section_aux = generate(config, ctx, harmony, rng, /*register_to_harmony=*/false);

    // Add notes to collected notes
    for (const auto& note : section_aux.notes()) {
      all_notes.push_back(note);
    }
  }

  // Unison deliberately follows vocal expression, including passing tones.
  // Keep those exact doubles out of the generic chord-tone/collision cleanup;
  // they are emitted with the same exception below.
  std::vector<NoteEvent> vocal_doubles;
  std::vector<NoteEvent> processed_notes;
  vocal_doubles.reserve(all_notes.size());
  processed_notes.reserve(all_notes.size());
  for (const auto& note : all_notes) {
    if (isVocalUnisonDouble(note, vocal_track)) {
      vocal_doubles.push_back(note);
    } else {
      processed_notes.push_back(note);
    }
  }

  postProcessNotes(processed_notes, harmony);
  all_notes = std::move(processed_notes);
  all_notes.insert(all_notes.end(), vocal_doubles.begin(), vocal_doubles.end());

  // Sort notes by start tick for monotony tracking
  NoteTimeline::sortByStartTick(all_notes);

  // Add to output track with monotony tracking and collision detection
  // Track actual output pitches (after collision avoidance) for accurate monotony detection
  uint8_t actual_last_pitch = 0;
  int actual_consecutive_count = 0;
  Tick previous_onset = 0;
  bool has_previous_onset = false;

  // Voices this track has already written, so a later one can be asked about
  // them. Aux is not one line: a counter-melody and a doubling that sits a few
  // ticks off the beat are both written here, so its own voices overlap without
  // sharing an onset -- and the consonance check below is asked about every
  // track except this one.
  struct PlacedVoice {
    Tick start;
    Tick end;
    uint8_t pitch;
  };
  std::vector<PlacedVoice> placed_voices;
  placed_voices.reserve(all_notes.size());

  for (const auto& note : all_notes) {
    const bool is_vocal_double = isVocalUnisonDouble(note, vocal_track);
    // Notes that begin together are voices of one chord, not steps along a
    // line. Monotony and leap describe a line, so measuring an inner voice
    // against the voice under it moves the voice off the harmony and the
    // chord-tone guard below then drops it, leaving a pad sounding as a
    // single pitch.
    const bool is_chord_voice = has_previous_onset && note.start_tick == previous_onset;
    has_previous_onset = true;
    previous_onset = note.start_tick;
    // Get the sounding chord for potential pitch variation
    ChordToneHelper note_chord = chordToneHelperAt(harmony, note.start_tick);

    // Per-onset vocal ceiling: the section-level aux_vocal_ceiling is derived
    // from the vocal's HIGHEST pitch, so the monotony tracker below could
    // still raise a pitch above a locally lower vocal note (register
    // crossing). Cap at the lowest vocal pitch overlapping this note's span,
    // mirroring resolveAuxPitch and the Motif per-onset ceiling.
    uint8_t note_ceiling = aux_vocal_ceiling;
    {
      uint8_t local_vocal_low = harmony.getLowestPitchForTrackInRange(
          note.start_tick, note.start_tick + note.duration, TrackRole::Vocal);
      if (local_vocal_low > 0) {
        note_ceiling = std::min(note_ceiling, std::max(local_vocal_low, AUX_LOW));
      }
    }

    // Use PitchMonotonyTracker to suggest initial pitch based on desired pitch
    PitchMonotonyTracker temp_tracker(/*enable_leap_guard=*/true);
    temp_tracker.last_pitch = actual_last_pitch;
    temp_tracker.consecutive_count = actual_consecutive_count;
    uint8_t suggested_pitch =
        (is_vocal_double || is_chord_voice)
            ? note.note
            : temp_tracker.trackAndSuggest(note.note, AUX_LOW, note_ceiling, &note_chord);

    NoteOptions opts;
    opts.start = note.start_tick;
    opts.duration = note.duration;
    opts.desired_pitch = suggested_pitch;
    opts.velocity = note.velocity;

    // Energy-linked velocity floor to ensure audibility
    SectionEnergy note_energy = SectionEnergy::Medium;
    for (const auto& sec : *song_ctx.sections) {
      if (note.start_tick >= sec.start_tick && note.start_tick < sec.endTick()) {
        note_energy = sec.energy;
        break;
      }
    }
    uint8_t vel_floor =
        static_cast<uint8_t>(std::clamp(30 + static_cast<int>(note_energy) * 5, 30, 45));
    if (opts.velocity < vel_floor) {
      opts.velocity = vel_floor;
    }

    opts.role = TrackRole::Aux;
    opts.preference =
        is_vocal_double ? PitchPreference::NoCollisionCheck : PitchPreference::PreferChordTones;
    opts.range_low = is_vocal_double ? 0 : AUX_LOW;
    opts.range_high = is_vocal_double ? 127 : note_ceiling;
    opts.source = NoteSource::Aux;
    opts.chord_boundary =
        is_vocal_double ? ChordBoundaryPolicy::None : AuxGenerator::kChordBoundary;
    // Record original pitch for provenance (before monotony tracker adjustment)
    opts.original_pitch = note.note;
    // Pass monotony info so collision avoidance also avoids consecutive same pitch
    opts.prev_pitch = is_chord_voice ? 0 : actual_last_pitch;
    opts.consecutive_same_count = is_chord_voice ? 0 : actual_consecutive_count;

    // Prevent harmony registration for notes that may be skipped by
    // the leap guard.  We defer registration until after the check.
    opts.register_to_harmony = false;
    auto result = createNoteWithResult(harmony, opts);
    if (result.note) {
      // Final leap guard: if collision avoidance pushed the pitch beyond the
      // max-leap constraint, skip this note instead of introducing a jarring
      // jump (e.g. 20+ semitones at a section boundary).  Aux notes are
      // non-essential, so dropping one is preferable to a large leap.
      if (!is_vocal_double && !is_chord_voice && actual_last_pitch > 0) {
        int final_leap =
            std::abs(static_cast<int>(result.final_pitch) - static_cast<int>(actual_last_pitch));
        if (final_leap > kMaxLeapSemitones) {
          continue;  // Skip this note
        }
      }

      // Defensive guard: if collision avoidance MOVED the pitch to a
      // non-chord-tone (all chord tones were occupied), skip the note.
      // Aux is non-essential so silence is preferable to dissonance.
      // Generator-chosen pitches that survived unchanged are kept as-is:
      // functions like Unison deliberately double the vocal (incl. passing
      // tones), and dropping those notes guts the aux line's density.
      if (!is_vocal_double && result.final_pitch != note.note) {
        int fpc = result.final_pitch % 12;
        ChordTones fct = harmony.getChordTonesAt(note.start_tick);
        bool final_is_chord_tone = false;
        for (uint8_t ci = 0; ci < fct.count; ++ci) {
          if (fct.pitch_classes[ci] == fpc) {
            final_is_chord_tone = true;
            break;
          }
        }
        if (!final_is_chord_tone) {
          continue;
        }
      }

      // A voice of this same track sounding a semitone away is a clash the
      // check above cannot see, because it is asked about every track but this
      // one. The exemption a vocal double carries is from the chord-tone and
      // collision rules, so that it can follow the vocal's passing tones; it is
      // not licence to sound against another aux voice, which is not following
      // the vocal at all. Dropping the later note states the rule the two
      // guards above already state for this track: an aux note is optional, and
      // silence beats a clash.
      //
      // The doubling offset is what makes the duration half of the question
      // load-bearing here. Two consecutive melody notes a semitone apart do not
      // overlap, but their doubles are placed a few ticks either side of the
      // beat, so the earlier one can run a fraction of a beat into the later.
      // That is the smear a doubling is made of, not two voices held together,
      // and the same duration-aware rule every other gate uses says so.
      {
        const Tick note_end = opts.start + result.note->duration;
        const ChordTones voicing = harmony.getChordTonesAt(opts.start);
        bool clusters = false;
        for (const auto& placed : placed_voices) {
          if (placed.start >= note_end || placed.end <= opts.start) continue;
          if (!isVoicingCluster(result.final_pitch, placed.pitch, voicing)) continue;
          const Tick overlap_start = std::max(opts.start, placed.start);
          const Tick overlap = std::min(note_end, placed.end) - overlap_start;
          const int semitones =
              std::abs(static_cast<int>(result.final_pitch) - static_cast<int>(placed.pitch));
          if (isToleratedPassingTone(semitones, overlap, result.final_pitch, placed.pitch,
                                     overlap_start, TrackRole::Aux, TrackRole::Aux)) {
            continue;
          }
          clusters = true;
          break;
        }
        if (clusters) continue;
        placed_voices.push_back({opts.start, note_end, result.final_pitch});
      }

      // Register to harmony now that the note passed all guards
      harmony.registerNote(opts.start, result.note->duration, result.final_pitch, opts.role);

      track.addNote(*result.note);
      // An inner chord voice must not become the line's last pitch, or the next
      // onset is measured against the top of the chord instead of its root.
      if (is_chord_voice) continue;
      // Update monotony tracking with actual output pitch
      uint8_t actual_pitch = result.final_pitch;
      if (actual_pitch == actual_last_pitch) {
        actual_consecutive_count++;
      } else {
        actual_consecutive_count = 1;
        actual_last_pitch = actual_pitch;
      }
    }
  }
}

void AuxGenerator::resolvePitchClashes(std::vector<NoteEvent>& notes, IHarmonyContext& harmony) {
  // Try to fix any remaining clashes with other harmonic tracks (Bass, Chord, etc.)
  // If no safe pitch can be found, keep the original pitch and let createNoteAndAdd handle it
  for (auto& note : notes) {
    Tick note_end = note.start_tick + note.duration;

    // Check if this note clashes with other tracks
    if (!harmony.isConsonantWithOtherTracks(note.note, note.start_tick, note.duration,
                                            TrackRole::Aux)) {
      // Check if note crosses a chord boundary - need to consider both chords
      Tick chord_change = harmony.getNextChordChangeTick(note.start_tick);
      bool crosses_chord =
          (chord_change > 0 && chord_change > note.start_tick && chord_change < note_end);

      // Get chord tones - if crosses chord, need tones that work in both
      auto start_chord_tones = harmony.getChordTonesAt(note.start_tick);
      std::vector<int> valid_tones;

      if (crosses_chord) {
        // Find tones that are chord tones in BOTH chords
        auto end_chord_tones = harmony.getChordTonesAt(chord_change);
        for (int tone : start_chord_tones) {
          if (std::find(end_chord_tones.begin(), end_chord_tones.end(), tone) !=
              end_chord_tones.end()) {
            valid_tones.push_back(tone);
          }
        }
        // If no common tones, use start chord tones and trim note
        if (valid_tones.empty()) {
          valid_tones.assign(start_chord_tones.begin(), start_chord_tones.end());
          // Trim note to before chord change
          if (chord_change - note.start_tick >= kMinNoteDuration) {
            note.duration = chord_change - note.start_tick - 10;
          }
        }
      } else {
        valid_tones.assign(start_chord_tones.begin(), start_chord_tones.end());
      }

      int octave = note.note / 12;
      int best_pitch = -1;
      int best_dist = 100;

      for (int tone : valid_tones) {
        for (int oct_offset = -1; oct_offset <= 1; ++oct_offset) {
          int candidate = (octave + oct_offset) * 12 + tone;
          if (candidate < static_cast<int>(AUX_LOW) || candidate > static_cast<int>(AUX_HIGH)) {
            continue;
          }

          // Check if this candidate is safe (use trimmed duration if applicable)
          if (harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(candidate), note.start_tick,
                                                 note.duration, TrackRole::Aux)) {
            int dist = std::abs(candidate - static_cast<int>(note.note));
            if (dist < best_dist) {
              best_dist = dist;
              best_pitch = candidate;
            }
          }
        }
      }

      if (best_pitch >= 0) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t old_pitch = note.note;
#endif
        note.note = static_cast<uint8_t>(best_pitch);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (old_pitch != note.note) {
          note.prov_original_pitch = old_pitch;
          note.addTransformStep(TransformStepType::CollisionAvoid, old_pitch, note.note, 0, 0);
        }
#endif
      }
      // If no safe pitch found, keep the original pitch
      // createNoteAndAdd will handle final collision resolution
    }
  }
}

void AuxGenerator::postProcessNotes(std::vector<NoteEvent>& notes, IHarmonyContext& harmony) {
  resolvePitchClashes(notes, harmony);
  deisolateNotes(notes, harmony);
}

void AuxGenerator::deisolateNotes(std::vector<NoteEvent>& notes, IHarmonyContext& harmony) {
  if (notes.size() < 1) return;

  // Work on a start-sorted copy of indices so neighbour gaps are accurate even
  // though `notes` may have been appended out of order by call-and-response.
  NoteTimeline::sortByStartTick(notes);

  // A note is "isolated" when both the preceding and following onsets are more
  // than one bar away (matches the analyzer's 1-bar-silence-both-sides rule).
  constexpr Tick kIsolationGap = TICKS_PER_BAR;

  std::vector<NoteEvent> companions;
  for (size_t i = 0; i < notes.size(); ++i) {
    Tick start = notes[i].start_tick;
    bool left_gap = (i == 0) || (start - notes[i - 1].start_tick > kIsolationGap);
    bool right_gap = (i + 1 == notes.size()) || (notes[i + 1].start_tick - start > kIsolationGap);
    if (!(left_gap && right_gap)) continue;

    // Place a companion a quarter-note after the isolated note (same bar), on a
    // chord tone near the isolated pitch so the pair forms a small gesture.
    Tick companion_start = start + TICK_QUARTER;
    // Keep companion inside the isolated note's bar to avoid leaking into a
    // potentially masked-off neighbouring section.
    Tick bar_end = (start / TICKS_PER_BAR + 1) * TICKS_PER_BAR;
    if (companion_start >= bar_end) {
      // Note sits late in the bar: place the companion just before it instead.
      companion_start = start - TICK_QUARTER;
      if (companion_start < (start / TICKS_PER_BAR) * TICKS_PER_BAR) continue;
    }

    int companion_pitch =
        harmony.snapToNearestChordTone(static_cast<int>(notes[i].note) - 2, companion_start);
    companion_pitch =
        std::clamp(companion_pitch, static_cast<int>(AUX_LOW), static_cast<int>(AUX_HIGH));

    uint8_t companion_pitch_safe =
        resolveAuxPitch(static_cast<uint8_t>(companion_pitch), companion_start, TICK_EIGHTH,
                        nullptr, harmony, AUX_LOW, AUX_HIGH, /*dissonance_tolerance=*/0.0f);

    NoteEvent companion;
    companion.start_tick = companion_start;
    companion.duration = TICK_EIGHTH;
    companion.note = companion_pitch_safe;
    companion.velocity = static_cast<uint8_t>(notes[i].velocity * 0.85f);
    companions.push_back(companion);
  }

  for (const auto& c : companions) {
    notes.push_back(c);
  }
  NoteTimeline::sortByStartTick(notes);
}

std::array<bool, 8> AuxGenerator::rollPulseLoopMask(std::mt19937& rng, float density) {
  std::array<bool, 8> mask{};
  int active_slots = 0;
  for (auto& slot : mask) {
    slot = rng_util::rollProbability(rng, density);
    if (slot) ++active_slots;
  }
  if (active_slots < 2) {
    mask[0] = mask[4] = true;  // Guarantee a minimal half-note pulse
  }
  return mask;
}

AuxGenerator::GrooveAccentMask AuxGenerator::rollGrooveAccentMask(std::mt19937& rng,
                                                                  float density) {
  GrooveAccentMask mask{};
  const float fill_probability = std::clamp(density * 0.85f, 0.0f, 0.9f);
  mask.beat2 = rng_util::rollProbability(rng, density);
  mask.beat4 = rng_util::rollProbability(rng, density);
  for (auto& fill : mask.fills) {
    fill = rng_util::rollProbability(rng, fill_probability);
  }
  if (!mask.beat2 && !mask.beat4) {
    mask.beat2 = mask.beat4 = true;  // GrooveAccent without a backbeat is empty
  }
  return mask;
}

std::vector<NoteEvent> AuxGenerator::generatePulseLoop(const AuxContext& ctx,
                                                       const AuxConfig& config,
                                                       const IHarmonyContext& harmony,
                                                       std::mt19937& rng) {
  std::vector<NoteEvent> result;

  // A1: Get function meta for dissonance tolerance
  const auto& meta = getAuxFunctionMeta(AuxFunction::PulseLoop);

  uint8_t aux_low, aux_high;
  calculateAuxRange(config, ctx.main_tessitura, aux_low, aux_high);

  // Get chord tones for the section
  ChordTones ct = harmony.getChordTonesAt(ctx.section_start);
  if (ct.count == 0) return result;

  // Create a short repeating pattern (2-4 notes)
  int pattern_length = rng_util::rollRange(rng, 2, 4);

  // Build pattern pitches from chord tones.  Each chord tone is octave-shifted
  // INTO [aux_low, aux_high] rather than dropped when it falls below the floor;
  // otherwise low chord tones (e.g. C3/E3 under an aux_low of G3) vanish and the
  // pattern collapses onto a single repeated pitch (monotone aux runs).
  std::vector<uint8_t> pattern_pitches;
  int base_octave = aux_low / 12;

  // The length limits how many tones the pattern keeps, not which ones are
  // tried: a narrow window may hold only the fifth.
  for (int i = 0;
       i < static_cast<int>(ct.count) && static_cast<int>(pattern_pitches.size()) < pattern_length;
       ++i) {
    int pc = ct.pitch_classes[i];
    if (pc < 0) continue;
    int pitch = base_octave * 12 + pc;
    while (pitch < aux_low) pitch += 12;
    while (pitch > aux_high) pitch -= 12;
    if (pitch >= aux_low && pitch <= aux_high) {
      pattern_pitches.push_back(static_cast<uint8_t>(pitch));
    }
  }

  // De-duplicate while preserving order so a 3-note pattern stays 3 distinct
  // pitches (different octaves of the same pc may have folded together).
  std::vector<uint8_t> unique_pitches;
  for (uint8_t p : pattern_pitches) {
    if (std::find(unique_pitches.begin(), unique_pitches.end(), p) == unique_pitches.end()) {
      unique_pitches.push_back(p);
    }
  }
  pattern_pitches = unique_pitches;

  if (pattern_pitches.empty()) return result;

  // Calculate velocity
  uint8_t velocity = vel::scale(ctx.base_velocity, config.velocity_ratio);

  // Repeat pattern throughout section
  Tick note_duration = TICK_EIGHTH;
  Tick current_tick = ctx.section_start;
  size_t pattern_idx = 0;

  // A pulse loop must actually loop: rolling every 8th slot independently
  // reads as random onsets (repeat_cell_consistency 0.17 vs RhythmSync
  // reference 0.625-0.742). Roll a one-bar slot mask once per SONG and repeat
  // it verbatim across sections; density_ratio still controls bar fullness.
  if (!pulse_loop_mask_) {
    pulse_loop_mask_ = rollPulseLoopMask(rng, config.density_ratio * meta.base_density);
  }
  const std::array<bool, 8>& slot_mask = *pulse_loop_mask_;

  // Breathing slots: the last active slot drops on 1 bar in 4 and the first
  // active slot on 1 bar in 8, so the loop breathes and
  // repeat_cell_consistency stays inside the reference band (0.625-0.742)
  // rather than saturating at 1.0.
  int last_active_slot = -1;
  int first_active_slot = -1;
  for (int i = 0; i < 8; ++i) {
    if (slot_mask[i]) {
      if (first_active_slot < 0) first_active_slot = i;
      last_active_slot = i;
    }
  }

  while (current_tick < ctx.section_end) {
    // A2: Apply density ratio (EventProbability behavior, per-bar loop mask)
    int slot = static_cast<int>((current_tick % TICKS_PER_BAR) / TICK_EIGHTH);
    if (!slot_mask[slot]) {
      current_tick += note_duration;
      continue;
    }
    if (slot == last_active_slot || slot == first_active_slot) {
      Tick bar_idx = (current_tick - ctx.section_start) / TICKS_PER_BAR;
      bool drop_last = (slot == last_active_slot && bar_idx % 4 == 3);
      bool drop_first =
          (slot == first_active_slot && last_active_slot != first_active_slot && bar_idx % 8 == 1);
      if (drop_last || drop_first) {
        current_tick += note_duration;
        continue;
      }
    }

    // Keep the rhythm cell, but map its chord-tone contour to the chord that
    // is active at this onset. A section may span multiple harmony changes.
    uint8_t pitch = static_cast<uint8_t>(harmony.snapToNearestChordTone(
        pattern_pitches[pattern_idx % pattern_pitches.size()], current_tick));

    // A7: Check for collision with function-specific tolerance
    pitch = resolveAuxPitch(pitch, current_tick, note_duration, ctx.main_melody, harmony, aux_low,
                            aux_high, meta.dissonance_tolerance);

    result.push_back({current_tick, note_duration, pitch, velocity});

    current_tick += note_duration;
    pattern_idx++;
  }

  // Call-and-response: accent the existing loop note nearest each vocal rest.
  // Adding separate response notes (even snapped onto loop slots) duplicates
  // onset positions, which reads as a different bar cell in repeat-cell
  // metrics and breaks the loop identity RhythmSync references hold. A
  // velocity accent gives the same conversational lift without extra onsets.
  if (ctx.rest_positions != nullptr && !ctx.rest_positions->empty()) {
    constexpr float kResponseProbability = 0.72f;
    for (const Tick& rest_start : *ctx.rest_positions) {
      Tick snapped = ((rest_start + TICK_EIGHTH / 2) / TICK_EIGHTH) * TICK_EIGHTH;
      if (snapped < ctx.section_start || snapped >= ctx.section_end) {
        continue;
      }
      if (!rng_util::rollProbability(rng, kResponseProbability)) {
        continue;
      }
      for (auto& note : result) {
        if (note.start_tick == snapped) {
          note.velocity = static_cast<uint8_t>(
              std::min<int>(static_cast<int>(static_cast<float>(note.velocity) * 1.18f), 127));
          break;
        }
      }
    }
  }

  return result;
}

std::vector<NoteEvent> AuxGenerator::generateGrooveAccent(const AuxContext& ctx,
                                                          const AuxConfig& config,
                                                          const IHarmonyContext& harmony,
                                                          std::mt19937& rng) {
  std::vector<NoteEvent> result;

  // A1: Get function meta
  const auto& meta = getAuxFunctionMeta(AuxFunction::GrooveAccent);

  uint8_t aux_low, aux_high;
  calculateAuxRange(config, ctx.main_tessitura, aux_low, aux_high);

  uint8_t velocity = vel::scale(ctx.base_velocity, config.velocity_ratio);

  int octave = aux_low / 12;
  auto chordTonePitchAt = [&](Tick tick, uint8_t tone_index, bool raise_octave = false) {
    ChordTones ct = harmony.getChordTonesAt(tick);
    if (ct.count == 0) return std::optional<uint8_t>{};
    int pc = ct.pitch_classes[tone_index % ct.count];
    int pitch = (octave + (raise_octave ? 1 : 0)) * 12 + pc;
    while (pitch < aux_low) pitch += 12;
    while (pitch > aux_high) pitch -= 12;
    if (pitch < aux_low || pitch > aux_high) return std::optional<uint8_t>{};
    return std::optional<uint8_t>{static_cast<uint8_t>(pitch)};
  };

  // Offbeat ("and") groove fills thicken the backbeat into a counter-melodic
  // line.  GrooveAccent on its own only fires beats 2 & 4 (max 2 notes/bar),
  // which left RhythmSync choruses far below the 3-4 notes/bar density of
  // reference idol aux lines.  We add 8th-note offbeats gated on density so the
  // groove keeps its backbeat identity while reaching countermelody density.
  uint8_t fill_velocity = static_cast<uint8_t>(velocity * 0.82f);

  // Loop-once principle (same as PulseLoop): roll the backbeat presence and
  // the offbeat fill mask once per SONG, then repeat the resulting one-bar
  // groove cell verbatim across sections. Per-bar re-rolls read as random
  // onsets instead of a groove (repeat_cell_consistency far below RhythmSync
  // references).
  if (!groove_accent_mask_) {
    groove_accent_mask_ = rollGrooveAccentMask(rng, config.density_ratio * meta.base_density);
  }
  bool beat2_on = groove_accent_mask_->beat2;
  bool beat4_on = groove_accent_mask_->beat4;
  const std::array<bool, 4>& fill_mask = groove_accent_mask_->fills;

  // A5: Place accents on beat 2 and 4 (backbeat)
  // Future: Could vary based on VocalGrooveFeel from params
  Tick bar_length = TICKS_PER_BAR;
  Tick current_bar = (ctx.section_start / bar_length) * bar_length;

  while (current_bar < ctx.section_end) {
    // Beat 2
    Tick beat2 = current_bar + TICKS_PER_BEAT;
    if (beat2_on && beat2 >= ctx.section_start && beat2 < ctx.section_end) {
      // A7: Use function-specific dissonance tolerance (very low for accents)
      auto desired = chordTonePitchAt(beat2, 0);
      if (desired) {
        uint8_t pitch = resolveAuxPitch(*desired, beat2, TICK_EIGHTH, ctx.main_melody, harmony,
                                        aux_low, aux_high, meta.dissonance_tolerance);
        result.push_back({beat2, TICK_EIGHTH, pitch, velocity});
      }
    }

    // Beat 4
    Tick beat4 = current_bar + TICKS_PER_BEAT * 3;
    if (beat4_on && beat4 >= ctx.section_start && beat4 < ctx.section_end) {
      auto desired = chordTonePitchAt(beat4, 0);
      if (desired) {
        uint8_t pitch = resolveAuxPitch(*desired, beat4, TICK_EIGHTH, ctx.main_melody, harmony,
                                        aux_low, aux_high, meta.dissonance_tolerance);
        result.push_back({beat4, TICK_EIGHTH, pitch, velocity});
      }
    }

    // Offbeat fills on the "and" of every beat (5th for melodic contrast).
    // These soften the gap between backbeats so the line reads as a groove
    // rather than two isolated hits per bar.
    for (int beat = 0; beat < 4; ++beat) {
      Tick offbeat = current_bar + beat * TICKS_PER_BEAT + TICK_EIGHTH;
      if (offbeat < ctx.section_start || offbeat >= ctx.section_end) continue;
      if (!fill_mask[beat]) continue;

      auto desired = chordTonePitchAt(offbeat, static_cast<uint8_t>(beat == 0 ? 2 : 1), beat == 2);
      if (!desired) continue;
      uint8_t pitch = resolveAuxPitch(*desired, offbeat, TICK_EIGHTH, ctx.main_melody, harmony,
                                      aux_low, aux_high, meta.dissonance_tolerance);
      result.push_back({offbeat, TICK_EIGHTH, pitch, fill_velocity});
    }

    current_bar += bar_length;
  }

  // Call-and-response: Add accent notes at vocal rest positions (50% probability)
  // Creates rhythmic conversation during vocal pauses
  if (ctx.rest_positions != nullptr && !ctx.rest_positions->empty()) {
    constexpr float kAccentProbability = 0.65f;
    uint8_t accent_velocity =
        static_cast<uint8_t>(std::min(static_cast<int>(velocity * 1.15f), 127));  // Accented

    for (const Tick& rest_start : *ctx.rest_positions) {
      if (rest_start < ctx.section_start || rest_start >= ctx.section_end) {
        continue;
      }

      // 50% chance to add an accent at this rest position
      if (!rng_util::rollProbability(rng, kAccentProbability)) {
        continue;
      }

      // Get chord tones at this specific tick
      ChordTones rest_ct = harmony.getChordTonesAt(rest_start);
      if (rest_ct.count == 0) continue;

      // Use root for strong accent
      int pc = rest_ct.pitch_classes[0];
      if (pc < 0) continue;

      uint8_t accent_pitch = static_cast<uint8_t>(octave * 12 + pc);
      accent_pitch = std::clamp(accent_pitch, aux_low, aux_high);

      // Check for safety
      accent_pitch = resolveAuxPitch(accent_pitch, rest_start, TICK_EIGHTH, ctx.main_melody,
                                     harmony, aux_low, aux_high, meta.dissonance_tolerance);

      result.push_back({rest_start, TICK_EIGHTH, accent_pitch, accent_velocity});
    }
  }

  return result;
}

// ============================================================================
// Derivability Analysis
// ============================================================================

namespace {

// Analyze how consistent note durations are.
// Low variance in duration = high stability score.
float analyzeRhythmStability(const std::vector<NoteEvent>& notes) {
  std::vector<Tick> durations;
  durations.reserve(notes.size());
  for (const auto& note : notes) {
    durations.push_back(note.duration);
  }

  // Calculate duration variance
  Tick sum = 0;
  for (Tick d : durations) {
    sum += d;
  }
  Tick mean = sum / static_cast<Tick>(durations.size());

  float variance = 0.0f;
  for (Tick d : durations) {
    float diff = static_cast<float>(d - mean);
    variance += diff * diff;
  }
  variance /= static_cast<float>(durations.size());

  // Normalize: low variance = high stability
  // Typical duration ~240 ticks (eighth note), variance up to 60000
  float normalized_variance = variance / 60000.0f;
  return std::max(0.0f, 1.0f - normalized_variance);
}

// Analyze how clear the melodic direction is.
// Few direction changes or many consistent directions = high clarity.
float analyzeContourClarity(const std::vector<NoteEvent>& notes) {
  int direction_changes = 0;
  int consistent_direction = 0;
  int prev_direction = 0;

  for (size_t i = 1; i < notes.size(); ++i) {
    int diff = static_cast<int>(notes[i].note) - static_cast<int>(notes[i - 1].note);
    int direction = (diff > 0) ? 1 : (diff < 0) ? -1 : 0;

    if (direction != 0) {
      if (prev_direction != 0 && direction != prev_direction) {
        direction_changes++;
      } else if (prev_direction != 0 && direction == prev_direction) {
        consistent_direction++;
      }
      prev_direction = direction;
    }
  }

  // Clear contour: few direction changes, or many consistent directions
  float total_movements = static_cast<float>(direction_changes + consistent_direction);
  if (total_movements > 0) {
    float consistency_ratio = static_cast<float>(consistent_direction) / total_movements;
    return 0.4f + consistency_ratio * 0.6f;
  }
  return 0.5f;
}

// Analyze how simple the pitch relationships are.
// More simple intervals (unison, 2nd, 3rd) = higher simplicity score.
float analyzePitchSimplicity(const std::vector<NoteEvent>& notes) {
  int simple_intervals = 0;   // unison, 2nd, 3rd
  int complex_intervals = 0;  // 4th and larger

  for (size_t i = 1; i < notes.size(); ++i) {
    int interval = std::abs(static_cast<int>(notes[i].note) - static_cast<int>(notes[i - 1].note));
    if (interval <= 4) {
      simple_intervals++;
    } else {
      complex_intervals++;
    }
  }

  float total = static_cast<float>(simple_intervals + complex_intervals);
  if (total > 0) {
    return static_cast<float>(simple_intervals) / total;
  }
  return 0.5f;
}

}  // namespace

DerivabilityScore analyzeDerivability(const std::vector<NoteEvent>& notes) {
  if (notes.size() < 4) {
    // Too few notes to analyze meaningfully
    return {0.5f, 0.5f, 0.5f};
  }

  return {analyzeRhythmStability(notes), analyzeContourClarity(notes),
          analyzePitchSimplicity(notes)};
}

}  // namespace midisketch
