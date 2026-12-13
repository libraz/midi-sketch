/**
 * @file melody_hook.cpp
 * @brief MelodyDesigner::generateHook() implementation.
 *
 * Extracted from melody_designer.cpp for modularity.
 */

#include <algorithm>
#include <cmath>

#include "core/chord_utils.h"
#include "core/hook_utils.h"
#include "core/i_harmony_context.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/pitch_utils.h"
#include "core/timing_constants.h"
#include "core/track_clash_gates.h"
#include "core/track_velocity.h"
#include "track/melody/constraint_pipeline.h"
#include "track/melody/hook_rhythm_patterns.h"
#include "track/melody/melody_utils.h"
#include "track/melody/note_constraints.h"
#include "track/melody/pitch_constraints.h"
#include "track/melody/rhythm_generator.h"
#include "track/vocal/melody_designer.h"

namespace midisketch {

using melody::getHookRhythmPatterns;
using melody::HookRhythmPattern;
using melody::selectHookRhythmPatternIndex;

namespace {

// The head rests before its last note: the latest note before it that can end
// at two thirds of its length, floored to the 16th grid, after its start. Chant
// notes keep their length, and with no such note no rest is written.
void placeHeadRest(const std::vector<NoteEvent>& notes, size_t head, std::vector<Tick>& durations) {
  if (head < 2) return;
  for (size_t i = head - 1; i-- > 0;) {
    durations[i] = notes[i].duration;
    if (notes[i].is_syllabic_subdivision) continue;
    const Tick start = notes[i].start_tick;
    Tick end = start + notes[i].duration * 2 / 3;
    end -= end % TICK_SIXTEENTH;
    if (end > start) {
      durations[i] = end - start;
      return;
    }
  }
}

// ExtendOne lengthens the head's last note, which the note after the head
// usually clips before it sounds. The extension goes instead to the latest head
// note with room before its successor: half the note, capped at that onset and
// ending on the 16th grid, and never onto a note whose extension would close the
// head's only rest. Room stops at a chord change the final vocal clip would end
// the extended note on. With no such note the head rests instead.
void placeHeadExtension(const std::vector<NoteEvent>& notes, size_t head,
                        std::vector<Tick>& durations, const IHarmonyContext& harmony) {
  constexpr Tick kGrid = TICK_SIXTEENTH;
  auto room = [&](size_t i) -> Tick {
    if (i + 1 >= notes.size()) return 0;
    const Tick start = notes[i].start_tick;
    const Tick end = start + notes[i].duration;
    Tick want = std::min(start + notes[i].duration * 3 / 2, notes[i + 1].start_tick);
    want -= want % kGrid;
    if (want > end) {
      if (auto clipped = vocalChordBoundaryClip(harmony, notes[i].note, start, want - start)) {
        want = std::min(want, start + *clipped);
        want -= want % kGrid;
      }
    }
    return want > end ? want - end : 0;
  };
  auto gap = [&](size_t i) -> Tick {
    const Tick end = notes[i].start_tick + notes[i].duration;
    return notes[i + 1].start_tick > end ? notes[i + 1].start_tick - end : 0;
  };
  int rests = 0;
  for (size_t i = 0; i + 1 < head; ++i) rests += gap(i) >= kGrid;
  auto closes_only_rest = [&](size_t i) {
    return i + 1 < head && rests == 1 && gap(i) >= kGrid && gap(i) == room(i);
  };

  durations[head - 1] = notes[head - 1].duration;
  for (size_t i = head; i-- > 0;) {
    if (notes[i].is_syllabic_subdivision || room(i) == 0 || closes_only_rest(i)) continue;
    durations[i] = notes[i].duration + room(i);
    return;
  }
  placeHeadRest(notes, head, durations);
}

}  // namespace

bool MelodyDesigner::replayHookOccurrence(const MelodyTemplate& tmpl, std::vector<NoteEvent>& notes,
                                          const IHarmonyContext& harmony, std::mt19937& rng,
                                          uint8_t vocal_low, uint8_t vocal_high) {
  // A replayed section sounds the same number of hook statements the generated
  // one did, so it advances the count by that many. Counting it as one would
  // make the same music worth a different amount depending on whether it came
  // from the cache.
  const uint8_t statements =
      std::max<uint8_t>(hook_cache_.last_section_statements, static_cast<uint8_t>(1));
  const uint8_t first_occurrence = static_cast<uint8_t>(hook_cache_.repetition_count + 1);
  hook_cache_.repetition_count = static_cast<uint8_t>(hook_cache_.repetition_count + statements);

  if (tmpl.betrayal_threshold == 0 || notes.empty()) {
    return false;
  }
  const uint8_t threshold = tmpl.betrayal_threshold;
  // The replay hands back one block of notes rather than a statement at a time,
  // so the head it varies stands for the whole block: a threshold falling
  // anywhere inside it is a threshold this replay has to answer for.
  bool reached = false;
  for (uint8_t i = 0; i < statements; ++i) {
    const uint8_t occurrence = static_cast<uint8_t>(first_occurrence + i);
    if (occurrence >= threshold && (occurrence % threshold) == 0) {
      reached = true;
      break;
    }
  }
  if (!reached) {
    return false;
  }

  // This varies the restated chorus's opening, which returnChorusHead copies to
  // the midpoint: the chorus states its varied head twice, against the unvaried
  // head of the choruses before it.
  const HookBetrayal betrayal = selectBetrayal(1, rng);
  if (betrayal == HookBetrayal::None) {
    return false;
  }

  const size_t head = std::min(kSabiHeadNotes, notes.size());
  std::vector<int8_t> pitches;
  std::vector<Tick> durations;
  pitches.reserve(head);
  durations.reserve(head);
  for (size_t i = 0; i < head; ++i) {
    pitches.push_back(static_cast<int8_t>(notes[i].note));
    durations.push_back(notes[i].duration);
  }

  applyBetrayal(pitches, durations, betrayal, rng);
  if (betrayal == HookBetrayal::ExtendOne) placeHeadExtension(notes, head, durations, harmony);
  if (betrayal == HookBetrayal::SingleRest) placeHeadRest(notes, head, durations);

  for (size_t i = 0; i < head; ++i) {
    // A chant run the cached head carries is the hook itself; the betrayal
    // varies only the notes around it.
    if (notes[i].is_syllabic_subdivision) continue;
    const uint8_t old_pitch = notes[i].note;
    int new_pitch = std::clamp(static_cast<int>(pitches[i]), static_cast<int>(vocal_low),
                               static_cast<int>(vocal_high));
    auto candidates =
        getSafePitchCandidates(harmony, static_cast<uint8_t>(new_pitch), notes[i].start_tick,
                               notes[i].duration, TrackRole::Vocal, vocal_low, vocal_high);
    if (candidates.empty()) {
      // No safe pitch for the varied note. Leaving the hook note as it was is a
      // missed variation; taking the pitch anyway is an unverified mover, and
      // every clash that has ever reached the output came from one of those.
      continue;
    }
    // The walk that resolves the restated chorus snaps an illegal pitch back
    // onto a chord tone, so a pitch is written only where that walk, reading
    // the same neighbourhood, would keep it.
    std::vector<NoteEvent> line = notes;
    line[i].duration = durations[i];
    auto walk_keeps = [&](int pitch) {
      line[i].note = static_cast<uint8_t>(pitch);
      return melody::classifyVocalTone(harmony, pitch,
                                       melody::adjacentNeighborhood(line, i, line)) !=
             melody::ToneLegality::Illegal;
    };
    // A note the variation leaves alone is the hook: it returns as cached
    // wherever the walk keeps it, and is picked again only when it would not.
    const bool cached_stays =
        new_pitch == old_pitch &&
        std::any_of(candidates.begin(), candidates.end(),
                    [&](const PitchCandidate& c) { return c.pitch == old_pitch; }) &&
        walk_keeps(old_pitch);
    if (!cached_stays) {
      candidates.erase(
          std::remove_if(candidates.begin(), candidates.end(),
                         [&](const PitchCandidate& c) { return !walk_keeps(c.pitch); }),
          candidates.end());
    }
    if (!cached_stays && !candidates.empty()) {
      PitchSelectionHints hints;
      if (i > 0) {
        hints.prev_pitch = static_cast<int8_t>(notes[i - 1].note);
      }
      hints.note_duration = notes[i].duration;
      hints.tessitura_center = (vocal_low + vocal_high) / 2;
      notes[i].note = melody::selectAskedOrBestCandidate(candidates, new_pitch, notes[i].start_tick,
                                                         notes[i].duration, harmony, hints);
    }
    notes[i].duration = durations[i];
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (old_pitch != notes[i].note) {
      notes[i].prov_original_pitch = old_pitch;
      notes[i].addTransformStep(TransformStepType::MotionAdjust, old_pitch, notes[i].note, 0, 0);
    }
#endif
  }

  return true;
}

MelodyDesigner::PhraseResult MelodyDesigner::generateHook(const MelodyTemplate& tmpl,
                                                          Tick hook_start, Tick phrase_end,
                                                          const SectionContext& ctx, int prev_pitch,
                                                          const IHarmonyContext& harmony,
                                                          std::mt19937& rng) {
  PhraseResult result;
  result.notes.clear();

  // Initialize base pitch using chord at hook position
  const ChordTones start_chord_tones = melody::vocalSnapTonesAt(harmony, hook_start);
  int base_pitch;
  if (prev_pitch < 0) {
    base_pitch = melody::nearestPitchInSet(start_chord_tones, ctx.tessitura.center, 0, 127);
  } else {
    // Snap prev_pitch to current chord's chord tone
    base_pitch = melody::nearestPitchInSet(start_chord_tones, prev_pitch, 0, 127);
  }
  // Clamp base_pitch to vocal range
  base_pitch =
      std::clamp(base_pitch, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high));

