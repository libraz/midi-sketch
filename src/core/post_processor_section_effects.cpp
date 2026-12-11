/**
 * @file post_processor_section_effects.cpp
 * @brief PostProcessor section transition and exit pattern methods.
 *
 * Contains: applyExitFadeout, applyExitCutOff,
 * applyExitSustain, applyExitPattern, applyAllExitPatterns,
 * applyChorusDrop,
 * applyRitDecrescendo, applyEnhancedFinalHit.
 */

#include <algorithm>
#include <functional>

#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/i_chord_lookup.h"
#include "core/i_collision_detector.h"
#include "core/i_harmony_context.h"
#include "core/note_creator.h"
#include "core/note_source.h"
#include "core/pitch_utils.h"
#include "core/post_processor.h"
#include "core/timing_constants.h"
#include "core/velocity_constants.h"
#include "core/velocity_helper.h"
#include "track/accompaniment_ceiling.h"
#include "track/drums/drum_constants.h"

namespace midisketch {

// ============================================================================
// ExitPattern Helper Functions
// ============================================================================

namespace {

/// Roles whose notes must not come to sound the vocal's own pitch.
bool avoidsVocalUnison(TrackRole role) {
  return role == TrackRole::Chord || role == TrackRole::Motif || role == TrackRole::Arpeggio ||
         role == TrackRole::Guitar || role == TrackRole::Bass;
}

/// Pull an extension's end back to just before the vocal first sounds the note's
/// pitch inside it. The note's own length is kept: only the stretch is limited.
Tick clampExtensionBeforeVocalUnison(const IHarmonyContext* harmony, TrackRole role, uint8_t pitch,
                                     Tick start, Tick original_end, Tick proposed_end) {
  if (harmony == nullptr || !avoidsVocalUnison(role) || proposed_end <= original_end) {
    return proposed_end;
  }
  if (!vocalSoundsPitch(*harmony, pitch, start, proposed_end)) {
    return proposed_end;
  }
  // Smallest end whose window [start, end) reaches the vocal's unison.
  Tick low = original_end;
  Tick high = proposed_end;
  while (low < high) {
    const Tick mid = low + (high - low) / 2;
    if (vocalSoundsPitch(*harmony, pitch, start, mid)) {
      high = mid;
    } else {
      low = mid + 1;
    }
  }
  return std::max(original_end, high - 1);
}

}  // namespace

void PostProcessor::applyExitFadeout(std::vector<NoteEvent>& notes, Tick section_end,
                                     uint8_t section_bars) {
  // Velocity gradually decreases in last 2 bars (1.0 -> 0.4)
  uint8_t fade_bars = std::min(section_bars, static_cast<uint8_t>(2));
  Tick fade_start = section_end - fade_bars * TICKS_PER_BAR;
  Tick fade_duration = section_end - fade_start;
  if (fade_duration == 0) return;

  constexpr float kFadeStartMult = 1.0f;
  constexpr float kFadeEndMult = 0.4f;

  for (auto& note : notes) {
    if (note.start_tick >= fade_start && note.start_tick < section_end) {
      float progress =
          static_cast<float>(note.start_tick - fade_start) / static_cast<float>(fade_duration);
      float multiplier = kFadeStartMult + (kFadeEndMult - kFadeStartMult) * progress;
      int new_vel = static_cast<int>(note.velocity * multiplier);
      uint8_t clamped_vel = vel::clamp(new_vel);
#ifdef MIDISKETCH_NOTE_PROVENANCE
      if (clamped_vel != note.velocity) {
        note.addTransformStep(TransformStepType::PostProcessVelocity, note.velocity, clamped_vel, 0,
                              0);
      }
#endif
      note.velocity = clamped_vel;
    }
  }
}

void PostProcessor::applyExitCutOff(std::vector<NoteEvent>& notes, Tick section_start,
                                    Tick section_end) {
  // Truncate notes that extend beyond (section_end - TICKS_PER_BEAT)
  // and remove notes that start in the last beat
  Tick cutoff_point = section_end - TICKS_PER_BEAT;

  // Remove notes starting after cutoff within this section
  notes.erase(std::remove_if(notes.begin(), notes.end(),
                             [section_start, section_end, cutoff_point](const NoteEvent& note) {
                               return note.start_tick >= cutoff_point &&
                                      note.start_tick < section_end &&
                                      note.start_tick >= section_start;
                             }),
              notes.end());

  // Truncate notes that extend past the cutoff
  for (auto& note : notes) {
    if (note.start_tick >= section_start && note.start_tick < cutoff_point) {
      Tick note_end = note.start_tick + note.duration;
      if (note_end > cutoff_point) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        note.addTransformStep(TransformStepType::PostProcessDuration, 0, 0, -1, 0);
#endif
        note.duration = cutoff_point - note.start_tick;
      }
    }
  }
}

