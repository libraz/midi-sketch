/**
 * @file phrase_landing.h
 * @brief The close of a vocal phrase: which note lands, on what pitch, for how long.
 *
 * Shared by the designer and locked-rhythm generators so a phrase ends the same
 * way whichever path wrote it. The rule is chord-driven and draws no random
 * numbers: two statements of one phrase over the same chord land alike.
 */

#ifndef MIDISKETCH_TRACK_VOCAL_PHRASE_LANDING_H_
#define MIDISKETCH_TRACK_VOCAL_PHRASE_LANDING_H_

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "core/basic_types.h"
#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/pitch_utils.h"
#include "core/timing_constants.h"
#include "track/vocal/phrase_plan.h"

namespace midisketch {

/// Reference phrase ends are held about a beat at a breath and up to two at a close.
constexpr Tick kOpenLandingTicks = TICKS_PER_BEAT;
constexpr Tick kClosedLandingTicks = TICKS_PER_BEAT * 2;
/// A landing further than a third from the note before it is approached by step instead.
constexpr int kMaxLandingApproach = 4;

inline PhraseClose phraseCloseOf(const PlannedPhrase& phrase, size_t phrase_count) {
  if (phrase.pair_role == PhrasePairRole::Antecedent) return PhraseClose::Open;
  return phrase.phrase_index + 1u == phrase_count ? PhraseClose::Final : PhraseClose::Closed;
}

/// @brief End of the sung part of a phrase.
/// At least an eighth is left: a section's last phrase plans no breath, but one is cut before
/// the next section's first onset, and a landing held into it would be shortened again.
inline Tick phraseHoldEnd(const PlannedPhrase& phrase) {
  const Tick breath = std::max<Tick>(phrase.breath_after, TICK_EIGHTH);
  return phrase.end_tick > breath ? phrase.end_tick - breath : 0;
}

namespace landing_detail {

inline bool holds(const ChordTones& tones, int pitch_class) {
  return std::find(tones.begin(), tones.end(), pitch_class) != tones.end();
}

/// @brief Pitch classes a phrase of this kind may land on over @p chord.
inline std::vector<int> landingClasses(const ChordTones& chord, PhraseClose close) {
  assert(close != PhraseClose::None);
  constexpr int kTonic = 0;
  constexpr int kStable[] = {0, 4, 7};
  std::vector<int> classes;
  if (close == PhraseClose::Final && holds(chord, kTonic)) return {kTonic};
  for (int pc : kStable) {
    if (close == PhraseClose::Open && pc == kTonic) continue;
    if (holds(chord, pc)) classes.push_back(pc);
  }
  if (!classes.empty()) return classes;
  // No stable degree in the chord (ii, vii): any chord tone, the tonic still kept from an Open end.
  for (int pc : chord) {
    if (close != PhraseClose::Open || pc != kTonic) classes.push_back(pc);
  }
  return classes;
}

inline void repitch(NoteEvent& note, uint8_t pitch) {
  if (note.note == pitch) return;
#ifdef MIDISKETCH_NOTE_PROVENANCE
  note.addTransformStep(TransformStepType::ChordToneSnap, note.note, pitch, 0, 0);
#endif
  note.note = pitch;
}

/// @brief Landing pitch nearest @p anchor that is consonant for the whole held length.
/// @return -1 when no allowed pitch is in range and consonant
inline int pickLanding(const std::vector<int>& classes, int anchor, int current, Tick start,
                       Tick duration, const IHarmonyContext& harmony, int low, int high) {
  int best = -1;
  int best_cost = 0;
  for (int pitch = std::max(low, anchor - 11); pitch <= std::min(high, anchor + 11); ++pitch) {
    if (std::find(classes.begin(), classes.end(), pitch % 12) == classes.end()) continue;
    if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(pitch), start, duration,
                                            TrackRole::Vocal)) {
      continue;
    }
    // Distance from the note before decides; the phrase's own choice breaks a tie, then the lower.
    const int cost = std::abs(pitch - anchor) * 16 + std::min(15, std::abs(pitch - current));
    if (best < 0 || cost < best_cost) {
      best = pitch;
      best_cost = cost;
    }
  }
  return best;
}

}  // namespace landing_detail

