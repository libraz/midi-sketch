/**
 * @file melody_designer.cpp
 * @brief Implementation of MelodyDesigner track generation.
 */

#include "track/vocal/melody_designer.h"

#include <algorithm>
#include <cmath>

#include "core/chord_utils.h"
#include "core/harmonic_rhythm.h"
#include "core/hook_utils.h"
#include "core/i_harmony_context.h"
#include "core/melody_embellishment.h"
#include "core/motif_transform.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/phrase_patterns.h"
#include "core/pitch_utils.h"
#include "core/rng_util.h"
#include "core/timing_constants.h"
#include "core/velocity.h"
#include "core/velocity_helper.h"
#include "core/vocal_style_profile.h"
#include "track/melody/constraint_pipeline.h"
#include "track/melody/contour_direction.h"
#include "track/melody/hook_rhythm_patterns.h"
#include "track/melody/isolated_note_resolver.h"
#include "track/melody/leap_resolution.h"
#include "track/melody/melody_utils.h"
#include "track/melody/motif_support.h"
#include "track/melody/note_constraints.h"
#include "track/melody/pitch_constraints.h"
#include "track/melody/pitch_resolver.h"
#include "track/melody/rhythm_generator.h"
#include "track/melody/skeleton.h"
#include "track/vocal/phrase_planner.h"
#include "track/vocal/vocal_helpers.h"

namespace midisketch {

// Import melody submodule symbols
using melody::getBaseBreathDuration;
using melody::getBreathDuration;
using melody::getDirectionBiasForContour;
using melody::getMotifWeightForSection;
using melody::getRhythmUnit;
using melody::LeapResolutionState;
using melody::LockedRhythmContext;
// Free functions (formerly wrapped by MelodyDesigner methods)
using melody::applyDirectionInertia;
using melody::applyPitchChoice;
using melody::calculateTargetPitch;
using melody::evaluateWithGlobalMotif;
using melody::extractGlobalMotif;
using melody::generateMoraTimedRhythm;
using melody::generatePhraseRhythm;
using melody::getEffectivePlateauRatio;
using melody::getMaxStepInVowelSection;
using melody::getStabilizeStep;
using melody::isInSameVowelSection;
using melody::selectPitchChoice;
using melody::selectPitchForLockedRhythmEnhanced;
using melody::shouldLeap;

namespace {

// Default velocity for melody notes
constexpr uint8_t DEFAULT_VELOCITY = 100;

// Local wrapper - uses submodule function
int getEffectiveMaxInterval(SectionType section_type, uint8_t ctx_max_leap) {
  return melody::getEffectiveMaxInterval(section_type, ctx_max_leap);
}

Tick getPickupDuration(AnticipationRestMode mode) {
  switch (mode) {
    case AnticipationRestMode::Subtle:
      return TICK_SIXTEENTH;
    case AnticipationRestMode::Moderate:
      return TICK_EIGHTH;
    case AnticipationRestMode::Pronounced:
      return TICK_QUARTER;
    case AnticipationRestMode::Off:
    default:
      return 0;
  }
}

// Import additional submodule functions
using melody::applySequentialTransposition;
using melody::calculatePhraseCount;
using melody::getAnchorTonePitch;
using melody::getHookRhythmPatternCount;
using melody::getHookRhythmPatterns;
using melody::getNearestSafeChordTone;
using melody::HookRhythmPattern;
using melody::isAvoidNoteWithChord;
using melody::isAvoidNoteWithRoot;
using melody::selectHookRhythmPatternIndex;

/// Calculate effective subdivision ratio considering BPM and mora mode.
///
/// BPM scaling:
///   - Low BPM (<=80): long notes are natural → ×0.5
///   - Mid BPM (80-120): linear interpolation → 0.5→1.0
///   - High BPM (120-160): remaining long notes stand out → 1.0→1.3
///   - Very high (>160): cap → ×1.3
///
/// MoraTimed phrases already use their own word-group rhythm generator; they
/// need no post-hoc density scaling here.
float calcEffectiveSubRatio(float base_ratio, uint16_t bpm, bool is_mora_timed) {
  float bpm_factor;
  if (bpm <= 80) {
    bpm_factor = 0.5f;
  } else if (bpm <= 120) {
    bpm_factor = 0.5f + static_cast<float>(bpm - 80) * 0.0125f;  // 0.5→1.0
  } else if (bpm <= 160) {
    bpm_factor = 1.0f + static_cast<float>(bpm - 120) * 0.0075f;  // 1.0→1.3
  } else {
    bpm_factor = 1.3f;
  }

  (void)is_mora_timed;
  return std::min(0.5f, base_ratio * bpm_factor);
}

/// Syllabic subdivision: split long notes into repeated same-pitch notes.
/// @param notes      Input melody notes
/// @param ratio      Probability of subdividing each eligible note (0.0-0.5)
/// @param bpm        Beats per minute (for singability check)
/// @param min_ms     Minimum singable note duration in milliseconds
/// @param rng        Random number generator
std::vector<NoteEvent> subdivideSyllabic(const std::vector<NoteEvent>& notes, float ratio,
                                         uint16_t bpm, float min_ms, std::mt19937& rng) {
  if (notes.empty() || ratio <= 0.0f) {
    return notes;
  }

  // Calculate minimum singable duration in ticks
  Tick min_ticks = static_cast<Tick>(min_ms / 1000.0f * (bpm / 60.0f) * TICKS_PER_BEAT);
  if (min_ticks < TICK_SIXTEENTH) {
    min_ticks = TICK_SIXTEENTH;
  }

  std::vector<NoteEvent> result;
  result.reserve(notes.size() * 2);  // Estimate

  for (size_t i = 0; i < notes.size(); ++i) {
    const auto& note = notes[i];

    // Only a note of at least a quarter is re-articulated.
    //
    // This shadows the singability floor below: min_ticks is a sixteenth at its
    // smallest, so the `duration < min_ticks * 2` test can never reject a note
    // that has passed here, and reads as redundant. It is not. The floor says
    // what the singer can get out, and a pair of sixteenths is inside it at
    // idol tempos; this says what the device is for. Splitting a quarter into
    // two eighths re-articulates a held note, and splitting an eighth into two
    // sixteenths is a more emphatic figure that belongs to a much smaller share
    // of a line -- one probability cannot govern both, and with only one
    // configured, admitting the eighth makes the emphatic figure as common as
    // the ordinary one. Removing this raised the idol vocal's share of notes at
    // or under a sixteenth from 0.058 to 0.214 against a reference band that
    // ends at 0.123, in exchange for bringing its note density inside its own
    // band: a trade, not a gain. Anything that replaces this floor has to keep
    // the two figures at different rates.
    if (note.duration < TICK_QUARTER) {
      result.push_back(note);
      continue;
    }

    // Skip last note in phrase (phrase ending should sustain)
    if (i + 1 >= notes.size()) {
      result.push_back(note);
      continue;
    }

    // Skip if there's a gap before next note (rest before = sustain)
    Tick note_end = note.start_tick + note.duration;
    if (note_end < notes[i + 1].start_tick) {
      result.push_back(note);
      continue;
    }

    // Probability check
    if (!rng_util::rollProbability(rng, ratio)) {
      result.push_back(note);
      continue;
    }

    // Determine split count
    int split_count = 2;
    if (note.duration >= min_ticks * 4) {
      // 30% chance of 4-split for long notes
      split_count = rng_util::rollProbability(rng, 0.3f) ? 4 : 2;
    } else if (note.duration < min_ticks * 2) {
      // Too short to split
      result.push_back(note);
      continue;
    }

    // Calculate split duration, quantized to 16th note grid
    Tick raw_dur = note.duration / split_count;
    Tick split_dur = (raw_dur / TICK_SIXTEENTH) * TICK_SIXTEENTH;
    if (split_dur < min_ticks) {
      // Fallback: try 2-split if 4-split was too small
      if (split_count == 4) {
        split_count = 2;
        raw_dur = note.duration / 2;
        split_dur = (raw_dur / TICK_SIXTEENTH) * TICK_SIXTEENTH;
      }
      if (split_dur < min_ticks) {
        result.push_back(note);
        continue;
      }
    }

    // Generate subdivided notes
    Tick current_tick = note.start_tick;
    for (int s = 0; s < split_count; ++s) {
      NoteEvent sub_note = note;
      sub_note.start_tick = current_tick;
      // Last segment gets remaining duration
      if (s == split_count - 1) {
        sub_note.duration = note.start_tick + note.duration - current_tick;
      } else {
        sub_note.duration = split_dur;
      }
      // Velocity micro-variation
      int vel_delta = rng_util::rollRange(rng, -4, 4);
      sub_note.velocity =
          static_cast<uint8_t>(std::clamp(static_cast<int>(note.velocity) + vel_delta, 1, 127));
      sub_note.is_syllabic_subdivision = true;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      sub_note.prov_source = static_cast<uint8_t>(NoteSource::SyllabicSub);
#endif
      result.push_back(sub_note);
      current_tick += split_dur;
    }
  }

  return result;
}

/// @brief Rhythm of a phrase's first bar, read back from the notes it produced.
/// @return Empty when a note sits off the sixteenth grid (a triplet phrase is not restated)
std::vector<RhythmNote> headRhythmOf(const std::vector<NoteEvent>& notes, Tick phrase_start) {
  std::vector<RhythmNote> head;
  for (size_t i = 0; i < notes.size(); ++i) {
    if (notes[i].start_tick < phrase_start) continue;  // pickup
    const Tick offset = notes[i].start_tick - phrase_start;
    if (offset >= TICKS_PER_BAR) break;
    if (offset % TICK_SIXTEENTH != 0) return {};
    // A note runs to the next onset unless a rest of an eighth or more follows it.
    Tick length = notes[i].duration;
    if (i + 1 < notes.size() &&
        notes[i + 1].start_tick < notes[i].start_tick + length + TICK_EIGHTH) {
      length = notes[i + 1].start_tick - notes[i].start_tick;
    }
    const float beat = static_cast<float>(offset) / TICKS_PER_BEAT;
    head.push_back(
        {beat, static_cast<float>(length) / TICK_EIGHTH, static_cast<int>(beat) % 2 == 0});
  }
  return head;
}

/// @brief Open @p rhythm with @p head, keeping its own onsets from where the head ends.
void restateHeadRhythm(std::vector<RhythmNote>& rhythm, const std::vector<RhythmNote>& head) {
  if (head.size() < 2) return;
  constexpr float kBeatsPerBar = 4.0f;
  const float head_end = std::max(kBeatsPerBar, head.back().beat + head.back().eighths * 0.5f);
  std::vector<RhythmNote> restated = head;
  for (const auto& rn : rhythm) {
    if (rn.beat >= head_end) restated.push_back(rn);
  }
  // A phrase with nothing of its own after the head would be the head alone.
  if (restated.size() > head.size()) rhythm = std::move(restated);
}

/// @brief Apply cadence constraint based on phrase pair role.
/// Antecedent phrases should end on non-root (3rd/5th) for tension.
/// Consequent phrases should resolve to root for resolution.
void applyPhrasePairCadence(std::vector<NoteEvent>& notes, PhrasePairRole pair_role,
                            const IHarmonyContext& harmony, uint8_t vocal_low, uint8_t vocal_high) {
  if (notes.empty() || pair_role == PhrasePairRole::Independent) {
    return;
  }

  NoteEvent& last_note = notes.back();
  // The cadence resolves onto the chord the timeline states at this tick, not
  // onto the triad the degree would build: where a secondary dominant is
  // registered, its raised third is the tone the phrase is asking to land on,
  // and the degree's own diatonic third is a semitone away from it.
  const ChordTones chord_tones = harmony.getChordTonesAt(last_note.start_tick);
  int pitch_class = getPitchClass(last_note.note);

  // Root pitch class for the current chord degree
  int root_pc = chord_tones.empty() ? 0 : chord_tones[0];
  bool is_root = (pitch_class == root_pc);

  // The cadence can move the phrase's last note by up to a tritone. A note that
  // arrives at a pitch its own history does not reach is unreadable in
  // provenance: the analyzer attributes the landing tone to the phrase's
  // melodic decisions, and the pass that actually chose it leaves no mark.
  auto landOn = [&last_note](uint8_t new_pitch) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (last_note.note != new_pitch) {
      last_note.addTransformStep(TransformStepType::ChordToneSnap, last_note.note, new_pitch, 0, 0);
    }
#endif
    last_note.note = new_pitch;
  };