  // Song-level hook fixation: generate and cache hook motif once
  // "Variation is the enemy, Exact is justice" - use the same hook throughout the song
  if (!hook_cache_.chorus_hook.has_value()) {
    StyleMelodyParams hook_params{};
    hook_params.hook_repetition = ctx.hook_repetition;
    hook_cache_.chorus_hook = designChorusHook(hook_params, rng);
  }

  Motif hook = *hook_cache_.chorus_hook;

  // Hybrid approach: blend HookSkeleton contour hint with existing Motif
  // HookSkeleton provides melodic DNA, Motif provides rhythm (maintained)
  // HookIntensity influences skeleton selection: Strong → more Repeat/AscendDrop
  //
  // Hook density gradient: use stronger intensity in first half of sections
  // This makes the beginning more catchy while allowing variety later.
  // Two cached skeletons: one for first half (boosted), one for second half (base)
  uint8_t bar_in_section = static_cast<uint8_t>(tickToBar(hook_start - ctx.section_start));
  bool is_first_half = (bar_in_section < ctx.section_bars / 2);

  HookSkeleton selected_skeleton;
  if (is_first_half) {
    // First half: use boosted intensity skeleton
    if (!hook_cache_.skeleton.has_value()) {
      HookIntensity boosted =
          getPositionAwareIntensity(ctx.hook_intensity, bar_in_section, ctx.section_bars);
      hook_cache_.skeleton = selectHookSkeleton(ctx.section_type, rng, boosted);
    }
    selected_skeleton = *hook_cache_.skeleton;
  } else {
    // Second half: use base intensity skeleton (more variety)
    if (!hook_cache_.skeleton_later.has_value()) {
      hook_cache_.skeleton_later = selectHookSkeleton(ctx.section_type, rng, ctx.hook_intensity);
    }
    selected_skeleton = *hook_cache_.skeleton_later;
  }
  SkeletonPattern skeleton_contour = getSkeletonPattern(selected_skeleton);