void PostProcessor::applyExitSustain(std::vector<NoteEvent>& notes, Tick section_start,
                                     Tick section_end, const IChordLookup* chord_lookup,
                                     const IHarmonyContext* harmony, TrackRole track_role) {
  // Extend duration of notes in the last bar to reach section boundary,
  // but cap each note's extension at the start of the next chord to prevent overlaps
  Tick last_bar_start = section_end - TICKS_PER_BAR;

  // Collect notes in the last bar
  std::vector<NoteEvent*> last_bar_notes;
  for (auto& note : notes) {
    if (note.start_tick >= last_bar_start && note.start_tick < section_end &&
        note.start_tick >= section_start) {
      last_bar_notes.push_back(&note);
    }
  }

  if (last_bar_notes.empty()) return;

  // Sort by start_tick. stable_sort keeps the original order for simultaneous
  // notes so the result is deterministic across platforms.
  std::stable_sort(
      last_bar_notes.begin(), last_bar_notes.end(),
      [](const NoteEvent* a, const NoteEvent* b) { return a->start_tick < b->start_tick; });

  // Collect unique start_ticks (sorted)
  std::vector<Tick> unique_starts;
  for (const auto* note : last_bar_notes) {
    if (unique_starts.empty() || unique_starts.back() != note->start_tick) {
      unique_starts.push_back(note->start_tick);
    }
  }

  // Extend each note, capping at the next onset that is not a later voice of
  // this note's own strum: voices raked kStringRakeTicks apart are one attack.
  for (auto* note : last_bar_notes) {
    Tick max_end = section_end;
    Tick attack = note->start_tick;
    for (Tick start : unique_starts) {
      if (start <= note->start_tick) continue;
      if (start == attack + kStringRakeTicks) {
        attack = start;
        continue;
      }
      max_end = start;
      break;
    }
    if (max_end > note->start_tick) {
      Tick new_duration = max_end - note->start_tick;
      // Respect chord boundaries when extending
      if (chord_lookup != nullptr) {
        auto info = chord_lookup->analyzeChordBoundary(note->note, note->start_tick, new_duration);
        if (info.boundary_tick > 0 &&
            (info.safety == CrossBoundarySafety::NonChordTone ||
             info.safety == CrossBoundarySafety::AvoidNote) &&
            info.safe_duration >= TICK_SIXTEENTH) {
          new_duration = info.safe_duration;
        }
      }
      // Inter-track collision check: limit extension to avoid dissonance with other tracks
      if (harmony != nullptr) {
        Tick safe_end = harmony->getMaxSafeEnd(note->start_tick, note->note, track_role,
                                               note->start_tick + new_duration);
        if (safe_end > note->start_tick) {
          new_duration = safe_end - note->start_tick;
        }
      }
      new_duration = clampExtensionBeforeVocalUnison(
                         harmony, track_role, note->note, note->start_tick,
                         note->start_tick + note->duration, note->start_tick + new_duration) -
                     note->start_tick;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      if (new_duration != note->duration) {
        note->addTransformStep(TransformStepType::PostProcessDuration, 0, 0, 1, 0);
      }
#endif
      note->duration = new_duration;
    }
  }
}

// ============================================================================
// ExitPattern Implementation
// ============================================================================

void PostProcessor::applyExitPattern(MidiTrack& track, const Section& section,
                                     IHarmonyContext* harmony, TrackRole track_role) {
  if (section.exit_pattern == ExitPattern::None) {
    return;
  }

  auto& notes = track.notes();
  if (notes.empty()) return;

  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;

  switch (section.exit_pattern) {
    case ExitPattern::Fadeout:
      // An ending bar is approached by the ritardando's decrescendo alone.
      if (!hasEndingBar(section)) applyExitFadeout(notes, section_end, section.bars);
      break;
    case ExitPattern::FinalHit:
      // The hit is the rhythm section's and the chord's: applyEnhancedFinalHit.
      break;
    case ExitPattern::CutOff:
      applyExitCutOff(notes, section_start, section_end);
      break;
    case ExitPattern::Sustain:
      applyExitSustain(notes, section_start, section_end, harmony, harmony, track_role);
      break;
    case ExitPattern::None:
      break;
  }
}

