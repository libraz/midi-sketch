/**
 * @file phrase_cache.h
 * @brief Phrase caching structures for vocal melody generation.
 *
 * Provides structures for caching and reusing vocal phrases across sections.
 * Enables "varied repetition" where Chorus 1 and 2 share melodic content.
 */

#ifndef MIDISKETCH_TRACK_VOCAL_PHRASE_CACHE_H
#define MIDISKETCH_TRACK_VOCAL_PHRASE_CACHE_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <random>
#include <vector>

#include "core/rng_util.h"
#include "core/section_types.h"
#include "core/timing_constants.h"
#include "core/types.h"
#include "track/motif/motif_rhythm.h"
#include "track/vocal/phrase_plan.h"

namespace midisketch {

/**
 * @brief The first occurrence of a section type, replayed by every later one.
 *
 * Pop restates a section's tune on each return -- new lyrics, same melody -- so
 * the cache is keyed by section type alone. A later section of a different
 * length reuses the cached bars it shares and generates only the rest. The
 * starting chord is not part of the key: the progression restarts at every
 * section, and the chords a replay meets are answered by its own collision pass.
 *
 * What is cached is the resolved melody -- collision avoidance, ceiling and
 * recitation applied -- before the approach into the next section and the hook
 * emphasis, which a restatement takes from its own context.
 */
struct CachedPhrase {
  std::vector<NoteEvent> notes;  ///< Notes with timing relative to section start
  uint8_t bars;                  ///< Section length when cached
  uint8_t vocal_low;             ///< Vocal range when cached
  uint8_t vocal_high;
  uint8_t density = 100;  ///< Effective density percent of the cached section
  int reuse_count = 0;    ///< How many times this phrase has been reused
  int exact_run = 1;      ///< Identical statements ending at the latest, the original included
  /// Whether generating this phrase emitted a hook. Replays of a phrase that
  /// contains one are hook occurrences too, and the betrayal threshold counts
  /// what reaches the output rather than what was generated.
  bool contains_hook = false;
  std::vector<PhraseStart> phrase_starts;  ///< Bar-line phrase starts, relative to section start
};

// ============================================================================
// Rhythm Lock for RhythmSync-style generation
// ============================================================================

/**
 * @brief Cached rhythm pattern for RhythmSync-style "coordinate axis" locking.
 *
 * Stores onset positions (in beats) for reuse across sections.
 * The rhythm pattern becomes the fixed "coordinate axis" while pitch can vary.
 * This creates the addictive repeating riff characteristic of RhythmSync style.
 */
struct CachedRhythmPattern {
  std::vector<float> onset_beats;  ///< Onset positions in beats (0.0, 0.25, 0.5, ...)
  std::vector<float> durations;    ///< Duration of each note in beats
  uint8_t phrase_beats = 0;        ///< Original phrase length in beats
  bool is_locked = false;          ///< True after first phrase is generated

  /**
   * @brief Scale rhythm pattern to a different phrase length.
   * @param target_beats Target phrase length in beats
   * @return Scaled onset positions
   *
   * Used when applying a 2-bar pattern to a 4-bar section, etc.
   */
  std::vector<float> getScaledOnsets(uint8_t target_beats) const {
    if (phrase_beats == 0 || phrase_beats == target_beats || onset_beats.empty()) {
      return onset_beats;
    }
    float scale = static_cast<float>(target_beats) / phrase_beats;
    std::vector<float> scaled;
    scaled.reserve(onset_beats.size());
    for (float onset : onset_beats) {
      scaled.push_back(onset * scale);
    }
    return scaled;
  }

  /**
   * @brief Scale durations to a different phrase length.
   * @param target_beats Target phrase length in beats
   * @return Scaled durations
   */
  std::vector<float> getScaledDurations(uint8_t target_beats) const {
    if (phrase_beats == 0 || phrase_beats == target_beats || durations.empty()) {
      return durations;
    }
    float scale = static_cast<float>(target_beats) / phrase_beats;
    std::vector<float> scaled;
    scaled.reserve(durations.size());
    for (float dur : durations) {
      scaled.push_back(dur * scale);
    }
    return scaled;
  }

  /**
   * @brief Check if the pattern is valid and can be used.
   * @return True if pattern has onsets and is locked
   */
  bool isValid() const { return is_locked && !onset_beats.empty() && phrase_beats > 0; }