  // Blend skeleton contour with Motif contour (Motif 80%, Skeleton 20%)
  // This preserves the existing system while adding HookSkeleton influence.
  for (size_t i = 0; i < hook.contour_degrees.size() && i < skeleton_contour.length; ++i) {
    int8_t skeleton_hint = skeleton_contour.intervals[i % skeleton_contour.length];
    if (skeleton_hint != -128) {  // Skip rest markers
      hook.contour_degrees[i] =
          melody::blendHookContourStep(hook.contour_degrees[i], skeleton_hint);
    }
  }

  // Select rhythm pattern based on template style (cached per song for consistency)
  if (hook_cache_.rhythm_pattern_idx == SIZE_MAX) {
    hook_cache_.rhythm_pattern_idx = selectHookRhythmPatternIndex(tmpl, rng);
  }
  const HookRhythmPattern& rhythm_pattern = getHookRhythmPatterns()[hook_cache_.rhythm_pattern_idx];

  // The template's repetition count, as declared; the phrase end still stops a
  // statement that would not fit.
  const uint8_t repeat_count = tmpl.hook_repeat_count;

  // =========================================================================
  // HOOK BETRAYAL: Apply variation based on template threshold
  // =========================================================================
  // Track hook repetitions across the song. Apply betrayal when threshold is
  // reached. Threshold is template-specific:
  //   - threshold=3 (AnimeHighEnergy/short-form): early variation, faster evolution
  //   - threshold=4 (default): standard "3 times same, 4th different" rule
  //   - threshold=5 (ballad): late variation, more consistency
  //   - threshold=0: no betrayal (exact repetition)
  // A threshold counts statements of the hook, and one section states it
  // repeat_count times, so the statement that reaches the threshold is usually
  // inside a section rather than at its start. Deciding once per section both
  // misses the threshold -- three choruses cannot reach four -- and, when it did
  // fire, varied every statement in the section including the ones the rule
  // says stay the same.
  const uint8_t threshold = tmpl.betrayal_threshold;
  const uint8_t statements_before =
      static_cast<uint8_t>(hook_cache_.repetition_count + hook_cache_.section_statements);
  auto betrayalForStatement = [&](uint8_t rep) {
    if (threshold == 0) return HookBetrayal::None;
    const uint8_t occurrence = static_cast<uint8_t>(statements_before + rep + 1);
    if (occurrence < threshold || (occurrence % threshold) != 0) return HookBetrayal::None;
    return selectBetrayal(1, rng);  // 1 = non-first occurrence
  };