  if (pair_role == PhrasePairRole::Antecedent && is_root && chord_tones.size() >= 2) {
    // Antecedent ends on root -> move to nearest 3rd or 5th
    int target_pc = chord_tones[1];  // 3rd is usually chord_tones[1]
    int current = static_cast<int>(last_note.note);
    // Find nearest note with target pitch class within vocal range
    for (int offset = 0; offset <= 6; ++offset) {
      int up_pitch = current + offset;
      int down_pitch = current - offset;
      if (up_pitch <= vocal_high && up_pitch >= vocal_low && (up_pitch % 12) == target_pc) {
        auto new_pitch = static_cast<uint8_t>(up_pitch);
        if (harmony.isConsonantWithOtherTracks(new_pitch, last_note.start_tick, last_note.duration,
                                               TrackRole::Vocal)) {
          landOn(new_pitch);
          return;
        }
      }
      if (down_pitch >= vocal_low && down_pitch <= vocal_high && (down_pitch % 12) == target_pc) {
        auto new_pitch = static_cast<uint8_t>(down_pitch);
        if (harmony.isConsonantWithOtherTracks(new_pitch, last_note.start_tick, last_note.duration,
                                               TrackRole::Vocal)) {
          landOn(new_pitch);
          return;
        }
      }
    }
  } else if (pair_role == PhrasePairRole::Consequent && !is_root) {
    // Consequent not on root -> move to nearest root within vocal range
    int current = static_cast<int>(last_note.note);
    for (int offset = 0; offset <= 6; ++offset) {
      int up_pitch = current + offset;
      int down_pitch = current - offset;
      if (up_pitch <= vocal_high && up_pitch >= vocal_low && (up_pitch % 12) == root_pc) {
        auto new_pitch = static_cast<uint8_t>(up_pitch);
        if (harmony.isConsonantWithOtherTracks(new_pitch, last_note.start_tick, last_note.duration,
                                               TrackRole::Vocal)) {
          landOn(new_pitch);
          return;
        }
      }
      if (down_pitch >= vocal_low && down_pitch <= vocal_high && (down_pitch % 12) == root_pc) {
        auto new_pitch = static_cast<uint8_t>(down_pitch);
        if (harmony.isConsonantWithOtherTracks(new_pitch, last_note.start_tick, last_note.duration,
                                               TrackRole::Vocal)) {
          landOn(new_pitch);
          return;
        }
      }
    }
  }
}

}  // namespace

std::vector<NoteEvent> MelodyDesigner::generateSection(
    const MelodyTemplate& tmpl, const SectionContext& ctx, const IHarmonyContext& harmony,
    std::mt19937& rng, bool commit_hook_repetition, bool* generated_hook_out) {
  std::vector<NoteEvent> result;
  bool generated_hook = false;
  hook_cache_.section_statements = 0;

  // Phrase plan: the caller's when it supplied one (it knows the rhythm lock
  // and the section flow), otherwise planned here from the section context.
  PhrasePlan plan =
      ctx.phrase_plan != nullptr
          ? *ctx.phrase_plan
          : PhrasePlanner::buildPlan(ctx.section_type, ctx.section_start, ctx.section_end,
                                     ctx.section_bars, ctx.mood, ctx.vocal_style, nullptr, ctx.bpm,
                                     ctx.phrase_length_bars, ctx.anticipation_rest);
  if (ctx.disable_breathing_gaps) {
    for (auto& phrase : plan.phrases) {
      phrase.breath_before = 0;
      phrase.breath_after = 0;
      phrase.singable_end = phrase.end_tick;
    }
  }

  int prev_pitch = -1;
  int direction_inertia = 0;
  // First-bar rhythm of the antecedent the next consequent answers.
  std::vector<RhythmNote> antecedent_head;
  uint8_t antecedent_beats = 0;

  for (const auto& planned : plan.phrases) {
    // Calculate actual beats for this phrase
    uint8_t actual_beats = planned.beats;
    if (actual_beats < 2) continue;

    // Set up phrase context from plan
    SectionContext phrase_ctx = ctx;
    phrase_ctx.sub_phrase_index = planned.arc_stage;
    phrase_ctx.forced_contour = planned.contour;
    phrase_ctx.density_modifier *= planned.density_modifier;

    Tick phrase_start = planned.start_tick;
    // TODO(anacrusis): Future pickup note implementation should place notes
    // BEFORE phrase_start (in the previous phrase's tail guard zone),
    // not delay phrase_start forward. See AnticipationRestMode.

    // Generate hook or melody phrase
    // Skip hook for UltraVocaloid (high thirtysecond_ratio) - needs continuous machine-gun passages
    // HookIntensity::Off writes no hook: the phrase is an ordinary melody phrase.
    bool use_hook = planned.is_hook_position && tmpl.hook_note_count > 0 &&
                    phrase_ctx.thirtysecond_ratio < 0.8f &&
                    phrase_ctx.hook_intensity != HookIntensity::Off;

    // A consequent restates the first bar of its antecedent's rhythm; what each
    // of the two gains from embellishment afterwards is its own.
    const bool answers = !use_hook && planned.pair_role == PhrasePairRole::Consequent &&
                         antecedent_beats == actual_beats;

    PhraseResult phrase_result;
    if (use_hook) {
      generated_hook = true;
      Tick phrase_end = planned.end_tick - planned.breath_after;
      phrase_result =
          generateHook(tmpl, phrase_start, phrase_end, phrase_ctx, prev_pitch, harmony, rng);
    } else {
      phrase_result = generateMelodyPhrase(
          tmpl, phrase_start, actual_beats, phrase_ctx, prev_pitch, direction_inertia, harmony, rng,
          planned.target_note_count, answers ? &antecedent_head : nullptr);
    }
    antecedent_head.clear();
    antecedent_beats = 0;
    if (planned.pair_role == PhrasePairRole::Antecedent) {
      antecedent_head = headRhythmOf(phrase_result.notes, phrase_start);
      antecedent_beats = actual_beats;
    }

    // Apply sequential transposition for B sections (Zekvenz effect)
    // Creates ascending sequence: each phrase rises by 2-4-5 semitones
    applySequentialTransposition(phrase_result.notes, planned.phrase_index, ctx.section_type,
                                 ctx.key_offset, ctx.vocal_low, ctx.vocal_high);

    // Apply cadence constraint based on antecedent-consequent pair role
    applyPhrasePairCadence(phrase_result.notes, planned.pair_role, harmony, ctx.vocal_low,
                           ctx.vocal_high);

    // Optional anacrusis/pickup: place a short note just before non-initial phrases
    // when an anticipation rest mode reserves enough tail space.
    Tick pickup_duration = getPickupDuration(phrase_ctx.anticipation_rest);
    if (pickup_duration > 0 && planned.phrase_index > 0 && !phrase_result.notes.empty() &&
        phrase_start >= ctx.section_start + pickup_duration) {
      Tick pickup_start = phrase_start - pickup_duration;
      bool has_space = true;
      if (!result.empty()) {
        Tick prev_end = result.back().start_tick + result.back().duration;
        has_space = (prev_end + TICK_SIXTEENTH <= pickup_start);
        if (!has_space && pickup_start > TICK_SIXTEENTH) {
          Tick max_prev_end = pickup_start - TICK_SIXTEENTH;
          NoteEvent& prev_note = result.back();
          if (max_prev_end >= prev_note.start_tick + TICK_SIXTEENTH) {
            prev_note.duration = max_prev_end - prev_note.start_tick;
            has_space = true;
          }
        }
      }

      if (has_space) {
        const NoteEvent& first_note = phrase_result.notes.front();
        const ChordTones pickup_tones = melody::vocalSnapTonesAt(harmony, pickup_start);
        int pickup_pitch = melody::nearestPitchInSet(pickup_tones, first_note.note, 0, 127);
        pickup_pitch = std::clamp(pickup_pitch, static_cast<int>(ctx.vocal_low),
                                  static_cast<int>(ctx.vocal_high));
        if (!result.empty()) {
          pickup_pitch = melody::nearestPitchInSetWithinInterval(
              pickup_tones, pickup_pitch, result.back().note,
              getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones), ctx.vocal_low,
              ctx.vocal_high, &ctx.tessitura);
        }

        uint8_t pickup_velocity =
            static_cast<uint8_t>(std::max(1, static_cast<int>(first_note.velocity) - 12));
        NoteEvent pickup = createNoteWithoutHarmony(
            pickup_start, pickup_duration, static_cast<uint8_t>(pickup_pitch), pickup_velocity);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        pickup.prov_source = static_cast<uint8_t>(NoteSource::MelodyPhrase);
        pickup.prov_chord_degree = harmony.getChordDegreeAt(pickup_start);
        pickup.prov_lookup_tick = pickup_start;
        pickup.prov_original_pitch = static_cast<uint8_t>(pickup_pitch);
#endif
        phrase_result.notes.insert(phrase_result.notes.begin(), pickup);
      }
    }

    // Append notes to result, enforcing interval constraint between phrases
    int max_phrase_interval = getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones);
    for (const auto& note : phrase_result.notes) {
      NoteEvent adjusted_note = note;
      // Check interval with previous note in result
      if (!result.empty()) {
        int prev_note_pitch = result.back().note;
        int interval = std::abs(static_cast<int>(adjusted_note.note) - prev_note_pitch);
        if (interval > max_phrase_interval) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          uint8_t old_pitch = adjusted_note.note;
#endif
          // Pull the leap back onto a tone of the chord sounding here
          uint8_t interval_fixed = static_cast<uint8_t>(melody::nearestPitchInSetWithinInterval(
              melody::vocalSnapTonesAt(harmony, adjusted_note.start_tick), adjusted_note.note,
              prev_note_pitch, max_phrase_interval, ctx.vocal_low, ctx.vocal_high, &ctx.tessitura));
          // Re-verify collision safety after interval fix
          if (harmony.isConsonantWithOtherTracks(interval_fixed, adjusted_note.start_tick,
                                                 adjusted_note.duration, TrackRole::Vocal)) {
            adjusted_note.note = interval_fixed;
          }
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (old_pitch != adjusted_note.note) {
            adjusted_note.prov_original_pitch = old_pitch;
            adjusted_note.addTransformStep(TransformStepType::IntervalFix, old_pitch,
                                           adjusted_note.note, 0, 0);
          }
#endif
        }
      }
      // ABSOLUTE CONSTRAINT: Ensure pitch is on scale (prevents chromatic notes)