  /**
   * @brief Clear the cached pattern.
   */
  void clear() {
    onset_beats.clear();
    durations.clear();
    phrase_beats = 0;
    is_locked = false;
  }
};

/**
 * @brief Calculate pattern density (notes per bar) for RhythmLock validation.
 * @param pattern Rhythm pattern to evaluate
 * @return Density as notes per bar (4 beats)
 *
 * Used to validate that a rhythm pattern has sufficient density before locking.
 * Minimum density of 3.0 notes/bar ensures RhythmLock doesn't propagate sparse patterns.
 */
inline float calculatePatternDensity(const CachedRhythmPattern& pattern) {
  if (pattern.phrase_beats == 0 || pattern.onset_beats.empty()) {
    return 0.0f;
  }
  // Convert to notes per bar (4 beats)
  float bars = static_cast<float>(pattern.phrase_beats) / 4.0f;
  if (bars <= 0.0f) return 0.0f;
  return static_cast<float>(pattern.onset_beats.size()) / bars;
}

/**
 * @brief Extract rhythm pattern from generated notes.
 * @param notes Source notes (absolute timing)
 * @param section_start Section start tick
 * @param phrase_beats Phrase length in beats
 * @return Extracted rhythm pattern
 */
inline CachedRhythmPattern extractRhythmPattern(const std::vector<NoteEvent>& notes,
                                                Tick section_start, uint8_t phrase_beats) {
  CachedRhythmPattern pattern;
  pattern.phrase_beats = phrase_beats;

  for (const auto& note : notes) {
    float beat = static_cast<float>(note.start_tick - section_start) / TICKS_PER_BEAT;
    float duration = static_cast<float>(note.duration) / TICKS_PER_BEAT;
    pattern.onset_beats.push_back(beat);
    pattern.durations.push_back(duration);
  }

  pattern.is_locked = true;
  return pattern;
}

/**
 * @brief Extract rhythm pattern from a MidiTrack for a specific section.
 * @param track Source track (e.g., Motif track)
 * @param section_start Section start tick
 * @param section_end Section end tick
 * @return Extracted rhythm pattern for the section
 *
 * Used in RhythmSync paradigm to extract Motif's rhythm pattern for Vocal synchronization.
 * The Motif acts as the "coordinate axis" and Vocal should follow its rhythm.
 */
inline CachedRhythmPattern extractRhythmPatternFromTrack(const std::vector<NoteEvent>& track_notes,
                                                         Tick section_start, Tick section_end) {
  CachedRhythmPattern pattern;
  uint8_t section_beats = static_cast<uint8_t>((section_end - section_start) / TICKS_PER_BEAT);
  pattern.phrase_beats = section_beats;

  for (const auto& note : track_notes) {
    // Only include notes within this section
    if (note.start_tick >= section_start && note.start_tick < section_end) {
      float beat = static_cast<float>(note.start_tick - section_start) / TICKS_PER_BEAT;
      float duration = static_cast<float>(note.duration) / TICKS_PER_BEAT;
      pattern.onset_beats.push_back(beat);
      pattern.durations.push_back(duration);
    }
  }

  pattern.is_locked = !pattern.onset_beats.empty();
  return pattern;
}

// ============================================================================
// Phrase Boundary Detection for Breath Insertion
// ============================================================================

/**
 * @brief Get max notes per phrase based on section type.
 *
 * Section-type dependent phrasing length:
 * - Chorus: 12 (shorter phrases for open, breathable feel)
 * - Verse: 16 (longer phrases for storytelling density)
 * - Bridge: 8 (open, spacious phrasing)
 * - Others: 12 (reasonable default)
 *
 * @param section_type Section type
 * @return Maximum notes before forced breath
 */
inline int getMaxNotesPerPhrase(SectionType section_type) {
  switch (section_type) {
    case SectionType::A:
      return 16;
    case SectionType::B:
      return 12;
    case SectionType::Chorus:
    case SectionType::Drop:
      return 12;
    case SectionType::Bridge:
      return 8;
    default:
      return 12;
  }
}

/**
 * @brief Detect phrase boundaries from rhythm pattern for breath insertion.
 *
 * Analyzes gaps between notes to find natural breathing points.
 * Ensures vocally singable passages by enforcing maximum phrase length.
 * Section-type aware: Chorus uses shorter phrases, Bridge is more open.
 * Barline positions (beat 4 boundaries) are preferred as breath candidates.
 *
 * @param pattern Rhythm pattern to analyze
 * @param section_type Section type for phrase length control (default: A)
 * @return Vector of phrase boundary beats (positions where breath can occur)
 */
inline std::vector<float> detectPhraseBoundariesFromRhythm(
    const CachedRhythmPattern& pattern, SectionType section_type = SectionType::A) {
  std::vector<float> boundaries;
  if (pattern.onset_beats.size() <= 1) {
    return boundaries;
  }

  constexpr float kMinGapForBreath = 0.5f;  // Half-beat gap = natural breath point
  int max_notes = getMaxNotesPerPhrase(section_type);

  int notes_since_boundary = 0;
  for (size_t i = 1; i < pattern.onset_beats.size(); ++i) {
    float prev_end = pattern.onset_beats[i - 1] + pattern.durations[i - 1];
    float gap = pattern.onset_beats[i] - prev_end;
    notes_since_boundary++;

    // Check if this onset is near a barline (beat 0 of a bar)
    float beat_in_bar = std::fmod(pattern.onset_beats[i], 4.0f);
    bool is_barline = (beat_in_bar < 0.25f);

    // Phrase boundary when:
    // 1. Sufficient gap between notes (natural breath point)
    // 2. Too many consecutive notes (forced breath)
    // 3. Barline position when approaching max (prefer musically natural break)
    bool force_breath = notes_since_boundary >= max_notes;
    bool near_limit_at_barline = is_barline && notes_since_boundary >= (max_notes * 3 / 4);

    if (gap >= kMinGapForBreath || force_breath || near_limit_at_barline) {
      boundaries.push_back(pattern.onset_beats[i]);
      notes_since_boundary = 0;
    }
  }
  return boundaries;
}

/**
 * @brief Get breath duration based on section type and context.
 *
 * Context-dependent breath durations:
 * - Sub-phrase (within a phrase): minimal gap (32nd note)
 * - Phrase boundary (same section): standard gap (8th note)
 * - Section boundary: larger gap (quarter note) for dramatic pause
 * - Ballad: longer breaths for expressiveness
 *
 * @param section_type Current section type
 * @param is_ballad True if slow/ballad mood
 * @param is_section_boundary True if this is a section boundary (default: false)
 * @return Breath duration in ticks
 */
inline Tick getBreathDuration(SectionType section_type, bool is_ballad,
                              bool is_section_boundary = false, uint16_t bpm = 120) {
  Tick base;
  if (is_section_boundary) {
    // Section boundary: larger breath for dramatic pause
    base = TICK_QUARTER;  // 480 ticks
  } else {
    // Phrase boundary: standard breath.
    // Minimum is an 8th note (TICK_EIGHTH = 240 ticks = half a beat) so the
    // inter-phrase rest is always a perceptible breath. Anything shorter is not
    // recognized as a phrase boundary (the breathability heuristic treats gaps
    // below a half-beat as continuous singing), which would let phrases run on
    // for an entire section without breathing room.
    switch (section_type) {
      case SectionType::Chorus:
      case SectionType::Drop:
        base = TICK_EIGHTH;  // 240 ticks - minimal real breath for energy
        break;
      case SectionType::Bridge:
        base = TICK_EIGHTH;  // 240 ticks - spacious
        break;
      default:
        base = TICK_EIGHTH;  // 240 ticks
        break;
    }
  }

  // Ballads: longer breaths for expressiveness
  if (is_ballad) {
    base = static_cast<Tick>(base * 1.5f);
  }

  // BPM compensation: singers need ~150ms minimum for a breath regardless of tempo.
  // At fast tempos, fewer ticks correspond to the same real time, so we need more ticks.
  constexpr float kMinBreathSeconds = 0.15f;
  Tick min_breath_ticks = static_cast<Tick>(kMinBreathSeconds * bpm * TICKS_PER_BEAT / 60.0f);
  // A written breath is a rest at a grid length.
  return ceilToSixteenth(std::max(base, min_breath_ticks));
}

/// Shortest rest heard as a breath: a gap under half a beat reads as continuous singing.
constexpr Tick kMinBreathTicks = TICK_EIGHTH;

/// Shortest note a phrase may end on in front of its breath; anything shorter is
/// an isolated stub before the rest.
constexpr Tick kMinPhraseEndTicks = TICK_EIGHTH;

/**
 * @brief Leave a breath between a vocal note and the phrase starting at @p next_onset.
 *
 * The one rule every pass that writes, lengthens or merges a vocal note in front of a
 * phrase boundary goes through, so no pass keeps breath arithmetic of its own. The note
 * is only ever shortened: it ends at least max(@p breath, kMinBreathTicks) before
 * @p next_onset. When that would leave it shorter than @p min_singable nothing changes
 * and false is returned; the caller decides whether the note is dropped, becomes a
 * pickup or keeps the rest it has.
 *
 * @param start Start tick of the note
 * @param duration Duration of the note (shortened in place)
 * @param next_onset Start tick of the next phrase's first note
 * @param breath Rest the caller plans before @p next_onset
 * @param min_singable Shortest length the note may be left at
 * @return true when the rest before @p next_onset is at least the breath
 */
inline bool enforceMinimumBreath(Tick start, Tick& duration, Tick next_onset, Tick breath,
                                 Tick min_singable) {
  const Tick rest = std::max(breath, kMinBreathTicks);
  if (start + duration + rest <= next_onset) return true;
  if (start + min_singable + rest > next_onset) return false;
  duration = next_onset - rest - start;
  return true;
}

// ============================================================================
// Run-Based Onset Selection for RhythmSync Vocal
// ============================================================================

/// @brief Minimum vocal onset interval based on vocal physiology (~200ms).
constexpr float kMinVocalOnsetSeconds = 0.2f;

/// @brief Calculate BPM-dependent minimum onset interval in ticks.
///
/// Capped at one 8th note: above ~150 BPM the raw 200ms floor exceeds an 8th
/// (240 ticks), which silently bans straight-8th vocal runs — but RhythmSync
/// references (vocaloid/anison leads at 160-175 BPM) are built on exactly
/// those runs (4.87-10.34 notes/bar). This helper only feeds the RhythmSync
/// run-based onset map, so slower human-style paradigms are unaffected.
inline Tick calcMinOnsetInterval(uint16_t bpm) {
  Tick raw = static_cast<Tick>(std::ceil(kMinVocalOnsetSeconds * bpm * TICKS_PER_BEAT / 60.0f));
  return std::min(raw, static_cast<Tick>(TICK_EIGHTH));
}

/// Share of the singable grid one phrase's rhythm may occupy. Reference vocals
/// on an eighth-note grid sit at 0.57-0.74 of it (5 songs); above that every
/// slot is sung and there is no rhythm left to hear.
constexpr float kMaxOnsetOccupancy = 0.7f;

/// The same share for a chorus or drop. Reference choruses sit at a median 0.73
/// of their grid (0.46-1.25, 10 songs; the riff-riding one 0.71); at 0.76 a
/// locked chorus lands at 0.69, against 0.61 under the verse's share.
constexpr float kMaxChorusOnsetOccupancy = 0.76f;

/// Weight of the motif's accent against the cell's preference in [0, 1). At 1.0
/// a sixteenth-pulse motif leaves 0.59 of the vocal's onsets on the beat and
/// 0.11 off the eighth grid (references: 0.47 and 0.14).
constexpr float kAccentLean = 1.0f;

/// @brief One section type's vocal rhythm: a preference per sixteenth over two bars.
///
/// Every phrase of the section ranks its onsets by the same cell, so the rhythm
/// one phrase states is the rhythm the next restates. Odd phrases close on a
/// second bar of their own, which makes each pair a statement and an answer.
struct VocalRhythmCell {
  std::array<float, 16> head{};
  std::array<std::array<float, 16>, 2> tail{};

