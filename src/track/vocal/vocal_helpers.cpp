/**
 * @file vocal_helpers.cpp
 * @brief Implementation of vocal helper functions.
 */

#include "track/vocal/vocal_helpers.h"

#include <algorithm>
#include <cstdlib>

#include "core/chord_utils.h"
#include "core/i_chord_lookup.h"
#include "core/i_harmony_context.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/note_timeline_utils.h"
#include "core/pitch_utils.h"
#include "core/timing_constants.h"
#include "core/velocity_helper.h"
#include "track/melody/melody_utils.h"
#include "track/vocal/phrase_cache.h"
#include "track/vocal/vocal_post_process.h"
#include "track/vocal/vocal_recitation.h"

namespace midisketch {

namespace {

/// Shortest chorus that states its head twice: restated at the midpoint, and
/// emphasised there as a hook point.
constexpr uint8_t kChorusHeadRestateMinBars = 8;

}  // namespace

bool isHighEnergyVocalStyle(VocalStylePreset style) {
  switch (style) {
    case VocalStylePreset::Idol:
    case VocalStylePreset::BrightKira:
    case VocalStylePreset::CuteAffected:
    case VocalStylePreset::Anime:
    case VocalStylePreset::KPop:
      return true;
    default:
      return false;
  }
}

std::vector<NoteEvent> shiftTiming(const std::vector<NoteEvent>& notes, const IChordLookup& harmony,
                                   Tick offset) {
  std::vector<NoteEvent> result;
  result.reserve(notes.size());
  for (const auto& note : notes) {
    NoteEvent shifted = note;
    shifted.start_tick += offset;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (shifted.prov_chord_degree >= 0) {
      shifted.prov_lookup_tick = shifted.start_tick;
      shifted.prov_chord_degree = harmony.getChordDegreeAt(shifted.start_tick);
    }
#else
    (void)harmony;
#endif
    result.push_back(shifted);
  }
  return result;
}

void foldPitchesIntoRange(std::vector<NoteEvent>& notes, uint8_t low, uint8_t high) {
  for (auto& note : notes) {
    int pitch = note.note;
    while (pitch > high && pitch - 12 >= low) pitch -= 12;
    while (pitch < low && pitch + 12 <= high) pitch += 12;
    if (pitch == note.note) continue;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.prov_original_pitch = note.note;
    note.addTransformStep(TransformStepType::OctaveAdjust, note.note, static_cast<uint8_t>(pitch),
                          static_cast<int8_t>(pitch - note.note), 0);
#endif
    note.note = static_cast<uint8_t>(pitch);
  }
}

void thinToDensity(std::vector<NoteEvent>& notes, uint8_t density, uint8_t written_density,
                   Tick keep_before) {
  if (written_density == 0 || density >= written_density || notes.size() < 3) return;
  const size_t remove = notes.size() * (written_density - density) / written_density;
  if (remove == 0) return;

  auto gapBefore = [&notes](size_t idx) {
    const Tick prev_end = notes[idx - 1].start_tick + notes[idx - 1].duration;
    return notes[idx].start_tick > prev_end ? notes[idx].start_tick - prev_end : 0;
  };
  // Lower is weaker: off-8th, off-beat 8th, beats 2/4, beat 3.
  auto metricWeight = [](Tick tick) {
    const Tick pos = tick % TICKS_PER_BAR;
    if (pos % TICKS_PER_BEAT != 0) return pos % TICK_EIGHTH != 0 ? 0 : 1;
    return pos == 2 * TICKS_PER_BEAT ? 3 : 2;
  };

  struct Candidate {
    size_t idx;
    int weight;
  };
  std::vector<Candidate> candidates;
  for (size_t idx = 1; idx + 1 < notes.size(); ++idx) {
    if (notes[idx].is_syllabic_subdivision || notes[idx].start_tick < keep_before) continue;
    if (notes[idx].start_tick % TICKS_PER_BAR == 0) continue;
    if (gapBefore(idx) >= TICK_EIGHTH || gapBefore(idx + 1) >= TICK_EIGHTH) continue;
    candidates.push_back({idx, metricWeight(notes[idx].start_tick)});
  }
  std::stable_sort(candidates.begin(), candidates.end(),
                   [&notes](const Candidate& lhs, const Candidate& rhs) {
                     if (lhs.weight != rhs.weight) return lhs.weight < rhs.weight;
                     return notes[lhs.idx].duration < notes[rhs.idx].duration;
                   });
  std::vector<bool> dropped(notes.size(), false);
  for (size_t i = 0; i < candidates.size() && i < remove; ++i) dropped[candidates[i].idx] = true;

  std::vector<NoteEvent> kept;
  kept.reserve(notes.size());
  for (size_t idx = 0; idx < notes.size(); ++idx) {
    if (!dropped[idx]) {
      kept.push_back(notes[idx]);
      continue;
    }
    // The held note ends where the dropped one did; candidates are legato, so
    // the previous note reaches it.
    NoteEvent& held = kept.back();
    held.duration = notes[idx].start_tick + notes[idx].duration - held.start_tick;
    if (notes[idx].phrase_close != PhraseClose::None) held.phrase_close = notes[idx].phrase_close;
  }
  notes = std::move(kept);
}

std::vector<NoteEvent> toRelativeTiming(const std::vector<NoteEvent>& notes, Tick section_start) {
  std::vector<NoteEvent> result;
  result.reserve(notes.size());
  for (const auto& note : notes) {
    NoteEvent relative = note;
    relative.start_tick -= section_start;
    result.push_back(relative);
  }
  return result;
}

int8_t getRegisterShift(SectionType type, const StyleMelodyParams& params, int occurrence) {
  int8_t base_shift = 0;
  switch (type) {
    case SectionType::A:
      base_shift = params.verse_register_shift;
      break;
    case SectionType::B:
      base_shift = params.prechorus_register_shift;
      break;
    case SectionType::Chorus:
      base_shift = params.chorus_register_shift;
      break;
    case SectionType::Bridge:
      base_shift = params.bridge_register_shift;
      break;
    default:
      base_shift = 0;
      break;
  }

  // Progressive tessitura shift for hook sections only.
  // Later verses should stay in the lower setup register so the next chorus
  // still feels like a lift.
  if (type == SectionType::Chorus || type == SectionType::Drop) {
    if (occurrence == 2) {
      // 2nd occurrence: +2 semitones for noticeable lift
      base_shift += 2;
    } else if (occurrence >= 3) {
      // 3rd+ occurrence: the added lift grows with the occurrence and stops at
      // +4. The cap is on this added term, not on the resulting shift: the
      // style's own chorus_register_shift is still underneath it.
      int progressive_shift = std::min(occurrence, 4);
      base_shift += static_cast<int8_t>(progressive_shift);
    }
  }

  return base_shift;
}

float getDensityModifier(SectionType type, const StyleMelodyParams& params) {
  switch (type) {
    case SectionType::A:
      return params.verse_density_modifier;
    case SectionType::B:
      return params.prechorus_density_modifier;
    case SectionType::Chorus:
      return params.chorus_density_modifier;
    case SectionType::Bridge:
      return params.bridge_density_modifier;
    default:
      return 1.0f;
  }
}

float getThirtysecondRatio(SectionType type, const StyleMelodyParams& params) {
  switch (type) {
    case SectionType::A:
      return params.verse_thirtysecond_ratio;
    case SectionType::B:
      return params.prechorus_thirtysecond_ratio;
    case SectionType::Chorus:
      return params.chorus_thirtysecond_ratio;
    case SectionType::Bridge:
      return params.bridge_thirtysecond_ratio;
    default:
      return params.thirtysecond_note_ratio;  // Fallback to base ratio
  }
}

float getSubdivisionRatio(SectionType type, const StyleMelodyParams& params) {
  switch (type) {
    case SectionType::A:
      return params.verse_sub_ratio > 0.0f ? params.verse_sub_ratio : params.syllabic_sub_ratio;
    case SectionType::B:
      return params.prechorus_sub_ratio > 0.0f ? params.prechorus_sub_ratio
                                               : params.syllabic_sub_ratio;
    case SectionType::Chorus:
      return params.chorus_sub_ratio > 0.0f ? params.chorus_sub_ratio : params.syllabic_sub_ratio;
    case SectionType::Bridge:
      return params.bridge_sub_ratio > 0.0f ? params.bridge_sub_ratio : params.syllabic_sub_ratio;
    default:
      return params.syllabic_sub_ratio;  // Fallback to base ratio
  }
}

float getConsecutiveSameNoteProb(SectionType type, const StyleMelodyParams& params) {
  // Hook sections (Chorus, B) benefit from same-note repetition for catchiness.
  // Higher probability = more pitch repetition = more memorable hooks.
  // Example: AnimeHighEnergy "reference pop track" - repeated notes in chorus create earworm.
  // The hook sections take their own value whatever the style asks for: the
  // default melody parameters (0.6) sit below it, so capping the hook value by
  // the style removed the repeated notes most choruses open on.
  switch (type) {
    case SectionType::Chorus:
      return 0.75f;
    case SectionType::B:
      return 0.65f;
    default:
      return params.consecutive_same_note_prob;
  }
}

bool sectionHasVocals(SectionType type) {
  switch (type) {
    case SectionType::Intro:
    case SectionType::Interlude:
    case SectionType::Outro:
    case SectionType::Chant:
    case SectionType::MixBreak:
      return false;
    default:
      return true;
  }
}

void applyVelocityBalance(std::vector<NoteEvent>& notes, float scale) {
  for (auto& note : notes) {
    int vel = static_cast<int>(note.velocity * scale);
    note.velocity = vel::clamp(vel);
  }
}

void applyHookIntensity(std::vector<NoteEvent>& notes, SectionType section_type,
                        HookIntensity intensity, Tick section_start, uint8_t section_bars) {
  if (intensity == HookIntensity::Off || notes.empty()) {
    return;
  }

  // Hook points, by rung: Light the chorus start, Normal also the chorus
  // midpoint where its head is restated, Strong and above also the B start.
  const bool is_chorus = section_type == SectionType::Chorus || section_type == SectionType::Drop;
  std::vector<Tick> hook_points;
  if (is_chorus) {
    hook_points.push_back(section_start);
    if (intensity >= HookIntensity::Normal && section_bars >= kChorusHeadRestateMinBars) {
      hook_points.push_back(section_start + static_cast<Tick>(section_bars / 2) * TICKS_PER_BAR);
    }
  } else if (section_type == SectionType::B && intensity >= HookIntensity::Strong) {
    hook_points.push_back(section_start);
  }
  if (hook_points.empty()) return;

  // Apply effects based on intensity
  float duration_mult = 1.0f;
  float velocity_boost = 0.0f;

  switch (intensity) {
    case HookIntensity::Light:
      duration_mult = 1.3f;   // 30% longer
      velocity_boost = 5.0f;  // Slight velocity boost
      break;
    case HookIntensity::Normal:
      duration_mult = 1.5f;  // 50% longer
      velocity_boost = 10.0f;
      break;
    case HookIntensity::Strong:
    case HookIntensity::Maximum:
      // Maximum's extra meaning (locked repetition, simple patterns) is carried
      // by hook skeleton selection; on this emphasis ladder it shares the top
      // rung with Strong. It must still name a case here, because an intensity
      // that falls through the switch leaves the emphasis at its default and
      // makes the whole call a no-op.
      duration_mult = 2.0f;  // Double duration
      velocity_boost = 15.0f;
      break;
    case HookIntensity::Off:
      break;
  }

  // Apply to the first few notes of each hook point's first two beats
  size_t max_notes = (intensity == HookIntensity::Light)    ? 1
                     : (intensity == HookIntensity::Normal) ? 2
                                                            : 3;
  constexpr Tick kHookWindow = TICKS_PER_BEAT * 2;
  for (Tick point : hook_points) {
    size_t applied = 0;
    for (auto& note : notes) {
      if (applied >= max_notes) break;
      if (note.start_tick < point || note.start_tick >= point + kHookWindow) continue;
      note.duration = static_cast<Tick>(note.duration * duration_mult);
      note.velocity = vel::withDelta(note.velocity, velocity_boost);
      ++applied;
    }
  }
}

void restateChorusHead(std::vector<NoteEvent>& notes, Tick section_start, uint8_t section_bars,
                       const IHarmonyContext& harmony) {
  constexpr Tick kHeadTicks = kChorusHookBars * TICKS_PER_BAR;
  if (section_bars < kChorusHeadRestateMinBars || notes.empty()) return;

  NoteTimeline::sortByStartTick(notes);
  const Tick offset = static_cast<Tick>(section_bars / 2) * TICKS_PER_BAR;
  const Tick answer_start = section_start + offset;

  // A head note flagged as a same-pitch run (the hook chant) is restated as one,
  // or the run guards would break the answer's copy of the figure.
  struct HeadNote {
    Tick tick;
    uint8_t pitch;
    bool run;
  };
  std::vector<HeadNote> head;
  for (const auto& note : notes) {
    if (note.start_tick >= section_start && note.start_tick < section_start + kHeadTicks) {
      head.push_back({note.start_tick + offset, note.note, note.is_syllabic_subdivision});
    }
  }

  for (size_t idx = 0; idx < notes.size(); ++idx) {
    NoteEvent& note = notes[idx];
    if (note.start_tick < answer_start || note.start_tick >= answer_start + kHeadTicks) continue;
    auto match = std::find_if(head.begin(), head.end(), [&note](const HeadNote& entry) {
      return entry.tick == note.start_tick;
    });
    if (match == head.end()) continue;
    // Where the answer's onsets only partly match the head, a copied pitch can
    // land beside an uncopied note of the same pitch. That repeat is a seam the
    // head never sang, so the note keeps its own pitch.
    if (match->pitch != note.note) {
      auto copied = [&head](Tick tick) {
        return std::any_of(head.begin(), head.end(),
                           [tick](const HeadNote& entry) { return entry.tick == tick; });
      };
      const size_t head_idx = static_cast<size_t>(match - head.begin());
      const bool seam_before = idx > 0 && !copied(notes[idx - 1].start_tick) &&
                               notes[idx - 1].note == match->pitch &&
                               (head_idx == 0 || head[head_idx - 1].pitch != match->pitch);
      const bool seam_after =
          idx + 1 < notes.size() && !copied(notes[idx + 1].start_tick) &&
          notes[idx + 1].note == match->pitch &&
          (head_idx + 1 >= head.size() || head[head_idx + 1].pitch != match->pitch);
      if (seam_before || seam_after) continue;
    }
    if (match->pitch == note.note) {
      note.is_syllabic_subdivision = note.is_syllabic_subdivision || match->run;
      continue;
    }

    const uint8_t before = note.note;
    note.note = match->pitch;
    const bool legal =
        melody::classifyVocalTone(harmony, note.note, melody::neighborhoodAt(notes, idx)) !=
            melody::ToneLegality::Illegal &&
        harmony.isConsonantWithOtherTracks(note.note, note.start_tick, note.duration,
                                           TrackRole::Vocal);
    if (!legal) {
      note.note = before;
      continue;
    }
    note.is_syllabic_subdivision = note.is_syllabic_subdivision || match->run;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    note.recordPitchMove(TransformStepType::MotionAdjust, before, note.note);
#endif
  }
}

namespace {

/// Whether the bar at @p bar_a sounds the chords of the bar at @p bar_b.
bool barsShareChords(const IHarmonyContext& harmony, Tick bar_a, Tick bar_b) {
  for (Tick t = 0; t < TICKS_PER_BAR; t += TICK_SIXTEENTH) {
    if (harmony.getChordDegreeAt(bar_a + t) != harmony.getChordDegreeAt(bar_b + t) ||
        harmony.getChordExtensionAt(bar_a + t) != harmony.getChordExtensionAt(bar_b + t) ||
        harmony.isSecondaryDominantAt(bar_a + t) != harmony.isSecondaryDominantAt(bar_b + t)) {
      return false;
    }
  }
  return true;
}

/// Whether @p line strikes the same places in the bars at @p bar_a and @p bar_b.
bool barsShareOnsets(const std::vector<NoteEvent>& line, Tick bar_a, Tick bar_b) {
  std::vector<Tick> a, b;
  for (const auto& note : line) {
    if (note.start_tick >= bar_a && note.start_tick < bar_a + TICKS_PER_BAR) {
      a.push_back(note.start_tick - bar_a);
    }
    if (note.start_tick >= bar_b && note.start_tick < bar_b + TICKS_PER_BAR) {
      b.push_back(note.start_tick - bar_b);
    }
  }
  std::sort(a.begin(), a.end());
  a.erase(std::unique(a.begin(), a.end()), a.end());
  std::sort(b.begin(), b.end());
  b.erase(std::unique(b.begin(), b.end()), b.end());
  return a == b;
}

/// Marks each midpoint bar that sings the chorus's highest note where no bar
/// outside the midpoint does.
void markBarsHoldingThePeak(const std::vector<NoteEvent>& line, Tick section_start,
                            uint8_t section_bars, Tick offset, bool holds[kChorusHookBars]) {
  const Tick section_end = section_start + static_cast<Tick>(section_bars) * TICKS_PER_BAR;
  const Tick midpoint = section_start + offset;
  int peak_elsewhere = 0;
  int peak_bar[kChorusHookBars] = {};
  for (const auto& note : line) {
    if (note.start_tick < section_start || note.start_tick >= section_end) continue;
    const Tick bar =
        note.start_tick < midpoint ? kChorusHookBars : (note.start_tick - midpoint) / TICKS_PER_BAR;
    int& peak = bar < kChorusHookBars ? peak_bar[bar] : peak_elsewhere;
    peak = std::max(peak, static_cast<int>(note.note));
  }
  const int peak_midpoint = *std::max_element(peak_bar, peak_bar + kChorusHookBars);
  for (uint8_t bar = 0; bar < kChorusHookBars; ++bar) {
    holds[bar] = peak_midpoint > peak_elsewhere && peak_bar[bar] == peak_midpoint;
  }
}

/// Length of the same-pitch run through line[idx], counted as
/// breakConsecutiveSamePitch counts it: a chant note neither counts nor breaks.
int samePitchRunThrough(const std::vector<NoteEvent>& line, size_t idx) {
  if (line[idx].is_syllabic_subdivision) return 0;
  int len = 1;
  for (size_t k = idx; k > 0; --k) {
    if (line[k - 1].is_syllabic_subdivision) continue;
    if (line[k - 1].note != line[idx].note) break;
    ++len;
  }
  for (size_t k = idx + 1; k < line.size(); ++k) {
    if (line[k].is_syllabic_subdivision) continue;
    if (line[k].note != line[idx].note) break;
    ++len;
  }
  return len;
}

/// What a returned note's place can answer differently from the head's.
struct SeamAsk {
  bool before;  ///< the note before it is not the head's
  bool after;   ///< the note after it is not the head's
  bool chord;   ///< ask the legality rule again where the return sings it
};

/// Whether line[idx] sung at @p pitch is accepted where the return put it.
bool returnAccepts(std::vector<NoteEvent>& line, size_t idx, int pitch, SeamAsk ask,
                   const IHarmonyContext& harmony, int max_leap) {
  const uint8_t kept = line[idx].note;
  line[idx].note = static_cast<uint8_t>(pitch);
  bool ok = harmony.isConsonantWithOtherTracks(line[idx].note, line[idx].start_tick,
                                               line[idx].duration, TrackRole::Vocal);
  if (ok && ask.before && idx > 0) ok = std::abs(pitch - line[idx - 1].note) <= max_leap;
  if (ok && ask.after && idx + 1 < line.size()) {
    ok = std::abs(pitch - line[idx + 1].note) <= max_leap;
  }
  if (ok && (ask.before || ask.after)) ok = samePitchRunThrough(line, idx) <= kVocalMaxSamePitchRun;
  if (ok && ask.chord) {
    ok = melody::classifyVocalTone(harmony, pitch, melody::neighborhoodAt(line, idx)) !=
         melody::ToneLegality::Illegal;
  }
  line[idx].note = kept;
  return ok;
}

/// Copy the head's bars marked in @p literal over the midpoint.
/// @return the head bar whose copy found no place at a seam, or -1.
int copyHeadBars(std::vector<NoteEvent>& notes, Tick section_start, Tick offset,
                 const bool literal[kChorusHookBars], const IHarmonyContext& harmony, int max_leap,
                 uint8_t low, uint8_t high) {
  constexpr Tick kHeadTicks = kChorusHookBars * TICKS_PER_BAR;
  const Tick answer_start = section_start + offset;
  auto inLiteralBar = [&](Tick tick, Tick window_start) {
    return tick >= window_start && tick < window_start + kHeadTicks &&
           literal[(tick - window_start) / TICKS_PER_BAR];
  };

  struct Copy {
    NoteEvent note;
    bool head_legal;        ///< the legality rule accepts the note where the head sings it
    bool answered = false;  ///< the answer already sings this onset
  };
  std::vector<Copy> copies;
  for (size_t idx = 0; idx < notes.size(); ++idx) {
    if (!inLiteralBar(notes[idx].start_tick, section_start)) continue;
    Copy copy{notes[idx], melody::classifyVocalTone(harmony, notes[idx].note,
                                                    melody::neighborhoodAt(notes, idx)) !=
                              melody::ToneLegality::Illegal};
    copy.note.start_tick += offset;
    copies.push_back(copy);
  }
  if (copies.empty()) return -1;

  // A note the answer already sings at a head onset stays that note and takes
  // the head's pitch and shape, so its history still says what it was.
  std::vector<NoteEvent> kept;
  kept.reserve(notes.size() + copies.size());
  for (const auto& note : notes) {
    if (!inLiteralBar(note.start_tick, answer_start)) {
      kept.push_back(note);
      continue;
    }
    auto match = std::find_if(copies.begin(), copies.end(), [&note](const Copy& copy) {
      return copy.note.start_tick == note.start_tick;
    });
    if (match == copies.end()) continue;
    NoteEvent returned = note;
    returned.note = match->note.note;
    returned.duration = match->note.duration;
    returned.velocity = match->note.velocity;
    returned.is_syllabic_subdivision = match->note.is_syllabic_subdivision;
    returned.bend_decisions = match->note.bend_decisions;
    returned.phrase_close = match->note.phrase_close;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (returned.note != note.note) {
      returned.recordPitchMove(TransformStepType::HookReturn, note.note, returned.note);
    }
#endif
    match->note = returned;
    match->answered = true;
  }
  for (auto& copy : copies) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (!copy.answered) {
      copy.note.recordPitchMove(TransformStepType::HookReturn, copy.note.note, copy.note.note);
    }
#endif
    kept.push_back(copy.note);
  }
  notes = std::move(kept);
  NoteTimeline::sortByStartTick(notes);

