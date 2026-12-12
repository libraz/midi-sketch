/**
 * @file note_creator.cpp
 * @brief Implementation of unified note creation API.
 */

#include "core/note_creator.h"

#include <algorithm>
#include <cmath>

#include "core/chord_utils.h"
#include "core/i_harmony_context.h"
#include "core/midi_track.h"
#include "core/pitch_utils.h"
#include "core/track_velocity.h"

namespace midisketch {

namespace {

// Helper to check if a boundary safety level is considered safe
bool isSafeBoundary(CrossBoundarySafety safety) {
  return safety == CrossBoundarySafety::NoBoundary || safety == CrossBoundarySafety::ChordTone ||
         safety == CrossBoundarySafety::Tension;
}

/// Two octaves: below this, a shared pitch class reads as the bass doubling the
/// vocal rather than supporting it, and the low end goes hollow.
constexpr int kMinVocalOctaveSeparation = 24;

// The chord's own fifth: the tone at root + 7 or root + 6 that belongs to the chord
// (a diminished chord keeps its flattened fifth), perfect when neither is present.
int chordFifthPitchClass(const ChordTones& chord_tones) {
  const int root = chord_tones[0];
  const int diminished_fifth = (root + 6) % 12;
  const int perfect_fifth = (root + 7) % 12;
  const bool has_perfect =
      std::find(chord_tones.begin(), chord_tones.end(), perfect_fifth) != chord_tones.end();
  const bool has_diminished =
      std::find(chord_tones.begin(), chord_tones.end(), diminished_fifth) != chord_tones.end();
  return (!has_perfect && has_diminished) ? diminished_fifth : perfect_fifth;
}

// Helper to check if a pitch class is root or 5th of the chord
bool isRootOrFifth(int pitch_class, const ChordTones& chord_tones) {
  if (chord_tones.empty()) return false;
  // Root is typically first chord tone
  return pitch_class == chord_tones[0] || pitch_class == chordFifthPitchClass(chord_tones);
}

// Create NoteEvent with provenance; it carries the track's velocity
NoteEvent buildNoteEvent(const IHarmonyContext& harmony, Tick start, Tick duration, uint8_t pitch,
                         TrackRole role, NoteSource source, bool record_provenance,
                         uint8_t original_pitch = 0) {
  NoteEvent event = NoteEventBuilder::create(start, duration, pitch, trackVelocity(role));

#ifdef MIDISKETCH_NOTE_PROVENANCE
  if (record_provenance) {
    event.prov_chord_degree = harmony.getChordDegreeAt(start);
    event.prov_lookup_tick = start;
    event.prov_source = static_cast<uint8_t>(source);
    // Use original_pitch if provided, otherwise use final pitch
    event.prov_original_pitch = (original_pitch != 0) ? original_pitch : pitch;
  }
#else
  (void)harmony;
  (void)source;
  (void)record_provenance;
  (void)original_pitch;
#endif

  return event;
}

// Rank candidates based on preference and monotony avoidance
void rankCandidates(std::vector<PitchCandidate>& candidates, PitchPreference preference,
                    bool consider_boundary = false, uint8_t prev_pitch = 0,
                    int consecutive_same_count = 0) {
  // Monotony threshold: if 3+ consecutive same pitches, strongly penalize repeating
  constexpr int kMonotonyThreshold = 3;
  bool avoid_same_as_prev = (prev_pitch > 0 && consecutive_same_count >= kMonotonyThreshold);

  std::stable_sort(
      candidates.begin(), candidates.end(),
      [preference, consider_boundary, prev_pitch, avoid_same_as_prev](const PitchCandidate& a,
                                                                      const PitchCandidate& b) {
        // Pre-primary: avoid consecutive same pitch when monotony threshold exceeded
        if (avoid_same_as_prev) {
          bool a_same = (a.pitch == prev_pitch);
          bool b_same = (b.pitch == prev_pitch);
          if (a_same != b_same) {
            return !a_same;  // Prefer the one that's different
          }
        }

        // Primary: prefer pitches that didn't need resolution
        if (a.strategy != b.strategy) {
          if (a.strategy == CollisionAvoidStrategy::None) return true;
          if (b.strategy == CollisionAvoidStrategy::None) return false;
        }

        // Cross-boundary safety (when chord boundary policy is active)
        if (consider_boundary && a.is_safe_across_boundary != b.is_safe_across_boundary) {
          return a.is_safe_across_boundary;
        }

        // Secondary: preference-specific ranking
        switch (preference) {
          case PitchPreference::PreferRootFifth: {
            // An octave of the pitch asked for keeps its function, so a root
            // asked for stays the root rather than yielding to a nearer fifth.
            const bool a_same_class = a.interval_from_desired % 12 == 0;
            const bool b_same_class = b.interval_from_desired % 12 == 0;
            if (a_same_class != b_same_class) {
              return a_same_class;
            }
            // Prefer root/5th over other chord tones
            if (a.is_root_or_fifth != b.is_root_or_fifth) {
              return a.is_root_or_fifth;
            }
            break;
          }

          case PitchPreference::PreferChordTones:
            // Prefer chord tones
            if (a.is_chord_tone != b.is_chord_tone) {
              return a.is_chord_tone;
            }
            break;

          case PitchPreference::PreserveContour:
            // Prefer smaller intervals to preserve melodic shape
            break;

          default:
            break;
        }

        // Tertiary: a pitch the harmony accounts for beats one it does not.
        //
        // Without this the ordering below it decides, and the nearest way out of
        // a collision is a semitone -- which from a scale tone lands outside the
        // key every time. The note is then chromatic for no reason any chord in
        // the song can give, while the scale tone a whole tone away, or the
        // chord tone a third away, was available and was ranked lower purely for
        // being further. A chromatic candidate that is a chord tone keeps its
        // place: a borrowed chord and a secondary dominant are spelled that way.
        //
        // The scored path (selectBestCandidate) has always weighed this, and the
        // vocal generators drop non-scale candidates before they get here. This
        // is the same question asked once for every caller that ranks instead.
        bool a_in_harmony = a.is_chord_tone || a.is_scale_tone;
        bool b_in_harmony = b.is_chord_tone || b.is_scale_tone;
        if (a_in_harmony != b_in_harmony) {
          return a_in_harmony;
        }

        // A candidate that sounds a vocal pitch class within two octaves is the
        // bass shadowing the lead rather than supporting it. The bass writers
        // clear this on the pitch they ask for, but the pitch that sounds is the
        // one the search returns, and the distance key below would trade a
        // cleared pitch for a doubling one semitone nearer the one asked for.
        // Ranked under harmonic membership, so it reorders chord tones rather
        // than pulling the bass off the chord.
        if (a.doubles_vocal != b.doubles_vocal) {
          return !a.doubles_vocal;
        }

        // Quaternary: prefer smaller interval from desired
        int a_dist = std::abs(a.interval_from_desired);
        int b_dist = std::abs(b.interval_from_desired);
        if (a_dist != b_dist) {
          return a_dist < b_dist;
        }

        // Final: guide tones (3rd/7th) break equal-distance ties.
        // NOTE: this key must apply unconditionally. The previous version
        // compared guide tones only when BOTH candidates were chord tones,
        // which violates strict weak ordering (the "tie" relation is not
        // transitive across chord-tone / non-chord-tone boundaries), making
        // std::stable_sort results implementation-defined — libstdc++ and
        // libc++ produced different candidate orders from identical input,
        // breaking cross-platform reproducibility.
        bool a_guide = a.is_chord_tone && a.is_guide_tone;
        bool b_guide = b.is_chord_tone && b.is_guide_tone;
        if (a_guide != b_guide) {
          return a_guide;
        }
        return false;  // Equivalent: stable_sort keeps insertion order.
      });
}

// Parameters for provenance transform recording, used by recordProvenanceTransforms().
struct ProvenanceParams {
  uint8_t true_original = 0;       // Pre-adjustment pitch
  uint8_t desired_pitch = 0;       // Desired pitch from NoteOptions
  uint8_t final_pitch = 0;         // Actual pitch used for the note
  bool record_provenance = true;   // Whether to record provenance at all
  bool was_chord_clipped = false;  // Whether chord boundary clipping occurred
  Tick original_duration = 0;      // Duration before any clipping
  Tick final_duration = 0;         // Duration after clipping
  int8_t next_degree = -1;         // Chord degree after the boundary