  /// Preference for an onset @p phrase_beat beats into phrase @p phrase_index.
  float at(float phrase_beat, uint8_t phrase_index) const {
    const int sixteenth = std::max(0, static_cast<int>(std::lround(phrase_beat * 4.0f)));
    const size_t slot = static_cast<size_t>(sixteenth % 16);
    return (sixteenth / 16) % 2 == 0 ? head[slot] : tail[phrase_index % 2][slot];
  }
};

/// @brief Draw the rhythm cell of a section type from a stream of its own.
inline VocalRhythmCell makeVocalRhythmCell(uint32_t seed, SectionType section_type) {
  const uint32_t keyed = seed ^ (static_cast<uint32_t>(section_type) * 0x9E3779B9u);
  std::mt19937 rng(rng_util::saltedSeed(keyed, rng_util::stream_salt::kRhythmCell));
  VocalRhythmCell cell;
  for (float& value : cell.head) value = rng_util::rollUnit(rng);
  for (auto& bar : cell.tail) {
    for (float& value : bar) value = rng_util::rollUnit(rng);
  }
  return cell;
}

/// @brief Choose the vocal's onsets for a RhythmSync section.
///
/// The motif supplies the grid and the accents, not the onset list: a phrase may
/// sing any motif onset and any eighth, and takes the ones its section's rhythm
/// cell ranks highest, leaning on the motif's accents. One cell ranks every
/// phrase of a section type, so phrases restate a rhythm instead of each filling
/// its bars from the front.
///
/// @param pattern Motif rhythm pattern for the section
/// @param phrase_plan PhrasePlan with per-phrase target_note_count
/// @param tmpl_config Motif rhythm template config (for accent weights)
/// @param bpm Current BPM
/// @param section_start Section start tick (absolute)
/// @param seed Song seed the section's rhythm cell is drawn from
/// @return Onsets in time order; a motif onset keeps its source articulation
inline CachedRhythmPattern buildRunBasedOnsetMap(
    const CachedRhythmPattern& pattern, const PhrasePlan& phrase_plan,
    const motif_detail::MotifRhythmTemplateConfig& tmpl_config, uint16_t bpm, Tick section_start,
    uint32_t seed) {
  CachedRhythmPattern result;
  result.phrase_beats = pattern.phrase_beats;
  result.is_locked = pattern.is_locked;

  auto appendOnset = [&](float beat, float duration) {
    result.onset_beats.push_back(beat);
    if (!pattern.durations.empty()) result.durations.push_back(duration);
  };
  auto sourceDuration = [&](size_t index) {
    return index < pattern.durations.size() ? pattern.durations[index] : 0.0f;
  };

  std::vector<size_t> ordered_indices;
  ordered_indices.reserve(pattern.onset_beats.size());
  for (size_t index = 0; index < pattern.onset_beats.size(); ++index) {
    ordered_indices.push_back(index);
  }
  std::stable_sort(ordered_indices.begin(), ordered_indices.end(), [&](size_t left, size_t right) {
    return pattern.onset_beats[left] < pattern.onset_beats[right];
  });
  ordered_indices.erase(std::unique(ordered_indices.begin(), ordered_indices.end(),
                                    [&](size_t left, size_t right) {
                                      return pattern.onset_beats[left] ==
                                             pattern.onset_beats[right];
                                    }),
                        ordered_indices.end());

  if (pattern.onset_beats.empty() || phrase_plan.phrases.empty()) {
    for (size_t index : ordered_indices) {
      appendOnset(pattern.onset_beats[index], sourceDuration(index));
    }
    return result;
  }

  Tick min_interval_ticks = calcMinOnsetInterval(bpm);
  float min_interval_beats = static_cast<float>(min_interval_ticks) / TICKS_PER_BEAT;

  // Accent a template gives a beat: the weight of its nearest position.
  auto accentOf = [](const motif_detail::MotifRhythmTemplateConfig& config, float beat) -> float {
    float beat_in_bar = std::fmod(beat, 4.0f);
    if (beat_in_bar < 0.0f) beat_in_bar += 4.0f;
    float best_dist = 100.0f;
    float best_weight = 0.5f;
    for (uint8_t ti = 0; ti < config.note_count; ++ti) {
      if (config.beat_positions[ti] < 0) break;
      float dist = std::abs(beat_in_bar - config.beat_positions[ti]);
      if (dist < best_dist) {
        best_dist = dist;
        best_weight = config.accent_weights[ti];
      }
    }
    return best_weight;
  };
  // An eighth the motif leaves empty is accented as a plain eighth pulse would.
  const auto& eighth_pulse = motif_detail::getTemplateConfig(MotifRhythmTemplate::EighthDrive);
  const VocalRhythmCell cell = makeVocalRhythmCell(seed, phrase_plan.section_type);

  struct Candidate {
    float beat;
    float duration;  ///< Source articulation; 0 for an eighth the motif does not play
    float score;
  };

  // Process each phrase independently
  for (const auto& phrase : phrase_plan.phrases) {
    // Convert phrase boundaries to beat-relative (from section start)
    float phrase_start_beat =
        static_cast<float>(phrase.start_tick - section_start) / TICKS_PER_BEAT;
    // Use singable_end (pre-computed: end_tick - breath_after). In front of a
    // breath the last onset also needs room for a phrase-end note, or that note
    // runs over the breath to the next onset.
    Tick onset_limit = phrase.singable_end;
    // A phrase a pickup follows ends on a note of a beat, the length the pickup leaves it.
    const Tick end_note = phrase.pickup_room > 0 ? TICKS_PER_BEAT : kMinPhraseEndTicks;
    const Tick reserved = std::max(phrase.breath_after, kMinBreathTicks) + end_note;
    if (phrase.breath_after > 0 && phrase.end_tick >= phrase.start_tick + reserved) {
      onset_limit = phrase.end_tick - reserved + 1;  // an onset exactly at the limit fits
    }
    float phrase_end_beat = static_cast<float>(onset_limit - section_start) / TICKS_PER_BEAT;

    auto scoreAt = [&](float beat, const motif_detail::MotifRhythmTemplateConfig& config) {
      return cell.at(beat - phrase_start_beat, phrase.phrase_index) +
             kAccentLean * accentOf(config, beat);
    };

    // The phrase's singable grid: the motif's onsets, then the eighths between them.
    std::vector<Candidate> candidates;
    for (size_t i : ordered_indices) {
      float b = pattern.onset_beats[i];
      if (b >= phrase_start_beat && b < phrase_end_beat) {
        candidates.push_back({b, sourceDuration(i), scoreAt(b, tmpl_config)});
      }
    }
    const size_t motif_count = candidates.size();
    for (float b = std::ceil(phrase_start_beat * 2.0f) * 0.5f; b < phrase_end_beat; b += 0.5f) {
      const bool played =
          std::any_of(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(motif_count),
                      [&](const Candidate& c) { return std::abs(c.beat - b) < 0.01f; });
      if (!played) candidates.push_back({b, 0.0f, scoreAt(b, eighth_pulse)});
    }
    if (candidates.empty()) continue;
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.beat < b.beat; });

