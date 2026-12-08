/**
 * @file phrase_pickup.h
 * @brief The pickup a vocal phrase is entered over: how long it is and what it sings.
 *
 * One entry is drawn per section type from a stream of its own, so every phrase
 * of a section leans into its bar the same way and the draw moves nothing else.
 * Shared by the designer and locked-rhythm generators and by the section entry.
 */

#ifndef MIDISKETCH_TRACK_VOCAL_PHRASE_PICKUP_H_
#define MIDISKETCH_TRACK_VOCAL_PHRASE_PICKUP_H_

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

#include "core/basic_types.h"
#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/pitch_utils.h"
#include "core/rng_util.h"
#include "core/timing_constants.h"
#include "track/vocal/phrase_plan.h"

namespace midisketch {

/// Reference phrase starts (10 songs, 413 starts): 0.45 enter on or after the bar line,
/// 0.25 over one eighth, 0.08 over two, 0.22 over three or four.
constexpr float kEntryOnBarShare = 0.45f;
constexpr float kEntryOneEighthShare = 0.25f;
constexpr float kEntryTwoEighthShare = 0.08f;
/// Reference pickups reach their downbeat from below 110 times in 141.
constexpr float kEntryFromBelowShare = 0.78f;
/// The note before a pickup keeps at least this much; the breath between them is an eighth.
constexpr Tick kMinNoteBeforePickup = TICKS_PER_BEAT;

/// @brief Draw the entry of a section type from a stream of its own, so the draw moves nothing
/// else.
/// @param style Song-level value mixed in: the entry is a trait of the song, and the song is
///        its seed and its style
inline PhraseEntry makePhraseEntry(uint32_t seed, uint32_t style, SectionType section_type) {
  const uint32_t keyed =
      seed ^ (style * 0x85EBCA6Bu) ^ (static_cast<uint32_t>(section_type) * 0x9E3779B9u);
  std::mt19937 rng(rng_util::saltedSeed(keyed, rng_util::stream_salt::kPhraseEntry));
  PhraseEntry entry;
  const float length = rng_util::rollUnit(rng);
  if (length < kEntryOnBarShare) {
    entry.pickup_eighths = 0;
  } else if (length < kEntryOnBarShare + kEntryOneEighthShare) {
    entry.pickup_eighths = 1;
  } else if (length < kEntryOnBarShare + kEntryOneEighthShare + kEntryTwoEighthShare) {
    entry.pickup_eighths = 2;
  } else {
    entry.pickup_eighths = 3;
  }
  entry.side = rng_util::rollUnit(rng) < kEntryFromBelowShare ? -1 : 1;
  return entry;
}

namespace pickup_detail {

inline bool holds(const ChordTones& tones, int pitch_class) {
  return std::find(tones.begin(), tones.end(), pitch_class) != tones.end();
}

inline int scaleStep(int pitch, int side) {
  int next = pitch + side;
  while (!isDiatonic(next)) next += side;
  return next;
}

/// A pickup that cannot open on a step leaps in from a chord tone at most a fourth away.
constexpr int kMaxPickupLeap = 5;

/// @brief Chord tone nearest @p wanted that can open a pickup in front of @p next.
/// @param arriving Chord the pickup arrives on, for the note next to the downbeat; else nullptr
/// @return -1 when the chord offers none in reach
inline int openingTone(const ChordTones& tones, const ChordTones* arriving, int wanted, int next,
                       Tick tick, Tick note_ticks, const IHarmonyContext& harmony, uint8_t low,
                       uint8_t high) {
  int best = -1;
  int best_cost = 0;
  for (int pitch = std::max<int>(low, next - kMaxPickupLeap);
       pitch <= std::min<int>(high, next + kMaxPickupLeap); ++pitch) {
    const bool is_tone =
        holds(tones, pitch % 12) || (arriving != nullptr && holds(*arriving, pitch % 12));
    if (!is_tone || !harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(pitch), tick,
                                                        note_ticks, TrackRole::Vocal)) {
      continue;
    }
    // Repeating the note it leads to is the last choice.
    const int cost = std::abs(pitch - wanted) * 2 + (pitch == next ? kMaxPickupLeap * 2 : 0);
    if (best < 0 || cost < best_cost) {
      best = pitch;
      best_cost = cost;
    }
  }
  return best;
}

/// @brief Run into @p target from @p side, nearest the downbeat first.
///
/// Every note is consonant with the other tracks. The note that opens the run is
/// a tone of the chord sounding under it; the ones after it pass by step. Only
/// the note next to the downbeat may instead belong to the chord it arrives on.
inline std::vector<uint8_t> runInto(const NoteEvent& target, int side, uint8_t count,
                                    Tick note_ticks, const IHarmonyContext& harmony, uint8_t low,
                                    uint8_t high) {
  std::vector<uint8_t> run;
  int pitch = target.note;
  for (uint8_t slot = 0; slot < count; ++slot) {
    pitch = scaleStep(pitch, side);
    const Tick tick = target.start_tick - (slot + 1u) * note_ticks;
    if (pitch < low || pitch > high ||
        !harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(pitch), tick, note_ticks,
                                            TrackRole::Vocal)) {
      break;
    }
    run.push_back(static_cast<uint8_t>(pitch));
  }
  while (!run.empty()) {
    const size_t opening = run.size() - 1;
    const Tick tick = target.start_tick - static_cast<Tick>(opening + 1) * note_ticks;
    const ChordTones tones = harmony.getChordTonesAt(tick);
    const ChordTones arriving_tones = harmony.getChordTonesAt(target.start_tick);
    const ChordTones* arriving = opening == 0 ? &arriving_tones : nullptr;
    const int pitch_class = run[opening] % 12;
    if (holds(tones, pitch_class) || (arriving != nullptr && holds(*arriving, pitch_class))) break;
    const int next = opening == 0 ? target.note : run[opening - 1];
    const int tone =
        openingTone(tones, arriving, run[opening], next, tick, note_ticks, harmony, low, high);
    if (tone >= 0) {
      run[opening] = static_cast<uint8_t>(tone);
      break;
    }
    run.pop_back();
  }
  if (run.empty() && count > 0) {
    // No step next to the downbeat can be sung: one chord tone leaps in.
    const Tick tick = target.start_tick - note_ticks;
    const ChordTones arriving = harmony.getChordTonesAt(target.start_tick);
    const int tone =
        openingTone(harmony.getChordTonesAt(tick), &arriving, scaleStep(target.note, side),
                    target.note, tick, note_ticks, harmony, low, high);
    if (tone >= 0) run.push_back(static_cast<uint8_t>(tone));
  }
  return run;
}

}  // namespace pickup_detail