  // Collision avoidance info (only for candidate-based paths)
  bool has_collision_avoid = false;
  int8_t colliding_pitch = 0;  // Pitch that caused the collision

  // MotionAdjust target: which pitch the MotionAdjust step targets.
  // For candidate-based paths, this is desired_pitch (MotionAdjust covers
  // original->desired, CollisionAvoid covers desired->final).
  // For the octave fallback path, this is final_pitch (MotionAdjust covers
  // the full original->final range directly).
  // Defaults to 0, meaning "use desired_pitch" (the common case).
  uint8_t motion_adjust_target = 0;
};

// Record provenance transform steps on a NoteEvent.
// Consolidates the MotionAdjust / CollisionAvoid / ChordBoundaryClip recording
// that was previously duplicated across all exit paths of createNoteWithResult().
void recordProvenanceTransforms(NoteEvent& event, const ProvenanceParams& params) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
  if (!params.record_provenance) return;

  // MotionAdjust: original pitch was different from target pitch (pre-collision resolution).
  // For candidate-based paths, target is desired_pitch; for octave fallback, target is final_pitch.
  uint8_t motion_target =
      (params.motion_adjust_target != 0) ? params.motion_adjust_target : params.desired_pitch;
  if (params.true_original != motion_target) {
    event.addTransformStep(TransformStepType::MotionAdjust, params.true_original, motion_target, 0,
                           0);
  }

  // CollisionAvoid: pitch was changed to avoid dissonance
  if (params.has_collision_avoid) {
    event.addTransformStep(TransformStepType::CollisionAvoid, params.desired_pitch,
                           params.final_pitch, params.colliding_pitch, 0);
  }

  // ChordBoundaryClip: duration was shortened at chord boundary
  if (params.was_chord_clipped) {
    event.addTransformStep(
        TransformStepType::ChordBoundaryClip,
        static_cast<uint8_t>(params.original_duration > 255 ? 255 : params.original_duration),
        static_cast<uint8_t>(params.final_duration > 255 ? 255 : params.final_duration),
        params.next_degree, 0);
  }
#else
  (void)event;
  (void)params;
#endif
}

// Try octave adjustments to find a consonant fallback pitch when no candidates
// are available. Returns the resolved pitch, or nullopt if all attempts fail.
// Handles: octave folding for out-of-range, octave sweep for dissonance, and
// PreserveContour monotony check.
std::optional<uint8_t> resolveWithOctaveFallback(const IHarmonyContext& harmony,
                                                 const NoteOptions& opts, Tick effective_duration) {
  // Fold into range by octaves (preserves pitch class, so a chord tone stays a
  // chord tone), then clamp as last resort. A single hard clamp would land on
  // a range edge, which under a vocal-pitch ceiling can double the vocal on an
  // arbitrary (possibly non-chord) tone.
  uint8_t fallback_pitch = opts.desired_pitch;
  if (fallback_pitch > opts.range_high) {
    int folded = static_cast<int>(fallback_pitch);
    while (folded > static_cast<int>(opts.range_high) &&
           folded - 12 >= static_cast<int>(opts.range_low)) {
      folded -= 12;
    }
    fallback_pitch = (folded <= static_cast<int>(opts.range_high)) ? static_cast<uint8_t>(folded)
                                                                   : opts.range_high;
  } else if (fallback_pitch < opts.range_low) {
    int folded = static_cast<int>(fallback_pitch);
    while (folded < static_cast<int>(opts.range_low) &&
           folded + 12 <= static_cast<int>(opts.range_high)) {
      folded += 12;
    }
    fallback_pitch = (folded >= static_cast<int>(opts.range_low)) ? static_cast<uint8_t>(folded)
                                                                  : opts.range_low;
  }

  // Final safety check: if fallback still causes dissonance, try octave shifts
  if (!harmony.isConsonantWithOtherTracks(fallback_pitch, opts.start, effective_duration,
                                          opts.role)) {
    bool found_safe = false;
    for (int oct_offset : {-1, 1, -2, 2}) {
      int adjusted = static_cast<int>(fallback_pitch) + oct_offset * 12;
      if (adjusted >= static_cast<int>(opts.range_low) &&
          adjusted <= static_cast<int>(opts.range_high) &&
          harmony.isConsonantWithOtherTracks(static_cast<uint8_t>(adjusted), opts.start,
                                             effective_duration, opts.role)) {
        fallback_pitch = static_cast<uint8_t>(adjusted);
        found_safe = true;
        break;
      }
    }
    if (!found_safe) {
      return std::nullopt;
    }
  }

  // PreserveContour: skip if fallback would cause severe monotony
  if (opts.preference == PitchPreference::PreserveContour && opts.prev_pitch > 0 &&
      opts.consecutive_same_count >= 4 && fallback_pitch == opts.prev_pitch) {
    return std::nullopt;
  }

  return fallback_pitch;
}

// Finalize a CreateNoteResult: set all result fields and optionally register
// the note with the harmony context. Consolidates the result construction
// code that was previously duplicated across all exit paths.
void finalizeResult(CreateNoteResult& result, NoteEvent event, uint8_t final_pitch,
                    uint8_t true_original, CollisionAvoidStrategy strategy, Tick final_duration,
                    IHarmonyContext& harmony, const NoteOptions& opts) {
  result.note = event;
  result.final_pitch = final_pitch;
  result.strategy_used = strategy;
  result.was_adjusted = (final_pitch != true_original);

  if (opts.register_to_harmony) {
    harmony.registerNote(opts.start, final_duration, final_pitch, opts.role);
    result.was_registered = true;
  }
}

}  // namespace