#ifdef MIDISKETCH_NOTE_PROVENANCE
      uint8_t pre_snap_pitch = adjusted_note.note;
#endif
      int snapped = snapToNearestScaleTone(adjusted_note.note, ctx.key_offset);
      uint8_t snapped_clamped = static_cast<uint8_t>(
          std::clamp(snapped, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high)));
      // Re-verify collision safety after scale snap
      if (snapped_clamped != adjusted_note.note &&
          !harmony.isConsonantWithOtherTracks(snapped_clamped, adjusted_note.start_tick,
                                              adjusted_note.duration, TrackRole::Vocal)) {
        snapped_clamped = adjusted_note.note;  // Keep original if snap introduces collision
      }
      adjusted_note.note = snapped_clamped;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      if (pre_snap_pitch != adjusted_note.note) {
        if (adjusted_note.prov_original_pitch == 0) {
          adjusted_note.prov_original_pitch = pre_snap_pitch;
        }
        adjusted_note.addTransformStep(TransformStepType::ScaleSnap, pre_snap_pitch,
                                       adjusted_note.note, 0, 0);
      }
#endif
      result.push_back(adjusted_note);
    }

    // Insert an inter-phrase breath gap by shortening the last note of this
    // phrase so it ends at singable_end (= end_tick - breath_after). Without
    // this, consecutive phrases produce one continuous, un-breathable stream
    // that runs for an entire section. The breath gap must be at least a
    // half-beat (TICK_EIGHTH) for the phrase boundary to register as a real
    // breath; otherwise it is perceived as continuous singing.
    if (planned.breath_after > 0 && !phrase_result.notes.empty() && !result.empty()) {
      Tick breath = std::max<Tick>(planned.breath_after, TICK_EIGHTH);
      Tick singable_end = (planned.end_tick > breath) ? (planned.end_tick - breath) : 0;
      NoteEvent& last = result.back();
      Tick last_end = last.start_tick + last.duration;
      if (last_end > singable_end && singable_end > last.start_tick + TICK_SIXTEENTH) {
        last.duration = singable_end - last.start_tick;
      }
    }

    // Update state for next phrase
    // Use actual last pitch after transposition and adjustment (not original)
    if (!result.empty()) {
      prev_pitch = result.back().note;
    } else {
      prev_pitch = phrase_result.last_pitch;
    }
    direction_inertia = phrase_result.direction_inertia;
  }

  // Apply melodic embellishment (non-chord tones) if enabled
  if (ctx.enable_embellishment && !result.empty()) {
    EmbellishmentConfig emb_config = MelodicEmbellisher::getConfigForMood(ctx.mood);
    // Scale NCT density for later occurrences (2nd chorus gets 1.2x, 3rd+ gets 1.4x).
    // A later occurrence restates its cached melody, so this reaches only the
    // bars it writes past the restated ones.
    emb_config.adjustForOccurrence(ctx.section_occurrence);
    std::vector<std::pair<Tick, Tick>> breath_ranges;
    breath_ranges.reserve(plan.phrases.size());
    for (const auto& planned : plan.phrases) {
      if (planned.breath_after > 0 && planned.end_tick > planned.breath_after) {
        breath_ranges.emplace_back(planned.end_tick - planned.breath_after, planned.end_tick);
      }
    }
    result = MelodicEmbellisher::embellish(result, emb_config, harmony, ctx.key_offset, rng,
                                           breath_ranges);
  }

  // Final downbeat chord-tone enforcement with interval constraint.
  // Ensures all notes on beat 1 sound a chord tone (or a figure the shared
  // legality rule licenses) even after embellishment, and re-applies the
  // section/blueprint-aware maximum interval.
  //
  // The accented dissonance that resolves down by step is the point of an
  // expressive pop or ballad vocal, so melody::classifyVocalTone -- the same
  // rule the collision-avoidance and post-generation passes ask -- decides what
  // may stay. Using one rule is what keeps a figure admitted here from being
  // flattened onto its resolution pitch further down the pipeline.
  int prev_final_pitch = -1;
  int effective_max_interval = getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones);
  for (size_t note_idx = 0; note_idx < result.size(); ++note_idx) {
    auto& note = result[note_idx];
    Tick bar_pos = positionInBar(note.start_tick);
    bool is_downbeat = bar_pos < TICKS_PER_BEAT / 4;
    if (is_downbeat) {
      const ChordTones chord_tones = melody::vocalSnapTonesAt(harmony, note.start_tick);
      melody::MelodicNeighborhood neighborhood = melody::neighborhoodAt(result, note_idx);
      // The walk decides each note against the pitch the previous one was left
      // with, not the one it was written with, so the interval this snap tries
      // to preserve is the interval that will actually be sung.
      neighborhood.prev_pitch = prev_final_pitch;
      const melody::ToneLegality legality =
          melody::classifyVocalTone(harmony, note.note, neighborhood, ctx.key_offset);
      if (legality != melody::ToneLegality::ChordTone) {
        if (legality == melody::ToneLegality::Illegal) {
          // Use interval-aware snapping to preserve melodic contour
          uint8_t old_pitch = note.note;
          int new_pitch;
          if (prev_final_pitch >= 0) {
            new_pitch = melody::nearestPitchInSetWithinInterval(
                chord_tones, note.note, prev_final_pitch, effective_max_interval, ctx.vocal_low,
                ctx.vocal_high, &ctx.tessitura);
          } else {
            new_pitch = melody::nearestPitchInSet(chord_tones, note.note, 0, 127);
          }
          // Defensive clamp to ensure vocal range is respected
          new_pitch = std::clamp(new_pitch, static_cast<int>(ctx.vocal_low),
                                 static_cast<int>(ctx.vocal_high));
          // Re-verify collision safety after chord tone snap
          if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(new_pitch), note.start_tick,
                                                  note.duration, TrackRole::Vocal)) {
            new_pitch = old_pitch;  // Keep original if snap introduces collision
          }
          note.note = static_cast<uint8_t>(new_pitch);
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (old_pitch != note.note) {
            note.prov_original_pitch = old_pitch;
            note.addTransformStep(TransformStepType::ChordToneSnap, old_pitch, note.note, 0, 0);
          }
#endif
        }
      }
    }
    // Enforce interval constraint between all consecutive notes
    if (prev_final_pitch >= 0) {
      int interval = std::abs(static_cast<int>(note.note) - prev_final_pitch);
      if (interval > effective_max_interval) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t old_pitch = note.note;
#endif
        int constrained_pitch = melody::nearestPitchInSetWithinInterval(
            melody::vocalSnapTonesAt(harmony, note.start_tick), note.note, prev_final_pitch,
            effective_max_interval, ctx.vocal_low, ctx.vocal_high, &ctx.tessitura);
        // Defensive clamp to ensure vocal range is respected
        constrained_pitch = std::clamp(constrained_pitch, static_cast<int>(ctx.vocal_low),
                                       static_cast<int>(ctx.vocal_high));
        // Re-verify collision safety after interval fix
        if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(constrained_pitch),
                                                note.start_tick, note.duration, TrackRole::Vocal)) {
          constrained_pitch = note.note;  // Keep original if fix introduces collision
        }
        note.note = static_cast<uint8_t>(constrained_pitch);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (old_pitch != note.note) {
          note.prov_original_pitch = old_pitch;
          note.addTransformStep(TransformStepType::IntervalFix, old_pitch, note.note, 0, 0);
        }