  Tick current_tick = hook_start;

  // Generate hook notes with chord-aware pitch selection
  int prev_hook_pitch = base_pitch;

  // =========================================================================
  // SABI HEAD RESTORATION: Apply cached first 4 pitches for chorus consistency
  // =========================================================================
  // If we have cached sabi pitches, use them for the first 4 notes.
  // This ensures the chorus "hook head" remains consistent across the song.
  bool use_cached_sabi = (hook_cache_.pitches_cached && ctx.section_type == SectionType::Chorus);

  // Track consecutive same notes for J-POP style probability curve
  melody::ConsecutiveSameNoteTracker consecutive_tracker{
      0, std::clamp(ctx.consecutive_same_note_prob, 0.0f, 1.0f)};

  // Track previous note duration for leap preparation
  Tick prev_note_duration = TICKS_PER_BEAT;  // Default to quarter note

  // Use rhythm pattern's note count, but limit by available contour degrees
  size_t contour_limit =
      std::min(static_cast<size_t>(rhythm_pattern.note_count), hook.contour_degrees.size());

  // Track overall note index across all repetitions for sabi caching
  size_t total_note_idx = 0;

  // Which stretches of the result are a statement the threshold fell on, and
  // what variation each one takes.
  struct BetrayedStatement {
    size_t begin;
    size_t end;
    HookBetrayal kind;
  };
  std::vector<BetrayedStatement> betrayed;
  uint8_t statements_emitted = 0;