bool doublesVocalPitchClass(const ICollisionDetector& harmony, uint8_t pitch, Tick start,
                            Tick duration, Tick next_onset) {
  Tick end = std::min(start + duration, next_onset);
  // The note's own onset is always its question, however short the note.
  end = std::max(end, start + 1);
  uint8_t vocal_low = harmony.getLowestPitchForTrackInRange(start, end, TrackRole::Vocal);
  if (vocal_low == 0) return false;  // No vocal sounding across this span
  uint8_t vocal_high = harmony.getHighestPitchForTrackInRange(start, end, TrackRole::Vocal);

  // The lowest vocal pitch in the span that could carry this pitch class is the
  // one to clear, so a vocal note two octaves up does not condemn the pitch for
  // nothing.
  int nearest_double = static_cast<int>(vocal_low);
  nearest_double += ((getPitchClass(pitch) - nearest_double) % 12 + 12) % 12;
  if (nearest_double > static_cast<int>(vocal_high)) {
    return false;  // No vocal note in the span can carry this pitch class
  }
  return nearest_double - static_cast<int>(pitch) < kMinVocalOctaveSeparation;
}

Tick undoubledEnd(const ICollisionDetector& harmony, uint8_t pitch, Tick start, Tick own_end,
                  Tick proposed_end) {
  if (proposed_end <= own_end) return proposed_end;
  auto doubles = [&](Tick end) {
    return doublesVocalPitchClass(harmony, pitch, start, end - start, end);
  };
  if (!doubles(proposed_end)) return proposed_end;
  if (doubles(own_end)) return own_end;
  Tick clear = own_end;
  Tick doubled = proposed_end;
  while (doubled - clear > 1) {
    const Tick mid = clear + (doubled - clear) / 2;
    if (doubles(mid)) {
      doubled = mid;
    } else {
      clear = mid;
    }
  }
  return clear;
}

// ============================================================================
// Main API
// ============================================================================

std::optional<NoteEvent> createNote(IHarmonyContext& harmony, const NoteOptions& opts) {
  return createNoteWithResult(harmony, opts).note;
}

std::optional<NoteEvent> createNoteAndAdd(MidiTrack& track, IHarmonyContext& harmony,
                                          const NoteOptions& opts) {
  auto result = createNoteWithResult(harmony, opts);
  if (result.note) {
    track.addNote(*result.note);
  }
  return result.note;
}