#endif
      }
    }
    prev_final_pitch = note.note;
  }

  // Syllabic subdivision: split long same-pitch notes for lyric syllables.
  //
  // A locked rhythm does not pass through here, so the paradigm whose reference
  // songs want this most never gets it. Under RhythmSync the vocal takes its
  // onsets from the coordinate-axis track and is built by the locked-rhythm
  // path instead; the ratio is configured for those blueprints and the split
  // runs zero times in their output. Their reference vocals put more than half
  // their notes at or under a sixteenth, and the generated ones put well under
  // one percent there.
  //
  // Moving the call is not the fix on its own. The locked vocal cannot be
  // denser than the rhythm it is locked to, and that rhythm is the motif's,
  // which is itself at the bottom of its own reference band. A syllable pair
  // added here would be a syllable the coordinate axis never played.
  if (ctx.syllabic_sub_ratio > 0.0f && !result.empty()) {
    float min_ms = isHighEnergyVocalStyle(ctx.vocal_style) ? 80.0f : 120.0f;
    float effective_ratio =
        calcEffectiveSubRatio(ctx.syllabic_sub_ratio, ctx.bpm, ctx.is_mora_timed);
    if (effective_ratio > 0.0f) {
      result = subdivideSyllabic(result, effective_ratio, ctx.bpm, min_ms, rng);
    }
  }

  // Remove duplicate notes at same tick (can happen from phrase boundary edge cases)
  if (result.size() > 1) {
    std::vector<NoteEvent> deduplicated;
    deduplicated.reserve(result.size());
    deduplicated.push_back(result[0]);
    for (size_t i = 1; i < result.size(); ++i) {
      if (result[i].start_tick > deduplicated.back().start_tick) {
        deduplicated.push_back(result[i]);
      }
      // If same tick, keep only the first note (discard duplicate)
    }
    result = std::move(deduplicated);
  }

  if (generated_hook_out != nullptr) {
    *generated_hook_out = generated_hook;
  }
  if (commit_hook_repetition && generated_hook) {
    hook_cache_.repetition_count =
        static_cast<uint8_t>(hook_cache_.repetition_count + hook_cache_.last_section_statements);
  }
  return result;
}

std::vector<NoteEvent> MelodyDesigner::generateSectionWithEvaluation(
    const MelodyTemplate& tmpl, const SectionContext& ctx, const IHarmonyContext& harmony,
    std::mt19937& rng, VocalStylePreset vocal_style, MelodicComplexity melodic_complexity,
    int candidate_count) {
  struct Candidate {
    std::vector<NoteEvent> notes;
    float score;
    HookCache hook_cache;
    bool generated_hook;
  };
  // Each candidate must start from the same hook state.  Otherwise the first
  // generated candidate permanently fixes the chorus contour/rhythm before
  // scoring can choose a winner.
  const HookCache base_hook_cache = hook_cache_;
  std::vector<Candidate> candidates;
  candidates.reserve(static_cast<size_t>(candidate_count));

  // Get unified style profile for consistent bias and evaluation
  const VocalStyleProfile& profile = getVocalStyleProfile(vocal_style);
  StyleBias bias = adjustBiasForComplexity(profile.bias, melodic_complexity);
  const EvaluatorConfig& config = profile.evaluator;

  for (int i = 0; i < candidate_count; ++i) {
    hook_cache_ = base_hook_cache;
    // Generate a candidate melody
    bool generated_hook = false;
    std::vector<NoteEvent> melody =
        generateSection(tmpl, ctx, harmony, rng, false, &generated_hook);

    // Combine style-specific evaluation with penalty-based culling
    // Style evaluation: positive features (contour, pattern, surprise)
    MelodyScore style_score = MelodyEvaluator::evaluate(melody, harmony);
    float style_total = style_score.total(config);

    // Culling evaluation: penalty-based (singing difficulty, monotony, gaps)
    // Pass vocal_style for style-specific gap thresholds and breathless penalty
    Tick phrase_duration = ctx.section_end - ctx.section_start;
    float culling_score =
        MelodyEvaluator::evaluateForCulling(melody, harmony, phrase_duration, vocal_style);

    // StyleBias evaluation: interval pattern preferences
    float bias_score = 1.0f;
    if (melody.size() >= 2) {
      int stepwise_count = 0, skip_count = 0, leap_count = 0;
      int same_pitch_count = 0;
      for (size_t j = 1; j < melody.size(); ++j) {
        int interval =
            std::abs(static_cast<int>(melody[j].note) - static_cast<int>(melody[j - 1].note));
        if (interval == 0) {
          same_pitch_count++;
        } else if (interval <= 2) {
          stepwise_count++;
        } else if (interval <= 4) {
          skip_count++;
        } else {
          leap_count++;
        }
      }
      int total_intervals = static_cast<int>(melody.size()) - 1;
      if (total_intervals > 0) {
        // Calculate weighted interval score based on StyleBias
        float stepwise_ratio = static_cast<float>(stepwise_count) / total_intervals;
        float skip_ratio = static_cast<float>(skip_count) / total_intervals;
        float leap_ratio = static_cast<float>(leap_count) / total_intervals;
        float same_ratio = static_cast<float>(same_pitch_count) / total_intervals;

        // Bias score: weight each interval type by style preference
        bias_score = stepwise_ratio * bias.stepwise_weight + skip_ratio * bias.skip_weight +
                     leap_ratio * bias.leap_weight + same_ratio * bias.same_pitch_weight;
        // Normalize to ~1.0 range
        bias_score =
            bias_score /
            (bias.stepwise_weight + bias.skip_weight + bias.leap_weight + bias.same_pitch_weight) *
            4.0f;
        bias_score = std::clamp(bias_score, 0.5f, 1.5f);
      }
    }

    // Combined score: 40% style, 40% culling, 20% bias
    float combined_score = style_total * 0.4f + culling_score * 0.4f + bias_score * 0.2f;

    // GlobalMotif bonus: reward for similar contour/intervals
    // Weight scaled by section type so important sections preserve motif identity.
    // - Chorus: 0.35 (maximum hook recognition)
    // - A (1st): 0.15 (introduce motif fragments)
    // - B: 0.22 (strong tension building)
    // - A (2nd+): 0.25 (reinforce recognition; written only past a restated head)
    // - Bridge: 0.05 (contrast, deliberately different)
    // Uses section-specific variant for appropriate transformation:
    // - Chorus: original motif (strongest recognition)
    // - A section: diminished (faster feel)
    // - B section: sequenced (building tension)
    // - Bridge: inverted (contrast)
    // - Outro: fragmented (winding down)
    if (cached_global_motif_.has_value() && cached_global_motif_->isValid()) {
      const GlobalMotif& motif_variant = getMotifForSection(ctx.section_type);
      float raw_motif_bonus = evaluateWithGlobalMotif(melody, motif_variant);
      // Apply section-specific weight multiplier
      float section_weight = getMotifWeightForSection(ctx.section_type, ctx.section_occurrence);
      float motif_bonus = raw_motif_bonus * (section_weight / 0.35f);  // Normalize to max 0.35
      combined_score += motif_bonus;
    }

    candidates.push_back({std::move(melody), combined_score, hook_cache_, generated_hook});
  }

  // Sort by score (highest first). stable_sort keeps insertion order for
  // equal scores so tie-breaking is deterministic across platforms.
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const Candidate& a, const Candidate& b) { return a.score > b.score; });

  // Cull bottom 50%: only keep top half
  size_t keep_count = std::max(static_cast<size_t>(1), candidates.size() / 2);

  // Select probabilistically from top candidates (maintains diversity)
  // Use weighted selection: higher scores have higher probability
  auto commitCandidate = [&](Candidate& candidate) {
    hook_cache_ = candidate.hook_cache;
    if (candidate.generated_hook) {
      hook_cache_.repetition_count =
          static_cast<uint8_t>(hook_cache_.repetition_count + hook_cache_.last_section_statements);
    }

    // The evaluated winner is the source of truth for the chorus head. Hook
    // generation records a provisional head while building each candidate,
    // but later constraints and embellishment can change it. Refreshing here
    // prevents the first generated (or pre-transform) candidate from freezing
    // the next chorus.
    if (ctx.section_type == SectionType::Chorus && candidate.notes.size() >= 8) {
      for (size_t note_idx = 0; note_idx < 8; ++note_idx) {
        const NoteEvent& note = candidate.notes[note_idx];
        hook_cache_.sabi_pitches[note_idx] = note.note;
        hook_cache_.sabi_durations[note_idx] = note.duration;
        hook_cache_.sabi_velocities[note_idx] = note.velocity;
        hook_cache_.sabi_tick_advances[note_idx] =
            (note_idx + 1 < 8) ? candidate.notes[note_idx + 1].start_tick - note.start_tick
                               : note.duration;
      }
      hook_cache_.pitches_cached = true;
      hook_cache_.rhythm_cached = true;
    }
  };

  float total_weight = 0.0f;
  for (size_t i = 0; i < keep_count; ++i) {
    total_weight += candidates[i].score;
  }

  if (total_weight > 0.0f) {
    float roll = rng_util::rollFloat(rng, 0.0f, total_weight);
    float cumulative = 0.0f;
    for (size_t i = 0; i < keep_count; ++i) {
      cumulative += candidates[i].score;
      if (roll <= cumulative) {
        commitCandidate(candidates[i]);
        return std::move(candidates[i].notes);
      }
    }
  }

  // Fallback: return best candidate
  commitCandidate(candidates[0]);
  return std::move(candidates[0].notes);
}