    // Onsets the grid can hold at the minimum interval.
    int capacity = 0;
    float last_beat = -min_interval_beats;
    for (const auto& c : candidates) {
      if (c.beat - last_beat >= min_interval_beats) {
        ++capacity;
        last_beat = c.beat;
      }
    }

    const bool chorus = phrase_plan.section_type == SectionType::Chorus ||
                        phrase_plan.section_type == SectionType::Drop;
    const float occupancy = chorus ? kMaxChorusOnsetOccupancy : kMaxOnsetOccupancy;
    const int ceiling =
        std::max(2, static_cast<int>(std::lround(occupancy * static_cast<float>(capacity))));
    // PhrasePlanner has already folded density_modifier into target_note_count.
    // A chorus takes its ceiling instead: the locked path never calls the hook writer.
    const int target = chorus ? ceiling : std::max(static_cast<int>(phrase.target_note_count), 2);
    const size_t keep_count = static_cast<size_t>(std::min(target, ceiling));

    // Accept onsets in descending score order, rejecting any onset closer than
    // min_interval to an already-accepted one. A chronological gap filter would
    // keep a bar-end 16th and then drop the downbeat it crowds; score-first
    // lets the stronger of the two stand. stable_sort keeps time order for
    // equal scores so tie-breaking is deterministic across platforms.
    std::vector<size_t> order(candidates.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right) {
      return candidates[left].score > candidates[right].score;
    });
    std::vector<size_t> chosen;
    chosen.reserve(keep_count);
    for (size_t index : order) {
      if (chosen.size() >= keep_count) break;
      const bool conflict = std::any_of(chosen.begin(), chosen.end(), [&](size_t accepted) {
        return std::abs(candidates[index].beat - candidates[accepted].beat) < min_interval_beats;
      });
      if (!conflict) chosen.push_back(index);
    }
    std::sort(chosen.begin(), chosen.end());

    // A lone fast pair interrupts a sustained lyric. Keep its stronger attack;
    // consecutive fast intervals belong to a run and keep their articulation.
    const float singable_beats = kMinVocalOnsetSeconds * bpm / 60.0f;
    auto beatAt = [&](size_t i) { return candidates[chosen[i]].beat; };
    const size_t count = chosen.size();
    for (size_t i = 0; i < count; ++i) {
      const float beat = beatAt(i);
      if (i > 0 && i + 1 < count && beat != std::round(beat)) {
        const bool fast_before = beat - beatAt(i - 1) < singable_beats;
        const bool fast_after = beatAt(i + 1) - beat < singable_beats;
        if (fast_before != fast_after) {
          const bool lone_pair =
              fast_before ? (i < 2 || beatAt(i - 1) - beatAt(i - 2) >= singable_beats)
                          : (i + 2 == count || beatAt(i + 2) - beatAt(i + 1) >= singable_beats);
          const float other_beat = fast_before ? beatAt(i - 1) : beatAt(i + 1);
          if (lone_pair && other_beat == std::round(other_beat)) continue;
        }
      }
      appendOnset(beat, candidates[chosen[i]].duration);
    }
  }

  return result;
}

}  // namespace midisketch

#endif  // MIDISKETCH_TRACK_VOCAL_PHRASE_CACHE_H