CreateNoteResult createNoteWithResult(IHarmonyContext& harmony, const NoteOptions& opts) {
  CreateNoteResult result;
  result.original_duration = opts.duration;

  // Determine the true original pitch (pre-adjustment)
  uint8_t true_original = (opts.original_pitch != 0) ? opts.original_pitch : opts.desired_pitch;

  // Working duration (may be shortened by chord boundary processing)
  Tick effective_duration = opts.duration;

  // Chord boundary processing (before collision check)
  ChordBoundaryInfo boundary_info;
  bool boundary_active = (opts.chord_boundary != ChordBoundaryPolicy::None);

  if (boundary_active) {
    boundary_info = harmony.analyzeChordBoundary(opts.desired_pitch, opts.start, opts.duration);

    // Only process if there's a boundary crossing with significant overlap
    if (boundary_info.boundary_tick > 0 && boundary_info.overlap_ticks >= kPassingToneOverlap) {
      switch (opts.chord_boundary) {
        case ChordBoundaryPolicy::ClipAtBoundary:
          // Always clip at boundary
          effective_duration = boundary_info.safe_duration;
          result.was_chord_clipped = true;
          break;

        case ChordBoundaryPolicy::ClipIfUnsafe:
          // Clip only for NonChordTone or AvoidNote
          if (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
              boundary_info.safety == CrossBoundarySafety::AvoidNote) {
            effective_duration = boundary_info.safe_duration;
            result.was_chord_clipped = true;
          }
          break;

        case ChordBoundaryPolicy::PreferSafe:
          // Don't clip yet - will be used in candidate ranking
          // Only clip as fallback after candidate selection
          break;

        case ChordBoundaryPolicy::None:
          break;
      }
    }
  }

  // NoCollisionCheck: skip safety check, just create the note
  if (opts.preference == PitchPreference::NoCollisionCheck) {
    // Safety net: fold into [range_low, range_high] by octaves (preserves the
    // pitch class, so a chord tone stays a chord tone). When no octave fits,
    // the note is refused: a chromatic clamp to the range edge would sound a
    // pitch the caller never verified (observed: C4 clamped to Bb2 under a
    // guitar ceiling of 46, a major 2nd against the bass).
    uint8_t final_pitch = opts.desired_pitch;
    if (opts.range_high > 0 && opts.range_low <= opts.range_high) {
      int folded = final_pitch;
      while (folded > opts.range_high && folded - 12 >= opts.range_low) folded -= 12;
      while (folded < opts.range_low && folded + 12 <= opts.range_high) folded += 12;
      if (folded < opts.range_low || folded > opts.range_high) {
        result.strategy_used = CollisionAvoidStrategy::Failed;
        return result;
      }
      final_pitch = static_cast<uint8_t>(folded);
    }

    NoteEvent event = buildNoteEvent(harmony, opts.start, effective_duration, final_pitch,
                                     opts.role, opts.source, opts.record_provenance, true_original);

    ProvenanceParams prov;
    prov.true_original = true_original;
    prov.desired_pitch = opts.desired_pitch;
    prov.final_pitch = final_pitch;
    prov.record_provenance = opts.record_provenance;
    prov.was_chord_clipped = result.was_chord_clipped;
    prov.original_duration = opts.duration;
    prov.final_duration = effective_duration;
    prov.next_degree = boundary_info.next_degree;
    recordProvenanceTransforms(event, prov);

#ifdef MIDISKETCH_NOTE_PROVENANCE
    // The fold above is the only pitch change this path can make; record it
    // so the note is never a silent mover in provenance forensics.
    if (final_pitch != opts.desired_pitch && opts.record_provenance) {
      event.addTransformStep(TransformStepType::RangeClamp, opts.desired_pitch, final_pitch,
                             static_cast<int8_t>(opts.range_low),
                             static_cast<int8_t>(opts.range_high));
    }
#endif

    finalizeResult(result, event, final_pitch, true_original, CollisionAvoidStrategy::None,
                   effective_duration, harmony, opts);
    return result;
  }

  // Check if desired pitch is within range AND safe (with effective duration)
  bool in_range = (opts.desired_pitch >= opts.range_low && opts.desired_pitch <= opts.range_high);
  bool is_safe = in_range && harmony.isConsonantWithOtherTracks(opts.desired_pitch, opts.start,
                                                                effective_duration, opts.role);

  // Chord: try shortening duration before changing pitch.
  // Preserves correct voicing even when Motif enters mid-sustain.
  if (opts.role == TrackRole::Chord && in_range && !is_safe) {
    Tick safe_end = harmony.getMaxSafeEnd(opts.start, opts.desired_pitch, opts.role,
                                          opts.start + effective_duration);
    Tick safe_dur = safe_end - opts.start;
    constexpr Tick kMinChordDuration = 480;  // Quarter note minimum
    if (safe_dur >= kMinChordDuration && safe_dur < effective_duration) {
      effective_duration = safe_dur;
      is_safe = harmony.isConsonantWithOtherTracks(opts.desired_pitch, opts.start,
                                                   effective_duration, opts.role);
    }
  }

  if (is_safe) {
    // PreferChordTones: even if desired pitch is collision-safe, force candidate
    // generation when it's not a chord tone.  This ensures Aux/Chord/Arpeggio
    // tracks always land on chord tones rather than passing through non-chord-tone
    // pitches that happen to be collision-free.
    if (is_safe && opts.preference == PitchPreference::PreferChordTones) {
      auto chord_tones = harmony.getChordTonesAt(opts.start);
      int pc = opts.desired_pitch % 12;
      bool is_chord_tone = false;
      for (int ct : chord_tones) {
        if (ct == pc) {
          is_chord_tone = true;
          break;
        }
      }
      if (!is_chord_tone) {
        is_safe = false;  // Force candidate generation
      }
    }

    // PreserveContour: even if desired pitch is safe, check for severe monotony
    // and try to find an alternative pitch to break the repetition.
    if (opts.preference == PitchPreference::PreserveContour && opts.prev_pitch > 0 &&
        opts.consecutive_same_count >= 4 && opts.desired_pitch == opts.prev_pitch) {
      // Desired pitch would continue monotony - try to find alternative
      is_safe = false;  // Force candidate generation
    }
    // PreserveContour: also check if desired pitch would cause a large leap from prev
    if (opts.preference == PitchPreference::PreserveContour && opts.prev_pitch > 0) {
      int leap = std::abs(static_cast<int>(opts.desired_pitch) - static_cast<int>(opts.prev_pitch));
      if (leap > 12) {
        // Large leap - try to find alternative
        is_safe = false;  // Force candidate generation
      }
    }
  }

  if (is_safe) {
    // For PreferSafe: check if this pitch needs boundary clip
    if (opts.chord_boundary == ChordBoundaryPolicy::PreferSafe && boundary_info.boundary_tick > 0 &&
        boundary_info.overlap_ticks >= kPassingToneOverlap &&
        (boundary_info.safety == CrossBoundarySafety::NonChordTone ||
         boundary_info.safety == CrossBoundarySafety::AvoidNote)) {
      // Pitch is collision-safe but not boundary-safe: clip as fallback
      effective_duration = boundary_info.safe_duration;
      result.was_chord_clipped = true;
    }

    NoteEvent event = buildNoteEvent(harmony, opts.start, effective_duration, opts.desired_pitch,
                                     opts.role, opts.source, opts.record_provenance, true_original);

    ProvenanceParams prov;
    prov.true_original = true_original;
    prov.desired_pitch = opts.desired_pitch;
    prov.final_pitch = opts.desired_pitch;
    prov.record_provenance = opts.record_provenance;
    prov.was_chord_clipped = result.was_chord_clipped;
    prov.original_duration = opts.duration;
    prov.final_duration = effective_duration;
    prov.next_degree = boundary_info.next_degree;
    recordProvenanceTransforms(event, prov);

    finalizeResult(result, event, opts.desired_pitch, true_original, CollisionAvoidStrategy::None,
                   effective_duration, harmony, opts);
    return result;
  }

  // SkipIfUnsafe: don't try to resolve, just skip
  if (opts.preference == PitchPreference::SkipIfUnsafe) {
    result.strategy_used = CollisionAvoidStrategy::Failed;
    return result;
  }

  // Get candidates and select the best one
  bool consider_boundary =
      (opts.chord_boundary == ChordBoundaryPolicy::PreferSafe && boundary_info.boundary_tick > 0 &&
       boundary_info.overlap_ticks >= kPassingToneOverlap);

  auto candidates = getSafePitchCandidates(
      harmony, opts.desired_pitch, opts.start, effective_duration, opts.role, opts.range_low,
      opts.range_high, opts.preference, 5, opts.prev_pitch, opts.consecutive_same_count);

  // Annotate candidates with cross-boundary safety for PreferSafe
  if (consider_boundary && !candidates.empty()) {
    for (auto& c : candidates) {
      auto c_boundary = harmony.analyzeChordBoundary(c.pitch, opts.start, opts.duration);
      c.cross_boundary_safety = c_boundary.safety;
      c.is_safe_across_boundary = isSafeBoundary(c_boundary.safety);
    }
    // Re-rank with boundary awareness and monotony avoidance
    rankCandidates(candidates, opts.preference, true, opts.prev_pitch, opts.consecutive_same_count);
  } else if (!candidates.empty() && opts.prev_pitch > 0 && opts.consecutive_same_count >= 3) {
    // Re-rank with monotony avoidance only (no boundary consideration)
    rankCandidates(candidates, opts.preference, false, opts.prev_pitch,
                   opts.consecutive_same_count);
  }

  // PreserveContour: filter out candidates that would cause large leaps from prev_pitch
  // This prevents collision avoidance from creating jarring melodic discontinuities.
  constexpr int kMaxLeapFromPrev = 12;  // 1 octave maximum
  if (opts.preference == PitchPreference::PreserveContour && opts.prev_pitch > 0 &&
      !candidates.empty()) {
    std::vector<PitchCandidate> leap_safe_candidates;
    for (const auto& c : candidates) {
      int leap_from_prev = std::abs(static_cast<int>(c.pitch) - static_cast<int>(opts.prev_pitch));
      if (leap_from_prev <= kMaxLeapFromPrev) {
        leap_safe_candidates.push_back(c);
      }
    }
    if (!leap_safe_candidates.empty()) {
      candidates = std::move(leap_safe_candidates);
    }
    // If no candidates within leap limit, fall through to use original candidates
    // (some leap is better than no note in most cases)
  }

  // PreserveContour: if monotony is severe (4+ consecutive), filter out prev_pitch entirely
  // and skip the note if no alternatives exist. This prevents long runs of repeated pitches.
  // Note: prev_pitch is the actual output pitch from the previous note, not the desired pitch.
  if (opts.preference == PitchPreference::PreserveContour && opts.prev_pitch > 0 &&
      opts.consecutive_same_count >= 4 && !candidates.empty()) {
    std::vector<PitchCandidate> different_pitch_candidates;
    for (const auto& c : candidates) {
      if (c.pitch != opts.prev_pitch) {
        different_pitch_candidates.push_back(c);
      }
    }
    if (!different_pitch_candidates.empty()) {
      candidates = std::move(different_pitch_candidates);
    } else {
      // All candidates resolve to prev_pitch - skip this note to break monotony
      result.strategy_used = CollisionAvoidStrategy::Failed;
      return result;
    }
  }

  if (candidates.empty()) {
    // No safe pitch found - try octave adjustments as last resort
    auto resolved = resolveWithOctaveFallback(harmony, opts, effective_duration);
    if (!resolved) {
      result.strategy_used = CollisionAvoidStrategy::Failed;
      return result;
    }

    uint8_t fallback_pitch = *resolved;

    // The chord-tone preferences hold through the fallback too: it folds by
    // octaves and then clamps, and a clamp does not preserve the pitch class.
    if (opts.preference == PitchPreference::PreferChordTones ||
        opts.preference == PitchPreference::PreferRootFifth) {
      auto chord_tones = harmony.getChordTonesAt(opts.start);
      int fallback_pc = fallback_pitch % 12;
      bool is_chord_tone =
          std::find(chord_tones.begin(), chord_tones.end(), fallback_pc) != chord_tones.end();
      if (!is_chord_tone) {
        result.strategy_used = CollisionAvoidStrategy::Failed;
        return result;
      }
    }

    NoteEvent event = buildNoteEvent(harmony, opts.start, effective_duration, fallback_pitch,
                                     opts.role, opts.source, opts.record_provenance, true_original);

    ProvenanceParams prov;
    prov.true_original = true_original;
    prov.desired_pitch = opts.desired_pitch;
    prov.final_pitch = fallback_pitch;
    prov.record_provenance = opts.record_provenance;
    prov.has_collision_avoid = true;
    prov.motion_adjust_target = fallback_pitch;  // Fallback: MotionAdjust covers full range
    prov.was_chord_clipped = result.was_chord_clipped;
    prov.original_duration = opts.duration;
    prov.final_duration = effective_duration;
    prov.next_degree = boundary_info.next_degree;
    recordProvenanceTransforms(event, prov);

    finalizeResult(result, event, fallback_pitch, true_original,
                   CollisionAvoidStrategy::ExhaustiveSearch, effective_duration, harmony, opts);
    return result;
  }

  // Use best candidate
  const PitchCandidate& best = candidates[0];

  // For PreferSafe: if best candidate is boundary-safe, use original duration
  Tick final_duration = effective_duration;
  if (opts.chord_boundary == ChordBoundaryPolicy::PreferSafe && best.is_safe_across_boundary) {
    final_duration = opts.duration;
    result.was_chord_clipped = false;  // Safe pitch found, no clip needed
  } else if (opts.chord_boundary == ChordBoundaryPolicy::PreferSafe &&
             !best.is_safe_across_boundary) {
    // Fallback: clip duration for boundary-unsafe candidate
    final_duration = boundary_info.safe_duration;
    result.was_chord_clipped = true;
  }

  NoteEvent event = buildNoteEvent(harmony, opts.start, final_duration, best.pitch, opts.role,
                                   opts.source, opts.record_provenance, true_original);

  ProvenanceParams prov;
  prov.true_original = true_original;
  prov.desired_pitch = opts.desired_pitch;
  prov.final_pitch = best.pitch;
  prov.record_provenance = opts.record_provenance;
  prov.has_collision_avoid = (best.pitch != opts.desired_pitch);
  prov.colliding_pitch = static_cast<int8_t>(best.colliding_pitch);
  prov.was_chord_clipped = result.was_chord_clipped;
  prov.original_duration = opts.duration;
  prov.final_duration = final_duration;
  prov.next_degree = boundary_info.next_degree;
  recordProvenanceTransforms(event, prov);

  finalizeResult(result, event, best.pitch, true_original, best.strategy, final_duration, harmony,
                 opts);

  return result;
}