  const Tick first_tick = copies.front().note.start_tick;
  const Tick last_tick = copies.back().note.start_tick;
  Tick run_end = 0;  // last onset of the chant run already asked
  for (const auto& copy : copies) {
    const Tick tick = copy.note.start_tick;
    size_t idx = 0;
    while (idx < notes.size() && notes[idx].start_tick != tick) ++idx;
    if (idx >= notes.size()) continue;
    const int bar = static_cast<int>((tick - answer_start) / TICKS_PER_BAR);
    const bool first = tick == first_tick, last = tick == last_tick;
    const int own = notes[idx].note;

    if (notes[idx].is_syllabic_subdivision) {
      // A chant run moves as one, or the bar is not the head's.
      if (run_end != 0 && tick <= run_end) continue;
      bool accepted = true;
      for (size_t k = idx; k < notes.size() && notes[k].is_syllabic_subdivision &&
                           notes[k].note == own && notes[k].start_tick <= last_tick;
           ++k) {
        run_end = notes[k].start_tick;
        accepted =
            accepted && returnAccepts(notes, k, own,
                                      SeamAsk{notes[k].start_tick == first_tick,
                                              notes[k].start_tick == last_tick, copy.head_legal},
                                      harmony, max_leap);
      }
      if (accepted) continue;
      if (!moveHeldRun(notes, idx, idx > 0 ? static_cast<int>(notes[idx - 1].note) : -1, max_leap,
                       low, high, harmony, TransformStepType::HookReturn)) {
        return bar;
      }
      continue;
    }

    // The bars share their chords but not the notes around them, and a tone's
    // legality reads its neighbours, so every note the head sang legally is asked again.
    const SeamAsk seam{first, last, copy.head_legal};
    if (returnAccepts(notes, idx, own, seam, harmony, max_leap)) continue;
    // Nearest scale pitch that both neighbours, the chord and the other tracks
    // accept, the side of the neighbour the head did not have first.
    const int toward = (last && !first && idx + 1 < notes.size()) ? notes[idx + 1].note
                       : idx > 0                                  ? notes[idx - 1].note
                                                                  : own;
    // The note before is resolved by this one, so a repair prefers a pitch that
    // keeps it resolved; with none, dropping the bar from the return costs more.
    int best = -1;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
      const bool keep_before = pass == 0 && idx > 0;
      for (int distance = 1; distance <= 12 && best < 0; ++distance) {
        const int near_side = toward >= own ? distance : -distance;
        for (int delta : {near_side, -near_side}) {
          const int candidate = own + delta;
          if (candidate < low || candidate > high || !isScaleTone(candidate % 12)) continue;
          if (!returnAccepts(notes, idx, candidate, SeamAsk{true, true, true}, harmony, max_leap)) {
            continue;
          }
          if (keep_before) {
            const uint8_t kept_pitch = notes[idx].note;
            const bool before_legal =
                melody::classifyVocalTone(harmony, notes[idx - 1].note,
                                          melody::neighborhoodAt(notes, idx - 1)) !=
                melody::ToneLegality::Illegal;
            notes[idx].note = static_cast<uint8_t>(candidate);
            const bool after_legal =
                melody::classifyVocalTone(harmony, notes[idx - 1].note,
                                          melody::neighborhoodAt(notes, idx - 1)) !=
                melody::ToneLegality::Illegal;
            notes[idx].note = kept_pitch;
            if (before_legal && !after_legal) continue;
          }
          best = candidate;
          break;
        }
      }
    }
    if (best >= 0) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
      notes[idx].recordPitchMove(TransformStepType::HookReturn, static_cast<uint8_t>(own),
                                 static_cast<uint8_t>(best));
#endif
      notes[idx].note = static_cast<uint8_t>(best);
    } else if (!harmony.isConsonantWithOtherTracks(notes[idx].note, notes[idx].start_tick,
                                                   notes[idx].duration, TrackRole::Vocal)) {
      // Nothing the other tracks accept: the return is sung without this note.
      notes.erase(notes.begin() + static_cast<std::ptrdiff_t>(idx));
    } else {
      return bar;
    }
  }

  // The return keeps the head's onsets; a note sounding into the next is cut there.
  for (size_t idx = 0; idx + 1 < notes.size(); ++idx) {
    const Tick next = notes[idx + 1].start_tick;
    if (next < answer_start || notes[idx].start_tick >= answer_start + kHeadTicks) continue;
    if (notes[idx].start_tick + notes[idx].duration > next) {
      notes[idx].duration = next - notes[idx].start_tick;
    }
  }
  return -1;
}

}  // namespace