void PostProcessor::applyAllExitPatterns(std::vector<MidiTrack*>& tracks,
                                         const std::vector<Section>& sections,
                                         IHarmonyContext* harmony) {
  std::vector<TrackRole> empty_roles;
  applyAllExitPatterns(tracks, empty_roles, sections, false, harmony);
}

void PostProcessor::applyAllExitPatterns(std::vector<MidiTrack*>& tracks,
                                         const std::vector<TrackRole>& roles,
                                         const std::vector<Section>& sections, bool vocal_supplied,
                                         IHarmonyContext* harmony) {
  for (const auto& section : sections) {
    if (section.exit_pattern == ExitPattern::None) {
      continue;
    }

    for (size_t i = 0; i < tracks.size(); ++i) {
      if (tracks[i] != nullptr) {
        if (i < roles.size()) {
          // The vocal owns its section-end sustain (applySectionEndSustain), which
          // keeps the breath before the next section; stretching its last bar here
          // runs it into the next downbeat. Entry patterns skip it the same way.
          if (roles[i] == TrackRole::Vocal && section.exit_pattern == ExitPattern::Sustain) {
            continue;
          }
          // A supplied vocal is the caller's to the tick; only a fade shapes its level.
          if (roles[i] == TrackRole::Vocal && vocal_supplied &&
              section.exit_pattern == ExitPattern::CutOff) {
            continue;
          }
          applyExitPattern(*tracks[i], section, harmony, roles[i]);
        } else {
          // No real role available for this track. Do NOT pretend TrackRole::Vocal:
          // that would apply wrong dissonance rules in getMaxSafeEnd for Sustain
          // exit patterns (a non-vocal note checked as if it were vocal, excluding
          // the wrong track). Skip the harmony-dependent inter-track collision check
          // instead by passing no harmony context for this track.
          applyExitPattern(*tracks[i], section, nullptr, TrackRole::Vocal);
        }
      }
    }
  }
}

// ============================================================================
// Chorus Drop Implementation
// ============================================================================

