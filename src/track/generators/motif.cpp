/**
 * @file motif.cpp
 * @brief Implementation of MotifGenerator.
 *
 * Background motif track generation with RhythmSync/RhythmLock coordination support.
 * Motif can act as "coordinate axis" in RhythmSync paradigm with Locked policy.
 */

#include "track/generators/motif.h"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <vector>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/motif.h"
#include "core/motif_types.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/pitch_monotony_tracker.h"
#include "core/pitch_utils.h"
#include "core/production_blueprint.h"
#include "core/rng_util.h"
#include "core/section_utils.h"
#include "core/song.h"
#include "core/sustain_trimmer.h"
#include "core/timing_constants.h"
#include "track/motif/motif_rhythm.h"
#include "track/motif/motif_vocal_coordination.h"

namespace midisketch {

// =============================================================================
// RiffPolicy Cache for Locked/Evolving modes
// =============================================================================

/// Cache for RiffPolicy::Locked and RiffPolicy::Evolving modes.
/// Stores the pattern from the first valid section to reuse across sections.
struct MotifRiffCache {
  std::vector<NoteEvent> pattern;
  std::vector<NoteEvent> original_pattern;
  bool cached = false;
};

// =============================================================================
// M1: ScaleType Support - Convert scale type to interval array
// =============================================================================

// Internal implementation details for motif track generation.
namespace motif_detail {

// Scale interval arrays and getScaleIntervals() are now in pitch_utils.h.

// M1: Determine appropriate scale type based on chord quality and mood
ScaleType selectScaleType(bool is_minor, Mood mood) {
  if (is_minor) {
    switch (mood) {
      case Mood::Dramatic:
      case Mood::DarkPop:
        return ScaleType::HarmonicMinor;
      case Mood::Chill:
      case Mood::CityPop:
        return ScaleType::Dorian;
      default:
        return ScaleType::NaturalMinor;
    }
  } else {
    switch (mood) {
      case Mood::Synthwave:
      case Mood::FutureBass:
        return ScaleType::Mixolydian;
      default:
        return ScaleType::Major;
    }
  }
}

// degreeToPitch() is now in pitch_utils.h.

// Adjust pitch to avoid dissonance by resolving to nearest chord tone.
// The avoid-note rule is stated in terms of the degree and cannot see an
// alteration the timeline registered, so the tone a secondary dominant or a
// suspension replaced passes it untouched; `helper` is what knows the chord is
// spelled otherwise here.
int adjustForChord(int pitch, uint8_t chord_root, bool is_minor, int8_t chord_degree,
                   const ChordToneHelper& helper) {
  if (!isAvoidNoteWithContext(pitch, chord_root, is_minor, chord_degree) &&
      !helper.contradictsAlteration(pitch % 12)) {
    return pitch;
  }
  return helper.nearestChordTone(static_cast<uint8_t>(std::clamp(pitch, 0, 127)));
}

// Snap pitch to a safe scale tone using ChordToneHelper.
// Diatonic-ness is what earns a pitch the right to stay here, and over an
// altered chord the tone the chord moved away from is the diatonic one, so it
// has to be excluded by name rather than by that test.
int snapToSafeScaleTone(int pitch, uint8_t chord_root, bool is_minor, int8_t chord_degree,
                        float melodic_freedom, std::mt19937& rng, const ChordToneHelper& helper) {
  uint8_t clamped = static_cast<uint8_t>(std::clamp(pitch, 0, 127));

  if (isDiatonic(pitch) && !isAvoidNoteWithContext(pitch, chord_root, is_minor, chord_degree) &&
      !helper.contradictsAlteration(pitch % 12)) {
    // Passing tone: diatonic but not a chord tone
    if (!helper.isChordTone(clamped)) {
      if (rng_util::rollProbability(rng, melodic_freedom)) {
        return pitch;
      }
    } else {
      return pitch;
    }
  }

  return helper.nearestChordTone(clamped);
}

// Adjust pitch to nearest diatonic scale tone
int adjustToDiatonic(int pitch) {
  if (isDiatonic(pitch)) {
    return pitch;
  }
  int pitch_class = ((pitch % 12) + 12) % 12;
  int adjustment = 0;
  switch (pitch_class) {
    case 1:
      adjustment = -1;
      break;
    case 3:
      adjustment = -1;
      break;
    case 6:
      adjustment = +1;
      break;
    case 8:
      adjustment = -1;
      break;
    case 10:
      adjustment = -1;
      break;
  }
  return pitch + adjustment;
}

// Adjust pitch to nearest diatonic scale tone, rounding toward range_center
// to distribute pitches more evenly across the range.
int adjustToDiatonicTowardCenter(int pitch, int range_center) {
  if (isDiatonic(pitch)) {
    return pitch;
  }
  // Try rounding toward center first, then away if result is not diatonic
  int toward_center = (pitch < range_center) ? pitch + 1 : pitch - 1;
  if (isDiatonic(toward_center)) {
    return toward_center;
  }
  // Toward-center wasn't diatonic, try the other direction
  int away_from_center = (pitch < range_center) ? pitch - 1 : pitch + 1;
  if (isDiatonic(away_from_center)) {
    return away_from_center;
  }
  // Fallback to original fixed-direction logic
  return adjustToDiatonic(pitch);
}

// Adjust pitch to nearest scale tone
int adjustPitchToScale(int pitch, uint8_t key_root, ScaleType scale) {
  const int* intervals = getScaleIntervals(scale);
  int pitch_class = ((pitch - static_cast<int>(key_root)) % 12 + 12) % 12;

  for (int i = 0; i < 7; ++i) {
    if (intervals[i] == pitch_class) {
      return pitch;
    }
  }

  int best_pitch = pitch;
  int best_dist = 12;

  for (int i = 0; i < 7; ++i) {
    int scale_pc = intervals[i];
    int dist1 = std::abs(scale_pc - pitch_class);
    int dist2 = 12 - dist1;
    int dist = std::min(dist1, dist2);

    if (dist < best_dist) {
      best_dist = dist;
      if (scale_pc > pitch_class) {
        if (scale_pc - pitch_class <= 6) {
          best_pitch = pitch + (scale_pc - pitch_class);
        } else {
          best_pitch = pitch - (12 - scale_pc + pitch_class);
        }
      } else {
        if (pitch_class - scale_pc <= 6) {
          best_pitch = pitch - (pitch_class - scale_pc);
        } else {
          best_pitch = pitch + (12 - pitch_class + scale_pc);
        }
      }
    }
  }

  return best_pitch;
}

// Generate pitch sequence with antecedent-consequent structure
std::vector<int> generatePitchSequence(uint8_t note_count, MotifMotion motion, std::mt19937& rng,
                                       int max_leap_degrees = 7, bool prefer_stepwise = false) {
  std::vector<int> degrees;

  // Guard: documented range is 3-8 notes. For degenerate counts (< 3) the
  // antecedent/consequent split below cannot produce a well-formed phrase
  // (it would always emit exactly 3 degrees regardless of note_count).
  // Return a minimal valid sequence sized to note_count so callers that index
  // by position do not over-read.
  //
  // Note on the historical "underflow" concern in the consequent loop
  // (`i < note_count - 1`): `note_count - 1` undergoes integer promotion to
  // int, so for note_count==0 it evaluates to -1 (not 255), and `i` is promoted
  // to int in the comparison. The loop is therefore safe even without this
  // guard, but we add the guard to make the contract explicit and avoid the
  // sloppy "always 3 degrees" behavior for note_count < 3.
  if (note_count < 3) {
    // Root, then alternate root/5th to fill the requested count.
    for (uint8_t idx = 0; idx < note_count; ++idx) {
      degrees.push_back((idx % 2 == 0) ? 0 : 4);
    }
    return degrees;
  }

  // Ostinato: static harmonic foundation. Earlier versions alternated
  // root / {5th, octave}, but the octave is the same pitch class as the root and
  // collapses to the root under the per-note vocal ceiling and the voice-limit
  // freeze re-quantization (see coordinator applyVoiceLimit). The result was long
  // runs of identical root pitches. Rotate through distinct scale degrees so the
  // ostinato keeps pitch-class variety even after downstream re-quantization,
  // while still anchoring on the root for harmonic stability.
  if (motion == MotifMotion::Ostinato) {
    // Pool of chord-tone degrees with distinct pitch classes (root, 3rd, 5th).
    // Octave (7) is intentionally excluded: it duplicates the root's pitch class.
    static constexpr int kOstinatoVariants[] = {4, 2, 4};  // 5th, 3rd, 5th
    int variant_cursor = rng_util::rollRange(rng, 0, 2);
    for (uint8_t idx = 0; idx < note_count; ++idx) {
      if (idx % 2 == 0) {
        degrees.push_back(0);  // Root anchor on strong subdivisions
      } else {
        degrees.push_back(kOstinatoVariants[variant_cursor % 3]);
        ++variant_cursor;
      }
    }
    return degrees;
  }

  auto constrainedStep = [max_leap_degrees, prefer_stepwise](int step) {
    // `prefer_stepwise` is a melodic contract, not merely a weaker leap
    // ceiling: retain only adjacent scale-degree motion.  The previous
    // two-degree allowance still produced frequent third/fourth jumps once
    // rendered to semitones, especially across the antecedent/consequent
    // boundary of lyrical (Ballad) motifs.
    int limit = prefer_stepwise ? std::min(1, max_leap_degrees) : max_leap_degrees;
    return std::clamp(step, -limit, limit);
  };

  uint8_t half = note_count / 2;

  degrees.push_back(0);
  int current = 0;

  for (uint8_t i = 1; i < half; ++i) {
    int step = 0;
    switch (motion) {
      case MotifMotion::Stepwise: {
        int limit = std::min(2, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, limit);
        if (step == 0) step = 1;
        break;
      }
      case MotifMotion::GentleLeap: {
        int limit = std::min(3, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, limit);
        if (step == 0) step = 1;
        break;
      }
      case MotifMotion::WideLeap: {
        int limit = std::min(5, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, limit);
        if (step == 0) step = (rng_util::rollRange(rng, -limit, limit) > 0) ? 2 : -2;
        break;
      }
      case MotifMotion::NarrowStep: {
        step = rng_util::rollRange(rng, -1, 1);
        if (step == 0) step = 1;
        break;
      }
      case MotifMotion::Disjunct: {
        int limit = std::min(6, max_leap_degrees);
        int magnitude = rng_util::rollRange(rng, 2, limit);
        step = rng_util::rollRange(rng, 0, 1) ? magnitude : -magnitude;
        break;
      }
      case MotifMotion::Ostinato:
        break;  // Handled by early return above
    }
    step = constrainedStep(step);
    current += step;
    current = std::clamp(current, -4, 7);
    degrees.push_back(current);
  }

  int question_endings[] = {1, 3};
  degrees.push_back(question_endings[rng_util::rollRange(rng, 0, 1)]);

  current = degrees.back();
  for (uint8_t i = half + 1; i < note_count - 1; ++i) {
    int step = 0;
    switch (motion) {
      case MotifMotion::Stepwise: {
        int limit = std::min(2, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, limit);
        if (step == 0) step = -1;
        break;
      }
      case MotifMotion::GentleLeap: {
        int limit = std::min(3, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, std::min(2, limit));
        if (step == 0) step = -1;
        break;
      }
      case MotifMotion::WideLeap: {
        int limit = std::min(4, max_leap_degrees);
        step = rng_util::rollRange(rng, -limit, std::min(3, limit));
        if (step == 0) step = -2;
        break;
      }
      case MotifMotion::NarrowStep: {
        step = rng_util::rollRange(rng, -1, 1);
        if (step == 0) step = -1;
        break;
      }
      case MotifMotion::Disjunct: {
        int limit = std::min(4, max_leap_degrees);
        int magnitude = rng_util::rollRange(rng, 1, limit);
        step = (rng_util::rollRange(rng, 0, 2) < 2) ? -magnitude : magnitude;
        break;
      }
      case MotifMotion::Ostinato:
        break;  // Handled by early return above
    }
    step = constrainedStep(step);
    current += step;
    current = std::clamp(current, -4, 7);
    degrees.push_back(current);
  }

  int answer_endings[] = {0, 2, 4};
  degrees.push_back(answer_endings[rng_util::rollRange(rng, 0, 2)]);

  return degrees;
}

}  // namespace motif_detail

// =============================================================================
// MotifGenerator Implementation
// =============================================================================

std::vector<NoteEvent> generateMotifPattern(const GeneratorParams& params, std::mt19937& rng) {
  const MotifParams& motif_params = params.motif;
  std::vector<NoteEvent> pattern;

  int key_offset = 0;
  uint8_t base_note = motif_params.register_high ? 67 : 60;

  // Determine whether to use template-based or legacy rhythm generation
  bool use_template = (motif_params.rhythm_template != MotifRhythmTemplate::None);

  std::vector<Tick> positions;
  uint8_t effective_note_count = motif_params.note_count;
  const motif_detail::MotifRhythmTemplateConfig* tmpl_config = nullptr;

  if (use_template) {
    tmpl_config = &motif_detail::getTemplateConfig(motif_params.rhythm_template);
    positions = motif_detail::generateRhythmPositionsFromTemplate(motif_params.rhythm_template);
    effective_note_count = tmpl_config->note_count;
  } else {
    positions = motif_detail::generateRhythmPositions(
        motif_params.rhythm_density, motif_params.length, motif_params.note_count, rng);
  }

  int max_leap_degrees = 7;
  bool prefer_stepwise = false;
  if (params.blueprint_ref != nullptr) {
    max_leap_degrees = (params.blueprint_ref->constraints.max_leap_semitones * 7 + 11) / 12;
    prefer_stepwise = params.blueprint_ref->constraints.prefer_stepwise;
  }

  // Clamp note_count to the documented 3-8 range before generating the pitch
  // sequence. Template configs already provide valid counts (>= 4), but the
  // legacy path forwards motif_params.note_count directly, which could in
  // principle be out of range.
  uint8_t clamped_note_count = static_cast<uint8_t>(std::clamp<int>(effective_note_count, 3, 16));
  std::vector<int> degrees = motif_detail::generatePitchSequence(
      clamped_note_count, motif_params.motion, rng, max_leap_degrees, prefer_stepwise);

  uint8_t base_velocity = motif_params.velocity_fixed ? 80 : 75;

  size_t pitch_idx = 0;
  for (size_t i = 0; i < positions.size(); ++i) {
    Tick pos = positions[i];
    int degree = degrees[pitch_idx % degrees.size()];
    int pitch = degreeToPitch(degree, base_note, key_offset);
    pitch = std::clamp(pitch, 36, 96);

    // Calculate note duration: fill gap with articulation margin
    Tick note_duration;
    if (i + 1 < positions.size()) {
      Tick gap = positions[i + 1] - pos;
      if (use_template && motif_params.rhythm_template == MotifRhythmTemplate::ChordPulseStabs) {
        note_duration = std::min(gap, static_cast<Tick>(TICK_SIXTEENTH));
      } else if (use_template &&
                 motif_params.rhythm_template == MotifRhythmTemplate::StraightSixteenth) {
        note_duration = gap;
      } else {
        note_duration = motif_detail::riffNoteDuration(gap);
      }
    } else {
      // Last note: fill to end of cycle with articulation. The cycle is as long
      // as the rhythm actually spans, which a template decides, not the
      // configured bar count.
      Tick cycle_length = motif_detail::motifCycleLength(pos, motif_params.length);
      Tick gap_to_end = cycle_length - pos;
      if (use_template && motif_params.rhythm_template == MotifRhythmTemplate::ChordPulseStabs) {
        note_duration = std::min(gap_to_end, static_cast<Tick>(TICK_SIXTEENTH));
      } else if (use_template &&
                 motif_params.rhythm_template == MotifRhythmTemplate::StraightSixteenth) {
        note_duration = std::max(gap_to_end, static_cast<Tick>(TICK_SIXTEENTH));
      } else {
        note_duration =
            std::max(motif_detail::riffNoteDuration(gap_to_end), static_cast<Tick>(TICK_SIXTEENTH));
      }
    }

    // Calculate velocity from template accent weights
    uint8_t velocity = base_velocity;
    if (use_template && tmpl_config != nullptr && i < 16 && tmpl_config->accent_weights[i] >= 0) {
      // accent=1.0 → base_vel, accent=0.5 → base_vel * 0.775
      float accent = tmpl_config->accent_weights[i];
      velocity = static_cast<uint8_t>(base_velocity * (0.55f + accent * 0.45f));
    }

    auto note = createNoteWithoutHarmony(pos, note_duration, static_cast<uint8_t>(pitch), velocity);
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.prov_source = static_cast<uint8_t>(NoteSource::Motif);
    note.prov_lookup_tick = pos;
    note.prov_original_pitch = static_cast<uint8_t>(pitch);
#endif
    pattern.push_back(note);
    pitch_idx++;
  }

  return pattern;
}

// ============================================================================
// Motif Note Generation Helper
// ============================================================================

namespace {

/// @brief Context for generating a single motif note.
struct MotifNoteContext {
  Tick absolute_tick;           ///< Absolute position in song
  Tick section_end;             ///< End of current section
  uint8_t current_bar;          ///< Current bar within section
  uint8_t effective_density;    ///< Density after adjustments
  bool is_rhythm_lock_global;   ///< Whether in RhythmSync coordinate axis mode
  bool sequence_bridge_answer;  ///< Whether this onset starts the bridge's sequenced answer
  bool add_octave;              ///< Whether to add octave doubling
  uint8_t base_velocity;        ///< Base velocity from role meta
  MotifRole role;               ///< Motif role (Hook or Texture)
  SectionType section_type;     ///< Current section type for register variation
  uint8_t motif_range_high;     ///< Effective upper range limit (vocal-aware)
  uint8_t motif_range_low;      ///< Effective lower range limit (vocal-aware)
};

bool isBridgeAnswerOnset(const Section& section, Tick absolute_tick) {
  const Tick relative_tick = absolute_tick - section.start_tick;
  const uint8_t phrase_index = static_cast<uint8_t>(relative_tick / (4 * TICKS_PER_BAR));
  const Tick beat_in_bar = relative_tick % TICKS_PER_BAR;
  return (phrase_index == 1 || phrase_index == 3) && beat_in_bar >= 2 * TICKS_PER_BEAT;
}

/// @brief Result of motif pitch calculation with transform tracking.
struct MotifPitchResult {
  int pitch;                 ///< Final adjusted pitch
  int section_octave_shift;  ///< Section-based octave shift (+12, -12, or 0)
  int range_octave_up;       ///< Octave up count for range clamping (multiples of 12)
  bool avoid_note_snapped;   ///< Whether avoid note snap was applied
  bool sequence_answer_applied = false;
  uint8_t sequence_answer_input = 0;
  uint8_t sequence_answer_output = 0;
};

/// @brief Calculate adjusted pitch for a motif note.
/// @param note Source note from pattern
/// @param ctx Note context
/// @param params Generator params
/// @param motif_params Motif-specific params
/// @param harmony Harmony context
/// @param vocal_ctx Optional vocal coordination context
/// @param base_note_override Base note override for vocal coordination
/// @param rng Random number generator
/// @return MotifPitchResult with adjusted pitch and transform info
MotifPitchResult calculateMotifPitch(const NoteEvent& note, const MotifNoteContext& ctx,
                                     const GeneratorParams& params, const MotifParams& motif_params,
                                     IHarmonyCoordinator* harmony, const MotifContext* vocal_ctx,
                                     uint8_t base_note_override, std::mt19937& rng) {
  MotifPitchResult result = {0, 0, 0, false, false, 0, 0};

  if (ctx.is_rhythm_lock_global) {
    // Coordinate axis mode: preserve riff shape via cycle-unit diatonic transposition,
    // then correct avoid notes against the current chord.
    int pitch = static_cast<int>(note.note);

    // --- Step 1: Cycle-unit diatonic transposition ---
    // Use chord at riff cycle start to transpose the entire riff diatonically.
    // This preserves the riff's interval relationships while following the chord progression.
    Tick cycle_start = ctx.absolute_tick - note.start_tick;
    int8_t cycle_degree = harmony->getChordDegreeAt(cycle_start);
    uint8_t cycle_root_midi = degreeToRoot(cycle_degree, Key::C);
    int cycle_root_pc = static_cast<int>(cycle_root_midi) % 12;
    static constexpr int kSemitoneToDegree[] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
    int chord_scale_degree = kSemitoneToDegree[cycle_root_pc];

    if (chord_scale_degree != 0) {
      int base_note = motif_params.register_high ? 67 : 60;
      int original_degree = pitchToMajorDegree(pitch, base_note);
      int transposed_degree = original_degree + chord_scale_degree;
      pitch = degreeToPitch(transposed_degree, base_note, 0);
    }

    // --- Step 2: Dynamic register separation ---
    // base_note_override is computed from calculateMotifRegister() using
    // config-based vocal range (not vocal analysis, since Motif is generated first).
    if (base_note_override != 0) {
      int pattern_base = motif_params.register_high ? 67 : 60;
      int register_shift = static_cast<int>(base_note_override) - pattern_base;
      pitch += register_shift;
    }

    // --- Step 3: Section-based register variation ---
    // Chorus/Drop uses higher register, Bridge uses lower register.
    // Use moderate intervals (P5/P4) rather than full octaves to avoid
    // extremes that could clash with other tracks or hit ceiling.
    int octave_shift = 0;
    switch (ctx.section_type) {
      case SectionType::Chorus:
      case SectionType::Drop:
        octave_shift = 7;  // Perfect 5th up for energy
        break;
      case SectionType::Bridge:
        octave_shift = -5;  // Perfect 4th down for contrast
        break;
      default:
        break;  // Verse, Intro, Outro, Interlude use original register
    }
    // Reduce shift if it would push pitch into ceiling (causes pitch concentration)
    constexpr int kCeilingMargin = 5;
    int effective_high = static_cast<int>(ctx.motif_range_high);
    int effective_low = static_cast<int>(ctx.motif_range_low);
    if (octave_shift > 0 && pitch + octave_shift > effective_high - kCeilingMargin) {
      octave_shift = std::max(0, effective_high - kCeilingMargin - pitch);
    }
    pitch += octave_shift;
    result.section_octave_shift = octave_shift;

    // --- Step 4: Snap to diatonic after shifts ---
    // Register and section shifts may introduce non-diatonic pitches.
    // Round toward range center to distribute pitches more evenly.
    int range_center = (effective_low + effective_high) / 2;
    pitch = motif_detail::adjustToDiatonicTowardCenter(pitch, range_center);

    // --- Step 5: Octave fold-down (if above range), then fold-up, and clamp ---
    // Fold down first: pitches above motif_range_high are folded into range.
    while (pitch > effective_high && pitch - 12 >= effective_low) {
      pitch -= 12;
    }
    int range_octave_up = 0;
    while (pitch < effective_low && pitch + 12 <= effective_high) {
      pitch += 12;
      range_octave_up += 12;
    }
    result.range_octave_up = range_octave_up;
    pitch = std::clamp(pitch, effective_low, effective_high);

    if (ctx.sequence_bridge_answer && isDiatonic(pitch)) {
      constexpr int kDiatonicThirdDegrees = 2;
      constexpr int kMotifBaseNote = 60;
      const int answer_pitch = degreeToPitch(
          pitchToMajorDegree(pitch, kMotifBaseNote) + kDiatonicThirdDegrees, kMotifBaseNote, 0);
      if (answer_pitch >= effective_low && answer_pitch <= effective_high) {
        result.sequence_answer_applied = answer_pitch != pitch;
        result.sequence_answer_input = static_cast<uint8_t>(pitch);
        result.sequence_answer_output = static_cast<uint8_t>(answer_pitch);
        pitch = answer_pitch;
      }
    }

    // --- Step 6: Chord/avoid correction ---
    // Check against current chord (not cycle start chord) to handle mid-riff
    // chord changes. Use nearestInRange to resolve within valid range,
    // preventing clamp->avoid->clamp cycles.
    int8_t current_degree = harmony->getChordDegreeAt(ctx.absolute_tick);
    uint8_t current_root = degreeToRoot(current_degree, Key::C);
    Chord current_chord = getChordNotes(current_degree);
    bool current_is_minor = (current_chord.intervals[1] == 3);
    int pre_avoid = pitch;
    ChordToneHelper ct_helper = chordToneHelperAt(*harmony, ctx.absolute_tick);
    if (motif_params.rhythm_template == MotifRhythmTemplate::ChordPulseStabs ||
        isAvoidNoteWithContext(pitch, current_root, current_is_minor, current_degree) ||
        ct_helper.contradictsAlteration(pitch % 12)) {
      pitch = ct_helper.nearestInRange(static_cast<uint8_t>(std::clamp(pitch, 0, 127)),
                                       ctx.motif_range_low, ctx.motif_range_high);
    }
    result.avoid_note_snapped = (pitch != pre_avoid);

    result.pitch = pitch;
    return result;
  }

  // Standard mode: apply pitch adjustments
  int8_t degree = harmony->getChordDegreeAt(ctx.absolute_tick);
  uint8_t chord_root = degreeToRoot(degree, Key::C);
  Chord chord = getChordNotes(degree);
  bool is_minor = (chord.intervals[1] == 3);
  ChordToneHelper ct_helper = chordToneHelperAt(*harmony, ctx.absolute_tick);

  ScaleType scale = motif_detail::selectScaleType(is_minor, params.mood);
  int adjusted_pitch = motif_detail::adjustPitchToScale(note.note, 0, scale);
  adjusted_pitch =
      motif_detail::adjustForChord(adjusted_pitch, chord_root, is_minor, degree, ct_helper);

  if (vocal_ctx && motif_params.dynamic_register && base_note_override != 0) {
    int original_base = motif_params.register_high ? 67 : 60;
    int register_shift = static_cast<int>(base_note_override) - original_base;
    adjusted_pitch += register_shift;
  }

  if (vocal_ctx && motif_params.contrary_motion) {
    int8_t vocal_dir =
        motif_detail::getVocalDirection(vocal_ctx->direction_at_tick, ctx.absolute_tick);
    adjusted_pitch = motif_detail::applyContraryMotion(adjusted_pitch, vocal_dir,
                                                       motif_params.contrary_motion_strength, rng);
  }

  {
    int std_high = static_cast<int>(ctx.motif_range_high);
    int std_low = static_cast<int>(ctx.motif_range_low);
    int std_center = (std_low + std_high) / 2;
    adjusted_pitch = motif_detail::adjustToDiatonicTowardCenter(adjusted_pitch, std_center);

    // Fold down first: pitches above range_high are folded into range
    while (adjusted_pitch > std_high && adjusted_pitch - 12 >= std_low) {
      adjusted_pitch -= 12;
    }
    while (adjusted_pitch < std_low && adjusted_pitch + 12 <= std_high) {
      adjusted_pitch += 12;
    }
    adjusted_pitch = std::clamp(adjusted_pitch, std_low, std_high);
  }

  if (params.paradigm == GenerationParadigm::RhythmSync) {
    int8_t degree_for_snap = harmony->getChordDegreeAt(ctx.absolute_tick);
    uint8_t chord_root_for_snap = degreeToRoot(degree_for_snap, Key::C);
    Chord chord_for_snap = getChordNotes(degree_for_snap);
    bool is_minor_for_snap = (chord_for_snap.intervals[1] == 3);
    if (motif_params.rhythm_template == MotifRhythmTemplate::ChordPulseStabs) {
      adjusted_pitch =
          ct_helper.nearestInRange(static_cast<uint8_t>(std::clamp(adjusted_pitch, 0, 127)),
                                   ctx.motif_range_low, ctx.motif_range_high);
    } else {
      adjusted_pitch = motif_detail::snapToSafeScaleTone(
          adjusted_pitch, chord_root_for_snap, is_minor_for_snap, degree_for_snap,
          motif_params.melodic_freedom, rng, ct_helper);
    }
  }

  // Snap non-chord tones on strong beats to avoid close interval issues
  // Skip for RhythmSync: motif is the coordinate axis (generated first),
  // so there are no other tracks to clash with yet.
  bool is_strong_beat = (ctx.absolute_tick % TICKS_PER_BEAT == 0);
  uint8_t clamped = static_cast<uint8_t>(std::clamp(adjusted_pitch, 0, 127));
  // The register shift, the scale rounding and the octave folding above all
  // choose by key alone, and the tone an altered chord replaced is in the key --
  // so whichever of them speaks last can put it back after the chord was
  // consulted. The question is therefore asked once more here, at the end of the
  // chain and on every beat: a weak beat is no licence for a cross relation.
  bool contradicts_chord = ct_helper.contradictsAlteration(clamped % 12);
  bool snap_on_strong_beat = is_strong_beat && params.paradigm != GenerationParadigm::RhythmSync &&
                             !ct_helper.isChordTone(clamped);
  if (contradicts_chord || snap_on_strong_beat) {
    adjusted_pitch = ct_helper.nearestInRange(clamped, ctx.motif_range_low, ctx.motif_range_high);
  }

  result.pitch = adjusted_pitch;
  return result;
}

/// @brief Calculate velocity for a motif note.
/// @param base_vel Base velocity from role meta
/// @param is_chorus Whether in chorus section
/// @param section_type Current section type
/// @param velocity_fixed Whether velocity is fixed
/// @param is_phrase_start Whether this is the first note in a phrase cycle
/// @param is_phrase_end Whether this is the last note in a phrase cycle
/// @return Adjusted velocity
uint8_t calculateMotifVelocity(uint8_t base_vel, bool is_chorus, SectionType section_type,
                               bool velocity_fixed, bool is_phrase_start = false,
                               bool is_phrase_end = false) {
  int vel = static_cast<int>(base_vel);

  // Fixed velocity means the motif supplies a stable pulse while the drums
  // carry the groove. Do not reintroduce phrase or section dynamics here;
  // the post-processing pipeline intentionally excludes this track as well.
  if (velocity_fixed) {
    return static_cast<uint8_t>(std::clamp(vel, 30, 127));
  }

  if (!velocity_fixed) {
    if (is_chorus) {
      vel += 10;
    } else if (isBookendSection(section_type)) {
      vel = static_cast<int>(base_vel * 0.85f);
    }
  }

  // Phrase-shaped micro-variation for expressive motifs.
  if (is_phrase_start) {
    vel += 3;  // Attack feel at phrase head
  } else if (is_phrase_end) {
    vel -= 2;  // Tail fade at phrase end
  }

  // Section type adjustment for expressiveness
  if (section_type == SectionType::Chorus) {
    vel += 5;
  } else if (section_type == SectionType::Bridge) {
    vel -= 3;
  }

  return static_cast<uint8_t>(std::clamp(vel, 30, 127));
}

/// @brief Select best alternative pitch when consecutive same pitch threshold exceeded.
/// Prefers nearby chord tones with different pitch class from current pitch.
/// @param current_pitch The repeated pitch to escape from
/// @param harmony Harmony context for chord tone lookup
/// @param tick Current tick for chord degree lookup
/// @param range_low Minimum allowed pitch
/// @param range_high Maximum allowed pitch
/// @return Alternative pitch, or current_pitch if no better option found
uint8_t selectBestAlternative(uint8_t current_pitch, IHarmonyCoordinator* harmony, Tick tick,
                              uint8_t range_low, uint8_t range_high) {
  ChordToneHelper ct_helper = chordToneHelperAt(*harmony, tick);
  const auto& pitch_classes = ct_helper.pitchClasses();
  int current_pc = current_pitch % 12;
  int current_octave = current_pitch / 12;

  uint8_t best = current_pitch;
  int best_dist = 127;

  for (int ct_pc : pitch_classes) {
    if (ct_pc == current_pc) continue;
    // Try octaves near current pitch
    for (int oct = current_octave - 1; oct <= current_octave + 1; ++oct) {
      if (oct < 0 || oct > 10) continue;
      int candidate = oct * 12 + static_cast<int>(ct_pc);
      if (candidate < range_low || candidate > range_high) continue;
      int dist = std::abs(candidate - static_cast<int>(current_pitch));
      if (dist > 0 && dist < best_dist) {
        best_dist = dist;
        best = static_cast<uint8_t>(candidate);
      }
    }
  }
  return best;
}

/// @brief Deterministic hash for variation without RNG consumption.
/// Combines seed, section, cycle, and note indices into a pseudo-random value.
uint32_t motifVariationHash(uint32_t seed, size_t section_idx, size_t cycle_idx, size_t onset_idx) {
  return seed ^ (static_cast<uint32_t>(section_idx) * 2654435761u) ^
         (static_cast<uint32_t>(cycle_idx) * 40499u) ^ static_cast<uint32_t>(onset_idx);
}

// =============================================================================
// Cycle-level rhythm variation (riff naturalization)
// =============================================================================
//
// References show near-unique onset cells per bar (repeat_cell_consistency
// 0.05-0.5) while verbatim riff repetition measures 0.97. These helpers mutate
// the onset rhythm of a pattern copy so each cycle reads as a played phrase
// instead of a sequenced loop. All mutations preserve onset ordering and stay
// within the cycle length.

/// @brief Split one onset into two half-duration notes (adds a 16th-feel pulse).
/// @return true if a subdivision was applied
bool subdivideOnset(std::vector<NoteEvent>& pattern, size_t idx) {
  if (idx >= pattern.size()) return false;
  NoteEvent& note = pattern[idx];
  if (note.duration < TICK_SIXTEENTH * 2) return false;
  Tick half = note.duration / 2;
  NoteEvent second = note;
  second.start_tick = note.start_tick + half;
  second.duration = note.duration - half;
  second.velocity = static_cast<uint8_t>(second.velocity * 0.85f);
  note.duration = half;
  pattern.insert(pattern.begin() + static_cast<std::ptrdiff_t>(idx) + 1, second);
  return true;
}

/// @brief Merge an onset into its predecessor (inverse of subdivision).
/// @return true if a merge was applied
bool mergeOnsetIntoPrev(std::vector<NoteEvent>& pattern, size_t idx) {
  if (idx == 0 || idx >= pattern.size()) return false;
  NoteEvent& prev = pattern[idx - 1];
  const NoteEvent& cur = pattern[idx];
  prev.duration = cur.start_tick + cur.duration - prev.start_tick;
  pattern.erase(pattern.begin() + static_cast<std::ptrdiff_t>(idx));
  return true;
}

/// @brief Shift a non-first onset by one sixteenth, preserving onset ordering.
/// @return true if the onset was displaced
bool displaceOnset(std::vector<NoteEvent>& pattern, size_t idx, bool forward, Tick cycle_length) {
  if (idx == 0 || idx >= pattern.size()) return false;
  NoteEvent& cur = pattern[idx];
  constexpr Tick kShift = TICK_SIXTEENTH;
  if (forward) {
    Tick next_start = (idx + 1 < pattern.size()) ? pattern[idx + 1].start_tick : cycle_length;
    if (cur.start_tick + kShift + TICK_SIXTEENTH > next_start) return false;
    cur.start_tick += kShift;
    cur.duration = std::min(cur.duration, next_start - cur.start_tick);
  } else {
    NoteEvent& prev = pattern[idx - 1];
    if (cur.start_tick < kShift) return false;
    Tick new_start = cur.start_tick - kShift;
    if (new_start < prev.start_tick + TICK_SIXTEENTH) return false;
    cur.start_tick = new_start;
    if (prev.start_tick + prev.duration > new_start) {
      prev.duration = new_start - prev.start_tick;
    }
  }
  return true;
}

/// @brief Insert a 16th-note pickup before an onset when the preceding gap allows.
/// @return true if a pickup was inserted
bool addPickupBefore(std::vector<NoteEvent>& pattern, size_t idx) {
  if (idx == 0 || idx >= pattern.size()) return false;
  NoteEvent& cur = pattern[idx];
  NoteEvent& prev = pattern[idx - 1];
  if (cur.start_tick < TICK_SIXTEENTH) return false;
  Tick pickup_start = cur.start_tick - TICK_SIXTEENTH;
  if (pickup_start < prev.start_tick + TICK_SIXTEENTH) return false;
  NoteEvent pickup = cur;
  pickup.start_tick = pickup_start;
  pickup.duration = TICK_SIXTEENTH;
  pickup.velocity = static_cast<uint8_t>(pickup.velocity * 0.8f);
  if (prev.start_tick + prev.duration > pickup_start) {
    prev.duration = pickup_start - prev.start_tick;
  }
  pattern.insert(pattern.begin() + static_cast<std::ptrdiff_t>(idx), pickup);
  return true;
}

}  // namespace

/// @brief Apply deterministic per-cycle rhythm variation to a motif pattern.
///
/// Subdivision is weighted highest because it simultaneously addresses the
/// three reference gaps: cell variety, note density, and short-pulse ratio.
/// High/Peak sections receive an extra op (denser, busier riffs in choruses).
/// LockedPitch/LockedAll patterns are returned verbatim to preserve their
/// fixed-pitch/fixed-riff contracts; LockedContour may still receive light
/// rhythmic expression while preserving the contour. Under the RhythmSync
/// coordinate axis the caller skips this entirely, so the two policies coincide.
/// Deterministic via motifVariationHash for seed reproducibility.
std::vector<NoteEvent> applyCycleRhythmVariation(const std::vector<NoteEvent>& base, uint32_t seed,
                                                 size_t sec_idx, size_t cycle_idx,
                                                 Tick cycle_length, SectionEnergy energy,
                                                 RiffPolicy policy) {
  std::vector<NoteEvent> pattern = base;
  if (policy == RiffPolicy::LockedPitch || policy == RiffPolicy::LockedAll) return pattern;
  if (pattern.size() < 2) return pattern;
  // First cycle of the first section presents the riff verbatim.
  if (sec_idx == 0 && cycle_idx == 0) return pattern;

  bool locked = (policy == RiffPolicy::LockedContour);
  bool high_energy = (energy == SectionEnergy::High || energy == SectionEnergy::Peak);
  int ops = locked ? 1 : 2;
  if (high_energy) ++ops;

  for (int op = 0; op < ops; ++op) {
    uint32_t h =
        motifVariationHash(seed, sec_idx, cycle_idx, 0x5A5Au + static_cast<size_t>(op) * 131u);
    size_t idx = 1 + (h % (pattern.size() - 1));  // never mutate the beat-1 onset
    switch ((h >> 8) % 4) {
      case 0:
      case 1:  // subdivision biased: adds short pulses + density
        subdivideOnset(pattern, idx);
        break;
      case 2:
        displaceOnset(pattern, idx, ((h >> 16) & 1) != 0, cycle_length);
        break;
      case 3:
        addPickupBefore(pattern, idx);
        break;
    }
  }
  return pattern;
}

/// @brief Mutate a cached Evolving riff in place (gradual transform per section).
///
/// Replaces the previous behavior (occasional full regeneration) with 1-2
/// persistent rhythm mutations plus a small pitch mutation so the riff keeps
/// its identity while its onset cell and pitch contour drift across the song.
/// Onset count is kept within [3, 12] per cycle.
void evolveRiffPattern(std::vector<NoteEvent>& pattern, Tick cycle_length, std::mt19937& rng) {
  if (pattern.size() < 3) return;
  int num_ops = rng_util::rollProbability(rng, 0.5f) ? 2 : 1;
  for (int i = 0; i < num_ops; ++i) {
    size_t idx =
        static_cast<size_t>(rng_util::rollRange(rng, 1, static_cast<int>(pattern.size()) - 1));
    if (pattern.size() >= 12) {
      mergeOnsetIntoPrev(pattern, idx);
      continue;
    }
    switch (rng_util::rollRange(rng, 0, 3)) {
      case 0:
        subdivideOnset(pattern, idx);
        break;
      case 1:
        displaceOnset(pattern, idx, rng_util::rollProbability(rng, 0.5f), cycle_length);
        break;
      case 2:
        addPickupBefore(pattern, idx);
        break;
      case 3:
        if (pattern.size() > 4) {
          mergeOnsetIntoPrev(pattern, idx);
        } else {
          subdivideOnset(pattern, idx);
        }
        break;
    }
  }

  static constexpr int kPitchOffsets[] = {2, -2, 5, -5, 7, -7};
  static constexpr size_t kPitchOffsetCount = sizeof(kPitchOffsets) / sizeof(kPitchOffsets[0]);
  size_t pitch_idx =
      static_cast<size_t>(rng_util::rollRange(rng, 1, static_cast<int>(pattern.size()) - 1));
  int offset_cursor = rng_util::rollRange(rng, 0, static_cast<int>(kPitchOffsetCount) - 1);
  int original_pitch = pattern[pitch_idx].note;
  for (size_t attempt = 0; attempt < kPitchOffsetCount; ++attempt) {
    int offset = kPitchOffsets[(offset_cursor + static_cast<int>(attempt)) %
                               static_cast<int>(kPitchOffsetCount)];
    int shifted = snapToNearestScaleTone(original_pitch + offset, 0);
    shifted = std::clamp(shifted, 48, 96);
    if (shifted != original_pitch) {
      pattern[pitch_idx].note = static_cast<uint8_t>(shifted);
      break;
    }
  }
}

namespace {

/// @brief Cached note entry for Locked/RhythmSync replay.
struct LockedNoteEntry {
  Tick relative_tick;  // Offset from section start
  Tick duration;
  uint8_t pitch;
  uint8_t velocity;
};

struct LockedNoteCache {
  Tick source_length = 0;
  std::vector<LockedNoteEntry> entries;
  uint8_t density = 100;  ///< Effective density of the section the entries were recorded from
};

/// @brief Density percent a section plays at: its modifier and backing density applied.
uint8_t effectiveMotifDensity(const Section& section) {
  float density_mult = 1.0f;
  switch (section.getEffectiveBackingDensity()) {
    case BackingDensity::Thin:
      density_mult = 0.85f;
      break;
    case BackingDensity::Normal:
      break;
    case BackingDensity::Thick:
      density_mult = 1.10f;
      break;
  }
  const uint8_t modified = section.getModifiedDensity(section.density_percent);
  return static_cast<uint8_t>(std::min(100.0f, static_cast<float>(modified) * density_mult));
}

/// @brief Shared state for motif generation across sections.
struct MotifGenerationState {
  uint8_t motif_prev_pitch = 0;
  int motif_consecutive_same = 0;
  PitchMonotonyTracker monotony_tracker;
  std::map<SectionType, LockedNoteCache> locked_note_cache;
  std::map<SectionType, LockedNoteCache> coord_axis_note_cache;
  std::map<SectionType, std::vector<NoteEvent>> section_patterns;
  std::map<SectionType, std::vector<NoteEvent>> hint_patterns;
  /// Hint patterns as first generated. `hint_patterns` is mutated in place by the
  /// Evolving policy, so a final-chorus reprise needs the untouched copy to quote
  /// from, the same way `riff_cache` keeps `original_pattern` beside `pattern`.
  std::map<SectionType, std::vector<NoteEvent>> hint_patterns_original;
  /// The notes the first chorus played. An Evolving riff is already several
  /// mutations old by the time the first chorus arrives, because the intro and verse
  /// evolve it too. What a listener carries into the last chorus is the hook from the
  /// first one as it sounded, after its per-cycle variation and thinning, so the
  /// reprise replays these notes rather than regenerating from the pattern.
  LockedNoteCache first_chorus_notes;
  MotifRiffCache riff_cache;
  size_t sec_idx = 0;
};

/// @brief Check if a pitch is a chord tone at the given tick.
/// @param pitch MIDI pitch
/// @param harmony Harmony context for chord degree lookup
/// @param tick Tick for chord lookup
/// @return true if pitch class matches a chord tone at the tick's chord
bool isChordToneAtTick(uint8_t pitch, IHarmonyCoordinator* harmony, Tick tick) {
  return chordToneHelperAt(*harmony, tick).isChordTone(pitch);
}

}  // namespace

/// @brief Compute the effective upper range limit for a motif note, lowered to
/// the concurrent vocal pitch (local skyline) so the motif never crosses above
/// the vocal melody.
///
/// In pop arrangement the vocal should occupy the highest register; an
/// accompaniment note that sounds above the overlapping vocal note buries the
/// melody (see scripts/check_pitch_crossing.py, which flags
/// motif_pitch - vocal_pitch > 0 for temporally overlapping notes).
///
/// @param base_range_high The section-level upper range limit.
/// @param enforce_vocal_ceiling False for the RhythmSync paradigm, where Motif
///        is the coordinate axis generated BEFORE the vocal (no vocal exists
///        yet, so no ceiling can be enforced).
/// @param harmony Harmony coordinator (tracks already-generated vocal notes).
/// @param note_start Absolute start tick of the motif note.
/// @param note_duration Duration of the motif note.
/// @param range_low Lower range limit (ceiling is never lowered below this).
/// @return Effective upper range limit for this onset.
uint8_t computeVocalCeilingForNote(uint8_t base_range_high, bool enforce_vocal_ceiling,
                                   IHarmonyCoordinator* harmony, Tick note_start,
                                   Tick note_duration, uint8_t range_low) {
  if (!enforce_vocal_ceiling) {
    return base_range_high;
  }
  // Allow the motif to reach the vocal pitch but not exceed it (mirrors
  // check_pitch_crossing threshold of 0: violation when motif - vocal > 0).
  //
  // The crossing criterion flags a violation against ANY vocal note overlapping
  // this onset, so a single motif note that spans a descending vocal run must
  // stay at or below the LOWEST overlapping vocal pitch (not the skyline peak).
  // Use the minimum vocal pitch across the note's time span.
  uint8_t local_vocal_low = harmony->getLowestPitchForTrackInRange(
      note_start, note_start + note_duration, TrackRole::Vocal);
  if (local_vocal_low == 0) {
    // No vocal sounding during this onset (vocal rest): keep section limit.
    return base_range_high;
  }
  uint8_t ceiling = local_vocal_low;
  // Keep a small playable search window. If a local vocal dip sits at or below
  // the motif floor, clamping the ceiling to range_low collapses every
  // collision/monotony alternative to one pitch and creates stuck-note runs.
  constexpr uint8_t kMinMotifCeilingSpan = 5;
  uint8_t minimum_ceiling = static_cast<uint8_t>(
      std::min(127, static_cast<int>(range_low) + static_cast<int>(kMinMotifCeilingSpan)));
  if (ceiling < minimum_ceiling) {
    ceiling = minimum_ceiling;
  }
  return std::min(base_range_high, ceiling);
}

namespace {

/// @brief Whether the chord sounding at a tick rejects a motif pitch.
///
/// An avoid note against the chord's root, or a pitch class an altered chord
/// (a secondary dominant) has raised or lowered away.
bool isMotifAvoidNoteAt(int pitch, const IHarmonyCoordinator& harmony, Tick tick) {
  const int8_t degree = harmony.getChordDegreeAt(tick);
  const Chord chord = getChordNotes(degree);
  return isAvoidNoteWithContext(pitch, degreeToRoot(degree, Key::C), chord.intervals[1] == 3,
                                degree) ||
         chordToneHelperAt(harmony, tick).contradictsAlteration(pitch % 12);
}

/// @brief Whether a motif pitch may sound over the chord at a tick.
///
/// A tone of the sounding chord, or a tone of the key that the chord neither
/// avoids nor has altered away.
bool chordAcceptsMotifPitch(uint8_t pitch, const IHarmonyCoordinator& harmony, Tick tick) {
  const auto tones = harmony.getChordTonesAt(tick);
  if (std::find(tones.begin(), tones.end(), pitch % 12) != tones.end()) {
    return true;
  }
  return isDiatonic(pitch) && !isMotifAvoidNoteAt(pitch, harmony, tick);
}

/// @brief The pitch to ask for when the motif's own pitch clashes with another track.
///
/// The collision search ranks by safety, so its way out of a clash can be the
/// very pitch the avoid-note screen rejected -- a major seventh over IV, which
/// the bass voiced after the motif can then no longer put its root under -- or,
/// in a range the vocal has pinched, a pitch outside the key. The way out is
/// chosen here under the screen every other motif pitch passes, over every safe
/// pitch of the range; when the chord rejects them all the onset has no pitch.
/// @return A safe pitch the chord accepts, or nothing when the range holds none
std::optional<uint8_t> resolveClashOffAvoidNotes(const IHarmonyCoordinator& harmony, uint8_t pitch,
                                                 Tick tick, Tick duration, uint8_t range_low,
                                                 uint8_t range_high,
                                                 const MotifGenerationState& state) {
  if (harmony.isConsonantWithOtherTracks(pitch, tick, duration, TrackRole::Motif)) {
    return pitch;
  }
  for (const auto& candidate : getSafePitchCandidates(
           harmony, pitch, tick, duration, TrackRole::Motif, range_low, range_high,
           PitchPreference::PreserveContour, static_cast<size_t>(range_high - range_low) + 1,
           state.motif_prev_pitch, state.motif_consecutive_same)) {
    if (chordAcceptsMotifPitch(candidate.pitch, harmony, tick)) {
      return candidate.pitch;
    }
  }
  return std::nullopt;
}

/// @brief Re-seat a cached riff pitch the chord at the replay position rejects.
///
/// A locked riff is recorded once and played back over whatever harmony the
/// section it lands in states, so every cached pitch has to be asked again at
/// the position it now sounds. A pitch may stay if the chord sounding here
/// contains it, or if the key does and it is neither an avoid note against that
/// chord nor the tone the chord replaced by its chromatic neighbour.
///
/// The first clause is what keeps the riff intact: the tracker can carry a
/// secondary dominant or a planned extension whose colour tones are not in the
/// degree's plain diatonic triad, and moving a note that belongs to the chord
/// sounding here would change individual notes of the riff and destroy its
/// contour.
///
/// The second is why the question cannot be narrowed to the dissonances that
/// have names. A riff recorded over a borrowed chord carries that chord's
/// colour tones with it, and over a different chord they belong to neither the
/// chord nor the key -- the flat sixth of bVI heard over bVII is not an avoid
/// note and states no cross relation, and it is still a colour tone of a chord
/// that is not playing.
///
/// Both replay paths ask this. They differ in which section a riff is taken
/// from, not in whether the harmony it was written over is the harmony it now
/// sounds against, so a gate on one of them and not the other would leave the
/// same question unasked wherever the riff policy happens to route.
///
/// @return The cached pitch, or the nearest tone of the sounding chord in range
uint8_t reseatCachedPitch(uint8_t pitch, const IHarmonyCoordinator& harmony, Tick tick,
                          uint8_t range_low, uint8_t range_high) {
  if (chordAcceptsMotifPitch(pitch, harmony, tick)) {
    return pitch;
  }
  const ChordToneHelper helper = chordToneHelperAt(harmony, tick);
  return helper.nearestInRange(pitch, range_low, range_high);
}

/// @brief Record the notes a section played, for a later section to replay.
LockedNoteCache recordSectionNotes(const MidiTrack& track, const Section& section,
                                   uint8_t density) {
  LockedNoteCache cache;
  cache.source_length = section.endTick() - section.start_tick;
  cache.density = density;
  for (const auto& evt : track.notes()) {
    if (evt.start_tick >= section.start_tick && evt.start_tick < section.endTick()) {
      cache.entries.push_back(
          {evt.start_tick - section.start_tick, evt.duration, evt.note, evt.velocity});
    }
  }
  return cache;
}

/// @brief Replay recorded notes over a section (non-coordinate-axis).
///
/// Serves the Locked replay of a repeated section type and the Evolving
/// final-chorus reprise of the first chorus: both play back what an earlier
/// section sounded, re-asked against the harmony at the replay position.
void replayCachedNotesLocked(MidiTrack& track, const Section& section, const LockedNoteCache& cache,
                             IHarmonyCoordinator* harmony, MotifGenerationState& state,
                             uint8_t motif_range_high, uint8_t motif_range_low,
                             bool enforce_vocal_ceiling, std::mt19937& rng) {
  Tick tile_length =
      cache.source_length > 0 ? cache.source_length : section.endTick() - section.start_tick;
  std::vector<uint8_t> onset_pitches;
  Tick onset_tick = 0;
  bool has_onset = false;
  // The cache already carries its source section's thinning, so this section
  // only thins by the density it has beyond that (a bar keeps at least one note).
  const float keep_percent =
      std::min(100.0f, 100.0f * static_cast<float>(effectiveMotifDensity(section)) /
                           static_cast<float>(std::max<uint8_t>(cache.density, 1)));
  std::map<uint8_t, size_t> bar_note_count;
  Tick decided_tick = 0;
  bool has_decision = false;
  bool skip_onset = false;
  for (Tick tile_start = section.start_tick; tile_start < section.endTick();
       tile_start += tile_length) {
    for (const auto& entry : cache.entries) {
      Tick absolute_tick = tile_start + entry.relative_tick;
      if (absolute_tick >= section.endTick()) continue;

      const uint8_t current_bar =
          static_cast<uint8_t>(tickToBar(absolute_tick - section.start_tick));
      if (!has_decision || absolute_tick != decided_tick) {
        decided_tick = absolute_tick;
        has_decision = true;
        skip_onset = keep_percent < 100.0f &&
                     rng_util::rollFloat(rng, 0.0f, 100.0f) > keep_percent &&
                     bar_note_count[current_bar] > 0;
      }
      if (skip_onset) continue;

      // Per-onset vocal ceiling: the cached pitch was vocal-clamped for its
      // ORIGINAL section, but the vocal differs in the replay section, so the
      // ceiling must be recomputed here.
      uint8_t eff_range_high =
          computeVocalCeilingForNote(motif_range_high, enforce_vocal_ceiling, harmony,
                                     absolute_tick, entry.duration, motif_range_low);
      uint8_t desired = std::min<uint8_t>(entry.pitch, eff_range_high);
      desired =
          reseatCachedPitch(desired, *harmony, absolute_tick, motif_range_low, eff_range_high);

      if (!has_onset || absolute_tick != onset_tick) {
        onset_pitches.clear();
        onset_tick = absolute_tick;
        has_onset = true;
      }
      desired = clearOfOnsetVoices(*harmony, desired, absolute_tick, onset_pitches, motif_range_low,
                                   eff_range_high);

      // Two-stage strategy for consistency:
      // - If cached pitch is safe AND a chord tone at replay tick: keep as-is (100% consistency)
      // - Otherwise: use PreserveContour to resolve while preserving melodic shape
      bool cached_pitch_safe = harmony->isConsonantWithOtherTracks(
          desired, absolute_tick, entry.duration, TrackRole::Motif);
      bool is_chord_tone_at_replay = isChordToneAtTick(desired, harmony, absolute_tick);

      if (!cached_pitch_safe) {
        const auto resolved =
            resolveClashOffAvoidNotes(*harmony, desired, absolute_tick, entry.duration,
                                      motif_range_low, eff_range_high, state);
        if (!resolved) continue;
        desired = *resolved;
      }

      NoteOptions opts;
      opts.start = absolute_tick;
      opts.duration = entry.duration;
      opts.desired_pitch = desired;
      opts.original_pitch = entry.pitch;  // A replay move is a move off the cached pitch
      opts.velocity = entry.velocity;
      opts.role = TrackRole::Motif;
      if (cached_pitch_safe && is_chord_tone_at_replay) {
        opts.preference = PitchPreference::NoCollisionCheck;
      } else {
        opts.preference = PitchPreference::PreserveContour;
      }
      opts.range_low = motif_range_low;
      opts.range_high = eff_range_high;
      opts.source = NoteSource::Motif;
      opts.prev_pitch = state.motif_prev_pitch;
      opts.consecutive_same_count = state.motif_consecutive_same;

      auto result = createNoteAndAdd(track, *harmony, opts);
      if (result) {
        ++bar_note_count[current_bar];
        onset_pitches.push_back(result->note);
        if (result->note == state.motif_prev_pitch) {
          state.motif_consecutive_same++;
        } else {
          state.motif_consecutive_same = 1;
        }
        state.motif_prev_pitch = result->note;
      }
    }
  }
}

/// @brief Replay cached notes for RhythmSync coordinate axis mode.
/// @return true if notes were replayed, false otherwise
bool replayCachedNotesCoordinateAxis(MidiTrack& track, const Section& section,
                                     IHarmonyCoordinator* harmony, MotifGenerationState& state,
                                     uint8_t motif_range_high, uint8_t motif_range_low) {
  auto cache_it = state.coord_axis_note_cache.find(section.type);
  if (cache_it == state.coord_axis_note_cache.end()) {
    return false;
  }

  const LockedNoteCache& cache = cache_it->second;
  Tick tile_length =
      cache.source_length > 0 ? cache.source_length : section.endTick() - section.start_tick;
  std::vector<uint8_t> onset_pitches;
  Tick onset_tick = 0;
  bool has_onset = false;
  for (Tick tile_start = section.start_tick; tile_start < section.endTick();
       tile_start += tile_length) {
    for (const auto& entry : cache.entries) {
      Tick absolute_tick = tile_start + entry.relative_tick;
      if (absolute_tick >= section.endTick()) continue;

      if (!has_onset || absolute_tick != onset_tick) {
        onset_pitches.clear();
        onset_tick = absolute_tick;
        has_onset = true;
      }

      uint8_t replay_pitch = reseatCachedPitch(entry.pitch, *harmony, absolute_tick,
                                               motif_range_low, motif_range_high);
      replay_pitch = clearOfOnsetVoices(*harmony, replay_pitch, absolute_tick, onset_pitches,
                                        motif_range_low, motif_range_high);

      NoteOptions opts;
      opts.start = absolute_tick;
      opts.duration = entry.duration;
      opts.desired_pitch = static_cast<uint8_t>(replay_pitch);
      opts.original_pitch = entry.pitch;
      opts.velocity = entry.velocity;
      opts.role = TrackRole::Motif;
      opts.preference = PitchPreference::NoCollisionCheck;
      opts.range_low = motif_range_low;
      opts.range_high = motif_range_high;
      opts.source = NoteSource::Motif;
      auto replayed = createNoteAndAdd(track, *harmony, opts);
      if (replayed) {
        onset_pitches.push_back(replayed->note);
      }
    }
  }
  return true;
}

/// @brief Resolve which pattern to use based on RiffPolicy and section state.
/// @param[out] section_pattern Storage for newly generated section pattern (must outlive return)
/// @param[out] hint_pattern Storage for hint-generated pattern (must outlive return)
/// @return Pointer to the pattern to use for this section
std::vector<NoteEvent>* resolveCurrentPattern(
    std::vector<NoteEvent>& pattern, const Section& section, const GeneratorParams& params,
    const MotifParams& motif_params, MotifGenerationState& state, bool is_locked, RiffPolicy policy,
    bool reprise_original_evolving_riff, const MotifRoleMeta& role_meta, std::mt19937& rng,
    std::vector<NoteEvent>& section_pattern, std::vector<NoteEvent>& hint_pattern) {
  // motif_motion_hint override: generate section-specific pattern with hinted motion.
  // The hint stands in for the automatic motion only, never for the caller's.
  std::vector<NoteEvent>* hint_pattern_ptr = nullptr;
  if (section.motif_motion_hint > 0 && !params.motif_motion_explicit) {
    GeneratorParams hint_params = params;
    hint_params.motif.motion = static_cast<MotifMotion>(section.motif_motion_hint - 1);
    if (policy == RiffPolicy::Evolving) {
      auto iter = state.hint_patterns.find(section.type);
      if (iter == state.hint_patterns.end()) {
        iter =
            state.hint_patterns.emplace(section.type, generateMotifPattern(hint_params, rng)).first;
        state.hint_patterns_original[section.type] = iter->second;
      } else if (!reprise_original_evolving_riff) {
        Tick cycle_length = motif_detail::motifCycleLengthOf(iter->second, motif_params.length);
        evolveRiffPattern(iter->second, cycle_length, rng);
      }
      hint_pattern_ptr = &iter->second;
      // The reprise quotes the opening statement, so it has to reach past every
      // mutation this hint pattern has accumulated since. Freezing the evolution
      // here is not enough: the pattern has already drifted.
      if (reprise_original_evolving_riff) {
        auto original = state.hint_patterns_original.find(section.type);
        if (original != state.hint_patterns_original.end() && !original->second.empty()) {
          hint_pattern_ptr = &original->second;
        }
      }
    } else {
      hint_pattern = generateMotifPattern(hint_params, rng);
      hint_pattern_ptr = &hint_pattern;
    }
  }

  // L2: Determine which pattern to use based on RiffPolicy
  std::vector<NoteEvent>* current_pattern = &pattern;

  if (policy == RiffPolicy::Evolving && reprise_original_evolving_riff &&
      !state.riff_cache.original_pattern.empty()) {
    current_pattern = &state.riff_cache.original_pattern;
  } else if (is_locked && state.riff_cache.cached) {
    current_pattern = &state.riff_cache.pattern;
  } else if (policy == RiffPolicy::Evolving && state.riff_cache.cached) {
    // Gradual transform: mutate the cached riff once per section instead of
    // occasional full regeneration. The riff keeps its identity while its
    // onset cell drifts across the song (Evolving semantics).
    Tick cycle_length =
        motif_detail::motifCycleLengthOf(state.riff_cache.pattern, motif_params.length);
    evolveRiffPattern(state.riff_cache.pattern, cycle_length, rng);
    current_pattern = &state.riff_cache.pattern;
  } else if (policy == RiffPolicy::Free) {
    if (motif_params.repeat_scope == MotifRepeatScope::FullSong) {
      // FullSong keeps one motif identity for the whole song, Free or not.
      current_pattern = &pattern;
    } else {
      auto iter = state.section_patterns.find(section.type);
      if (iter == state.section_patterns.end()) {
        if (rng_util::rollProbability(rng, role_meta.exact_repeat_prob)) {
          state.section_patterns[section.type] = pattern;
        } else {
          section_pattern = generateMotifPattern(params, rng);
          state.section_patterns[section.type] = section_pattern;
        }
        current_pattern = &state.section_patterns[section.type];
      } else {
        current_pattern = &iter->second;
      }
    }
  } else {
    current_pattern = &state.riff_cache.pattern;
  }

  if (!state.riff_cache.cached) {
    state.riff_cache.cached = true;
  }

  // Override pattern with motif_motion_hint if set
  if (hint_pattern_ptr != nullptr && !hint_pattern_ptr->empty()) {
    current_pattern = hint_pattern_ptr;
  }

  return current_pattern;
}

/// @brief Determine whether a motif note should be skipped due to variation,
/// phrase tail rest, density thinning, or vocal response mode.
/// @return true if the note should be skipped
bool shouldSkipMotifNote(const Section& section, Tick absolute_tick, Tick pos, size_t cycle_idx,
                         size_t onset_idx, bool is_rhythm_lock_global, uint8_t current_bar,
                         std::map<uint8_t, size_t>& bar_note_count, const GeneratorParams& params,
                         const MotifParams& motif_params, const MotifContext* vocal_ctx,
                         MotifGenerationState& state, std::mt19937& rng) {
  // Hash-based note omission for variation (non-coordinate-axis, cycle > 0)
  if (cycle_idx > 0 && !is_rhythm_lock_global) {
    Tick pos_in_bar = absolute_tick % TICKS_PER_BAR;
    if (pos_in_bar > 0) {  // Not beat 1
      uint32_t skip_hash = motifVariationHash(params.seed, state.sec_idx, cycle_idx, onset_idx);
      if ((skip_hash % 100) < 8) {
        return true;
      }
    }
  }

  // Phrase tail rest: the riff gives up the second half of the phrase's last
  // bar. The offset is the track's own constant so a later pass that writes
  // into this bar can ask for it rather than restate it.
  {
    uint8_t section_bar = static_cast<uint8_t>(tickToBar(absolute_tick - section.start_tick));
    Tick bar_start = section.start_tick + section_bar * TICKS_PER_BAR;
    Tick silence_start =
        bar_start + phraseTailSilenceOffset(section.phrase_tail_rest, section_bar, section.bars,
                                            MotifGenerator::kPhraseTailSilence);
    if (absolute_tick >= silence_start) {
      return true;
    }
  }

  // Apply density_percent to skip notes
  const uint8_t effective_density = effectiveMotifDensity(section);

  // In coordinate axis mode (RhythmLock), skip density/response thinning
  // to maintain riff consistency - the motif pattern should repeat exactly.
  if (!is_rhythm_lock_global && effective_density < 100) {
    bool should_skip = (rng_util::rollFloat(rng, 0.0f, 100.0f) > effective_density);

    if (should_skip && bar_note_count[current_bar] == 0) {
      should_skip = false;
    }
    if (should_skip) {
      return true;
    }
  }

  // L5: Vocal Coordination - Response Mode (skip in coordinate axis mode)
  if (!is_rhythm_lock_global && vocal_ctx && motif_params.response_mode) {
    bool in_rest = motif_detail::isInVocalRest(absolute_tick, vocal_ctx->rest_positions);
    if (!in_rest) {
      float skip_prob = vocal_ctx->vocal_density * 0.4f;
      if (rng_util::rollProbability(rng, skip_prob) && bar_note_count[current_bar] > 0) {
        return true;
      }
    }
  }

  (void)pos;  // Used by caller for bar calculation
  return false;
}

/// @brief Re-apply avoid note correction after vocal ceiling clamp in coordinate axis mode.
/// Clamping may have changed the pitch to an avoid note for the current chord.
/// @return Corrected pitch
int applyPostCeilingAvoidNote(int adjusted_pitch, Tick absolute_tick, IHarmonyCoordinator* harmony,
                              uint8_t motif_range_low, uint8_t motif_range_high) {
  if (isMotifAvoidNoteAt(adjusted_pitch, *harmony, absolute_tick)) {
    adjusted_pitch = chordToneHelperAt(*harmony, absolute_tick)
                         .nearestInRange(static_cast<uint8_t>(adjusted_pitch), motif_range_low,
                                         motif_range_high);
  }
  return adjusted_pitch;
}

/// @brief Calculate velocity for a motif note including template mode and micro-variation.
/// @return Final velocity value
uint8_t calculateMotifNoteVelocity(const NoteEvent& note, bool is_chorus,
                                   bool is_rhythm_lock_global, const MotifParams& motif_params,
                                   const MotifRoleMeta& role_meta, SectionType section_type,
                                   size_t cycle_idx, size_t onset_idx, Tick absolute_tick,
                                   uint32_t seed, size_t sec_idx, size_t pattern_size) {
  uint8_t vel;
  if (is_rhythm_lock_global && motif_params.rhythm_template != MotifRhythmTemplate::None) {
    // Template mode: use pattern velocity (already has accent weighting)
    vel = note.velocity;
    if (is_chorus) {
      vel = std::min(static_cast<uint8_t>(127), static_cast<uint8_t>(vel + 10));
    }
  } else {
    bool phrase_start = (onset_idx == 0);
    bool phrase_end = (onset_idx + 1 == pattern_size);
    vel = calculateMotifVelocity(role_meta.velocity_base, is_chorus, section_type,
                                 motif_params.velocity_fixed, phrase_start, phrase_end);
  }

  // Hash-based velocity micro-variation for repeated cycles (non-beat-1 notes)
  if (cycle_idx > 0) {
    Tick pos_in_bar = absolute_tick % TICKS_PER_BAR;
    if (pos_in_bar > 0) {
      uint32_t var_hash = motifVariationHash(seed, sec_idx, cycle_idx, onset_idx);
      int vel_offset = static_cast<int>(var_hash % 11) - 5;  // -5 to +5
      vel = static_cast<uint8_t>(std::clamp(static_cast<int>(vel) + vel_offset, 30, 127));
    }
  }

  return vel;
}

/// @brief Resolve final pitch applying monotony tracking or coordinate axis safety valve.
/// @return Final pitch value
uint8_t resolveMotifFinalPitch(int adjusted_pitch, bool is_rhythm_lock_global,
                               IHarmonyCoordinator* harmony, Tick absolute_tick,
                               MotifGenerationState& state, uint8_t motif_range_low,
                               uint8_t motif_range_high) {
  if (is_rhythm_lock_global) {
    // Coordinate axis + Locked: use pitch as-is from pattern + section shift.
    // Safety valve: if same pitch repeated > 8 times, select chord tone alternative.
    uint8_t final_pitch = static_cast<uint8_t>(std::clamp(
        adjusted_pitch, static_cast<int>(motif_range_low), static_cast<int>(motif_range_high)));
    // Break runs earlier than before (was 8). A coordinate-axis riff is allowed
    // to repeat a pitch for emphasis, but 8 identical onsets in a row read as a
    // stuck note. 5 preserves short ostinato repeats while cutting the long
    // monotone runs flagged by the analyzer for BP5/7.
    constexpr int kCoordAxisMonotonyThreshold = 5;
    if (final_pitch == state.motif_prev_pitch) {
      state.motif_consecutive_same++;
    } else {
      state.motif_consecutive_same = 1;
    }
    if (state.motif_consecutive_same > kCoordAxisMonotonyThreshold) {
      final_pitch = selectBestAlternative(final_pitch, harmony, absolute_tick, motif_range_low,
                                          motif_range_high);
    }
    state.motif_prev_pitch = final_pitch;
    return final_pitch;
  }

  // Apply monotony tracking to avoid consecutive same pitches
  // Pass the sounding chord so alternatives are selected from its tones
  ChordToneHelper current_chord = chordToneHelperAt(*harmony, absolute_tick);
  return state.monotony_tracker.trackAndSuggest(static_cast<uint8_t>(adjusted_pitch),
                                                motif_range_low, motif_range_high, &current_chord);
}

/// @brief Emit a motif note in coordinate axis mode (no collision avoidance).
/// Records provenance transforms and handles octave doubling.
void emitMotifNoteCoordAxis(MidiTrack& track, IHarmonyCoordinator& harmony, const NoteEvent& note,
                            Tick absolute_tick, uint8_t final_pitch, uint8_t vel,
                            const MotifPitchResult& pitch_result, bool add_octave,
                            bool add_stab_voice, uint8_t motif_range_low,
                            uint8_t motif_range_high) {
  NoteOptions opts;
  opts.start = absolute_tick;
  opts.duration = note.duration;
  opts.desired_pitch = final_pitch;
  opts.velocity = vel;
  opts.role = TrackRole::Motif;
  opts.preference = PitchPreference::NoCollisionCheck;  // Coordinate axis
  opts.range_low = motif_range_low;
  opts.range_high = motif_range_high;
  opts.source = NoteSource::Motif;
  opts.original_pitch = note.note;  // Track pre-adjustment pitch

  auto added_note_opt = createNoteAndAdd(track, harmony, opts);

  // Record transforms for provenance tracking
#ifdef MIDISKETCH_NOTE_PROVENANCE
  if (added_note_opt) {
    NoteEvent& added_note = track.notes().back();
    if (pitch_result.section_octave_shift != 0) {
      added_note.addTransformStep(
          TransformStepType::OctaveAdjust, note.note,
          static_cast<uint8_t>(note.note + pitch_result.section_octave_shift),
          static_cast<int8_t>(pitch_result.section_octave_shift / 12), 0);
    }
    if (pitch_result.range_octave_up != 0) {
      uint8_t pre_range =
          static_cast<uint8_t>(std::clamp(note.note + pitch_result.section_octave_shift, 0, 127));
      added_note.addTransformStep(TransformStepType::OctaveAdjust, pre_range,
                                  static_cast<uint8_t>(pre_range + pitch_result.range_octave_up),
                                  static_cast<int8_t>(pitch_result.range_octave_up / 12), 1);
    }
    if (pitch_result.sequence_answer_applied) {
      const int semitone_shift = static_cast<int>(pitch_result.sequence_answer_output) -
                                 static_cast<int>(pitch_result.sequence_answer_input);
      added_note.addTransformStep(
          TransformStepType::SequenceTranspose, pitch_result.sequence_answer_input,
          pitch_result.sequence_answer_output, static_cast<int8_t>(semitone_shift), 0);
    }
    if (pitch_result.avoid_note_snapped) {
      uint8_t pre_snap =
          pitch_result.sequence_answer_applied
              ? pitch_result.sequence_answer_output
              : static_cast<uint8_t>(std::clamp(
                    note.note + pitch_result.section_octave_shift + pitch_result.range_octave_up, 0,
                    127));
      added_note.addTransformStep(TransformStepType::ChordToneSnap, pre_snap, final_pitch, 0, 0);
    }
  }
#else
  (void)added_note_opt;  // Suppress unused variable warning
  (void)pitch_result;
#endif

  // Octave doubling in RhythmLock. Skip when the octave layer exceeds the
  // motif range: NoCollisionCheck's range fold would land it back on the base
  // pitch, producing a pointless unison duplicate (counted as a same-pitch
  // run by the monotony checks).
  if (add_octave) {
    int octave_pitch = final_pitch + 12;
    if (octave_pitch <= 108 && octave_pitch <= static_cast<int>(motif_range_high)) {
      uint8_t octave_vel = static_cast<uint8_t>(vel * 0.85f);
      NoteOptions octave_opts = opts;
      octave_opts.desired_pitch = static_cast<uint8_t>(octave_pitch);
      octave_opts.velocity = octave_vel;
      createNoteAndAdd(track, harmony, octave_opts);
    }
  }

  // ChordPulseStabs: add a chord-tone stab voice below the lead pulse.
  // RhythmSync chord-pulse references play these pulses as 2+ voice synth
  // stabs, not single notes. The voice is the highest chord tone at least a
  // 3rd below the lead, so the dyad is always a consonant triad interval.
  if (add_stab_voice && final_pitch >= motif_range_low + 3) {
    ChordToneHelper stab_helper = chordToneHelperAt(harmony, absolute_tick);
    auto candidates =
        stab_helper.allInRange(motif_range_low, static_cast<uint8_t>(final_pitch - 3));
    if (!candidates.empty()) {
      NoteOptions stab_opts = opts;
      stab_opts.desired_pitch = candidates.back();
      stab_opts.velocity = static_cast<uint8_t>(vel * 0.8f);
      createNoteAndAdd(track, harmony, stab_opts);
    }
  }
}

/// @brief Emit a motif note in standard mode with collision avoidance.
/// Updates monotony state and handles octave doubling.
/// @return true if note was emitted, false if skipped
bool emitMotifNoteStandard(MidiTrack& track, IHarmonyCoordinator& harmony, const NoteEvent& note,
                           Tick absolute_tick, uint8_t final_pitch, uint8_t vel, bool add_octave,
                           uint8_t motif_range_low, uint8_t motif_range_high,
                           MotifGenerationState& state) {
  constexpr Tick kSwingMargin = 120;
  Tick check_duration = note.duration + kSwingMargin;

  NoteOptions opts;
  opts.start = absolute_tick;
  opts.duration = check_duration;  // Include swing margin for collision check
  opts.desired_pitch = final_pitch;
  opts.velocity = vel;
  opts.role = TrackRole::Motif;
  opts.preference = PitchPreference::PreserveContour;  // Prefers octave shifts
  opts.range_low = motif_range_low;
  opts.range_high = motif_range_high;
  opts.source = NoteSource::Motif;
  opts.chord_boundary = MotifGenerator::kChordBoundary;
  opts.original_pitch = note.note;  // Track pre-adjustment pitch
  opts.prev_pitch = state.motif_prev_pitch;
  opts.consecutive_same_count = state.motif_consecutive_same;

  const auto resolved =
      resolveClashOffAvoidNotes(harmony, final_pitch, absolute_tick, check_duration,
                                motif_range_low, motif_range_high, state);
  if (!resolved) {
    return false;
  }
  opts.desired_pitch = *resolved;

  auto motif_note = createNoteAndAdd(track, harmony, opts);

  if (!motif_note) {
    return false;
  }

  // The swing margin above widens the collision check window only; restore
  // the pattern's true duration so staccato notes keep their articulation.
  // Harmony registration keeps the wider window (conservative is safe), and
  // chord-boundary clips shorter than the true duration are preserved.
  if (!track.notes().empty()) {
    NoteEvent& added = track.notes().back();
    if (added.start_tick == absolute_tick && added.note == motif_note->note) {
      added.duration = std::min(added.duration, note.duration);
    }
  }

  // Update monotony tracker
  if (motif_note->note == state.motif_prev_pitch) {
    state.motif_consecutive_same++;
  } else {
    state.motif_consecutive_same = 1;
  }
  state.motif_prev_pitch = motif_note->note;

  // L4: Add octave doubling for chorus. The +12 layer must not cross the vocal
  // ceiling, so cap it at motif_range_high (already lowered to the local vocal
  // skyline by the caller).
  if (add_octave) {
    int octave_pitch = motif_note->note + 12;
    if (octave_pitch <= std::min<int>(108, motif_range_high)) {
      uint8_t octave_vel = static_cast<uint8_t>(vel * 0.85f);
      NoteOptions octave_opts;
      octave_opts.start = absolute_tick;
      octave_opts.duration = note.duration;
      octave_opts.desired_pitch = static_cast<uint8_t>(octave_pitch);
      octave_opts.velocity = octave_vel;
      octave_opts.role = TrackRole::Motif;
      octave_opts.preference = PitchPreference::SkipIfUnsafe;  // Optional layer
      octave_opts.range_low = motif_range_low;
      octave_opts.range_high = motif_range_high;
      octave_opts.source = NoteSource::Motif;

      createNoteAndAdd(track, harmony, octave_opts);
    }
  }

  return true;
}

/// @brief Cache section notes for replay: Locked mode (standard and coordinate axis)
/// and the first chorus an Evolving final chorus reprises.
void cacheMotifNotes(const MidiTrack& track, const Section& section, bool is_locked,
                     bool is_rhythm_lock_global, bool is_evolving_first_chorus,
                     MotifGenerationState& state) {
  // Locked mode: cache output notes for this section type
  if (is_locked && !is_rhythm_lock_global &&
      state.locked_note_cache.find(section.type) == state.locked_note_cache.end()) {
    LockedNoteCache cache = recordSectionNotes(track, section, effectiveMotifDensity(section));
    if (!cache.entries.empty()) {
      state.locked_note_cache[section.type] = std::move(cache);
    }
  }

  // RhythmSync coordinate axis + Locked: cache output notes for replay
  if (is_rhythm_lock_global &&
      state.coord_axis_note_cache.find(section.type) == state.coord_axis_note_cache.end()) {
    LockedNoteCache cache = recordSectionNotes(track, section, 100);
    if (!cache.entries.empty()) {
      state.coord_axis_note_cache[section.type] = std::move(cache);
    }
  }

  if (is_evolving_first_chorus && state.first_chorus_notes.entries.empty()) {
    state.first_chorus_notes = recordSectionNotes(track, section, effectiveMotifDensity(section));
  }
}

/// @brief Generate motif notes for a single section.
void generateMotifForSection(MidiTrack& track, const Section& section, const FullTrackContext& ctx,
                             const GeneratorParams& params, MotifGenerationState& state,
                             std::vector<NoteEvent>& pattern, bool is_locked,
                             bool is_rhythm_lock_global, bool is_coda_bridge, RiffPolicy policy,
                             bool reprise_original_evolving_riff, bool is_evolving_first_chorus,
                             uint8_t base_note_override, uint8_t motif_range_high,
                             uint8_t motif_range_low, MotifRole role,
                             const MotifRoleMeta& role_meta, bool enforce_vocal_ceiling) {
  std::mt19937& rng = *ctx.rng;
  IHarmonyCoordinator* harmony = ctx.harmony;
  const MotifContext* vocal_ctx = ctx.vocal_ctx;
  const MotifParams& motif_params = params.motif;

  Tick section_end = section.endTick();
  bool is_chorus = (section.type == SectionType::Chorus);
  bool add_octave =
      is_chorus && motif_params.octave_layering_chorus && role_meta.allow_octave_layer;

  // Resolve pattern and hint pattern
  std::vector<NoteEvent> section_pattern;
  std::vector<NoteEvent> hint_pattern;
  std::vector<NoteEvent>* current_pattern = resolveCurrentPattern(
      pattern, section, params, motif_params, state, is_locked, policy,
      reprise_original_evolving_riff, role_meta, rng, section_pattern, hint_pattern);

  bool sequence_bridge_answer = false;
  if (is_coda_bridge && policy == RiffPolicy::LockedContour &&
      motif_params.rhythm_template != MotifRhythmTemplate::ChordPulseStabs &&
      motif_params.motion != MotifMotion::Ostinato &&
      section.motif_motion_hint != static_cast<uint8_t>(MotifMotion::Ostinato) + 1) {
    std::array<bool, 128> answerable_pitches{};
    size_t distinct_answerable_pitches = 0;
    for (const auto& note : *current_pattern) {
      if (note.duration >= TICKS_PER_BEAT || answerable_pitches[note.note]) continue;
      answerable_pitches[note.note] = true;
      ++distinct_answerable_pitches;
    }
    sequence_bridge_answer = distinct_answerable_pitches >= 3;
  }

  // The statement being tiled is the one that decides the stride. Advancing by
  // the configured bar count instead would restart a longer pattern before it
  // finished, sounding each statement over the previous one.
  Tick motif_length = motif_detail::motifCycleLengthOf(*current_pattern, motif_params.length);

  // Repeat motif across the section
  size_t cycle_idx = 0;
  for (Tick pos = section.start_tick; pos < section_end; pos += motif_length, ++cycle_idx) {
    std::map<uint8_t, size_t> bar_note_count;

    // Per-cycle rhythm variation: references vary onset cells nearly every
    // bar; verbatim repetition reads as mechanical. Coordinate axis mode
    // (RhythmSync) keeps the exact pattern - other tracks sync to it.
    // Voice-limited sections also skip variation: max_moving_voices wants a
    // steady texture, and varied bars defeat the freeze enforcement.
    std::vector<NoteEvent> varied_pattern;
    const std::vector<NoteEvent>* cycle_pattern = current_pattern;
    if (!is_rhythm_lock_global && !reprise_original_evolving_riff &&
        section.max_moving_voices == 0) {
      varied_pattern = applyCycleRhythmVariation(*current_pattern, params.seed, state.sec_idx,
                                                 cycle_idx, motif_length, section.energy, policy);
      cycle_pattern = &varied_pattern;
    }

    size_t onset_idx = 0;
    for (const auto& note : *cycle_pattern) {
      Tick absolute_tick = pos + note.start_tick;
      if (absolute_tick >= section_end) {
        ++onset_idx;
        continue;
      }

      // A partial final cycle is valid for short sections. Keep its onsets,
      // but never let a note (or its octave/stab layer) bleed into the next
      // section.
      NoteEvent section_note = note;
      section_note.duration = std::min(note.duration, section_end - absolute_tick);
      if (section_note.duration == 0) {
        ++onset_idx;
        continue;
      }

      uint8_t current_bar = static_cast<uint8_t>(tickToBar(absolute_tick - pos));

      // Check all skip conditions
      if (shouldSkipMotifNote(section, absolute_tick, pos, cycle_idx, onset_idx,
                              is_rhythm_lock_global, current_bar, bar_note_count, params,
                              motif_params, vocal_ctx, state, rng)) {
        ++onset_idx;
        continue;
      }

      // Apply density_percent for note context
      const uint8_t effective_density = effectiveMotifDensity(section);

      // Per-onset vocal ceiling: lower the effective upper limit to the vocal
      // skyline at this note's time span so the motif never crosses above the
      // vocal. Skipped for RhythmSync (motif is generated before the vocal).
      uint8_t eff_range_high =
          computeVocalCeilingForNote(motif_range_high, enforce_vocal_ceiling, harmony,
                                     absolute_tick, section_note.duration, motif_range_low);

      // Build note context for pitch calculation
      MotifNoteContext note_ctx;
      note_ctx.absolute_tick = absolute_tick;
      note_ctx.section_end = section_end;
      note_ctx.current_bar = current_bar;
      note_ctx.effective_density = effective_density;
      note_ctx.is_rhythm_lock_global = is_rhythm_lock_global;
      note_ctx.sequence_bridge_answer = sequence_bridge_answer && note.duration < TICKS_PER_BEAT &&
                                        isBridgeAnswerOnset(section, absolute_tick) &&
                                        isDiatonic(note.note);
      note_ctx.add_octave = add_octave;
      note_ctx.base_velocity = role_meta.velocity_base;
      note_ctx.role = role;
      note_ctx.section_type = section.type;
      note_ctx.motif_range_high = eff_range_high;
      note_ctx.motif_range_low = motif_range_low;

      // Calculate adjusted pitch
      MotifPitchResult pitch_result =
          calculateMotifPitch(section_note, note_ctx, params, motif_params, harmony, vocal_ctx,
                              base_note_override, rng);

      // Clamp to vocal ceiling
      int adjusted_pitch = std::min(pitch_result.pitch, static_cast<int>(eff_range_high));

      // Re-apply avoid note correction after vocal ceiling clamp (coordinate axis only)
      if (is_rhythm_lock_global) {
        adjusted_pitch = applyPostCeilingAvoidNote(adjusted_pitch, absolute_tick, harmony,
                                                   motif_range_low, eff_range_high);
      }

      // Calculate velocity
      uint8_t vel = calculateMotifNoteVelocity(
          note, is_chorus, is_rhythm_lock_global, motif_params, role_meta, section.type, cycle_idx,
          onset_idx, absolute_tick, params.seed, state.sec_idx, cycle_pattern->size());

      // Resolve final pitch with monotony handling
      uint8_t final_pitch =
          resolveMotifFinalPitch(adjusted_pitch, is_rhythm_lock_global, harmony, absolute_tick,
                                 state, motif_range_low, eff_range_high);

      // Emit note based on mode. Pass eff_range_high so any octave-up shift
      // (PreserveContour) or doubling still respects the vocal ceiling.
      if (is_rhythm_lock_global) {
        bool add_stab_voice =
            (motif_params.rhythm_template == MotifRhythmTemplate::ChordPulseStabs);
        emitMotifNoteCoordAxis(track, *harmony, section_note, absolute_tick, final_pitch, vel,
                               pitch_result, add_octave, add_stab_voice, motif_range_low,
                               eff_range_high);
        bar_note_count[current_bar]++;
      } else {
        if (!emitMotifNoteStandard(track, *harmony, section_note, absolute_tick, final_pitch, vel,
                                   add_octave, motif_range_low, eff_range_high, state)) {
          ++onset_idx;
          continue;
        }
        bar_note_count[current_bar]++;
      }
      ++onset_idx;
    }
  }

  // Cache notes for locked/coordinate axis replay
  cacheMotifNotes(track, section, is_locked, is_rhythm_lock_global, is_evolving_first_chorus,
                  state);
}

}  // namespace

void MotifGenerator::doGenerateFullTrack(MidiTrack& track, const FullTrackContext& ctx) {
  const auto& params = *ctx.params;
  std::mt19937& rng = *ctx.rng;
  IHarmonyCoordinator* harmony = ctx.harmony;
  const MotifContext* vocal_ctx = ctx.vocal_ctx;

  // L1: Generate base motif pattern
  std::vector<NoteEvent> pattern = generateMotifPattern(params, rng);
  ctx.song->setMotifPattern(pattern);

  if (pattern.empty()) return;

  const MotifParams& motif_params = params.motif;

  // L5 (Vocal Coordination Layer): Calculate vocal-aware base note if context provided
  uint8_t base_note_override = 0;
  if (vocal_ctx && motif_params.dynamic_register) {
    base_note_override = motif_detail::calculateMotifRegister(
        vocal_ctx->vocal_low, vocal_ctx->vocal_high, motif_params.register_high,
        motif_params.register_offset);
  }

  const auto& sections = ctx.song->arrangement().sections();

  // Vocal median basis: restrict motif range using vocal median rather than
  // vocal ceiling alone. This prevents pitch concentration at the top of
  // the motif range (e.g., C4/D4/E4 when vocal ceiling is low).
  uint8_t motif_range_high = MOTIF_HIGH;
  uint8_t motif_range_low = MOTIF_LOW;
  {
    Tick song_end = ctx.song->arrangement().totalTicks();
    uint8_t vocal_high = harmony->getHighestPitchForTrackInRange(0, song_end, TrackRole::Vocal);
    uint8_t vocal_low = harmony->getLowestPitchForTrackInRange(0, song_end, TrackRole::Vocal);
    // Floor never drops below MOTIF_LOW; the ceiling keeps at least an octave above it.
    const auto fitToVocalMedian = [&](int vocal_median) {
      motif_range_low =
          static_cast<uint8_t>(std::max(static_cast<int>(MOTIF_LOW), vocal_median - 15));
      motif_range_high = static_cast<uint8_t>(
          std::min(static_cast<int>(MOTIF_HIGH),
                   std::max(vocal_median + 3, static_cast<int>(motif_range_low) + 12)));
    };
    if (vocal_high > 0 && vocal_low > 0) {
      // Use actual vocal data from harmony context (available when vocal is generated first)
      fitToVocalMedian((static_cast<int>(vocal_low) + static_cast<int>(vocal_high)) / 2);
    } else if (vocal_ctx) {
      // Fallback: use config-based vocal range from MotifContext
      // (for RhythmSync where motif is generated before vocal)
      fitToVocalMedian(
          (static_cast<int>(vocal_ctx->vocal_low) + static_cast<int>(vocal_ctx->vocal_high)) / 2);
    }
  }

  // M9: Determine motif role for this track
  MotifRole role = (params.composition_style == CompositionStyle::BackgroundMotif)
                       ? MotifRole::Hook
                       : MotifRole::Texture;
  MotifRoleMeta role_meta = getMotifRoleMeta(role);

  // Initialize shared generation state
  MotifGenerationState state;
  state.riff_cache.pattern = pattern;
  state.riff_cache.original_pattern = pattern;

  // Check if this is RhythmLock mode (coordinate axis)
  RiffPolicy policy = params.riff_policy;
  bool is_locked = isLockedRiffPolicy(policy);
  bool is_rhythm_lock_global = (params.paradigm == GenerationParadigm::RhythmSync) && is_locked;

  // Vocal ceiling enforcement: only when the vocal is generated BEFORE the
  // motif (Traditional and MelodyDriven paradigms). In RhythmSync the motif is
  // the coordinate axis generated first, so no vocal exists to clamp against.
  bool enforce_vocal_ceiling = (params.paradigm != GenerationParadigm::RhythmSync);

  for (size_t section_idx = 0; section_idx < sections.size(); ++section_idx) {
    const auto& section = sections[section_idx];
    const bool coda_bridge = is_rhythm_lock_global && policy == RiffPolicy::LockedContour &&
                             section.type == SectionType::Bridge && section.bars >= 16 &&
                             !hasTrack(section.track_mask, TrackMask::Vocal) &&
                             section_idx + 1 < sections.size() &&
                             sections[section_idx + 1].type == SectionType::Chorus &&
                             sections[section_idx + 1].drop_style == ChorusDropStyle::DrumHit;
    if (shouldSkipSection(section)) {
      state.sec_idx++;
      continue;
    }

    // Locked mode: replay cached notes for repeat section types
    if (is_locked && !is_rhythm_lock_global) {
      auto cache_it = state.locked_note_cache.find(section.type);
      if (cache_it != state.locked_note_cache.end()) {
        replayCachedNotesLocked(track, section, cache_it->second, harmony, state, motif_range_high,
                                motif_range_low, enforce_vocal_ceiling, rng);
        state.sec_idx++;
        continue;
      }
    }

    // RhythmSync coordinate axis + Locked: replay cached notes with avoid correction.
    if (is_rhythm_lock_global) {
      if (replayCachedNotesCoordinateAxis(track, section, harmony, state, motif_range_high,
                                          motif_range_low)) {
        state.sec_idx++;
        continue;
      }
    }

    const ChorusOccurrence chorus_occurrence =
        classifyChorusOccurrence(sections, section_idx, TrackMask::Motif);
    const bool is_evolving = policy == RiffPolicy::Evolving;

    // Evolving final chorus: reprise the first chorus as it was heard.
    if (is_evolving && chorus_occurrence == ChorusOccurrence::Final &&
        !state.first_chorus_notes.entries.empty()) {
      replayCachedNotesLocked(track, section, state.first_chorus_notes, harmony, state,
                              motif_range_high, motif_range_low, enforce_vocal_ceiling, rng);
      state.sec_idx++;
      continue;
    }

    // A chorus with no earlier one to quote reaches back to the riff the song opened with.
    const bool reprise_original_evolving_riff =
        is_evolving && (chorus_occurrence == ChorusOccurrence::Final ||
                        chorus_occurrence == ChorusOccurrence::Only);
    const bool is_evolving_first_chorus =
        is_evolving && chorus_occurrence == ChorusOccurrence::First;
    generateMotifForSection(
        track, section, ctx, params, state, pattern, is_locked, is_rhythm_lock_global, coda_bridge,
        policy, reprise_original_evolving_riff, is_evolving_first_chorus, base_note_override,
        motif_range_high, motif_range_low, role, role_meta, enforce_vocal_ceiling);

    state.sec_idx++;
  }

  // A note held into a chord it rubs a semitone against is released before the
  // change. The motif is registered when this returns, and every track voiced
  // after it reads that registration: a tail cut only later is a sound the bass
  // and chord have already given up their roots to, and that never plays.
  trimSustainsAtDissonantChordChanges(track, *harmony);

  // Post-generation avoid note correction is no longer needed because
  // secondary dominants are now pre-registered in the harmony context
  // before track generation (see secondary_dominant_planner.h).
}

}  // namespace midisketch