void returnChorusHead(std::vector<NoteEvent>& notes, Tick section_start, uint8_t section_bars,
                      const IHarmonyContext& harmony, const std::vector<NoteEvent>* locked_to,
                      int max_leap, uint8_t low, uint8_t high) {
  if (section_bars < kChorusHeadRestateMinBars || notes.empty()) return;
  // The return begins a phrase: a midpoint that is not a whole number of
  // hook-and-answer pairs from the chorus's start is mid-phrase and keeps what
  // was composed.
  if ((section_bars / 2) % (2 * kChorusHookBars) != 0) return;
  NoteTimeline::sortByStartTick(notes);
  const Tick offset = static_cast<Tick>(section_bars / 2) * TICKS_PER_BAR;

  // What else the return may not take: a bar over another chord, a bar off the
  // locked rhythm, a bar that alone holds the chorus's highest note, and (found
  // below) a bar whose seam has no place.
  bool holds_peak[kChorusHookBars];
  markBarsHoldingThePeak(notes, section_start, section_bars, offset, holds_peak);
  bool literal[kChorusHookBars];
  for (uint8_t bar = 0; bar < kChorusHookBars; ++bar) {
    const Tick head_bar = section_start + bar * TICKS_PER_BAR;
    literal[bar] =
        !holds_peak[bar] && barsShareChords(harmony, head_bar, head_bar + offset) &&
        (locked_to == nullptr || barsShareOnsets(*locked_to, head_bar, head_bar + offset));
  }
  // A bar whose return finds no place at a seam keeps what was composed there,
  // and the remaining bars are returned again against that neighbour.
  for (uint8_t attempt = 0; attempt <= kChorusHookBars; ++attempt) {
    std::vector<NoteEvent> returned = notes;
    const int refused =
        copyHeadBars(returned, section_start, offset, literal, harmony, max_leap, low, high);
    if (refused < 0) {
      notes = std::move(returned);
      return;
    }
    literal[refused] = false;
  }
}