// ============================================================================
// Drums/SE API
// ============================================================================

NoteEvent createNoteWithoutHarmony(Tick start, Tick duration, uint8_t pitch, uint8_t velocity) {
  return NoteEventBuilder::create(start, duration, pitch, velocity);
}

NoteEvent createNoteWithoutHarmonyAndAdd(MidiTrack& track, Tick start, Tick duration, uint8_t pitch,
                                         uint8_t velocity) {
  NoteEvent event = createNoteWithoutHarmony(start, duration, pitch, velocity);
  track.addNote(event);
  return event;
}

// ============================================================================
// Candidate-based API
// ============================================================================

std::vector<PitchCandidate> getSafePitchCandidates(const ICollisionDetector& harmony,
                                                   uint8_t desired_pitch, Tick start, Tick duration,
                                                   TrackRole role, uint8_t range_low,
                                                   uint8_t range_high, PitchPreference preference,
                                                   size_t max_candidates, uint8_t prev_pitch,
                                                   int consecutive_same_count) {
  std::vector<PitchCandidate> candidates;
  candidates.reserve(max_candidates * 2);  // May generate more, then trim

  auto chord_tones = harmony.getChordTonesAt(start);
  auto guide_pcs = getGuideTonePitchClasses(harmony.getChordDegreeAt(start));
  std::optional<CollisionInfo> desired_pitch_collision;

  auto getDesiredPitchCollision = [&]() -> const CollisionInfo& {
    if (!desired_pitch_collision) {
      desired_pitch_collision = harmony.getCollisionInfo(desired_pitch, start, duration, role);
    }
    return *desired_pitch_collision;
  };

  // Helper to add a candidate if safe
  auto tryAddCandidate = [&](uint8_t pitch, CollisionAvoidStrategy strategy) {
    if (pitch < range_low || pitch > range_high) return;
    // Skip duplicates: repeated pitches waste candidate slots (the list is
    // capped), squeezing out genuinely different alternatives.
    for (const auto& existing : candidates) {
      if (existing.pitch == pitch) return;
    }
    // Vocal melodies stay diatonic: the vocal pipeline snaps to scale BEFORE
    // collision resolution, so a chromatic candidate chosen here (interval
    // adjustment, doubling a chromatic accompaniment note, or a secondary
    // dominant chord tone) would leak through as a chromatic vocal note.
    if (role == TrackRole::Vocal && strategy != CollisionAvoidStrategy::None &&
        !isScaleTone(getPitchClass(pitch))) {
      return;
    }
    // Bass stays on chord tones: PreferRootFifth resolution must never land
    // on a 2nd/6th or a chromatic neighbor of the root. The bass defines the
    // harmony, so a resolved alternative is only valid if it is a tone of the
    // active chord (root/3rd/5th/7th in any octave).
    if (preference == PitchPreference::PreferRootFifth &&
        strategy != CollisionAvoidStrategy::None) {
      int cand_pc = getPitchClass(pitch);
      if (std::find(chord_tones.begin(), chord_tones.end(), cand_pc) == chord_tones.end()) {
        return;
      }
    }
    // A moved note lands in the key or the sounding chord: ranking cannot hold
    // this, since the only safe pitch in a narrow range wins by being alone.
    if (strategy != CollisionAvoidStrategy::None) {
      const int moved_pc = getPitchClass(pitch);
      if (!isScaleTone(moved_pc) &&
          std::find(chord_tones.begin(), chord_tones.end(), moved_pc) == chord_tones.end()) {
        return;
      }
    }
    if (!harmony.isConsonantWithOtherTracks(pitch, start, duration, role)) return;

    PitchCandidate candidate;
    candidate.pitch = pitch;
    candidate.strategy = strategy;
    candidate.interval_from_desired =
        static_cast<int8_t>(pitch) - static_cast<int8_t>(desired_pitch);

    // Musical attributes
    int pc = getPitchClass(pitch);
    candidate.is_chord_tone =
        std::find(chord_tones.begin(), chord_tones.end(), pc) != chord_tones.end();
    candidate.is_scale_tone = isScaleTone(pc);
    candidate.is_root_or_fifth = isRootOrFifth(pc, chord_tones);

    // Guide tone annotation (3rd/7th)
    candidate.is_guide_tone = std::find(guide_pcs.begin(), guide_pcs.end(), pc) != guide_pcs.end();

    // The doubling rule is a bass rule: it is what keeps the bass supporting the
    // lead rather than shadowing it an octave below, and no other role is voiced
    // against the vocal that way.
    if (preference == PitchPreference::PreferRootFifth) {
      candidate.doubles_vocal =
          doublesVocalPitchClass(harmony, pitch, start, duration, start + duration);
    }

    // Annotate cross-boundary safety for notes with meaningful duration
    if (duration >= 240) {  // TICK_EIGHTH
      auto binfo = harmony.analyzeChordBoundary(pitch, start, duration);
      candidate.cross_boundary_safety = binfo.safety;
      candidate.is_safe_across_boundary = isSafeBoundary(binfo.safety);
    }

    // Get collision info if there was a collision
    if (pitch != desired_pitch) {
      const auto& collision_info = getDesiredPitchCollision();
      if (collision_info.has_collision) {
        candidate.colliding_track = collision_info.colliding_track;
        candidate.colliding_pitch = collision_info.colliding_pitch;
      }
    }

    candidates.push_back(candidate);
  };

  // Strategy 1: Try desired pitch first (if safe, it's the best)
  if (harmony.isConsonantWithOtherTracks(desired_pitch, start, duration, role)) {
    tryAddCandidate(desired_pitch, CollisionAvoidStrategy::None);
    // Don't early-return for PreferChordTones/PreferRootFifth if the desired pitch
    // is not a chord tone — we need to generate chord-tone candidates instead.
    bool desired_is_chord_tone = false;
    int dpc = getPitchClass(desired_pitch);
    for (int ct : chord_tones) {
      if (ct == dpc) {
        desired_is_chord_tone = true;
        break;
      }
    }
    if (desired_is_chord_tone && candidates.size() >= max_candidates) {
      rankCandidates(candidates, preference);
      candidates.resize(max_candidates);
      return candidates;
    }
  }

  // Strategy 1.5: Try sounding pitches (doubling)
  // If another track is playing a pitch in range, we can safely double it.
  // This is especially important for Chord track when Motif has already placed notes.
  {
    auto sounding = harmony.getSoundingPitches(start, start + duration, role);
    for (uint8_t sounding_pitch : sounding) {
      if (sounding_pitch < range_low || sounding_pitch > range_high) continue;
      // Prefer pitches closer to desired
      // Vocal: allow up to 2 octaves for melodic flexibility (RhythmSync compatibility)
      // Other tracks: 1 octave limit for tighter voicing
      int dist = std::abs(static_cast<int>(sounding_pitch) - static_cast<int>(desired_pitch));
      int max_dist = (role == TrackRole::Vocal) ? 24 : 12;
      if (dist > max_dist) continue;
      tryAddCandidate(sounding_pitch, CollisionAvoidStrategy::ActualSounding);
    }
  }

  // Strategy 1.75: Scale-step neighbors of the desired pitch.
  // Generated BEFORE chord tones so the candidate cap cannot squeeze them
  // out: stepwise alternatives preserve the melodic line, and reference
  // vocal corpora prefer steps over chord-tone hops at every duration.
  // Skipped for PreferRootFifth (bass): a scale-step neighbor of the root
  // (e.g. E for an F root) is a non-chord tone on the downbeat, which the
  // bass role must never produce — chord tones in other octaves are the
  // correct alternatives there.
  if (preference != PitchPreference::PreferRootFifth) {
    for (int adj : {2, -2, 1, -1}) {
      int p = static_cast<int>(desired_pitch) + adj;
      if (p >= static_cast<int>(range_low) && p <= static_cast<int>(range_high) &&
          isScaleTone(getPitchClass(static_cast<uint8_t>(p)))) {
        tryAddCandidate(static_cast<uint8_t>(p), CollisionAvoidStrategy::ConsonantInterval);
      }
    }
  }

  // Strategy 2: Based on preference, try specific pitches.
  // For accompaniment, center the octave window on the legal range when the
  // desired pitch lies outside it (e.g. an arpeggio pattern far above a
  // vocal-pitch ceiling): octaves around an unreachable desired pitch would
  // yield zero candidates, leaving only exhaustive-search pitches near
  // range_high. Vocal keeps the window at the desired pitch: its candidates
  // must stay near the melodic line, not near the range edge.
  int octave = desired_pitch / 12;
  if (role != TrackRole::Vocal) {
    if (desired_pitch > range_high) {
      octave = range_high / 12;
    } else if (desired_pitch < range_low) {
      octave = range_low / 12;
    }
  }

  switch (preference) {
    case PitchPreference::PreferRootFifth:
      // Try root and 5th in nearby octaves
      if (!chord_tones.empty()) {
        int root = chord_tones[0];
        int fifth = chordFifthPitchClass(chord_tones);
        for (int oct_offset = -1; oct_offset <= 1; ++oct_offset) {
          int oct = octave + oct_offset;
          if (oct >= 0 && oct <= 10) {
            tryAddCandidate(static_cast<uint8_t>(oct * 12 + root),
                            CollisionAvoidStrategy::ChordTones);
            tryAddCandidate(static_cast<uint8_t>(oct * 12 + fifth),
                            CollisionAvoidStrategy::ChordTones);
          }
        }
      }
      break;

    case PitchPreference::PreferChordTones:
      // Try all chord tones in nearby octaves
      for (int ct : chord_tones) {
        for (int oct_offset = -1; oct_offset <= 1; ++oct_offset) {
          int oct = octave + oct_offset;
          if (oct >= 0 && oct <= 10) {
            tryAddCandidate(static_cast<uint8_t>(oct * 12 + ct),
                            CollisionAvoidStrategy::ChordTones);
          }
        }
      }
      break;

    case PitchPreference::PreserveContour:
      // When consecutive same pitches detected, prioritize different pitch class chord tones
      if (consecutive_same_count >= 2 && prev_pitch > 0 && !chord_tones.empty()) {
        int prev_pc = getPitchClass(prev_pitch);
        for (int ct : chord_tones) {
          if (ct == prev_pc) continue;  // Skip same pitch class as previous
          for (int oct_offset = 0; oct_offset <= 1; ++oct_offset) {
            // Try octaves near the desired pitch first, then expand
            for (int sign : {0, -1, 1}) {
              int oct = octave + sign + oct_offset * (sign >= 0 ? 1 : -1);
              if (oct < 0 || oct > 10) continue;
              uint8_t candidate_pitch = static_cast<uint8_t>(oct * 12 + ct);
              // Prefer candidates close to previous pitch for smooth contour
              int dist = std::abs(static_cast<int>(candidate_pitch) - static_cast<int>(prev_pitch));
              if (dist <= 7) {  // Within a 5th
                tryAddCandidate(candidate_pitch, CollisionAvoidStrategy::ChordTones);
              }
            }
          }
        }
      }
      // Try octave shifts (preserves pitch class)
      for (int oct_offset : {-1, 1, -2, 2}) {
        int pitch = desired_pitch + oct_offset * 12;
        if (pitch >= static_cast<int>(range_low) && pitch <= static_cast<int>(range_high)) {
          tryAddCandidate(static_cast<uint8_t>(pitch), CollisionAvoidStrategy::ActualSounding);
        }
      }
      // Then try chord tones
      for (int ct : chord_tones) {
        for (int oct_offset = -1; oct_offset <= 1; ++oct_offset) {
          int oct = octave + oct_offset;
          if (oct >= 0 && oct <= 10) {
            tryAddCandidate(static_cast<uint8_t>(oct * 12 + ct),
                            CollisionAvoidStrategy::ChordTones);
          }
        }
      }
      break;

    default:
      // Default strategy: chord tones first
      for (int ct : chord_tones) {
        for (int oct_offset = -1; oct_offset <= 1; ++oct_offset) {
          int oct = octave + oct_offset;
          if (oct >= 0 && oct <= 10) {
            tryAddCandidate(static_cast<uint8_t>(oct * 12 + ct),
                            CollisionAvoidStrategy::ChordTones);
          }
        }
      }
      break;
  }

  // Strategy 3: Consonant interval adjustments
  // Steps first: when the candidate cap cuts this list short, near-desired
  // adjustments must survive (collision avoidance should minimally perturb).
  static const int kConsonantIntervals[] = {2, -2, 1, -1, 3, -3, 4, -4, 5, -5, 7, -7, 12, -12};
  for (int adj : kConsonantIntervals) {
    int pitch = static_cast<int>(desired_pitch) + adj;
    if (pitch >= static_cast<int>(range_low) && pitch <= static_cast<int>(range_high)) {
      tryAddCandidate(static_cast<uint8_t>(pitch), CollisionAvoidStrategy::ConsonantInterval);
    }
    if (candidates.size() >= max_candidates * 2) break;  // Enough candidates
  }

  // Strategy 4: Exhaustive search (only if still need candidates)
  if (candidates.size() < max_candidates) {
    for (int dist = 1; dist <= 24 && candidates.size() < max_candidates * 2; ++dist) {
      for (int sign : {-1, 1}) {
        int pitch = static_cast<int>(desired_pitch) + sign * dist;
        if (pitch >= static_cast<int>(range_low) && pitch <= static_cast<int>(range_high)) {
          tryAddCandidate(static_cast<uint8_t>(pitch), CollisionAvoidStrategy::ExhaustiveSearch);
        }
      }
    }
  }

  // Strategy 5: Vocal diversity fallback
  // In RhythmSync, Vocal can get stuck on one pitch because Motif occupies
  // nearby pitches. Add octave-separated chord tones, but route them through
  // the same consonance/provenance path as every other candidate. In
  // particular, a wide M7/m9 is not automatically safe merely because its
  // absolute distance is large.
  if (role == TrackRole::Vocal && candidates.size() <= 2) {
    // Check if all current candidates are the same pitch
    bool all_same_pitch = true;
    if (!candidates.empty()) {
      uint8_t first_pitch = candidates[0].pitch;
      for (const auto& c : candidates) {
        if (c.pitch != first_pitch) {
          all_same_pitch = false;
          break;
        }
      }
    }

    if (all_same_pitch || candidates.size() <= 1) {
      // Add chord tones at octave distance from desired_pitch
      // These are more likely to be safe even in RhythmSync
      const auto sounding = harmony.getSoundingPitches(start, start + duration, role);
      for (int ct : chord_tones) {
        for (int oct_offset : {-2, 2, -1, 1}) {  // Try further octaves first
          int oct = octave + oct_offset;
          if (oct < 0 || oct > 10) continue;
          uint8_t candidate_pitch = static_cast<uint8_t>(oct * 12 + ct);
          if (candidate_pitch < range_low || candidate_pitch > range_high) continue;

          // Check that this pitch is at least an octave away from any sounding note
          bool octave_safe = true;
          for (uint8_t sp : sounding) {
            int dist = std::abs(static_cast<int>(candidate_pitch) - static_cast<int>(sp));
            if (dist > 0 && dist < 10) {  // Too close (less than minor 7th)
              octave_safe = false;
              break;
            }
          }

          if (octave_safe) {
            tryAddCandidate(candidate_pitch, CollisionAvoidStrategy::ExhaustiveSearch);
          }
        }
      }
    }
  }

  // PreferChordTones / PreferRootFifth: chord tones only, with no fallback.
  //
  // These two preferences are a hard contract, not a ranking hint: they exist so
  // the chord bed and the bass state the harmony the rest of the song is voiced
  // against. Falling back to the unfiltered list when no chord tone fits let a
  // non-chord tone be held for a whole bar against the chord it contradicts.
  // Returning nothing is the correct answer -- both callers already handle it,
  // by shortening the note or by leaving the voice to the minimum-voice fill.
  if (preference == PitchPreference::PreferChordTones ||
      preference == PitchPreference::PreferRootFifth) {
    std::vector<PitchCandidate> chord_tone_candidates;
    for (const auto& c : candidates) {
      if (c.is_chord_tone) {
        chord_tone_candidates.push_back(c);
      }
    }
    candidates = std::move(chord_tone_candidates);
  }

  // PreserveContour: filter out candidates with large leaps (>12 semitones)
  // This prevents Motif from making extreme jumps that break melodic contour.
  if (preference == PitchPreference::PreserveContour && !candidates.empty()) {
    constexpr int kMaxContourLeap = 12;  // 1 octave maximum
    std::vector<PitchCandidate> contour_safe_candidates;
    for (const auto& c : candidates) {
      if (std::abs(c.interval_from_desired) <= kMaxContourLeap) {
        contour_safe_candidates.push_back(c);
      }
    }
    // Only use filtered list if we have candidates within the leap limit
    if (!contour_safe_candidates.empty()) {
      candidates = std::move(contour_safe_candidates);
    }
    // If all candidates exceed the leap limit, the caller should skip the note
    // by checking if the returned candidate has a large interval
  }

  // Rank and trim (consider boundary if notes are long enough)
  bool has_boundary = (duration >= 240);
  rankCandidates(candidates, preference, has_boundary, prev_pitch, consecutive_same_count);
  if (candidates.size() > max_candidates) {
    candidates.resize(max_candidates);
  }

  return candidates;
}