void PostProcessor::applyChorusDrop(std::vector<MidiTrack*>& tracks,
                                    const std::vector<Section>& sections, MidiTrack* drum_track,
                                    ChorusDropStyle default_style) {
  constexpr uint8_t CRASH_NOTE = 49;  // Crash cymbal
  constexpr uint8_t CRASH_VEL = 110;  // Strong crash velocity

  // Find B sections followed by Chorus (or MixBreak/Drop sections that can also have drops)
  for (size_t idx = 0; idx + 1 < sections.size(); ++idx) {
    const Section& section = sections[idx];
    const Section& next_section = sections[idx + 1];

    // Only process sections before Chorus that could have a drop
    // (B sections, MixBreak, or any section with explicit drop_style)
    bool is_pre_chorus = (section.type == SectionType::B || section.type == SectionType::MixBreak ||
                          section.type == SectionType::Interlude) &&
                         next_section.type == SectionType::Chorus;

    // Use per-section drop_style if set, otherwise use default_style for B sections
    ChorusDropStyle style = section.drop_style;
    if (style == ChorusDropStyle::None) {
      // Fall back to default_style only for B sections before Chorus
      if (section.type == SectionType::B && next_section.type == SectionType::Chorus) {
        style = default_style;
      } else if (!is_pre_chorus) {
        continue;  // Skip sections without explicit drop_style that aren't B->Chorus
      }
    }

    // Skip if still None after fallback
    if (style == ChorusDropStyle::None || style == ChorusDropStyle::Continuous) {
      continue;
    }

    // Brief leaves the drum pulse intact and trims only backing tracks for the
    // last half-beat. Existing drop styles retain their one-beat zone.
    Tick section_end_tick = section.endTick();
    const Tick drop_duration =
        style == ChorusDropStyle::Brief ? TICKS_PER_BEAT / 2 : TICKS_PER_BEAT;
    Tick drop_start_tick = section_end_tick - drop_duration;
    Tick next_section_start_tick = next_section.start_tick;

    // Truncate melodic tracks in the drop zone
    for (MidiTrack* track : tracks) {
      if (track == nullptr) continue;

      auto& notes = track->notes();

      // Remove notes that start in the drop zone
      notes.erase(std::remove_if(notes.begin(), notes.end(),
                                 [drop_start_tick, section_end_tick](const NoteEvent& note) {
                                   return note.start_tick >= drop_start_tick &&
                                          note.start_tick < section_end_tick;
                                 }),
                  notes.end());

      // Truncate notes that extend into the drop zone
      for (auto& note : notes) {
        Tick note_end = note.start_tick + note.duration;
        if (note.start_tick < drop_start_tick && note_end > drop_start_tick) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          note.addTransformStep(TransformStepType::PostProcessDuration, 0, 0, -1, 0);
#endif
          note.duration = drop_start_tick - note.start_tick;
        }
      }
    }

    // Dramatic/DrumHit: also erase the drum notes of the drop zone, fills included
    //
    // A crash in the last sixteenth of the zone is noted before the cut. The kit
    // writes the chorus entry accent only when no crash is already sounding
    // within a sixteenth of the downbeat, so a crash there is the reason the
    // entry was left unwritten -- it is the arrival marker, played slightly
    // ahead of the beat, and not a note of the build. Silencing it without
    // putting one back leaves the chorus arriving unannounced.
    bool displaced_entry_crash = false;
    uint8_t displaced_entry_crash_vel = 0;
    if (style == ChorusDropStyle::Dramatic || style == ChorusDropStyle::DrumHit) {
      if (drum_track != nullptr && !drum_track->empty()) {
        auto& drum_notes = drum_track->notes();
        const Tick entry_anticipation_start = next_section_start_tick - TICK_SIXTEENTH;
        for (const NoteEvent& note : drum_notes) {
          if (note.note != CRASH_NOTE) continue;
          if (note.start_tick < entry_anticipation_start || note.start_tick >= section_end_tick) {
            continue;
          }
          displaced_entry_crash = true;
          displaced_entry_crash_vel = std::max(displaced_entry_crash_vel, note.velocity);
        }
        // Remove drum notes in drop zone (fill should be added separately)
        drum_notes.erase(std::remove_if(drum_notes.begin(), drum_notes.end(),
                                        [drop_start_tick, section_end_tick](const NoteEvent& note) {
                                          return note.start_tick >= drop_start_tick &&
                                                 note.start_tick < section_end_tick;
                                        }),
                         drum_notes.end());
      }
    }

    // Mark the next section's entry with a crash. DrumHit asks for one whether
    // or not the kit wrote anything, at its own strong level; the other styles
    // only restore the one the cut above took away, at the level the kit gave
    // it, so a drop that removed nothing still adds nothing.
    const bool mark_entry = (style == ChorusDropStyle::DrumHit) || displaced_entry_crash;
    if (mark_entry && drum_track != nullptr) {
      auto& drum_notes = drum_track->notes();
      // Check if crash already exists at next section start
      bool has_crash = false;
      for (const auto& note : drum_notes) {
        if (note.start_tick == next_section_start_tick && note.note == CRASH_NOTE) {
          has_crash = true;
          break;
        }
      }
      // Add crash cymbal at next section entry
      if (!has_crash) {
        NoteEvent crash;
        crash.start_tick = next_section_start_tick;
        crash.duration = TICKS_PER_BEAT;
        crash.note = CRASH_NOTE;
        crash.velocity =
            (style == ChorusDropStyle::DrumHit) ? CRASH_VEL : displaced_entry_crash_vel;
#ifdef MIDISKETCH_NOTE_PROVENANCE
        crash.prov_chord_degree = -1;
        crash.prov_lookup_tick = next_section_start_tick;
        crash.prov_source = static_cast<uint8_t>(NoteSource::PostProcess);
        crash.prov_original_pitch = CRASH_NOTE;
#endif
        drum_notes.push_back(crash);
      }
    }
  }
}

// ============================================================================
// Ritardando Implementation
// ============================================================================

namespace {}  // namespace