void addRefrainReturnPickup(std::vector<NoteEvent>& notes, Tick section_start,
                            const IHarmonyContext& harmony, uint8_t low, uint8_t high,
                            int max_interval) {
  NoteTimeline::sortByStartTick(notes);
  const auto first = std::find_if(notes.begin(), notes.end(), [section_start](const NoteEvent& n) {
    return n.start_tick >= section_start;
  });
  if (first == notes.end()) return;
  const NoteEvent entry = *first;
  // The pickup's two notes join whatever same-pitch run the entry opens.
  int run_with_pickup = 2;
  for (auto it = first; it != notes.end(); ++it) {
    if (it->is_syllabic_subdivision) continue;
    if (it->note != entry.note) break;
    ++run_with_pickup;
  }

  const Tick start = entry.start_tick - TICK_EIGHTH;
  const ChordTones tones = melody::vocalSnapTonesAt(harmony, start);
  const ChordTones next_tones = melody::vocalSnapTonesAt(harmony, start + TICK_SIXTEENTH);
  const int target_pitch = entry.note - 2;
  int best_distance = 128;
  int pickup_pitch = -1;
  for (int pitch = low; pitch <= high; ++pitch) {
    const int distance = std::abs(pitch - target_pitch);
    const int pc = getPitchClass(pitch);
    if (distance >= best_distance || std::abs(pitch - entry.note) > max_interval ||
        (pitch == entry.note && run_with_pickup > kVocalMaxSamePitchRun) ||
        !melody::isPitchClassInSet(tones, pc) || !melody::isPitchClassInSet(next_tones, pc) ||
        !harmony.isConsonantWithOtherTracks(pitch, start, TICK_EIGHTH, TrackRole::Vocal)) {
      continue;
    }
    best_distance = distance;
    pickup_pitch = pitch;
  }
  if (pickup_pitch < 0) return;

  for (Tick tick : {start, start + TICK_SIXTEENTH}) {
    auto pickup = createNoteWithoutHarmony(tick, TICK_SIXTEENTH, pickup_pitch,
                                           vel::scale(entry.velocity, 0.85f));
#ifdef MIDISKETCH_NOTE_PROVENANCE
    pickup.prov_source = static_cast<uint8_t>(NoteSource::MelodyPhrase);
    pickup.prov_chord_degree = harmony.getChordDegreeAt(tick);
    pickup.prov_lookup_tick = tick;
    pickup.prov_original_pitch = pickup_pitch;
#endif
    notes.push_back(pickup);
  }
  NoteTimeline::sortByStartTick(notes);
}

int headLiftPitch(const std::vector<NoteEvent>& notes, size_t idx, uint8_t ceiling) {
  const NoteEvent& note = notes[idx];
  auto nextScaleTone = [ceiling](int pitch) {
    ++pitch;
    while (pitch <= ceiling && !isScaleTone(getPitchClass(static_cast<uint8_t>(pitch)), 0)) {
      ++pitch;
    }
    return pitch <= ceiling ? pitch : -1;
  };
  // A lift onto a neighbour the note moved away from turns written motion into
  // a repeat; the next scale step up is still a lift.
  auto ontoNeighbour = [&](int pitch) {
    return (idx > 0 && notes[idx - 1].note != note.note && notes[idx - 1].note == pitch) ||
           (idx + 1 < notes.size() && notes[idx + 1].note != note.note &&
            notes[idx + 1].note == pitch);
  };
  int candidate = nextScaleTone(note.note);
  if (candidate >= 0 && ontoNeighbour(candidate)) {
    candidate = nextScaleTone(candidate);
    if (candidate >= 0 && ontoNeighbour(candidate)) candidate = -1;
  }
  return candidate;
}

namespace {

/// @brief Calculate groove shift for a single note based on groove type.
/// @param note The note to calculate shift for.
/// @param groove The groove feel to apply.
/// @return The shift amount in ticks (negative = earlier, positive = later).
int32_t calculateGrooveShift(const NoteEvent& note, VocalGrooveFeel groove) {
  constexpr int32_t TICK_8TH = TICKS_PER_BEAT / 2;   // 240 ticks
  constexpr int32_t TICK_16TH = TICKS_PER_BEAT / 4;  // 120 ticks

  Tick beat_pos = note.start_tick % TICKS_PER_BEAT;

  switch (groove) {
    case VocalGrooveFeel::OffBeat:
      // Shift on-beat notes slightly late, emphasize off-beats
      if (beat_pos < static_cast<Tick>(TICK_16TH)) {
        return kOffBeatGrooveShift;  // Push on-beats late
      }
      break;

    case VocalGrooveFeel::Swing:
      // Swing: delay second 8th note of each beat pair
      if (beat_pos >= static_cast<Tick>(TICK_8TH - TICK_16TH) &&
          beat_pos < static_cast<Tick>(TICK_8TH + TICK_16TH)) {
        return kSwingGrooveShift;
      }
      break;

    case VocalGrooveFeel::Syncopated: {
      Tick bar_pos = positionInBar(note.start_tick);
      // Beats 2 and 4 (at 480 and 1440 ticks)
      if ((bar_pos >= TICKS_PER_BEAT - static_cast<Tick>(TICK_16TH) &&
           bar_pos < TICKS_PER_BEAT + static_cast<Tick>(TICK_16TH)) ||
          (bar_pos >= TICKS_PER_BEAT * 3 - static_cast<Tick>(TICK_16TH) &&
           bar_pos < TICKS_PER_BEAT * 3 + static_cast<Tick>(TICK_16TH))) {
        return kSyncopatedGrooveShift;  // Anticipate
      }
    } break;

    case VocalGrooveFeel::Driving16th:
      // Slight rush on all 16th notes (energetic feel)
      if (beat_pos % static_cast<Tick>(TICK_16TH) < static_cast<Tick>(TICK_16TH / 4)) {
        return kDriving16thGrooveShift;  // Slight rush
      }
      break;

    case VocalGrooveFeel::Bouncy8th:
      // Bouncy: second 8th delayed (first 8th duration is handled separately)
      if (beat_pos >= static_cast<Tick>(TICK_8TH)) {
        return kBouncy8thGrooveShift;
      }
      break;

    default:
      break;
  }

  return 0;
}

}  // namespace