MelodyDesigner::PhraseResult MelodyDesigner::generateMelodyPhrase(
    const MelodyTemplate& tmpl, Tick phrase_start, uint8_t phrase_beats, const SectionContext& ctx,
    int prev_pitch, int direction_inertia, const IHarmonyContext& harmony, std::mt19937& rng,
    uint8_t target_note_count, const std::vector<RhythmNote>* restated_head) {
  PhraseResult result;
  result.notes.clear();
  result.direction_inertia = direction_inertia;

  // Calculate syncopation weight based on vocal groove, section type, and drive_feel
  // drive_feel modulates syncopation: laid-back = less, aggressive = more
  // When enable_syncopation is false, force weight to 0 (no syncopation effects)
  // ctx.syncopation_prob scales the result (StyleMelodyParams override)
  float syncopation_weight =
      ctx.enable_syncopation
          ? getSyncopationWeight(ctx.vocal_groove, ctx.section_type, ctx.drive_feel) *
                (ctx.syncopation_prob / 0.15f)  // Normalize: 0.15 = default, scale proportionally
          : 0.0f;
  syncopation_weight = std::min(syncopation_weight, 0.5f);  // Cap at 0.5

  // Apply long_note_ratio override from SectionContext if user explicitly set it
  MelodyTemplate effective_tmpl = tmpl;
  if (ctx.long_note_ratio_override >= 0.0f) {
    effective_tmpl.long_note_ratio = ctx.long_note_ratio_override;
  }

  // Generate rhythm pattern with section density modifier and 32nd note ratio
  std::vector<RhythmNote> rhythm;
  if (ctx.is_mora_timed) {
    // PhrasePlanner supplies a section/arc-aware mora target.  The dedicated
    // generator preserves word-group articulation and phrase-final extension;
    // using the generic template rhythm here made the public setting a no-op.
    uint8_t target = target_note_count > 0
                         ? target_note_count
                         : std::max<uint8_t>(2, static_cast<uint8_t>(phrase_beats * 2));
    rhythm = generateMoraTimedRhythm(phrase_beats, target, ctx.density_modifier, rng);
  } else {
    rhythm = generatePhraseRhythm(effective_tmpl, phrase_beats, ctx.density_modifier,
                                  ctx.thirtysecond_ratio, rng, ctx.paradigm, syncopation_weight,
                                  ctx.section_type, ctx.bpm, ctx.vocal_style);
  }

  // RhythmSync density boost: if output is too sparse, regenerate with higher density
  // Target: at least 2 notes per beat (phrase_beats * 2) for RhythmSync paradigm
  // This ensures RhythmSync-style locked rhythms maintain their characteristic density
  if (!ctx.is_mora_timed && ctx.paradigm == GenerationParadigm::RhythmSync &&
      rhythm.size() < static_cast<size_t>(phrase_beats * 2)) {
    float boost = std::max(1.5f, static_cast<float>(phrase_beats * 2) / rhythm.size());
    float boosted_density = ctx.density_modifier * boost;
    rhythm = generatePhraseRhythm(effective_tmpl, phrase_beats, boosted_density,
                                  ctx.thirtysecond_ratio, rng, ctx.paradigm, syncopation_weight,
                                  ctx.section_type, ctx.bpm, ctx.vocal_style);
  }

  // A consequent opens on its antecedent's rhythm and departs in its second bar.
  if (restated_head != nullptr) restateHeadRhythm(rhythm, *restated_head);

  // =========================================================================
  // STYLE PARAM POST-PROCESSING: Apply zombie params to generated rhythm
  // =========================================================================

  // chorus_long_tones: Extend short notes to create sustained melody in Chorus.
  // Converts eighth-note durations to quarter notes for a more open, singable feel.
  // At BPM >= 145 with high-energy idol styles, disable to preserve rapid-fire density.
  bool apply_long_tones =
      ctx.chorus_long_tones && !(ctx.bpm >= 145 && isHighEnergyVocalStyle(ctx.vocal_style));
  if (ctx.section_type == SectionType::Chorus && apply_long_tones) {
    for (auto& rn : rhythm) {
      // Extend eighth notes (1.0 eighths) to quarter notes (2.0 eighths)
      if (rn.eighths >= 0.5f && rn.eighths < 2.0f) {
        rn.eighths = 2.0f;
      }
    }
  }

  // min_note_division: Filter notes shorter than the minimum allowed division.
  // Division value maps: 4=quarter, 8=eighth, 16=sixteenth, 32=thirty-second.
  // Expressed in eighths: quarter=2.0, eighth=1.0, sixteenth=0.5, thirty-second=0.25.
  if (ctx.min_note_division > 0) {
    float min_eighths = 8.0f / static_cast<float>(ctx.min_note_division);
    for (auto& rn : rhythm) {
      if (rn.eighths < min_eighths) {
        rn.eighths = min_eighths;
      }
    }
  }

  // allow_bar_crossing: Clip notes at bar boundaries when crossing is not allowed.
  // Prevents notes from sustaining across barlines for tighter phrasing.
  if (!ctx.allow_bar_crossing) {
    constexpr float kBeatsPerBar = 4.0f;  // 4/4 time
    for (auto& rn : rhythm) {
      float note_end_beat = rn.beat + rn.eighths * 0.5f;  // Convert eighths to beats
      float bar_start = std::floor(rn.beat / kBeatsPerBar) * kBeatsPerBar;
      float bar_end = bar_start + kBeatsPerBar;
      if (note_end_beat > bar_end) {
        float max_beats = bar_end - rn.beat;
        rn.eighths = std::max(0.25f, max_beats * 2.0f);  // Convert beats back to eighths
      }
    }
  }

  // Get chord degree at phrase start
  int8_t start_chord_degree = harmony.getChordDegreeAt(phrase_start);
  const ChordTones start_chord_tones = melody::vocalSnapTonesAt(harmony, phrase_start);

  // =========================================================================
  // MOTIF FRAGMENT ENFORCEMENT: Inject chorus motif fragments in A/B sections
  // =========================================================================
  // When enforce_motif_fragments is true and we have a cached GlobalMotif,
  // use 2-4 notes from the motif's interval_signature at phrase beginning.
  // This creates song-wide melodic unity by echoing chorus motif in verses.
  std::vector<int8_t> motif_fragment_intervals;
  if (ctx.enforce_motif_fragments && cached_global_motif_.has_value() &&
      cached_global_motif_->isValid()) {
    // Get appropriate variant for this section type
    const GlobalMotif& motif = getMotifForSection(ctx.section_type);

    // Extract 2-4 intervals from the motif signature (random count for variety)
    size_t fragment_length = static_cast<size_t>(
        rng_util::rollRange(rng, 2,
                            static_cast<int>(std::min(static_cast<size_t>(4),
                                                      static_cast<size_t>(motif.interval_count)))));

    for (size_t i = 0; i < fragment_length && i < motif.interval_count; ++i) {
      motif_fragment_intervals.push_back(motif.interval_signature[i]);
    }
  }

  // Calculate initial pitch if none provided
  int current_pitch;
  if (prev_pitch < 0) {
    // For Chorus/B sections, use anchor tone for memorable melodic anchoring
    if (ctx.section_type == SectionType::Chorus || ctx.section_type == SectionType::B) {
      current_pitch = getAnchorTonePitch(start_chord_degree, ctx.tessitura.center, ctx.vocal_low,
                                         ctx.vocal_high);
    } else {
      // Start near tessitura center for other sections
      current_pitch = ctx.tessitura.center;
      // Adjust to chord tone at phrase start
      current_pitch = melody::nearestPitchInSet(start_chord_tones, current_pitch, 0, 127);
      current_pitch = std::clamp(current_pitch, static_cast<int>(ctx.vocal_low),
                                 static_cast<int>(ctx.vocal_high));
    }
  } else {
    // Start from previous phrase's last pitch, but ensure smooth connection
    // If the interval from prev_pitch to a good starting pitch is too large,
    // find a chord tone that connects better
    current_pitch = prev_pitch;

    // Ground the phrase on a chord tone rather than wherever the last one
    // stopped, so a phrase whose chord context changed does not open on a note
    // belonging to the previous one.
    //
    // This is also, in practice, the bound on how far a phrase may open from
    // the one before it, and the bound is a tritone. nearestPitchInSet searches
    // every octave, so the chord tone it returns is always the closest
    // representative of its pitch class -- at most six semitones from
    // prev_pitch, and for a plain triad two or three. The section allowance
    // (getMaxMelodicIntervalForSection: an octave in a Chorus, a 14th in a
    // Bridge) therefore cannot express itself here: the widest interval a
    // section boundary can state is decided by the spacing of the chord's
    // tones, not by what the section permits. A chorus that enters an octave
    // above the verse it follows is not reachable from this code.
    int chord_tone = melody::nearestPitchInSet(start_chord_tones, current_pitch, 0, 127);
    int interval_to_chord = std::abs(chord_tone - prev_pitch);

    // Kept as a guard rather than removed: it states the connection this code
    // is allowed to make, and a future chord-tone lookup that is not
    // nearest-representative would need it. It does not fire today.
    constexpr int kMaxPhraseConnectionInterval = 7;  // Perfect 5th
    if (interval_to_chord <= kMaxPhraseConnectionInterval) {
      current_pitch = chord_tone;
    } else {
      // Move toward the chord tone by at most kMaxPhraseConnectionInterval.
      int direction = (chord_tone > prev_pitch) ? 1 : -1;
      int stepped_pitch = prev_pitch + direction * kMaxPhraseConnectionInterval;
      current_pitch = melody::nearestPitchInSet(start_chord_tones, stepped_pitch, 0, 127);
    }

    // The range belongs to the singer, so it binds whichever way the pitch above
    // was reached. Asked once here rather than inside a branch: the branch that
    // does not fire held the only copy, so the live one could open a phrase
    // above the ceiling. What the skeleton does with such a head is clamp it,
    // and a clamped head is no longer the chord tone the lines above chose it
    // for -- it is whichever pitch the boundary happens to be. Asking for the
    // nearest chord tone inside the range keeps both properties; it falls back
    // to the plain clamp only when the chord has no tone in range at all.
    current_pitch =
        melody::nearestPitchInSet(start_chord_tones, current_pitch, static_cast<int>(ctx.vocal_low),
                                  static_cast<int>(ctx.vocal_high));
  }

  // Calculate target pitch if template has target
  int target_pitch = -1;
  if (tmpl.has_target_pitch) {
    target_pitch = calculateTargetPitch(tmpl, ctx, current_pitch, harmony, rng);
  }

  // Skeleton-first generation: fix anchor chord tones at strong beats along
  // an arc contour, then fill between anchors with stepwise motion (see
  // track/melody/skeleton.h). Reference vocal melodies are predominantly
  // conjunct; the per-note random walk below remains as fallback for phrases
  // too short to carry a skeleton.
  int climax_amp =
      (ctx.section_type == SectionType::Chorus || ctx.section_type == SectionType::B) ? 7 : 4;
  melody::PhraseSkeleton skeleton =
      melody::computePhraseSkeleton(rhythm, phrase_start, current_pitch, target_pitch, climax_amp,
                                    harmony, ctx.vocal_low, ctx.vocal_high);

  // Track consecutive same notes for J-POP style probability curve
  melody::ConsecutiveSameNoteTracker consecutive_tracker{
      0, std::clamp(ctx.consecutive_same_note_prob, 0.0f, 1.0f)};

  // Track previous note duration for leap preparation principle
  // Pop vocal theory: large leaps need preparation time (longer preceding note)
  Tick prev_note_duration = TICKS_PER_BEAT;  // Default to quarter note

  // Track leap resolution state for multi-note stepwise resolution.
  LeapResolutionState leap_state;

  // Same-direction leap chain state (hard limit: no 3+ consecutive
  // same-direction leaps, which outline arpeggios instead of vocal lines)
  int leap_chain_len = 0;
  int leap_chain_dir = 0;

  // Generate notes for each rhythm position
  for (size_t i = 0; i < rhythm.size(); ++i) {
    const RhythmNote& rn = rhythm[i];
    float phrase_pos = static_cast<float>(i) / rhythm.size();

    // Calculate note timing first to get correct chord degree
    Tick note_start = phrase_start + static_cast<Tick>(rn.beat * TICKS_PER_BEAT);
    // Articulation-gap accumulation can push a rhythm position to (or past)
    // the phrase end; such a note has no room and would start inside the next
    // section (observed: a vocal note at a call-section boundary).
    if (note_start >= phrase_start + phrase_beats * TICKS_PER_BEAT) {
      break;
    }
    int8_t note_chord_degree = harmony.getChordDegreeAt(note_start);
    // The pitch classes actually sounding here. Every chord-tone decision below
    // reads this set, so a secondary dominant or a locally recoloured chord is
    // voiced as it sounds rather than as its degree would suggest.
    const ChordTones note_chord_tones = melody::vocalSnapTonesAt(harmony, note_start);

    // Select pitch movement (with rhythm-melody coupling and optional contour template)
    PitchChoice choice = selectPitchChoice(tmpl, phrase_pos, target_pitch >= 0, ctx.section_type,
                                           rng, rn.eighths, ctx.forced_contour);

    // =========================================================================
    // MOTIF FRAGMENT APPLICATION: Override pitch choice for first few notes
    // =========================================================================
    // When motif fragments are active, use the interval_signature to guide pitch.
    // This creates a subtle echo of the chorus motif in verse/pre-chorus sections.
    bool using_motif_fragment = false;
    int motif_target_pitch = -1;
    if (!motif_fragment_intervals.empty() && i > 0 && i <= motif_fragment_intervals.size()) {
      // Get the interval for this note (i-1 because first note is base)
      int8_t interval = motif_fragment_intervals[i - 1];
      // Calculate target pitch from previous pitch plus interval (in semitones)
      motif_target_pitch = current_pitch + interval;
      // Snap to nearest chord tone for harmonic safety
      motif_target_pitch = melody::nearestPitchInSet(note_chord_tones, motif_target_pitch, 0, 127);
      motif_target_pitch = std::clamp(motif_target_pitch, static_cast<int>(ctx.vocal_low),
                                      static_cast<int>(ctx.vocal_high));
      using_motif_fragment = true;
    }

    // Apply direction inertia (only if not using motif fragment)
    if (!using_motif_fragment) {
      choice = applyDirectionInertia(choice, result.direction_inertia, rng);
    }

    // Check vowel section constraint (skip if vowel constraints disabled)
    if (tmpl.vowel_constraint && i > 0 && !ctx.disable_vowel_constraints) {
      bool same_vowel = isInSameVowelSection(rhythm[i - 1].beat, rn.beat, phrase_beats);
      if (same_vowel) {
        int8_t max_step = getMaxStepInVowelSection(true);
        if (tmpl.max_step > max_step) {
          // Constrain to smaller steps within vowel section
          if (choice != PitchChoice::Same) {
            // Force step movement only
            if (rng_util::rollProbability(rng, 0.5f)) {
              choice = PitchChoice::Same;
            }
          }
        }
      }
    }

    // Apply pitch choice - now generates chord tones directly (chord-tone-first approach)
    // Use note_chord_degree (chord at this note's position) instead of ctx.chord_degree
    // Pass note_eighths for rhythm-melody coupling
    int new_pitch;
    int max_interval = getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones);
    if (using_motif_fragment && motif_target_pitch >= 0) {
      // Use motif-guided pitch for fragment notes
      new_pitch = motif_target_pitch;
    } else if (skeleton.valid && skeleton.anchor_pitch[i] >= 0) {
      // Skeleton anchor: chord tone on the arc, fixed before infill
      new_pitch = skeleton.anchor_pitch[i];
    } else if (skeleton.valid && skeleton.next_anchor[i] >= 0) {
      // Infill: step toward the next anchor
      int na = skeleton.next_anchor[i];
      new_pitch = melody::skeletonInfillPitch(current_pitch, skeleton.anchor_pitch[na],
                                              na - static_cast<int>(i), rng,
                                              ctx.vocal_attitude == VocalAttitude::Raw);
      new_pitch =
          std::clamp(new_pitch, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high));
    } else {
      new_pitch = applyPitchChoice(choice, current_pitch, target_pitch, note_chord_tones,
                                   ctx.key_offset, ctx.vocal_low, ctx.vocal_high,
                                   ctx.vocal_attitude, ctx.disable_vowel_constraints, rn.eighths,
                                   ctx.tension_usage, max_interval);
    }
    // Enforce maximum interval constraint (section-adaptive + blueprint constraint)
    // Use nearestChordToneWithinInterval to stay on chord tones
    // getEffectiveMaxInterval considers both section type and blueprint limits
    int interval = std::abs(new_pitch - current_pitch);
    if (interval > max_interval) {
      new_pitch = melody::nearestPitchInSetWithinInterval(
          note_chord_tones, new_pitch, current_pitch, max_interval, ctx.vocal_low, ctx.vocal_high,
          &ctx.tessitura);
    }

    // Multi-note leap resolution tracking
    int actual_interval = new_pitch - current_pitch;

    // Check if pending resolution should override the selected pitch
    if (leap_state.shouldApplyStep() && !result.notes.empty()) {
      float step_probability = ctx.prefer_stepwise ? 1.0f : 0.80f;

      if (rng_util::rollProbability(rng, step_probability)) {
        int best_step_pitch = melody::findStepwiseResolutionPitch(
            current_pitch, note_chord_tones, leap_state.direction, ctx.vocal_low, ctx.vocal_high);
        if (best_step_pitch >= 0) {
          new_pitch = best_step_pitch;
          actual_interval = new_pitch - current_pitch;
        }
      }
    }

    // Detect new leaps and start resolution tracking
    if (std::abs(actual_interval) >= melody::kLeapThreshold) {
      leap_state.startResolution(actual_interval);
    }

    // Leap preparation principle: limit leaps after short notes
    if (i > 0) {
      new_pitch = melody::applyLeapPreparationConstraint(
          new_pitch, current_pitch, prev_note_duration, note_chord_tones, ctx.vocal_low,
          ctx.vocal_high, &ctx.tessitura);
    }

    // Movement encouragement: avoid static repeats after long notes.
    // Skipped under skeleton guidance: the infill already re-aims at the next
    // anchor each note, and a forced post-long-note jump breaks the arc.
    if (i > 0 && !skeleton.valid) {
      new_pitch = melody::encourageMovementAfterLongNote(
          new_pitch, current_pitch, prev_note_duration, note_chord_tones, ctx.key_offset,
          ctx.vocal_low, ctx.vocal_high, rng);
    }

    // Avoid note check: melody should not form tritone/minor2nd with chord tones
    // (short weak-beat notes pass through as passing/neighbor tones)
    new_pitch = melody::enforceAvoidNoteConstraint(new_pitch, note_chord_tones, ctx.vocal_low,
                                                   ctx.vocal_high, note_start,
                                                   static_cast<Tick>(rn.eighths * TICK_EIGHTH));

    // Downbeat chord-tone constraint: beat 1 requires chord tones for harmonic
    // clarity (short stepwise approaches pass as appoggiaturas)
    new_pitch = melody::enforceDownbeatChordTone(
        new_pitch, note_start, note_chord_tones, current_pitch, ctx.vocal_low, ctx.vocal_high,
        ctx.disable_vowel_constraints, static_cast<Tick>(rn.eighths * TICK_EIGHTH));

    // Guide tone priority: on strong beats, bias toward 3rd/7th at configured rate.
    // Skipped under skeleton guidance: anchors are already chord tones on the
    // arc; re-voicing them toward a distant 3rd/7th manufactures leaps.
    if (ctx.guide_tone_rate > 0 && ctx.vocal_attitude != VocalAttitude::Raw && !skeleton.valid) {
      new_pitch = melody::enforceGuideToneOnDownbeat(new_pitch, note_start, note_chord_degree,
                                                     ctx.vocal_low, ctx.vocal_high,
                                                     ctx.guide_tone_rate, rng, current_pitch);
    }

    // Leap-after-reversal rule: prefer step motion in opposite direction after leaps.
    //
    // The rule does not act here, and it should not be wired up so that it
    // does. Each note is appended before current_pitch advances, so
    // result.notes.back() is the note current_pitch was taken from and
    // prev_interval is always zero -- below the rule's threshold, so it returns
    // its argument untouched.
    //
    // Reversal after a leap is already enforced by the pending resolution state
    // above, and that is the spelling of the rule that decides the line. Giving
    // this one the interval from the note before it instead stacks a second
    // enforcer on the first, and the line then reverses direction more often
    // rather than less while its phrases stop peaking inside themselves.
    // Running this one alone, with the pending resolution disabled, trades the
    // same amount back the other way: the melody's compass narrows, and the
    // widest reference melodies are the ones asking for it to open up.
    if (i > 0 && !result.notes.empty()) {
      int prev_note = result.notes.back().note;
      int prev_interval = current_pitch - prev_note;
      float phrase_pos = static_cast<float>(i) / rhythm.size();
      new_pitch = melody::applyLeapReversalRule(
          new_pitch, current_pitch, prev_interval, note_chord_tones, ctx.vocal_low, ctx.vocal_high,
          ctx.prefer_stepwise, rng, static_cast<int8_t>(ctx.section_type), phrase_pos);
    }

    // FINAL SAFETY CHECK: Re-enforce max interval after all adjustments
    // Previous adjustments (avoid note, downbeat snapping) might have created
    // large intervals. This final check ensures singability is maintained.
    {
      // Section-adaptive max interval + blueprint constraint
      int effective_max_interval =
          getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones);
      int final_interval = std::abs(new_pitch - current_pitch);
      if (final_interval > effective_max_interval) {
        new_pitch = melody::nearestPitchInSetWithinInterval(
            note_chord_tones, new_pitch, current_pitch, effective_max_interval, ctx.vocal_low,
            ctx.vocal_high, &ctx.tessitura);
      }
    }

    // Update direction inertia
    int movement = new_pitch - current_pitch;
    if (movement > 0) {
      result.direction_inertia = std::min(result.direction_inertia + 1, 3);
    } else if (movement < 0) {
      result.direction_inertia = std::max(result.direction_inertia - 1, -3);
    } else {
      // Same pitch - decay inertia
      if (result.direction_inertia > 0) result.direction_inertia--;
      if (result.direction_inertia < 0) result.direction_inertia++;
    }

    // Calculate duration from rhythm eighths field
    // This preserves short note durations regardless of quantized positions
    // (note_start already calculated above)
    // Use rhythm grid from template for triplet support
    Tick eighth_unit = getRhythmUnit(tmpl.rhythm_grid, true);
    Tick note_duration = static_cast<Tick>(rn.eighths * eighth_unit);

    // Cap to gap if next note is closer to prevent overlap
    if (i + 1 < rhythm.size()) {
      float beat_duration = rhythm[i + 1].beat - rn.beat;
      Tick gap_duration = static_cast<Tick>(beat_duration * TICKS_PER_BEAT);
      note_duration = std::min(note_duration, gap_duration);
    }

    // Vocal-friendly gate processing using constraint_pipeline
    bool is_phrase_end = (i == rhythm.size() - 1);
    bool is_phrase_start = (i == 0);

    // Phrase ending: ensure minimum duration for proper cadence
    // At fast tempos, use BPM-scaled minimum (~400ms) instead of fixed quarter note
    if (is_phrase_end) {
      constexpr float kMinPhraseEndSeconds = 0.4f;
      Tick bpm_phrase_end_min =
          static_cast<Tick>(kMinPhraseEndSeconds * ctx.bpm * TICKS_PER_BEAT / 60.0f);
      Tick phrase_end_min = std::max(static_cast<Tick>(TICK_QUARTER), bpm_phrase_end_min);
      note_duration = std::max(note_duration, phrase_end_min);
    }

    // Build gate context for constraint pipeline
    melody::GateContext gate_ctx;
    gate_ctx.is_phrase_end = is_phrase_end;
    gate_ctx.is_phrase_start = is_phrase_start;
    gate_ctx.note_duration = note_duration;
    gate_ctx.interval_from_prev =
        result.notes.empty() ? 0 : std::abs(new_pitch - result.notes.back().note);

    // Apply all duration constraints using the pipeline
    Tick phrase_end = phrase_start + phrase_beats * TICKS_PER_BEAT;
    note_duration = melody::applyAllDurationConstraints(note_start, note_duration, harmony,
                                                        phrase_end, gate_ctx);

    // =========================================================================
    // PHRASE END RESOLUTION: Enforce chord tone landing for singable cadences
    // =========================================================================
    // When phrase_end_resolution > 0, final notes should resolve to chord tones.
    // For Chorus sections, prefer root note for maximum stability and memorability.
    // This creates natural phrase endings that singers instinctively expect.
    if (is_phrase_end && tmpl.phrase_end_resolution > 0.0f) {
      if (rng_util::rollProbability(rng, tmpl.phrase_end_resolution)) {
        const ChordTones& chord_tones = note_chord_tones;
        int pitch_pc = new_pitch % 12;
        if (!melody::isPitchClassInSet(chord_tones, pitch_pc)) {
          // Snap to nearest chord tone
          new_pitch = melody::nearestPitchInSet(chord_tones, new_pitch, 0, 127);
          new_pitch = std::clamp(new_pitch, static_cast<int>(ctx.vocal_low),
                                 static_cast<int>(ctx.vocal_high));
        }
        // For Chorus/Drop sections, prefer root note for strong cadence (75%)
        // For B/Bridge sections, prefer root or 5th for moderate resolution (50%)
        float root_prob = 0.0f;
        bool allow_fifth = false;
        if (ctx.section_type == SectionType::Chorus || ctx.section_type == SectionType::Drop) {
          root_prob = 0.75f;
        } else if (ctx.section_type == SectionType::B || ctx.section_type == SectionType::Bridge) {
          root_prob = 0.50f;
          allow_fifth = true;
        }
        if (root_prob > 0.0f && rng_util::rollProbability(rng, root_prob)) {
          int root_pc = chord_tones.empty() ? 0 : chord_tones[0];
          int octave = new_pitch / 12;
          int root_pitch = octave * 12 + root_pc;
          if (root_pitch < static_cast<int>(ctx.vocal_low)) root_pitch += 12;
          if (root_pitch > static_cast<int>(ctx.vocal_high)) root_pitch -= 12;
          bool resolved = (root_pitch >= static_cast<int>(ctx.vocal_low) &&
                           root_pitch <= static_cast<int>(ctx.vocal_high));
          if (resolved) {
            new_pitch = root_pitch;
          } else if (allow_fifth && chord_tones.size() >= 3) {
            // Fall back to 5th for B/Bridge when root is out of range
            int fifth_pc = chord_tones[2];  // root(0), 3rd(1), 5th(2)
            int fifth_pitch = octave * 12 + fifth_pc;
            if (fifth_pitch < static_cast<int>(ctx.vocal_low)) fifth_pitch += 12;
            if (fifth_pitch > static_cast<int>(ctx.vocal_high)) fifth_pitch -= 12;
            if (fifth_pitch >= static_cast<int>(ctx.vocal_low) &&
                fifth_pitch <= static_cast<int>(ctx.vocal_high)) {
              new_pitch = fifth_pitch;
            }
          }
        }
      }
    }

    // Calculate velocity
    uint8_t velocity = DEFAULT_VELOCITY;
    if (rn.strong) {
      velocity = std::min(127, velocity + 10);
    }
    if (is_phrase_end) {
      velocity = static_cast<uint8_t>(velocity * 0.85f);
    }

    // Apply phrase-internal velocity curve for natural crescendo/decrescendo
    // This creates expression within the phrase beyond bar-level dynamics
    ContourType contour_for_curve = ctx.forced_contour.value_or(ContourType::Plateau);
    float phrase_curve = getPhraseNoteVelocityCurve(
        static_cast<int>(i), static_cast<int>(rhythm.size()), contour_for_curve);
    velocity = vel::clamp(static_cast<int>(velocity * phrase_curve));

    // Final clamp to ensure pitch is within vocal range
    // ABSOLUTE CONSTRAINT: Ensure pitch is on scale (prevents chromatic notes)
    new_pitch = snapToNearestScaleTone(new_pitch, ctx.key_offset);
    new_pitch =
        std::clamp(new_pitch, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high));

    // HARD CONSTRAINT: Never extend a same-direction leap chain to 3
    new_pitch =
        melody::enforceLeapChainLimit(new_pitch, current_pitch, leap_chain_len, leap_chain_dir,
                                      ctx.key_offset, ctx.vocal_low, ctx.vocal_high);

    // Apply pitch safety check to avoid collisions with other tracks (e.g., Motif tritone)
    // Use getSafePitchCandidates for unified collision resolution
    auto candidates =
        getSafePitchCandidates(harmony, static_cast<uint8_t>(new_pitch), note_start, note_duration,
                               TrackRole::Vocal, ctx.vocal_low, ctx.vocal_high);
    if (candidates.empty()) {
      continue;  // No safe pitch available
    }

    // Select best candidate considering melodic context
    PitchSelectionHints hints;
    hints.prev_pitch = static_cast<int8_t>(current_pitch);
    hints.note_duration = note_duration;
    hints.phrase_position = static_cast<float>(i) / rhythm.size();
    hints.tessitura_center = ctx.tessitura.center;
    hints.section_type = static_cast<int8_t>(ctx.section_type);
    hints.sub_phrase_index = static_cast<int8_t>(ctx.sub_phrase_index);
    // Propagate contour direction from accumulated direction inertia
    if (result.direction_inertia > 0)
      hints.contour_direction = 1;
    else if (result.direction_inertia < 0)
      hints.contour_direction = -1;
    new_pitch = selectBestCandidate(candidates, static_cast<uint8_t>(new_pitch), hints);

    // Apply repetition policy after collision-safe candidate selection. Earlier
    // pitch constraints and selectBestCandidate can both re-select the previous
    // pitch, so enforcing it before this point made the configured probability
    // ineffective.
    int repetition_constrained_pitch = new_pitch;
    if (melody::applyConsecutiveSameNoteConstraint(
            repetition_constrained_pitch, consecutive_tracker, current_pitch, note_chord_tones,
            ctx.key_offset, ctx.vocal_low, ctx.vocal_high, max_interval, rng)) {
      std::vector<PitchCandidate> movement_candidates;
      for (const auto& candidate : candidates) {
        if (candidate.pitch != current_pitch) {
          movement_candidates.push_back(candidate);
        }
      }
      if (!movement_candidates.empty()) {
        new_pitch = selectBestCandidate(movement_candidates,
                                        static_cast<uint8_t>(repetition_constrained_pitch), hints);
      }
    }

    // Add note (registration handled by VocalGenerator)
    NoteEvent note = createNoteWithoutHarmony(note_start, note_duration,
                                              static_cast<uint8_t>(new_pitch), velocity);
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.prov_source = static_cast<uint8_t>(NoteSource::MelodyPhrase);
    note.prov_chord_degree = note_chord_degree;
    note.prov_lookup_tick = note_start;
    note.prov_original_pitch = static_cast<uint8_t>(new_pitch);