/// @brief Where a pass that moves a phrase's closing note puts it.
///
/// The question landPhrase asks, asked again by the mover: the pitch nearest
/// @p moved that @p note's close may land on over the chord at its onset, in
/// [@p low, @p high] and consonant for the note's length.
/// @return @p moved when it already lands there, -1 when no such pitch exists
inline int relandMovedPitch(const NoteEvent& note, int moved, const IHarmonyContext& harmony,
                            int low, int high) {
  using namespace landing_detail;
  const std::vector<int> classes =
      landingClasses(harmony.getChordTonesAt(note.start_tick), note.phrase_close);
  return pickLanding(classes, moved, moved, note.start_tick, note.duration, harmony, low, high);
}

/// @brief Land the phrase held in notes[first, last).
///
/// A Closed or Final phrase lands on its last note that leaves a beat before
/// @p hold_end; onsets after it (all inside that beat) give way to the held
/// note. An Open phrase keeps every onset. Nothing in the phrase's first bar is
/// dropped or re-pitched as an approach, so a restated head survives.
///
/// @param phrase_start Bar-line start of the phrase (a pickup before it is not counted)
/// @param hold_end Where the sung part ends and the breath begins
/// @return Number of onsets dropped (the caller's indices past @p last shift by it)
inline size_t landPhrase(std::vector<NoteEvent>& notes, size_t first, size_t last,
                         PhraseClose close, Tick phrase_start, Tick hold_end,
                         const IHarmonyContext& harmony, uint8_t vocal_low, uint8_t vocal_high) {
  using namespace landing_detail;
  if (first >= last || last > notes.size()) return 0;

  const Tick body_start =
      hold_end > phrase_start + TICKS_PER_BAR ? phrase_start + TICKS_PER_BAR : phrase_start;
  const Tick max_hold = close == PhraseClose::Open ? kOpenLandingTicks : kClosedLandingTicks;

  // The note that lands: the last one, or for a close the last that can be held a beat.
  size_t land = last - 1;
  if (close != PhraseClose::Open) {
    while (land > first && notes[land].start_tick + TICKS_PER_BEAT > hold_end &&
           notes[land - 1].start_tick >= body_start) {
      --land;
    }
    if (notes[land].start_tick + TICKS_PER_BEAT > hold_end) land = last - 1;
  }

  NoteEvent& note = notes[land];
  const Tick old_end = note.start_tick + note.duration;
  Tick new_end = std::max(old_end, std::min(hold_end, note.start_tick + max_hold));
  const bool has_before = land > first;
  const int anchor = has_before ? notes[land - 1].note : note.note;
  const std::vector<int> classes = landingClasses(harmony.getChordTonesAt(note.start_tick), close);

  auto keepsOwnPitch = [&](Tick duration) {
    return std::find(classes.begin(), classes.end(), note.note % 12) != classes.end() &&
           std::abs(static_cast<int>(note.note) - anchor) <= kMaxLandingApproach &&
           harmony.isConsonantWithOtherTracks(note.note, note.start_tick, duration,
                                              TrackRole::Vocal);
  };
  auto landFor = [&](Tick duration) {
    if (keepsOwnPitch(duration)) return static_cast<int>(note.note);
    return pickLanding(classes, anchor, note.note, note.start_tick, duration, harmony, vocal_low,
                       vocal_high);
  };

  // Held across a chord change only when the landing belongs to the next chord too.
  int pitch = landFor(new_end - note.start_tick);
  const Tick change = harmony.getNextChordChangeTick(note.start_tick);
  if (pitch >= 0 && change > note.start_tick && change < new_end &&
      !holds(harmony.getChordTonesAt(change), pitch % 12)) {
    new_end = std::max(old_end, change);
    pitch = landFor(new_end - note.start_tick);
  }
  if (pitch < 0) {
    // Nothing consonant for the held length: land in place, unlengthened, tail kept.
    land = last - 1;
    NoteEvent& tail = notes[land];
    const int tail_anchor = land > first ? notes[land - 1].note : tail.note;
    const std::vector<int> tail_classes =
        landingClasses(harmony.getChordTonesAt(tail.start_tick), close);
    const int tail_pitch = pickLanding(tail_classes, tail_anchor, tail.note, tail.start_tick,
                                       tail.duration, harmony, vocal_low, vocal_high);
    if (tail_pitch >= 0) repitch(tail, static_cast<uint8_t>(tail_pitch));
    tail.phrase_close = close;
    return 0;
  }

  repitch(note, static_cast<uint8_t>(pitch));
  note.duration = new_end - note.start_tick;
  note.phrase_close = close;

  // Approach: a leap into the landing becomes the scale step next to it, on the leap's own side.
  if (has_before && notes[land - 1].start_tick >= body_start) {
    NoteEvent& before = notes[land - 1];
    const int gap = static_cast<int>(before.note) - pitch;
    if (std::abs(gap) > kMaxLandingApproach) {
      const int side = gap > 0 ? 1 : -1;
      const int step = isDiatonic(pitch + side) ? pitch + side : pitch + 2 * side;
      const bool repeats = land - 1 > first && notes[land - 2].note == step;
      if (!repeats && step >= vocal_low && step <= vocal_high &&
          harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(step), before.start_tick,
                                             before.duration, TrackRole::Vocal)) {
        repitch(before, static_cast<uint8_t>(step));
      }
    }
  }

  const size_t dropped = last - 1 - land;
  notes.erase(notes.begin() + static_cast<std::ptrdiff_t>(land + 1),
              notes.begin() + static_cast<std::ptrdiff_t>(last));
  return dropped;
}