void applyGrooveFeel(std::vector<NoteEvent>& notes, VocalGrooveFeel groove,
                     std::vector<PhraseStart>& phrase_starts) {
  if (groove == VocalGrooveFeel::Straight || notes.empty()) {
    return;  // No adjustment for straight timing
  }

  // Sort notes by start tick (pre-shift order)
  NoteTimeline::sortByStartTick(notes);

  // The first note written at or after each phrase start owns it.
  std::vector<size_t> owners(phrase_starts.size(), notes.size());
  for (size_t idx = 0, note = 0; idx < phrase_starts.size(); ++idx) {
    while (note < notes.size() && notes[note].start_tick < phrase_starts[idx].tick) ++note;
    owners[idx] = note;
  }

  constexpr int32_t TICK_8TH = TICKS_PER_BEAT / 2;  // 240 ticks
  constexpr Tick kMinGap = 10;                      // Minimum gap between notes
  constexpr Tick kMinDuration = TICK_32ND;          // 60 ticks minimum duration

  // Pass 1: Calculate shift amounts for all notes
  std::vector<int32_t> shifts(notes.size(), 0);
  for (size_t i = 0; i < notes.size(); ++i) {
    shifts[i] = notes[i].is_syllabic_subdivision ? 0 : calculateGrooveShift(notes[i], groove);

    // Bouncy8th: also shorten first 8th note duration
    if (groove == VocalGrooveFeel::Bouncy8th) {
      Tick beat_pos = notes[i].start_tick % TICKS_PER_BEAT;
      if (beat_pos < static_cast<Tick>(TICK_8TH) &&
          notes[i].duration > static_cast<Tick>(TICK_8TH)) {
        notes[i].duration = notes[i].duration * 85 / 100;  // 85% duration
      }
    }
  }

  // Pass 2: Apply shifts and adjust previous note durations to prevent overlaps
  for (size_t i = 0; i < notes.size(); ++i) {
    int32_t shift = shifts[i];

    if (shift < 0 && i > 0) {
      // Negative shift (anticipation): adjust previous note's duration to prevent overlap
      Tick new_start = static_cast<Tick>(
          std::max(static_cast<int64_t>(0), static_cast<int64_t>(notes[i].start_tick) + shift));

      // Calculate the maximum safe end for the previous note
      Tick max_prev_end = (new_start > kMinGap) ? (new_start - kMinGap) : 0;
      Tick prev_end = notes[i - 1].start_tick + notes[i - 1].duration;

      if (prev_end > max_prev_end) {
        // Shorten the previous note's duration to fit
        if (max_prev_end > notes[i - 1].start_tick) {
          Tick new_prev_duration = max_prev_end - notes[i - 1].start_tick;
          notes[i - 1].duration = std::max(new_prev_duration, kMinDuration);
        } else {
          // Can't fit: use minimum duration
          notes[i - 1].duration = kMinDuration;
        }
      }
    }

    // Apply shift
    if (shift != 0) {
      int64_t new_tick = static_cast<int64_t>(notes[i].start_tick) + shift;
      notes[i].start_tick = static_cast<Tick>(std::max(static_cast<int64_t>(0), new_tick));
    }
  }
  for (size_t idx = 0; idx < phrase_starts.size(); ++idx) {
    if (owners[idx] < notes.size()) phrase_starts[idx].tick = notes[owners[idx]].start_tick;
  }

  // Final pass: ensure no overlaps remain (safety net)
  NoteTimeline::fixOverlaps(notes);
}