#endif
    result.notes.push_back(note);

    // Update leap chain state from the final pitch (collision resolution may
    // have shifted it after the chain guard ran)
    melody::updateLeapChainState(new_pitch - current_pitch, leap_chain_len, leap_chain_dir);

    current_pitch = new_pitch;
    prev_note_duration = note_duration;  // Track for leap preparation
  }

  // POST-GENERATION: Resolve melodically isolated notes before returning
  melody::resolveIsolatedNotes(result.notes, harmony, ctx.vocal_low, ctx.vocal_high);

  // Re-check chord boundaries after isolated note resolution (pitch may have changed)
  for (auto& note : result.notes) {
    note.duration =
        melody::clampToChordBoundary(note.start_tick, note.duration, harmony, note.note);
  }

  // Absorb short final note into previous note when chord-boundary clipping
  // creates a very short phrase ending (< quarter note). A 230t fragment at
  // phrase end sounds choppy; extending the previous note is more singable.
  if (result.notes.size() >= 2) {
    auto& last = result.notes.back();
    if (last.duration < TICK_QUARTER) {
      auto& prev = result.notes[result.notes.size() - 2];
      Tick target_end = last.start_tick + last.duration;
      Tick extended_dur = target_end - prev.start_tick;
      // Verify the extension is safe at chord boundaries for the previous note's pitch
      Tick safe_dur =
          melody::clampToChordBoundary(prev.start_tick, extended_dur, harmony, prev.note);
      if (safe_dur > prev.duration) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        Tick old_dur = prev.duration;
        prev.addTransformStep(TransformStepType::ChordBoundaryClip,
                              static_cast<uint8_t>(old_dur >> 8),
                              static_cast<uint8_t>(safe_dur >> 8), 0, 0);
#endif
        prev.duration = safe_dur;
        result.notes.pop_back();
        current_pitch = result.notes.back().note;
      } else {
        // Can't extend prev across chord boundary.
        // Remove the short trailing note — phrase resolves on the previous sustained note.
        result.notes.pop_back();
        current_pitch = result.notes.empty() ? current_pitch : result.notes.back().note;
      }
    }
  }

  result.last_pitch = current_pitch;
  return result;
}

