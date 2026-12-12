/**
 * @file constraint_pipeline.cpp
 * @brief Implementation of melody constraint pipeline.
 */

#include "track/melody/constraint_pipeline.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/timing_constants.h"

namespace midisketch {
namespace melody {

Tick clampToChordBoundary(Tick note_start, Tick note_duration, const IHarmonyContext& harmony,
                          uint8_t pitch, Tick min_duration) {
  if (pitch == 0) {
    return note_duration;
  }
  if (min_duration == 0) {
    min_duration = TICK_SIXTEENTH;
  }

  auto boundary_info = harmony.analyzeChordBoundary(pitch, note_start, note_duration);

  // Clip if the note crosses a chord boundary with any meaningful overlap
  constexpr Tick kMinOverlap = 20;  // Ignore tiny overlaps from rounding
  if (boundary_info.boundary_tick > 0 && boundary_info.overlap_ticks >= kMinOverlap) {
    if (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
        boundary_info.safety == CrossBoundarySafety::AvoidNote) {
      // Clip to safe duration (just before chord boundary), respecting min duration
      Tick clipped = boundary_info.safe_duration;
      if (clipped < min_duration && boundary_info.boundary_tick > note_start) {
        clipped = boundary_info.boundary_tick - note_start;
      }
      if (clipped >= min_duration) {
        return clipped;
      }
      // Note is too close to boundary to clip meaningfully — keep original
    }
  }

  return note_duration;
}

Tick clampToPhraseBoundary(Tick note_start, Tick note_duration, Tick phrase_end,
                           Tick min_duration) {
  if (min_duration == 0) {
    min_duration = TICK_SIXTEENTH;
  }

  Tick note_end = note_start + note_duration;
  if (note_end <= phrase_end) {
    return note_duration;
  }

  // Note extends past phrase end - clamp it
  // Guard against underflow: keep original if no room
  if (phrase_end <= note_start) {
    return note_duration;
  }

  Tick new_duration = phrase_end - note_start;
  // Only clamp if result is long enough; otherwise keep original
  if (new_duration >= min_duration) {
    return new_duration;
  }
  return note_duration;
}

int findChordToneInDirection(int current_pitch, int8_t chord_degree, int direction,
                             uint8_t vocal_low, uint8_t vocal_high, int max_interval) {
  const ChordTones chord_tones = getChordTones(chord_degree);

  if (chord_tones.empty()) {
    return current_pitch;
  }

  int best_pitch = current_pitch;
  int best_dist = 1000;

  for (int ct_pc : chord_tones) {
    // Search multiple octaves
    for (int oct = 3; oct <= 7; ++oct) {
      int candidate = oct * 12 + ct_pc;

      // Check range
      if (candidate < vocal_low || candidate > vocal_high) continue;

      // Check direction
      if (direction > 0 && candidate <= current_pitch) continue;
      if (direction < 0 && candidate >= current_pitch) continue;

      // Check max interval
      int dist = std::abs(candidate - current_pitch);
      if (max_interval > 0 && dist > max_interval) continue;

      // Track best match
      if (dist < best_dist) {
        best_dist = dist;
        best_pitch = candidate;
      }
    }
  }

  return best_pitch;
}

bool absorbShortFinalNote(std::vector<NoteEvent>& notes, const IHarmonyContext& harmony) {
  if (notes.size() < 2) return false;
  const NoteEvent& last = notes.back();
  if (last.duration >= TICK_QUARTER) return false;
  NoteEvent& prev = notes[notes.size() - 2];
  const Tick extended_dur = last.start_tick + last.duration - prev.start_tick;
  const Tick safe_dur = clampToChordBoundary(prev.start_tick, extended_dur, harmony, prev.note);
  if (safe_dur > prev.duration) {
    if (safe_dur < extended_dur) return false;
#ifdef MIDISKETCH_NOTE_PROVENANCE
    prev.addTransformStep(TransformStepType::ChordBoundaryClip,
                          static_cast<uint8_t>(prev.duration >> 8),
                          static_cast<uint8_t>(safe_dur >> 8), 0, 0);
#endif
    prev.duration = safe_dur;
  }
  notes.pop_back();
  return true;
}

Tick applyAllDurationConstraints(Tick note_start, Tick note_duration,
                                 const IHarmonyContext& harmony, Tick phrase_end,
                                 uint8_t pitch) {
  // Clamp to chord boundary (pitch-aware)
  Tick duration = clampToChordBoundary(note_start, note_duration, harmony, pitch);

  // Clamp to phrase boundary
  duration = clampToPhraseBoundary(note_start, duration, phrase_end);

  return duration;
}

}  // namespace melody
}  // namespace midisketch