void applyCollisionAvoidanceWithIntervalConstraint(std::vector<NoteEvent>& notes,
                                                   const IHarmonyContext& harmony,
                                                   uint8_t vocal_low, uint8_t vocal_high,
                                                   SectionType section_type, uint8_t ctx_max_leap) {
  if (notes.empty()) return;

  // The singable-leap bound for THIS section.
  //
  // Music theory rationale: a major 6th is the largest interval untrained
  // singers reliably pitch, so it is the standing limit. A Chorus, MixBreak or
  // Drop is allowed the octave that carries a J-pop hook, and a Bridge a
  // minor 9th for contrast; getMaxMelodicIntervalForSection owns that table and
  // melody::getEffectiveMaxInterval narrows it by the blueprint's own budget.
  const int max_vocal_interval = melody::getEffectiveMaxInterval(section_type, ctx_max_leap);

  // The previous note's pitch before the chord-tone snap moved it. The snap
  // reads this rather than the pitch it wrote so that the interval it tries to
  // preserve is the one the melody generator wrote, not one already bent by the
  // previous note's own correction.
  int prev_pre_snap_pitch = -1;
  // Runs are read as the line was written, so a refused first note refuses its run.
  const std::vector<NoteEvent> written_line = notes;

  for (size_t i = 0; i < notes.size(); ++i) {
    auto& note = notes[i];

    // A chant or recitation run is resolved as one: moved together when one of
    // its notes collides or sounds over a chord that refuses it, or the leap
    // into it is too wide, otherwise kept.
    if (note.is_syllabic_subdivision && heldRunStart(notes, i) == i) {
      const int prev_pitch = i > 0 ? static_cast<int>(notes[i - 1].note) : -1;
      bool needs_move = prev_pitch >= 0 && std::abs(note.note - prev_pitch) > max_vocal_interval;
      for (size_t k = i; k < notes.size() && !needs_move && notes[k].is_syllabic_subdivision &&
                         notes[k].note == note.note;
           ++k) {
        needs_move =
            !harmony.isConsonantWithOtherTracks(notes[k].note, notes[k].start_tick,
                                                notes[k].duration, TrackRole::Vocal) ||
            melody::classifyVocalTone(harmony, notes[k].note, melody::neighborhoodAt(notes, k)) ==
                melody::ToneLegality::Illegal;
      }
      if (needs_move && !moveHeldRun(notes, i, prev_pitch, max_vocal_interval, vocal_low,
                                     vocal_high, harmony, TransformStepType::CollisionAvoid)) {
        // No pitch holds across the whole run: it stops being a run, and each
        // of its notes is resolved on its own below.
        const uint8_t held = note.note;
        for (size_t k = i;
             k < notes.size() && notes[k].is_syllabic_subdivision && notes[k].note == held; ++k) {
          notes[k].is_syllabic_subdivision = false;
        }
      }
    }
    if (note.is_syllabic_subdivision) {
      prev_pre_snap_pitch = note.note;
      continue;
    }

#ifdef MIDISKETCH_NOTE_PROVENANCE
    uint8_t old_pitch = note.note;
#endif

    // Collision avoidance moves a note only when it collides. The candidate
    // ranking scores chord tones above the pitch asked for, so running it on a
    // note that clashes with nothing replaced the melody's 9ths, 6ths and
    // sevenths with the nearest chord tone before the legality rule below was
    // ever asked about them.
    uint8_t safe_pitch = note.note;
    if (!harmony.isConsonantWithOtherTracks(note.note, note.start_tick, note.duration,
                                            TrackRole::Vocal)) {
      auto candidates = getSafePitchCandidates(harmony, note.note, note.start_tick, note.duration,
                                               TrackRole::Vocal, vocal_low, vocal_high);
      // Prefer diatonic candidates for vocal track
      auto it = std::remove_if(candidates.begin(), candidates.end(),
                               [](const PitchCandidate& c) { return !c.is_scale_tone; });
      if (it != candidates.begin()) {
        candidates.erase(it, candidates.end());
      }
      // Select best candidate considering melodic continuity
      PitchSelectionHints hints;
      if (i > 0) {
        hints.prev_pitch = static_cast<int8_t>(notes[i - 1].note);
      }
      hints.note_duration = note.duration;
      hints.tessitura_center = (vocal_low + vocal_high) / 2;
      if (!candidates.empty()) {
        safe_pitch = selectBestCandidate(candidates, note.note, hints);
      }
    }
    safe_pitch = static_cast<uint8_t>(std::clamp(
        static_cast<int>(safe_pitch), static_cast<int>(vocal_low), static_cast<int>(vocal_high)));

    // A figure the melody was written around keeps its collision-safe pitch.
    // Snapping it onto a chord tone converts the stepwise motion the melody
    // generator chose into 3-4 semitone leaps, and it destroys the accented
    // dissonances (appoggiaturas, suspensions) that carry the line's tension.
    // The rule that decides this is melody::classifyVocalTone, shared with the
    // designer and the post-generation passes.
    //
    // What the rule decides here is whether THIS note keeps its pitch. It is
    // not a guarantee that the figure survives: a passing tone is licensed by
    // where it resolves, the resolution is the next note, and the next
    // iteration may snap that note onto a chord tone. The walk moves forward
    // and never returns, so the figure is left approached by step and quitted
    // by the leap this comment describes. Re-resolving the stranded note does
    // not recover the step -- the chord tones flanking a diatonic non-chord
    // tone are the pitch it came from and the next lattice point, so every
    // available repair trades the step for a repeated note or a wider leap
    // than the one it was meant to remove.
    //
    // Knowing the resolution in advance does not change that, and the cost of
    // finding out is what makes this walk the right shape. Deciding the run
    // between two kept notes as one figure -- classify first, choose every
    // landing afterwards with both ends fixed and the whole figure scored --
    // was built and measured. It removes the stale neighbour and keeps the
    // shared grammar rules satisfied, but the reference profile does not move:
    // whatever the joint choice takes off the repeated-note ratio, it puts back
    // on direction changes and small leaps, because the chord tones flanking a
    // step are the pitch it came from and the next lattice point and there is
    // no third option. Priced low enough to leave the line's directional
    // consistency intact, the joint choice collapses onto a fixed end anyway;
    // priced high enough to refuse that, the line zigzags past what the corpus
    // does. The lever that would help is which notes are forced to move at all,
    // not which landing they take once they are.
    //
    // The surroundings are read from the immediate neighbours rather than with
    // the shared builder, and that is a deliberate narrowing of this site
    // alone. The shared reading treats a rearticulated unison as one held note,
    // which is the right reading of the figure and withdraws the licence from
    // roughly one vocal note in sixty here. The repair available at this point
    // is the snap below, and for those notes the nearest chord tone is the
    // pitch the line just left -- the trade the paragraph above describes, paid
    // on the metric the melody is already furthest outside: measured over the
    // reference corpus it pushed the repeated-note ratio and the direction
    // changes per hundred notes further from the target in every category that
    // has more than one reference song. The grammar this site can enforce is
    // bounded by the repair it can make.
    melody::MelodicNeighborhood neighborhood;
    neighborhood.start = note.start_tick;
    neighborhood.duration = note.duration;
    melody::readSameNoteRun(written_line, i, neighborhood);
    if (i > 0) neighborhood.prev_pitch = notes[i - 1].note;
    if (i + 1 < notes.size()) {
      Tick cur_end = note.start_tick + note.duration;
      neighborhood.next_pitch = notes[i + 1].note;
      neighborhood.next_start = notes[i + 1].start_tick;
      neighborhood.gap_to_next =
          notes[i + 1].start_tick > cur_end ? notes[i + 1].start_tick - cur_end : Tick{0};
    }
    const melody::ToneLegality legality =
        melody::classifyVocalTone(harmony, safe_pitch, neighborhood);
    const bool accented_dissonance = legality == melody::ToneLegality::Appoggiatura ||
                                     legality == melody::ToneLegality::Suspension;
    const bool keep_as_nct =
        legality != melody::ToneLegality::Illegal &&
        harmony.isConsonantWithOtherTracks(safe_pitch, note.start_tick, note.duration,
                                           TrackRole::Vocal, accented_dissonance);

    const ChordTones snap_tones = melody::vocalSnapTonesAt(harmony, note.start_tick);
    uint8_t snapped_pitch = safe_pitch;
    if (!keep_as_nct) {
      // Snap to chord tone (to maintain harmonic stability), keeping the
      // interval the phrase intended. Snapping to the nearest chord tone moves
      // both endpoints of an interval independently, which hands the melodic
      // distance over to the spacing of the chord-tone lattice; the declared
      // leap budget below then has nothing left to enforce.
      const int prev_final_pitch = (prev_pre_snap_pitch >= 0) ? notes[i - 1].note : -1;
      const int intended_interval =
          (prev_pre_snap_pitch >= 0) ? static_cast<int>(safe_pitch) - prev_pre_snap_pitch : 0;
      int snapped = melody::contourPitchInSet(snap_tones, safe_pitch, prev_final_pitch,
                                              intended_interval, vocal_low, vocal_high);
      snapped = std::clamp(snapped, static_cast<int>(vocal_low), static_cast<int>(vocal_high));
      // Re-snap to scale if clamp moved us off a chord tone
      snapped = snapToNearestScaleTone(snapped, 0);  // Always C major internally
      snapped_pitch = static_cast<uint8_t>(
          std::clamp(snapped, static_cast<int>(vocal_low), static_cast<int>(vocal_high)));
      // Re-verify collision safety after snapping (snapping can introduce new clashes)
      if (!harmony.isConsonantWithOtherTracks(snapped_pitch, note.start_tick, note.duration,
                                              TrackRole::Vocal)) {
        // Snapping broke collision safety - try diatonic snap of safe_pitch first
        int diatonic_safe = snapToNearestScaleTone(safe_pitch, 0);
        diatonic_safe =
            std::clamp(diatonic_safe, static_cast<int>(vocal_low), static_cast<int>(vocal_high));
        if (static_cast<uint8_t>(diatonic_safe) != snapped_pitch &&
            harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(diatonic_safe), note.start_tick,
                                               note.duration, TrackRole::Vocal)) {
          snapped_pitch = static_cast<uint8_t>(diatonic_safe);
        } else {
          // Last resort: collision-safe pitch (may be non-diatonic)
          snapped_pitch = safe_pitch;
        }
      }
    }
    note.note = snapped_pitch;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (old_pitch != note.note) {
      note.prov_original_pitch = old_pitch;
      note.addTransformStep(TransformStepType::ChordToneSnap, old_pitch, note.note, 0, 0);
    }
#endif

    // Re-enforce the interval constraint after collision-based adjustment.
    if (i > 0) {
      int prev_pitch = notes[i - 1].note;
      int interval = std::abs(static_cast<int>(note.note) - prev_pitch);
      if (interval > max_vocal_interval) {
        // Use nearestChordToneWithinInterval to find chord tone within constraint
#ifdef MIDISKETCH_NOTE_PROVENANCE
        uint8_t pre_interval_pitch = note.note;
#endif
        int new_pitch = melody::nearestPitchInSetWithinInterval(
            snap_tones, note.note, prev_pitch, max_vocal_interval, vocal_low, vocal_high);
        // Keep the vocal diatonic: a secondary dominant's chord tone can be
        // chromatic (e.g. G# on V/vi). Snap to scale, then pull back inside
        // the interval bound if the snap pushed it out.
        new_pitch = snapToNearestScaleTone(new_pitch, 0);  // C major internally
        if (std::abs(new_pitch - prev_pitch) > max_vocal_interval) {
          int dir = (new_pitch > prev_pitch) ? 1 : -1;
          new_pitch = prev_pitch + dir * max_vocal_interval;
          while (new_pitch != prev_pitch && !isScaleTone(new_pitch % 12)) {
            new_pitch -= dir;
          }
        }
        new_pitch =
            std::clamp(new_pitch, static_cast<int>(vocal_low), static_cast<int>(vocal_high));
        // Re-verify collision safety after interval fix
        if (!harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(new_pitch), note.start_tick,
                                                note.duration, TrackRole::Vocal)) {
          new_pitch = note.note;  // Keep the collision-safe pitch
        }
        note.note = static_cast<uint8_t>(new_pitch);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (pre_interval_pitch != note.note) {
          if (note.prov_original_pitch == 0) {
            note.prov_original_pitch = pre_interval_pitch;
          }
          note.addTransformStep(TransformStepType::IntervalFix, pre_interval_pitch, note.note, 0,
                                0);
        }
#endif
      }
    }

    prev_pre_snap_pitch = safe_pitch;
  }
}

void enforceSectionCeiling(std::vector<NoteEvent>& notes, const IHarmonyContext& harmony,
                           uint8_t vocal_low, uint8_t vocal_high,
                           const std::vector<NoteEvent>* line) {
  const std::vector<NoteEvent>& context = (line != nullptr) ? *line : notes;
  for (auto& note : notes) {
    if (note.note <= vocal_high) continue;

#ifdef MIDISKETCH_NOTE_PROVENANCE
    uint8_t old_pitch = note.note;
#endif

    // Clamp down to the ceiling, staying as close to the original contour as
    // possible (a gentle step down, not an octave drop, so the melody and any
    // tracks tracking the vocal ceiling are not disrupted).
    int lowered = std::clamp(static_cast<int>(note.note), static_cast<int>(vocal_low),
                             static_cast<int>(vocal_high));

    // Snap to the nearest diatonic scale tone at or below the ceiling so the
    // result never exceeds vocal_high (snapping up would re-breach the ceiling).
    int snapped = snapToNearestScaleTone(lowered, 0);  // C major internally
    if (snapped > vocal_high) {
      snapped = snapToNearestScaleTone(lowered - 1, 0);
    }
    snapped = std::clamp(snapped, static_cast<int>(vocal_low), static_cast<int>(vocal_high));
    // The low clamp can pin to a chromatic vocal_low; walk up to a scale tone.
    while (!isScaleTone(getPitchClass(static_cast<uint8_t>(snapped))) && snapped < vocal_high) {
      ++snapped;
    }
    uint8_t candidate = static_cast<uint8_t>(snapped);

    // Prefer a collision-safe result. When the pitch at the ceiling clashes, walk
    // DOWN through diatonic scale tones and take the first consonant one rather
    // than jumping straight to the octave below: an octave is itself a leap no
    // section allows, so that jump traded a ceiling breach for an unsingable
    // hole in the line, and the note after it had to climb all the way back.
    //
    // The walk stops at a perfect 5th. Past that the replacement is no longer
    // the same melodic gesture, and a transient clash on a diatonic pitch is the
    // lesser problem -- the same trade the ceiling snap above already makes.
    //
    // The walk also asks melody::classifyVocalTone, the rule every other pass
    // that moves a vocal pitch asks. Clearing the other tracks says nothing
    // about the chord this note sings over, and the ceiling lands often enough
    // on a scale tone the chord rejects that the clamp was the largest single
    // source of illegal downbeats. A legal pitch is preferred; when the walk
    // finds none, a merely consonant one is still taken, because leaving the
    // note above the ceiling is not an option here.
    // Callers that clamp one note at a time hand in the whole line as
    // `context`, so the figure the note belongs to is still visible; find the
    // note there and let the shared builder read its surroundings.
    size_t index_in_line = 0;
    while (index_in_line < context.size() && &context[index_in_line] != &note &&
           !(context[index_in_line].start_tick == note.start_tick &&
             context[index_in_line].note == note.note)) {
      ++index_in_line;
    }
    const melody::MelodicNeighborhood neighborhood = melody::neighborhoodAt(context, index_in_line);
    auto clearsOtherTracks = [&](int pitch) {
      return harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(pitch), note.start_tick,
                                                note.duration, TrackRole::Vocal);
    };
    auto chordAdmits = [&](int pitch) {
      return melody::classifyVocalTone(harmony, pitch, neighborhood) !=
             melody::ToneLegality::Illegal;
    };

    if (!clearsOtherTracks(candidate) || !chordAdmits(candidate)) {
      constexpr int kMaxCeilingDrop = 7;  // perfect 5th
      const int floor_pitch = std::max(static_cast<int>(vocal_low), snapped - kMaxCeilingDrop);
      int consonant_only = -1;
      int both = -1;
      for (int alt = snapped - 1; alt >= floor_pitch && both < 0; --alt) {
        if (!isScaleTone(getPitchClass(static_cast<uint8_t>(alt)))) continue;
        if (!clearsOtherTracks(alt)) continue;
        if (consonant_only < 0) consonant_only = alt;
        if (chordAdmits(alt)) both = alt;
      }
      if (both >= 0) {
        candidate = static_cast<uint8_t>(both);
      } else if (!clearsOtherTracks(candidate) && consonant_only >= 0) {
        candidate = static_cast<uint8_t>(consonant_only);
      }
      // Otherwise keep the (diatonic) snapped pitch even if it clashes:
      // a transient clash is preferable to a chromatic vocal note.
    }

    note.note = candidate;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    if (old_pitch != note.note) {
      if (note.prov_original_pitch == 0) {
        note.prov_original_pitch = old_pitch;
      }
      note.addTransformStep(TransformStepType::RangeClamp, old_pitch, note.note,
                            static_cast<int16_t>(vocal_low), static_cast<int16_t>(vocal_high));
    }
#endif
  }
}