// ============================================================================
// Musical candidate selection
// ============================================================================

// Section-type weight multipliers for 5-dimensional scoring.
// Rows: SectionType enum (Intro=0, A=1, B=2, Chorus=3, Bridge=4, Interlude=5, Outro=6, ...)
// Columns: Melodic, Harmonic, Contour, Tessitura, Intent
struct SectionWeights {
  float melodic;    // Dimension 1
  float harmonic;   // Dimension 2
  float contour;    // Dimension 3
  float tessitura;  // Dimension 4
  float intent;     // Dimension 5
};

static const SectionWeights kSectionWeightTable[] = {
    // Intro:      balanced
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    // A (Verse):  baseline reference
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    // B (Pre-chorus): non-chord tones permitted, contour emphasized, wider range
    {1.0f, 0.8f, 1.2f, 0.8f, 1.0f},
    // Chorus:     harmonic stability, relax intent constraint
    {1.0f, 1.2f, 1.0f, 1.0f, 0.8f},
    // Bridge:     exploratory - relax all constraints
    {0.8f, 0.7f, 0.8f, 0.5f, 1.0f},
    // Interlude:  balanced
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    // Outro:      stable, converge range
    {1.0f, 1.1f, 1.0f, 1.2f, 1.0f},
    // Chant:      balanced
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    // MixBreak:   balanced
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    // Drop:       balanced
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
};