/// @brief Write the pickup into @p downbeat, making room for it after @p before.
///
/// The pickup is as long as fits: it starts no earlier than @p earliest and an
/// eighth after what @p before keeps, and it is cut where the run cannot be sung
/// against the harmony. @p before is shortened to leave that eighth.
///
/// @param before Note sung before the pickup, or nullptr when the line starts here
/// @param count Notes asked for, each @p note_ticks long, ending at the downbeat
/// @param side Side to come from first; the other is taken when it carries a longer run
/// @return Pickup notes in time order, empty when none fits
inline std::vector<NoteEvent> writePickup(NoteEvent* before, const NoteEvent& downbeat,
                                          uint8_t count, Tick note_ticks, int side, Tick earliest,
                                          const IHarmonyContext& harmony, uint8_t low,
                                          uint8_t high) {
  using namespace pickup_detail;
  std::vector<NoteEvent> pickup;
  if (note_ticks == 0) return pickup;

  Tick floor = earliest;
  if (before != nullptr) {
    floor = std::max(
        floor, before->start_tick + std::min(before->duration, kMinNoteBeforePickup) + TICK_EIGHTH);
  }
  while (count > 0 && (downbeat.start_tick < count * note_ticks ||
                       downbeat.start_tick - count * note_ticks < floor)) {
    --count;
  }
  if (count == 0) return pickup;

  std::vector<uint8_t> run = runInto(downbeat, side, count, note_ticks, harmony, low, high);
  const std::vector<uint8_t> other =
      runInto(downbeat, -side, count, note_ticks, harmony, low, high);
  if (other.size() > run.size()) run = other;
  if (run.empty()) return pickup;

  const uint8_t velocity =
      static_cast<uint8_t>(std::max(1, static_cast<int>(downbeat.velocity) - 12));
  for (size_t slot = run.size(); slot-- > 0;) {
    const Tick tick = downbeat.start_tick - static_cast<Tick>(slot + 1) * note_ticks;
    NoteEvent note = createNoteWithoutHarmony(tick, note_ticks, run[slot], velocity);
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.prov_source = static_cast<uint8_t>(NoteSource::MelodyPhrase);
    note.prov_chord_degree = harmony.getChordDegreeAt(tick);
    note.prov_lookup_tick = tick;
    note.prov_original_pitch = run[slot];
#endif
    pickup.push_back(note);
  }

  if (before != nullptr) {
    const Tick room_end = pickup.front().start_tick - TICK_EIGHTH;
    if (before->start_tick + before->duration > room_end) {
      before->duration = room_end - before->start_tick;
    }
  }
  return pickup;
}

/// @brief Shape of the pickup into phrase @p index: the section's drawn entry, or one note
/// filling the room an anticipation rest mode keeps where the entry is on the bar line.
struct PickupShape {
  uint8_t count = 0;
  Tick note_ticks = 0;
};
inline PickupShape pickupShapeOf(const PhrasePlan& plan, size_t index) {
  if (index == 0 || index >= plan.phrases.size()) return {};
  if (plan.entry.pickup_eighths > 0) return {plan.entry.pickup_eighths, TICK_EIGHTH};
  return {1, plan.phrases[index - 1].pickup_room};
}

/// @brief Write the planned pickup in front of every phrase after the first.
/// @param notes The section's notes, sorted by start
inline void addPlannedPickups(std::vector<NoteEvent>& notes, const PhrasePlan& plan,
                              const IHarmonyContext& harmony, uint8_t vocal_low,
                              uint8_t vocal_high) {
  // Last phrase first, so an inserted pickup never shifts a phrase still to be found.
  for (size_t p = plan.phrases.size(); p-- > 1;) {
    const PickupShape shape = pickupShapeOf(plan, p);
    if (shape.note_ticks == 0) continue;
    const Tick start = plan.phrases[p].start_tick;
    const auto first =
        std::lower_bound(notes.begin(), notes.end(), start,
                         [](const NoteEvent& note, Tick tick) { return note.start_tick < tick; });
    if (first == notes.end() || first->start_tick != start) continue;
    NoteEvent* before = first == notes.begin() ? nullptr : &*(first - 1);
    const std::vector<NoteEvent> pickup =
        writePickup(before, *first, shape.count, shape.note_ticks, plan.entry.side,
                    plan.section_start, harmony, vocal_low, vocal_high);
    notes.insert(first, pickup.begin(), pickup.end());
  }
}

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_VOCAL_PHRASE_PICKUP_H_