ChorusPeaks realizedChorusPeaks(const std::vector<NoteEvent>& notes,
                                const std::vector<Section>& sections) {
  std::vector<uint8_t> hook(sections.size(), 0);
  for (const auto& note : notes) {
    for (size_t idx = 0; idx < sections.size(); ++idx) {
      const Section& section = sections[idx];
      if (note.start_tick < section.start_tick || note.start_tick >= section.endTick()) continue;
      if (section.type == SectionType::Chorus || section.type == SectionType::Drop) {
        hook[idx] = std::max(hook[idx], note.note);
      }
      break;
    }
  }
  ChorusPeaks peaks;
  peaks.led_into.assign(sections.size(), 0);
  uint8_t next = 0;
  for (size_t idx = sections.size(); idx-- > 0;) {
    peaks.led_into[idx] = next;
    if (hook[idx] > 0) next = hook[idx];
    peaks.song = std::max(peaks.song, hook[idx]);
  }
  return peaks;
}

uint8_t vocalCeilingAt(Tick tick, const std::vector<Section>& sections, const ChorusPeaks& peaks,
                       uint8_t vocal_high) {
  if (peaks.song == 0) return vocal_high;
  for (size_t idx = 0; idx < sections.size(); ++idx) {
    const Section& section = sections[idx];
    if (tick < section.start_tick || tick >= section.endTick()) continue;
    if (section.type == SectionType::Chorus || section.type == SectionType::Drop) {
      return vocal_high;
    }
    const uint8_t led_into = idx < peaks.led_into.size() ? peaks.led_into[idx] : 0;
    const int reference = led_into > 0 ? led_into : peaks.song;
    // A top is a note of the scale, so a line written up to it is not pulled off it afterwards.
    int top = std::min(static_cast<int>(vocal_high), reference - 1);
    while (top > 0 && !isScaleTone(getPitchClass(static_cast<uint8_t>(top)))) --top;
    return static_cast<uint8_t>(top);
  }
  return vocal_high;
}

namespace {

/// @p pitch moved down by @p steps scale tones of the internal C major.
int diatonicDown(int pitch, int steps) {
  for (int step = 0; step < steps; ++step) {
    --pitch;
    while (pitch > 0 && !isScaleTone(pitch % 12)) --pitch;
  }
  return pitch;
}

/// One end of a span being lowered, as the note outside it sees it.
struct SpanEdge {
  bool continues = false;  ///< The line runs on across this end: no planned breath separates it
};

int directionOf(int from, int to) { return (to > from) - (to < from); }

/// Whether @p trial may stand at @p pos: clear of the other tracks, and no
/// tone the chord admitted in @p written turned into one it refuses.
bool standsAfterShift(const std::vector<NoteEvent>& written, const std::vector<NoteEvent>& trial,
                      size_t pos, const IHarmonyContext& harmony) {
  const NoteEvent& note = trial[pos];
  if (!harmony.isConsonantWithOtherTracks(note.note, note.start_tick, note.duration,
                                          TrackRole::Vocal)) {
    return false;
  }
  const bool was_legal =
      melody::classifyVocalTone(harmony, written[pos].note, melody::neighborhoodAt(written, pos)) !=
      melody::ToneLegality::Illegal;
  return !was_legal ||
         melody::classifyVocalTone(harmony, note.note, melody::neighborhoodAt(trial, pos)) !=
             melody::ToneLegality::Illegal;
}

/// Whether trial[pos] is on the side of each neighbour inside [first, last]
/// that @p written had it on.
bool keepsDirections(const std::vector<NoteEvent>& written, const std::vector<NoteEvent>& trial,
                     size_t pos, size_t first, size_t last) {
  if (pos > first && directionOf(trial[pos - 1].note, trial[pos].note) !=
                         directionOf(written[pos - 1].note, written[pos].note)) {
    return false;
  }
  return pos >= last || directionOf(trial[pos].note, trial[pos + 1].note) ==
                            directionOf(written[pos].note, written[pos + 1].note);
}

/// Lower line[begin, end) as one unit so its peak fits under @p ceiling.
///
/// The smallest diatonic shift that fits is tried first and the octave last.
/// A shifted note that no longer stands is moved by up to a third to the
/// nearest scale tone that does and that keeps its side of both neighbours; a
/// shift is refused when a note has no such landing, when a note falls under
/// @p low, or when either end lands on the pitch of its outside neighbour.
/// A span no shift places is left as written.
void lowerSpanAsUnit(std::vector<NoteEvent>& line, size_t begin, size_t end,
                     const IHarmonyContext& harmony, uint8_t low, uint8_t ceiling, SpanEdge before,
                     SpanEdge after) {
  constexpr int kMaxRepair = 4;
  int peak = 0;
  for (size_t pos = begin; pos < end; ++pos) peak = std::max<int>(peak, line[pos].note);
  int steps = 1;
  while (steps <= 7 && diatonicDown(peak, steps) > ceiling) ++steps;

  // A repair is asked its direction across an end the line continues over.
  // The shift is not: lowering a phrase moves it against what it runs on from.
  const size_t first = before.continues && begin > 0 ? begin - 1 : begin;
  const size_t last = after.continues && end < line.size() ? end : end - 1;

  for (; steps <= 7; ++steps) {
    std::vector<NoteEvent> trial = line;
    bool admitted = true;
    for (size_t pos = begin; pos < end && admitted; ++pos) {
      const int moved = diatonicDown(trial[pos].note, steps);
      admitted = moved >= low;
      trial[pos].note = static_cast<uint8_t>(std::max(moved, 0));
    }
    for (size_t pos = begin; pos < end && admitted; ++pos) {
      if (standsAfterShift(line, trial, pos, harmony)) continue;
      // A repeated pitch is one note sung again, so its run is repaired as one.
      size_t run_begin = pos;
      while (run_begin > begin && line[run_begin - 1].note == line[pos].note) --run_begin;
      size_t run_end = pos + 1;
      while (run_end < end && line[run_end].note == line[pos].note) ++run_end;
      const int shifted = trial[pos].note;
      auto runStands = [&](int landing) {
        for (size_t at = run_begin; at < run_end; ++at)
          trial[at].note = static_cast<uint8_t>(landing);
        for (size_t at = run_begin; at < run_end; ++at) {
          if (!keepsDirections(line, trial, at, first, last) ||
              !standsAfterShift(line, trial, at, harmony)) {
            return false;
          }
        }
        return true;
      };
      admitted = false;
      for (int distance = 1; distance <= kMaxRepair && !admitted; ++distance) {
        for (int landing : {shifted - distance, shifted + distance}) {
          if (landing < low || landing > ceiling || !isScaleTone(landing % 12)) continue;
          if (runStands(landing)) {
            admitted = true;
            break;
          }
        }
      }
      pos = run_end - 1;
    }
    // A repair changes what its neighbours resolve to, so the span is read once more whole.
    for (size_t pos = begin; pos < end && admitted; ++pos) {
      admitted = keepsDirections(line, trial, pos, begin, end - 1) &&
                 standsAfterShift(line, trial, pos, harmony);
    }
    // An edge that lands on the pitch of the note outside the span turns two
    // notes written apart into a repeat.
    if (admitted && begin > 0 && line[begin - 1].note != line[begin].note &&
        trial[begin].note == line[begin - 1].note) {
      admitted = false;
    }
    if (admitted && end < line.size() && line[end].note != line[end - 1].note &&
        trial[end - 1].note == line[end].note) {
      admitted = false;
    }
    if (!admitted) continue;

    for (size_t pos = begin; pos < end; ++pos) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
      const uint8_t old_pitch = line[pos].note;
      if (old_pitch != trial[pos].note) {
        if (line[pos].prov_original_pitch == 0) line[pos].prov_original_pitch = old_pitch;
        line[pos].addTransformStep(TransformStepType::RangeClamp, old_pitch, trial[pos].note,
                                   static_cast<int16_t>(low), static_cast<int16_t>(ceiling));
      }
#endif
      line[pos].note = trial[pos].note;
    }
    return;
  }
}

}  // namespace