void PostProcessor::applyRitDecrescendo(std::vector<MidiTrack*>& tracks,
                                        const std::vector<Section>& sections) {
  for (const Section& section : sections) {
    const uint8_t rit_bars = endingRitBars(section);
    if (rit_bars == 0) continue;

    Tick section_end_tick = section.endTick();
    Tick rit_start_tick = section_end_tick - rit_bars * TICKS_PER_BAR;
    Tick rit_duration = section_end_tick - rit_start_tick;
    // The slope stops at the downbeat before the ending bar; the arrival holds it.
    const Tick hold_tick = section_end_tick - 2 * TICKS_PER_BAR;

    for (MidiTrack* track : tracks) {
      if (track == nullptr) continue;

      for (auto& note : track->notes()) {
        if (note.start_tick >= rit_start_tick && note.start_tick < section_end_tick) {
          const Tick at = std::min(note.start_tick, hold_tick);
          float progress =
              static_cast<float>(at - rit_start_tick) / static_cast<float>(rit_duration);

          // Velocity decrescendo: 1.0 -> 0.75 (25% softer at the end)
          float velocity_mult = 1.0f - progress * 0.25f;
          int new_vel = static_cast<int>(note.velocity * velocity_mult);
          // The shared pitched floor, never lifting a note that was already below it.
          uint8_t clamped_vel = vel::clamp(
              new_vel, std::min<int>(velocity::kPitchedVelocityFloor, note.velocity), 127);
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (clamped_vel != note.velocity) {
            note.addTransformStep(TransformStepType::PostProcessVelocity, note.velocity,
                                  clamped_vel, 2, 0);
          }
#endif
          note.velocity = clamped_vel;
        }
      }
    }
  }
}

// ============================================================================
// Enhanced FinalHit Implementation
// ============================================================================