static const SectionWeights& getSectionWeights(int8_t section_type_int) {
  if (section_type_int < 0 ||
      section_type_int >=
          static_cast<int8_t>(sizeof(kSectionWeightTable) / sizeof(kSectionWeightTable[0]))) {
    return kSectionWeightTable[1];  // Default: A (verse) baseline
  }
  return kSectionWeightTable[section_type_int];
}

uint8_t selectBestCandidate(const std::vector<PitchCandidate>& candidates, uint8_t fallback_pitch,
                            const PitchSelectionHints& hints) {
  if (candidates.empty()) {
    return fallback_pitch;
  }

  // No melodic context: return first candidate (already ranked by rankCandidates)
  if (hints.prev_pitch < 0) {
    return candidates[0].pitch;
  }

  // Get section-specific weight multipliers
  const SectionWeights& sw = getSectionWeights(hints.section_type);

  // 5-dimensional musical scoring
  int best_index = 0;
  float best_score = -1e9f;

  // Determine rhythm-interval category from note_duration
  // Short: < half beat (240), Long: >= 1 beat (480), Medium: in between
  enum class DurationCat { Short, Medium, Long };
  DurationCat dur_cat = DurationCat::Medium;
  if (hints.note_duration > 0) {
    if (hints.note_duration < 240) {
      dur_cat = DurationCat::Short;
    } else if (hints.note_duration >= 480) {
      dur_cat = DurationCat::Long;
    }
  }

  for (size_t i = 0; i < candidates.size(); ++i) {
    const auto& c = candidates[i];
    float score = 0.0f;

    int interval = static_cast<int>(c.pitch) - hints.prev_pitch;
    int abs_interval = std::abs(interval);

    // === Dimension 1: Melodic continuity (max 35) ===
    // Reference vocal corpora prefer stepwise motion at every duration (step
    // ratio 0.20-0.64 vs small-leap ratio <= 0.20 across all categories).
    // Steps outrank 3rds even after long notes; fast notes are nearly always
    // conjunct (reference run conjunct ratio 0.75+).
    float melodic_score = 0.0f;
    switch (dur_cat) {
      case DurationCat::Short:
        if (abs_interval == 0)
          melodic_score = 33.0f;
        else if (abs_interval <= 2)
          melodic_score = 35.0f;
        else if (abs_interval <= 4)
          melodic_score = 10.0f;
        else if (abs_interval <= 7)
          melodic_score = 2.0f;
        else
          melodic_score = -1.5f * abs_interval;
        break;
      case DurationCat::Long:
        if (abs_interval == 0)
          melodic_score = 18.0f;
        else if (abs_interval <= 2)
          melodic_score = 30.0f;
        else if (abs_interval <= 4)
          melodic_score = 22.0f;
        else if (abs_interval <= 7)
          melodic_score = 15.0f;
        else if (abs_interval <= 12)
          melodic_score = 8.0f;
        else
          melodic_score = -1.0f * abs_interval;
        break;
      case DurationCat::Medium:
        if (abs_interval == 0)
          melodic_score = 25.0f;
        else if (abs_interval <= 2)
          melodic_score = 30.0f;
        else if (abs_interval <= 4)
          melodic_score = 18.0f;
        else if (abs_interval <= 7)
          melodic_score = 8.0f;
        else
          melodic_score = -1.0f * abs_interval;
        break;
    }

    // === Consecutive same pitch penalty ===
    // Music theory: 1-2 consecutive same notes = OK (rhythmic figure)
    //               3 consecutive = moderate penalty
    //               4+ consecutive = strong penalty (monotonous, must avoid)
    if (abs_interval == 0 && hints.same_pitch_streak > 0) {
      if (hints.same_pitch_streak >= 3) {
        melodic_score -= 60.0f;  // 4th+ note: very strong penalty (force movement)
      } else if (hints.same_pitch_streak >= 2) {
        melodic_score -= 40.0f;  // 3rd note: strong penalty
      } else if (hints.same_pitch_streak >= 1) {
        melodic_score -= 15.0f;  // 2nd note: moderate penalty
      }
    }

    int interval_class = abs_interval % 12;
    if (abs_interval >= 10 && (interval_class == 1 || interval_class == 11)) {
      melodic_score -= 80.0f;
    }

    score += melodic_score * sw.melodic;

    // === Dimension 2: Harmonic stability (max 20) ===
    // Chord/scale gap kept moderate: a wide gap made chord tones a 3rd away
    // systematically outrank scale-tone steps, turning melodies into
    // chord-tone hopping. Downbeat anchoring is enforced separately.
    {
      float harmonic_score = 0.0f;
      if (c.is_chord_tone) {
        harmonic_score += 16.0f;
        if (c.is_root_or_fifth) harmonic_score += 4.0f;
      } else if (c.is_scale_tone) {
        harmonic_score += 12.0f;
      }
      score += harmonic_score * sw.harmonic;
    }

    // === Phrase position anchoring (max 8) ===
    // Pop music principle: phrase starts anchor on root/5th, phrase ends resolve.
    if (hints.phrase_position >= 0.0f) {
      if (hints.phrase_position < 0.15f && c.is_root_or_fifth) {
        score += 5.0f;  // Phrase start: anchor on root/5th
      }
      if (hints.phrase_position > 0.85f) {
        if (c.is_root_or_fifth)
          score += 8.0f;  // Phrase end: resolve to root/5th
        else if (c.is_chord_tone)
          score += 3.0f;  // Phrase end: chord tone OK
      }

      // Sub-phrase mid-point anchoring (development → climax boundary)
      if (hints.sub_phrase_index >= 0) {
        // Sub-phrase 1 (development): breathing point at 0.45-0.55
        if (hints.sub_phrase_index == 1 && hints.phrase_position >= 0.45f &&
            hints.phrase_position <= 0.55f) {
          if (c.is_chord_tone) score += 3.0f;  // Mid-phrase chord tone anchor
        }
      }
    }

    // === Dimension 3: Contour preservation (max 20) ===
    {
      float contour_score = 0.0f;
      if (hints.contour_direction != 0) {
        bool moving_in_preferred_direction = (hints.contour_direction > 0 && interval > 0) ||
                                             (hints.contour_direction < 0 && interval < 0);
        if (moving_in_preferred_direction) {
          contour_score = 20.0f;
        } else if (interval != 0) {
          contour_score = -10.0f;
        }
      }
      score += contour_score * sw.contour;
    }

    // === Dimension 4: Tessitura gravity (max 10) ===
    {
      int dist_from_center = std::abs(static_cast<int>(c.pitch) - hints.tessitura_center);
      float gravity = 10.0f - std::min(static_cast<float>(dist_from_center), 10.0f);
      score += gravity * sw.tessitura;
    }

    // === Dimension 5: Intent proximity (max ~15) ===
    score += (-std::abs(c.interval_from_desired) * 3.0f) * sw.intent;

    if (score > best_score) {
      best_score = score;
      best_index = static_cast<int>(i);
    }
  }

  return candidates[static_cast<size_t>(best_index)].pitch;
}

// ============================================================================
// Boundary safety annotation
// ============================================================================

void annotateBoundarySafety(std::vector<PitchCandidate>& candidates,
                            const ICollisionDetector& harmony, Tick start, Tick duration) {
  for (auto& c : candidates) {
    auto info = harmony.analyzeChordBoundary(c.pitch, start, duration);
    c.cross_boundary_safety = info.safety;
    c.is_safe_across_boundary = isSafeBoundary(info.safety);
  }
}

}  // namespace midisketch