void capNonChorusBelowChorusPeak(std::vector<NoteEvent>& notes, const IHarmonyContext& harmony,
                                 const std::vector<Section>& sections,
                                 const std::vector<PhraseStart>& phrase_starts, uint8_t vocal_low) {
  const ChorusPeaks chorus_peak = realizedChorusPeaks(notes, sections);
  if (chorus_peak.song == 0) return;

  // Lower each planned phrase that crosses its ceiling as a unit, so its
  // contour survives. A change of ceiling ends a phrase as well.
  std::vector<NoteEvent> line = notes;
  std::stable_sort(line.begin(), line.end(), [](const NoteEvent& a, const NoteEvent& b) {
    return a.start_tick < b.start_tick;
  });
  // The planned start that ends the phrase a note at @p tick belongs to.
  auto nextStart = [&](Tick tick) {
    return std::upper_bound(phrase_starts.begin(), phrase_starts.end(), tick,
                            [](Tick at, const PhraseStart& start) { return at < start.tick; });
  };
  size_t begin = 0;
  bool entered_soft = false;
  while (begin < line.size()) {
    const uint8_t ceiling = vocalCeilingAt(line[begin].start_tick, sections, chorus_peak, 127);
    const auto closing = nextStart(line[begin].start_tick);
    size_t end = begin + 1;
    while (end < line.size() &&
           (closing == phrase_starts.end() || line[end].start_tick < closing->tick) &&
           vocalCeilingAt(line[end].start_tick, sections, chorus_peak, 127) == ceiling) {
      ++end;
    }
    const bool leaves_soft =
        end < line.size() && closing != phrase_starts.end() && closing->soft &&
        line[end].start_tick >= closing->tick &&
        vocalCeilingAt(line[end].start_tick, sections, chorus_peak, 127) == ceiling;
    const bool crosses = std::any_of(line.begin() + begin, line.begin() + end,
                                     [&](const NoteEvent& note) { return note.note > ceiling; });
    if (crosses && ceiling >= vocal_low) {
      lowerSpanAsUnit(line, begin, end, harmony, vocal_low, ceiling, SpanEdge{entered_soft},
                      SpanEdge{leaves_soft});
    }
    entered_soft = leaves_soft;
    begin = end;
  }
  notes = std::move(line);

  // What no shift could place is clamped note by note.
  for (auto& note : notes) {
    const uint8_t ceiling = vocalCeilingAt(note.start_tick, sections, chorus_peak, 127);
    if (note.note <= ceiling) continue;
    const uint8_t cap = std::max(ceiling, vocal_low);
    std::vector<NoteEvent> one{note};
    enforceSectionCeiling(one, harmony, vocal_low, cap, &notes);
    // Whole-note assignment keeps the transform enforceSectionCeiling recorded;
    // copying the pitch alone would drop it and leave the move untraceable.
    note = one.front();
  }
}

void mergeSamePitchNotes(std::vector<NoteEvent>& notes, Tick max_gap) {
  if (notes.size() < 2) return;

  // Sort by start tick
  NoteTimeline::sortByStartTick(notes);

  // Merge same-pitch notes with short gaps
  std::vector<NoteEvent> merged;
  merged.reserve(notes.size());

  size_t i = 0;
  while (i < notes.size()) {
    NoteEvent current = notes[i];

    // Look ahead for same-pitch notes to merge
    while (i + 1 < notes.size()) {
      const NoteEvent& next = notes[i + 1];
      Tick current_end = current.start_tick + current.duration;
      Tick gap = (next.start_tick > current_end) ? (next.start_tick - current_end) : 0;

      // Same pitch and gap is small enough: merge (tie)
      if (next.note == current.note && gap <= max_gap) {
        // Never merge syllabic subdivision notes -- they represent
        // intentional same-pitch rearticulation for lyric syllables.
        if (current.is_syllabic_subdivision || next.is_syllabic_subdivision) {
          break;
        }
        // Extend current note to include next note
        Tick next_end = next.start_tick + next.duration;
        current.duration = next_end - current.start_tick;
        // Keep higher velocity (accent preservation)
        current.velocity = std::max(current.velocity, next.velocity);
        if (next.phrase_close != PhraseClose::None) current.phrase_close = next.phrase_close;
        i++;
      } else {
        break;
      }
    }

    merged.push_back(current);
    i++;
  }

  // After merging, ensure no overlaps (merged notes may extend past next different-pitch note)
  for (size_t j = 0; j + 1 < merged.size(); ++j) {
    Tick end_tick = merged[j].start_tick + merged[j].duration;
    if (end_tick > merged[j + 1].start_tick) {
      // Truncate to avoid overlap
      if (merged[j + 1].start_tick > merged[j].start_tick) {
        merged[j].duration = merged[j + 1].start_tick - merged[j].start_tick;
      }
    }
  }

  notes = std::move(merged);
}

void applySectionEndSustain(std::vector<NoteEvent>& notes, const std::vector<Section>& sections,
                            IHarmonyContext& harmony) {
  if (notes.empty() || sections.empty()) return;

  // Sort notes by start tick
  NoteTimeline::sortByStartTick(notes);

  // Target duration for section-end sustain by section type
  auto getTargetDuration = [](SectionType type) -> Tick {
    switch (type) {
      case SectionType::Chorus:
      case SectionType::Drop:
        return TICK_WHOLE;  // 1920 ticks - maximum sustain
      case SectionType::B:
        return TICK_HALF + TICK_QUARTER;  // 1440 ticks - dotted half
      case SectionType::Bridge:
        return TICK_HALF;  // 960 ticks
      case SectionType::A:
        return TICK_QUARTER;  // 480 ticks - modest but natural
      default:
        return TICK_HALF;  // 960 ticks - Intro/Outro resonance (lingering)
    }
  };

  for (const auto& section : sections) {
    Tick section_end = section.endTick();
    Tick target = getTargetDuration(section.type);

    // Find the last note in this section
    int last_idx = -1;
    for (int i = static_cast<int>(notes.size()) - 1; i >= 0; --i) {
      if (notes[i].start_tick >= section.start_tick && notes[i].start_tick < section_end) {
        last_idx = i;
        break;
      }
    }
    if (last_idx < 0) continue;

    NoteEvent& last_note = notes[last_idx];
    Tick desired_end = last_note.start_tick + target;

    // Constraint 1: Do not cross section boundary
    desired_end = std::min(desired_end, section_end);

    if (desired_end <= last_note.start_tick) {
      continue;
    }
    Tick desired_duration = desired_end - last_note.start_tick;

    // Constraint 2: Maintain the inter-section breath (a quarter note) before
    // the next section's first note
    if (static_cast<size_t>(last_idx) + 1 < notes.size() &&
        !enforceMinimumBreath(last_note.start_tick, desired_duration,
                              notes[last_idx + 1].start_tick, TICK_QUARTER, 0)) {
      continue;
    }

    // Constraint 3: Check chord boundary safety
    if (desired_duration > last_note.duration) {
      auto boundary_info =
          harmony.analyzeChordBoundary(last_note.note, last_note.start_tick, desired_duration);

      if (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
          boundary_info.safety == CrossBoundarySafety::AvoidNote) {
        // Use safe_duration (before chord boundary) if it's longer than current
        if (boundary_info.safe_duration > last_note.duration) {
          desired_duration = boundary_info.safe_duration;
        } else {
          continue;  // Can't extend safely
        }
      }

      // Constraint 4: Check collision safety with other tracks
      Tick safe_end = harmony.getMaxSafeEnd(last_note.start_tick, last_note.note, TrackRole::Vocal,
                                            last_note.start_tick + desired_duration);
      desired_duration = safe_end - last_note.start_tick;
    }

    // Only extend, never shorten
    if (desired_duration > last_note.duration) {
      last_note.duration = desired_duration;
    }
  }
}

}  // namespace midisketch