/// @brief Clear the room a plan keeps for the pickup that follows notes[first, last).
/// @return Number of onsets dropped: those that leave less than an eighth before @p hold_end
inline size_t clearPickupRoom(std::vector<NoteEvent>& notes, size_t first, size_t last,
                              Tick hold_end) {
  size_t end = last;
  while (end > first + 1 && notes[end - 1].start_tick + TICK_EIGHTH > hold_end) --end;
  notes.erase(notes.begin() + static_cast<std::ptrdiff_t>(end),
              notes.begin() + static_cast<std::ptrdiff_t>(last));
  return last - end;
}

/// @brief End @p note where the sung part ends, when it runs on into the pickup's room.
inline void endAtHoldEnd(NoteEvent& note, Tick hold_end) {
  if (note.start_tick + TICK_SIXTEENTH < hold_end && note.start_tick + note.duration > hold_end) {
    note.duration = hold_end - note.start_tick;
  }
}

/// @brief Land every phrase of @p plan found in a section's notes (sorted by start).
inline void landPlannedPhrases(std::vector<NoteEvent>& notes, const PhrasePlan& plan,
                               const IHarmonyContext& harmony, uint8_t vocal_low,
                               uint8_t vocal_high) {
  // Last phrase first, so dropped onsets never shift a range still to be read.
  for (size_t p = plan.phrases.size(); p-- > 0;) {
    const PlannedPhrase& phrase = plan.phrases[p];
    auto starts_before = [](const NoteEvent& note, Tick tick) { return note.start_tick < tick; };
    const auto begin =
        std::lower_bound(notes.begin(), notes.end(), phrase.start_tick, starts_before);
    const auto end = std::lower_bound(begin, notes.end(), phrase.end_tick, starts_before);
    const size_t first = static_cast<size_t>(begin - notes.begin());
    size_t last = static_cast<size_t>(end - notes.begin());
    const Tick hold_end = phraseHoldEnd(phrase);
    if (phrase.pickup_room > 0) last -= clearPickupRoom(notes, first, last, hold_end);
    last -= landPhrase(notes, first, last, phraseCloseOf(phrase, plan.phrases.size()),
                       phrase.start_tick, hold_end, harmony, vocal_low, vocal_high);
    if (phrase.pickup_room > 0 && last > first) endAtHoldEnd(notes[last - 1], hold_end);
  }
}

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_VOCAL_PHRASE_LANDING_H_