// generateHook moved to melody_hook.cpp

// selectPitchChoice, applyDirectionInertia, getEffectivePlateauRatio, shouldLeap,
// getStabilizeStep, isInSameVowelSection, getMaxStepInVowelSection
// moved to contour_direction.h/cpp as free functions in melody:: namespace.

// applyTransitionApproach and insertLeadingTone moved to melody_transition.cpp

// applyPitchChoice moved to pitch_resolver.h/cpp as free function in melody:: namespace.

// (old generateHook body removed — now in melody_hook.cpp)
int MelodyDesigner::calculateTargetPitch(const MelodyTemplate& tmpl, const SectionContext& ctx,
                                         [[maybe_unused]] int current_pitch,
                                         const IHarmonyContext& harmony,
                                         [[maybe_unused]] std::mt19937& rng) {
  return melody::calculateTargetPitch(ctx.tessitura.center, tmpl.tessitura_range, ctx.vocal_low,
                                      ctx.vocal_high, ctx.section_start, harmony);
}

// generatePhraseRhythm moved to rhythm_generator.h/cpp as free function in melody:: namespace.

// === Locked Rhythm Pitch Selection ===

uint8_t MelodyDesigner::selectPitchForLockedRhythmEnhanced(
    uint8_t prev_pitch, int8_t chord_degree, uint8_t vocal_low, uint8_t vocal_high,
    float phrase_position, int direction_inertia, size_t note_index, std::mt19937& rng,
    SectionType section_type, VocalAttitude vocal_attitude, int same_pitch_streak) {
  // Build context for enhanced selection
  LockedRhythmContext ctx;
  ctx.phrase_position = phrase_position;
  ctx.direction_inertia = direction_inertia;
  ctx.note_index = note_index;
  ctx.tessitura_center = (vocal_low + vocal_high) / 2;
  ctx.section_type = section_type;
  ctx.vocal_attitude = vocal_attitude;
  ctx.same_pitch_streak = same_pitch_streak;

  // Use GlobalMotif if available
  if (cached_global_motif_.has_value() && cached_global_motif_->isValid()) {
    ctx.motif_intervals = cached_global_motif_->interval_signature;
    ctx.motif_interval_count = cached_global_motif_->interval_count;
  } else {
    ctx.motif_intervals = nullptr;
    ctx.motif_interval_count = 0;
  }

  return melody::selectPitchForLockedRhythmEnhanced(prev_pitch, chord_degree, vocal_low, vocal_high,
                                                    ctx, rng);
}

// === GlobalMotif Support ===

// extractGlobalMotif and evaluateWithGlobalMotif moved to motif_support.h/cpp
// as free functions in melody:: namespace.

// ============================================================================
// Section-Specific Motif Variants
// ============================================================================

}  // namespace midisketch