void PostProcessor::applyEnhancedFinalHit(MidiTrack* bass_track, MidiTrack* drum_track,
                                          MidiTrack* chord_track, const Section& section,
                                          IHarmonyContext& harmony,
                                          const std::function<Tick(Tick)>& rhythm_grid) {
  if (section.exit_pattern != ExitPattern::FinalHit) {
    return;
  }

  Tick section_start = section.start_tick;
  Tick section_end = section_start + section.bars * TICKS_PER_BAR;
  Tick final_beat_start = section_end - TICKS_PER_BEAT;
  // Bass and kit are on the grid: their final beat is where it is played. A
  // note already there is found from the earlier of the two ticks, and a note
  // this pass strikes goes on the played one.
  const Tick played_final_beat = rhythm_grid(final_beat_start);
  const Tick final_hit_start = std::min(played_final_beat, final_beat_start);
  // The hit is that tick and not the beat: a later strike of a part that speaks
  // and stops (bass, kick) is a pickup, neither the hit nor a reason to omit it.
  const Tick final_hit_last = std::max(played_final_beat, final_beat_start);
  const auto isHit = [final_hit_start, final_hit_last](const NoteEvent& note) {
    return note.start_tick >= final_hit_start && note.start_tick <= final_hit_last;
  };

  constexpr uint8_t FINAL_HIT_VEL = 120;
  constexpr uint8_t BD_NOTE = 36;     // Bass drum
  constexpr uint8_t CRASH_NOTE = 49;  // Crash cymbal

  // Bass track: a strong strike on the final beat
  if (bass_track != nullptr) {
    auto& bass_notes = bass_track->notes();
    bool has_final_bass = false;
    // A root this pass strikes rings until the bass's own next strike.
    Tick hit_end = section_end;

    for (auto& note : bass_notes) {
      if (note.start_tick > final_hit_last && note.start_tick < hit_end) {
        hit_end = note.start_tick;
      }
      if (isHit(note)) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
        if (note.velocity < FINAL_HIT_VEL) {
          note.addTransformStep(TransformStepType::PostProcessVelocity, note.velocity,
                                FINAL_HIT_VEL, 5, 0);
        }
#endif
        note.velocity = std::max(note.velocity, FINAL_HIT_VEL);
        has_final_bass = true;
      }
    }

    // If no bass note exists on final beat, add one: the root of the chord
    // sounding there, in the bass range. The note is pitched, so it goes
    // through the note creation API: that is what resolves collisions and
    // registers the result with the harmony context, keeping later queries
    // aware of the note this pass added.
    if (!has_final_bass) {
      constexpr uint8_t kFinalHitBassOctave = 36;  // C2
      const uint8_t final_root = static_cast<uint8_t>(
          kFinalHitBassOctave +
          getPitchClass(degreeToRoot(harmony.getChordDegreeAt(final_beat_start), Key::C)));

      NoteOptions opts;
      opts.start = played_final_beat;
      opts.duration = hit_end - played_final_beat;
      opts.desired_pitch = final_root;
      opts.velocity = FINAL_HIT_VEL;
      opts.role = TrackRole::Bass;
      opts.preference = PitchPreference::PreferRootFifth;
      opts.range_low = BASS_LOW;
      opts.range_high = BASS_HIGH;
      opts.source = NoteSource::PostProcess;
      opts.original_pitch = final_root;
      const bool added = createNoteAndAdd(*bass_track, harmony, opts).has_value();

      // An ending without its bass is worse than an ending whose bass is not
      // the pitch the search would have preferred, so the root goes in even when
      // nothing was safe. It is registered all the same: a note that sounds and
      // is invisible to the harmony context is what later passes reason wrongly
      // from.
      if (!added) {
        NoteEvent final_bass = createNoteWithoutHarmony(
            played_final_beat, hit_end - played_final_beat, final_root, FINAL_HIT_VEL);
#ifdef MIDISKETCH_NOTE_PROVENANCE
        final_bass.prov_chord_degree = harmony.getChordDegreeAt(final_beat_start);
        final_bass.prov_lookup_tick = final_beat_start;
        final_bass.prov_source = static_cast<uint8_t>(NoteSource::PostProcess);
        final_bass.prov_original_pitch = final_root;
#endif
        bass_track->addNote(final_bass);
        harmony.registerNote(played_final_beat, hit_end - played_final_beat, final_root,
                             TrackRole::Bass);
      }
    }
  }

  // Drum track: kick + crash on the final beat
  // Only process if drum track has notes (drums are enabled)
  if (drum_track != nullptr && !drum_track->empty()) {
    auto& drum_notes = drum_track->notes();
    bool has_final_kick = false;
    bool has_final_crash = false;

    // Only boost core kit elements (kick, snare, crash) - not auxiliary percussion
    constexpr uint8_t SD_NOTE = 38;  // Snare drum
    for (auto& note : drum_notes) {
      // A crash rings: one anywhere in the span a crash on the hit would ring
      // over already speaks for it, and a second one there is a double.
      if (note.note == CRASH_NOTE && note.start_tick >= final_hit_start &&
          note.start_tick < section_end) {
        has_final_crash = true;
      }
      if (isHit(note)) {
        // Only boost kick, snare, and crash velocity
        if (note.note == BD_NOTE || note.note == SD_NOTE || note.note == CRASH_NOTE) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (note.velocity < FINAL_HIT_VEL) {
            note.addTransformStep(TransformStepType::PostProcessVelocity, note.velocity,
                                  FINAL_HIT_VEL, 5, 0);
          }
#endif
          note.velocity = std::max(note.velocity, FINAL_HIT_VEL);
        }
        if (note.note == BD_NOTE) has_final_kick = true;
      }
    }

    // Add kick if missing
    if (!has_final_kick) {
      NoteEvent kick;
      kick.start_tick = played_final_beat;
      kick.duration = TICKS_PER_BEAT / 2;
      kick.note = BD_NOTE;
      kick.velocity = FINAL_HIT_VEL;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      kick.prov_chord_degree = -1;
      kick.prov_lookup_tick = played_final_beat;
      kick.prov_source = static_cast<uint8_t>(NoteSource::PostProcess);
      kick.prov_original_pitch = BD_NOTE;
#endif
      drum_notes.push_back(kick);
    }

    // Add crash if missing
    if (!has_final_crash) {
      NoteEvent crash;
      crash.start_tick = played_final_beat;
      crash.duration = TICKS_PER_BEAT;
      crash.note = CRASH_NOTE;
      crash.velocity = FINAL_HIT_VEL;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      crash.prov_chord_degree = -1;
      crash.prov_lookup_tick = played_final_beat;
      crash.prov_source = static_cast<uint8_t>(NoteSource::PostProcess);
      crash.prov_original_pitch = CRASH_NOTE;
#endif
      drum_notes.push_back(crash);
    }

    // A crash takes the hand that keeps time, as the kit's own section-entry
    // accent does: the timekeeping stroke on the crash's tick yields, or the
    // tick asks for three hands.
    std::vector<Tick> crash_ticks;
    for (const auto& note : drum_notes) {
      if (note.note == CRASH_NOTE && note.start_tick >= final_hit_start &&
          note.start_tick < section_end) {
        crash_ticks.push_back(note.start_tick);
      }
    }
    drum_notes.erase(std::remove_if(drum_notes.begin(), drum_notes.end(),
                                    [&crash_ticks](const NoteEvent& note) {
                                      if (note.note != drums::CHH && note.note != drums::OHH &&
                                          note.note != drums::RIDE) {
                                        return false;
                                      }
                                      return std::find(crash_ticks.begin(), crash_ticks.end(),
                                                       note.start_tick) != crash_ticks.end();
                                    }),
                     drum_notes.end());
  }

  // Chord track: sustain final chord as whole note with strong velocity,
  // asking harmony how far the sustain can reach without clashing
  if (chord_track != nullptr) {
    auto& chord_notes = chord_track->notes();

    // The chord track states the harmony, and every note in it was created
    // under ChordBoundaryPolicy::ClipAtBoundary -- it stops where the chord it
    // spells stops. getMaxSafeEnd answers a different question, "what do the
    // other tracks allow", so an extension that asks only that one stretches a
    // voice of the second-to-last chord straight over the last one. Ask the
    // boundary the same way the note's own creation did.
    const auto clipAtChordBoundary = [&harmony](const NoteEvent& note, Tick proposed_end) {
      if (proposed_end <= note.start_tick) return proposed_end;
      const ChordBoundaryInfo info =
          harmony.analyzeChordBoundary(note.note, note.start_tick, proposed_end - note.start_tick);
      if (info.boundary_tick == 0 || info.overlap_ticks == 0) return proposed_end;
      if (info.safe_duration == 0) return proposed_end;
      return std::min(proposed_end, note.start_tick + info.safe_duration);
    };

    // One channel sounds a pitch once: a voice still ringing when the track
    // strikes its pitch again absorbs that strike, the final hit included.
    const auto clipAtOwnRestrike = [&chord_notes](const NoteEvent& note, Tick proposed_end) {
      for (const auto& other : chord_notes) {
        if (other.note == note.note && other.start_tick > note.start_tick) {
          proposed_end = std::min(proposed_end, other.start_tick);
        }
      }
      return proposed_end;
    };

    // The chord track is not on the rhythm grid: its final beat is the written one.
    for (auto& note : chord_notes) {
      if (note.start_tick >= final_beat_start && note.start_tick < section_end) {
        // Extend duration, but check for clashes against every registered track first
        Tick safe_end =
            harmony.getMaxSafeEnd(note.start_tick, note.note, TrackRole::Chord, section_end);
        safe_end = clipAtOwnRestrike(note, clipAtChordBoundary(note, safe_end));
        safe_end =
            clampExtensionBeforeVocalUnison(&harmony, TrackRole::Chord, note.note, note.start_tick,
                                            note.start_tick + note.duration, safe_end);
        if (safe_end > note.start_tick) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (safe_end - note.start_tick != note.duration) {
            note.addTransformStep(TransformStepType::PostProcessDuration, 0, 0, 1, 0);
          }
#endif
          note.duration = safe_end - note.start_tick;
        }
        // The chord's hit is the written tick; a voice struck after it is extended only.
        if (note.start_tick == final_beat_start) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (note.velocity < FINAL_HIT_VEL) {
            note.addTransformStep(TransformStepType::PostProcessVelocity, note.velocity,
                                  FINAL_HIT_VEL, 5, 0);
          }
#endif
          note.velocity = std::max(note.velocity, FINAL_HIT_VEL);
        }
      }
    }

    // Also extend chord notes from the last bar that could sustain through
    Tick last_bar_start = section_end - TICKS_PER_BAR;
    for (auto& note : chord_notes) {
      if (note.start_tick >= last_bar_start && note.start_tick < final_beat_start) {
        // Extend to section end, but check for clashes first
        Tick safe_end =
            harmony.getMaxSafeEnd(note.start_tick, note.note, TrackRole::Chord, section_end);
        safe_end = clipAtOwnRestrike(note, clipAtChordBoundary(note, safe_end));
        safe_end =
            clampExtensionBeforeVocalUnison(&harmony, TrackRole::Chord, note.note, note.start_tick,
                                            note.start_tick + note.duration, safe_end);
        if (safe_end > note.start_tick + note.duration) {
#ifdef MIDISKETCH_NOTE_PROVENANCE
          if (safe_end - note.start_tick != note.duration) {
            note.addTransformStep(TransformStepType::PostProcessDuration, 0, 0, 1, 0);
          }
#endif
          note.duration = safe_end - note.start_tick;
        }
      }
    }
  }
}

}  // namespace midisketch