  for (uint8_t rep = 0; rep < repeat_count; ++rep) {
    if (current_tick >= phrase_end) break;
    const size_t statement_begin = result.notes.size();
    const HookBetrayal statement_betrayal = betrayalForStatement(rep);
    for (size_t i = 0; i < contour_limit; ++i, ++total_note_idx) {
      if (current_tick >= phrase_end) break;
      // Get chord at this note's position
      int8_t note_chord_degree = harmony.getChordDegreeAt(current_tick);
      const ChordTones note_chord_tones = melody::vocalSnapTonesAt(harmony, current_tick);

      // Calculate pitch from contour, then snap to current chord
      int pitch = base_pitch + hook.contour_degrees[i % hook.contour_degrees.size()];

      // Apply cached sabi pitches for first 8 notes (if available)
      // This ensures the chorus hook head is consistent across the song
      bool use_cached_rhythm_for_note = false;
      if (use_cached_sabi && total_note_idx < 8) {
        pitch = static_cast<int>(hook_cache_.sabi_pitches[total_note_idx]);
        use_cached_rhythm_for_note = hook_cache_.rhythm_cached;
      }

      // Find nearest chord tone within vocal range and interval constraint
      int max_interval = melody::getEffectiveMaxInterval(ctx.section_type, ctx.max_leap_semitones);
      pitch = melody::nearestPitchInSetWithinInterval(note_chord_tones, pitch, prev_hook_pitch,
                                                      max_interval, ctx.vocal_low, ctx.vocal_high,
                                                      &ctx.tessitura);

      // Leap preparation principle: constrain leaps after very short notes
      // Same threshold as generateMelodyPhrase for consistency
      constexpr Tick VERY_SHORT_THRESHOLD = TICKS_PER_BEAT / 2;  // 0.5 beats
      constexpr int MAX_LEAP_AFTER_SHORT = 5;                    // Perfect 4th
      if ((rep > 0 || i > 0) && prev_note_duration < VERY_SHORT_THRESHOLD) {
        int leap = std::abs(pitch - prev_hook_pitch);
        if (leap > MAX_LEAP_AFTER_SHORT) {
          pitch = melody::nearestPitchInSetWithinInterval(note_chord_tones, pitch, prev_hook_pitch,
                                                          MAX_LEAP_AFTER_SHORT, ctx.vocal_low,
                                                          ctx.vocal_high, &ctx.tessitura);
        }
      }

      // Avoid note check: melody should not form tritone/minor2nd with chord tones
      pitch = melody::enforceAvoidNoteConstraint(pitch, note_chord_tones, ctx.vocal_low,
                                                 ctx.vocal_high);

      // Downbeat chord-tone constraint for hooks
      pitch = melody::enforceDownbeatChordTone(pitch, current_tick, note_chord_tones,
                                               prev_hook_pitch, ctx.vocal_low, ctx.vocal_high,
                                               true);  // disable_singability=true for hooks

      // NOTE: applyConsecutiveSameNoteConstraint moved after selectBestCandidate
      // to ensure the final pitch (after collision avoidance) is checked

      // The pattern counts plain eighths on either grid, as the phrase writer's rhythm does.
      uint8_t eighths = rhythm_pattern.durations[i];
      Tick note_duration = static_cast<Tick>(eighths) * TICK_EIGHTH;

      // ABSOLUTE CONSTRAINT: Ensure pitch is on scale (prevents chromatic notes)
      pitch = snapToNearestScaleTone(pitch, ctx.key_offset);
      pitch = std::clamp(pitch, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high));

      // FINAL SAFETY CHECK: Re-enforce max interval after all adjustments
      // Downbeat snapping and avoid note checks might have created large intervals
      {
        int final_interval = std::abs(pitch - prev_hook_pitch);
        if (final_interval > max_interval) {
          pitch = melody::nearestPitchInSetWithinInterval(note_chord_tones, pitch, prev_hook_pitch,
                                                          max_interval, ctx.vocal_low,
                                                          ctx.vocal_high, &ctx.tessitura);
          // Defensive clamp to ensure vocal range is respected
          pitch =
              std::clamp(pitch, static_cast<int>(ctx.vocal_low), static_cast<int>(ctx.vocal_high));
        }
      }

      // Apply cached rhythm (duration) for sabi consistency
      Tick final_duration = note_duration;
      Tick tick_advance = note_duration;  // Default: advance by pattern duration
      if (use_cached_rhythm_for_note) {
        final_duration = std::max(hook_cache_.sabi_durations[total_note_idx], TICK_SIXTEENTH);
        // For tick advancement, use the pattern duration to maintain grid-aligned timing
        tick_advance = hook_cache_.sabi_tick_advances[total_note_idx];
      }

      // Clamp duration so hook notes never exceed phrase boundary
      if (current_tick + final_duration > phrase_end) {
        final_duration = phrase_end - current_tick;
        if (final_duration < TICK_SIXTEENTH) break;  // Too short to be singable
      }

      // Apply pitch safety check to avoid collisions with other tracks (e.g., Motif tritone)
      // Use getSafePitchCandidates for unified collision resolution
      auto candidates =
          getSafePitchCandidates(harmony, static_cast<uint8_t>(pitch), current_tick, final_duration,
                                 TrackRole::Vocal, ctx.vocal_low, ctx.vocal_high);
      if (candidates.empty()) {
        // First note of hook MUST exist — try chord tones as fallback
        if (i == 0 && rep == 0) {
          uint8_t fallback_pitch =
              static_cast<uint8_t>(melody::nearestPitchInSet(note_chord_tones, pitch, 0, 127));
          fallback_pitch = static_cast<uint8_t>(std::clamp(static_cast<int>(fallback_pitch),
                                                           static_cast<int>(ctx.vocal_low),
                                                           static_cast<int>(ctx.vocal_high)));
          PitchCandidate fallback;
          fallback.pitch = fallback_pitch;
          fallback.is_chord_tone = true;
          candidates.push_back(fallback);
        } else {
          current_tick += tick_advance;
          continue;  // No safe pitch available
        }
      }

      // Select best candidate preserving hook shape
      PitchSelectionHints hints;
      hints.prev_pitch = static_cast<int8_t>(prev_hook_pitch);
      hints.note_duration = final_duration;
      hints.tessitura_center = ctx.tessitura.center;
      hints.section_type = static_cast<int8_t>(ctx.section_type);
      hints.sub_phrase_index = static_cast<int8_t>(ctx.sub_phrase_index);
      hints.same_pitch_streak = static_cast<int8_t>(consecutive_tracker.count);  // Pass streak
      pitch = melody::selectAskedOrBestCandidate(candidates, pitch, current_tick, final_duration,
                                                 harmony, hints);

      // Apply consecutive same note limit AFTER final pitch selection
      // This ensures we catch cases where collision avoidance re-selected the same pitch
      melody::applyConsecutiveSameNoteConstraint(pitch, consecutive_tracker, prev_hook_pitch,
                                                 note_chord_tones, ctx.key_offset, ctx.vocal_low,
                                                 ctx.vocal_high, max_interval, rng);

      NoteEvent hook_note = createNoteWithoutHarmony(current_tick, final_duration,
                                                     static_cast<uint8_t>(pitch), kVocalVelocity);
      hook_note.ternary_grid = tmpl.rhythm_grid == RhythmGrid::Ternary;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      hook_note.prov_source = static_cast<uint8_t>(NoteSource::Hook);
      hook_note.prov_chord_degree = note_chord_degree;
      hook_note.prov_lookup_tick = current_tick;
      hook_note.prov_original_pitch = static_cast<uint8_t>(pitch);
#else
      (void)note_chord_degree;
#endif
      result.notes.push_back(hook_note);

      prev_hook_pitch = pitch;
      prev_note_duration = final_duration;  // Track for leap preparation
      current_tick += tick_advance;
    }

    if (result.notes.size() > statement_begin) {
      ++statements_emitted;
      if (statement_betrayal != HookBetrayal::None) {
        betrayed.push_back({statement_begin, result.notes.size(), statement_betrayal});
      }
    }

    // Add gap after pattern (varies by pattern for natural breathing)
    current_tick += rhythm_pattern.gap_after;
  }
  hook_cache_.section_statements =
      static_cast<uint8_t>(hook_cache_.section_statements + statements_emitted);
  hook_cache_.last_section_statements = hook_cache_.section_statements;

  // =========================================================================
  // APPLY HOOK BETRAYAL
  // =========================================================================
  // Vary only the statements the threshold fell on. The statements before it
  // are the repetition the variation is heard against; changing them too would
  // leave nothing for the change to be a change from. In a chorus the threshold
  // usually falls on the midpoint the head returns to: a pitch variation survives
  // where the midpoint's onsets differ from the head's, and a rest or extension
  // variation is taken back by the head return.
  for (const auto& statement : betrayed) {
    std::vector<int8_t> pitches;
    std::vector<Tick> durations;
    pitches.reserve(statement.end - statement.begin);
    durations.reserve(statement.end - statement.begin);
    for (size_t i = statement.begin; i < statement.end; ++i) {
      pitches.push_back(static_cast<int8_t>(result.notes[i].note));
      durations.push_back(result.notes[i].duration);
    }

    applyBetrayal(pitches, durations, statement.kind, rng);
    if (statement.kind == HookBetrayal::SingleRest) {
      const std::vector<NoteEvent> statement_notes(result.notes.begin() + statement.begin,
                                                   result.notes.begin() + statement.end);
      placeHeadRest(statement_notes, statement_notes.size(), durations);
    }

    // Apply modifications back to notes (clamped to vocal range)
    // Also add pitch safety check and record original pitch in provenance
    for (size_t i = statement.begin; i < statement.end; ++i) {
      const size_t offset = i - statement.begin;
      if (offset >= pitches.size()) break;
      [[maybe_unused]] uint8_t old_pitch = result.notes[i].note;
      int new_pitch = std::clamp(static_cast<int>(pitches[offset]), static_cast<int>(ctx.vocal_low),
                                 static_cast<int>(ctx.vocal_high));

      // Apply pitch safety check for modified pitch
      // Use getSafePitchCandidates for unified collision resolution
      auto candidates = getSafePitchCandidates(harmony, static_cast<uint8_t>(new_pitch),
                                               result.notes[i].start_tick, result.notes[i].duration,
                                               TrackRole::Vocal, ctx.vocal_low, ctx.vocal_high);
      if (!candidates.empty()) {
        // Select best candidate considering neighboring notes for melodic continuity
        PitchSelectionHints hints;
        if (i > 0) {
          hints.prev_pitch = static_cast<int8_t>(result.notes[i - 1].note);
        }
        hints.note_duration = result.notes[i].duration;
        hints.tessitura_center = ctx.tessitura.center;
        hints.section_type = static_cast<int8_t>(ctx.section_type);
        hints.sub_phrase_index = static_cast<int8_t>(ctx.sub_phrase_index);
        result.notes[i].note =
            melody::selectAskedOrBestCandidate(candidates, new_pitch, result.notes[i].start_tick,
                                               result.notes[i].duration, harmony, hints);
      } else {
        // No safe pitch for the varied note. Leaving the hook note as it was is
        // a missed variation; taking the pitch anyway is an unverified mover,
        // and every clash that has ever reached the output came from one of
        // those. The duration change below still applies.
      }

#ifdef MIDISKETCH_NOTE_PROVENANCE
      // Record original pitch before betrayal modification
      if (old_pitch != result.notes[i].note) {
        result.notes[i].prov_original_pitch = old_pitch;
        result.notes[i].addTransformStep(TransformStepType::MotionAdjust, old_pitch,
                                         result.notes[i].note, 0, 0);
      }
#endif

      if (offset < durations.size()) {
        result.notes[i].duration = durations[offset];
      }

      // Re-check chord boundary after betrayal pitch/duration changes
      auto boundary_info = harmony.analyzeChordBoundary(
          result.notes[i].note, result.notes[i].start_tick, result.notes[i].duration);
      if (boundary_info.boundary_tick > 0 && boundary_info.overlap_ticks >= TICK_EIGHTH &&
          (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
           boundary_info.safety == CrossBoundarySafety::AvoidNote) &&
          boundary_info.safe_duration >= TICK_SIXTEENTH) {
        result.notes[i].duration = boundary_info.safe_duration;
      }
    }
  }

  // =========================================================================
  // SABI (CHORUS) HEAD CACHING: Store first 8 pitches and durations
  // =========================================================================
  // Cache the first 8 notes of the chorus hook for reuse in subsequent
  // chorus sections. This ensures the "sabi" (hook head) is memorable.
  // Rhythm (duration) is also cached for complete consistency.
  // NOTE: sabi_tick_advances stores the pattern durations for grid-aligned timing.
  if (!hook_cache_.pitches_cached && ctx.section_type == SectionType::Chorus &&
      result.notes.size() >= 8) {
    for (size_t i = 0; i < 8 && i < result.notes.size(); ++i) {
      hook_cache_.sabi_pitches[i] = result.notes[i].note;
      hook_cache_.sabi_durations[i] = result.notes[i].duration;
      // Store the pattern duration for grid-aligned tick advancement
      size_t pattern_idx = i % contour_limit;
      hook_cache_.sabi_tick_advances[i] =
          static_cast<Tick>(rhythm_pattern.durations[pattern_idx]) * TICK_EIGHTH;
    }
    hook_cache_.pitches_cached = true;
    hook_cache_.rhythm_cached = true;
  }

  // Absorb short final note into previous note when chord-boundary clipping
  // creates a very short hook ending (< quarter note).
  if (result.notes.size() >= 2) {
    auto& last = result.notes.back();
    if (last.duration < TICK_QUARTER) {
      auto& prev = result.notes[result.notes.size() - 2];
      Tick target_end = last.start_tick + last.duration;
      Tick extended_dur = target_end - prev.start_tick;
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
        prev_hook_pitch = result.notes.back().note;
      } else {
        // Can't extend prev across chord boundary.
        // Remove the short trailing note — phrase resolves on the previous sustained note.
        result.notes.pop_back();
        prev_hook_pitch = result.notes.empty() ? prev_hook_pitch : result.notes.back().note;
      }
    }
  }

  // Return last pitch for smooth transition to next phrase
  result.last_pitch = prev_hook_pitch;
  result.direction_inertia = 0;  // Reset inertia after hook

  return result;
}

}  // namespace midisketch
