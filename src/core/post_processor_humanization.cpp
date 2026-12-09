/**
 * @file post_processor_humanization.cpp
 * @brief PostProcessor humanization and timing offset methods.
 *
 * Contains: isStrongBeat, applyHumanization, fixVocalOverlaps,
 * getSectionTypeAtTick, applySectionAwareVelocityHumanization,
 * applyMicroTimingOffsets.
 */

#include <algorithm>
#include <limits>

#include "core/note_timeline_utils.h"
#include "core/post_processor.h"
#include "core/rng_util.h"
#include "core/timing_constants.h"
#include "core/timing_offset_calculator.h"
#include "core/velocity_helper.h"

namespace midisketch {

bool PostProcessor::isStrongBeat(Tick tick) {
  Tick position_in_bar = positionInBar(tick);
  // Beats 1 and 3 are at 0 and TICKS_PER_BEAT*2
  return position_in_bar < TICKS_PER_BEAT / 4 ||
         (position_in_bar >= TICKS_PER_BEAT * 2 &&
          position_in_bar < TICKS_PER_BEAT * 2 + TICKS_PER_BEAT / 4);
}

void PostProcessor::fixVocalOverlaps(MidiTrack& vocal_track) {
  auto& vocal_notes = vocal_track.notes();
  if (vocal_notes.size() <= 1) {
    return;
  }

  // Use NoteTimeline utilities for overlap fixing
  NoteTimeline::sortByStartTick(vocal_notes);
  NoteTimeline::fixOverlaps(vocal_notes);
}

SectionType PostProcessor::getSectionTypeAtTick(Tick tick, const std::vector<Section>& sections) {
  for (const auto& section : sections) {
    Tick section_end = section.endTick();
    if (tick >= section.start_tick && tick < section_end) {
      return section.type;
    }
  }
  return SectionType::A;  // Default fallback
}

void PostProcessor::applySectionAwareVelocityHumanization(std::vector<MidiTrack*>& tracks,
                                                          const std::vector<Section>& sections,
                                                          float humanize_velocity,
                                                          std::mt19937& rng) {
  for (MidiTrack* track : tracks) {
    auto& notes = track->notes();
    for (auto& note : notes) {
      SectionType section_type = getSectionTypeAtTick(note.start_tick, sections);

      // Section-dependent velocity variation range
      // Chorus/MixBreak: tight (±6%) for consistent energy
      // Verse(A)/Bridge/Intro/Outro: relaxed (±12%) for natural feel
      // B(Pre-chorus): moderate (±8%)
      float variation_pct;
      switch (section_type) {
        case SectionType::Chorus:
        case SectionType::MixBreak:
          variation_pct = 0.06f;
          break;
        case SectionType::B:
        case SectionType::Chant:
          variation_pct = 0.08f;
          break;
        default:  // A, Intro, Bridge, Interlude, Outro
          variation_pct = 0.12f;
          break;
      }

      variation_pct = std::min(variation_pct, std::clamp(humanize_velocity, 0.0f, 1.0f));

      // Strong beats get half the variation
      float beat_factor = isStrongBeat(note.start_tick) ? 0.5f : 1.0f;
      float max_variation = note.velocity * variation_pct * beat_factor;

      int new_vel = static_cast<int>(note.velocity) +
                    static_cast<int>(rng_util::rollFloat(rng, -max_variation, max_variation));
      // Notes at or below 35 are already ghost-level and may move freely within the (small)
      // variation; notes above 35 must not drop into that range.
      int min_velocity = (note.velocity <= 35) ? 1 : 36;
#ifdef MIDISKETCH_NOTE_PROVENANCE
      uint8_t old_vel = note.velocity;
#endif
      note.velocity = vel::clamp(new_vel, min_velocity, 127);
#ifdef MIDISKETCH_NOTE_PROVENANCE
      if (note.velocity != old_vel) {
        note.addTransformStep(TransformStepType::PostProcessVelocity, old_vel, note.velocity, 4, 0);
      }
#endif
    }
  }
}

// Helper functions for micro-timing have been extracted to TimingOffsetCalculator.
// See src/core/timing_offset_calculator.h for the refactored implementation.

void PostProcessor::applyMicroTimingOffsets(MidiTrack& /*vocal*/, MidiTrack& bass,
                                            MidiTrack& drum_track,
                                            const std::vector<Section>* sections,
                                            uint8_t drive_feel, VocalStylePreset vocal_style,
                                            DrumStyle drum_style, float humanize_timing,
                                            GenerationParadigm paradigm) {
  // Use TimingOffsetCalculator for clearer code structure and traceability.
  // The calculator encapsulates all timing logic previously in inline lambdas.
  // humanize_timing scales all timing offsets (0.0 = no timing variation, 1.0 = full variation)
  TimingOffsetCalculator calculator(drive_feel, vocal_style, drum_style, humanize_timing, paradigm);

  // A note moved late ends by the arrangement's end; without sections there is none to ask.
  const Tick arrangement_end = (sections != nullptr && !sections->empty())
                                   ? sections->back().endTick()
                                   : std::numeric_limits<Tick>::max();

  // Apply drum timing (beat-position-aware offsets)
  calculator.applyDrumOffsets(drum_track, arrangement_end);

  // Apply bass timing (consistent layback)
  calculator.applyBassOffset(bass, arrangement_end);

  // Vocal timing offsets DISABLED: vocal is a reference track (Vocaloid=precise,
  // recorded=pre-humanized). Timing shifts caused cascading issues:
  // jitter → overlaps → fixVocalOverlaps → new collisions → fixTrackVocalClashes.
  // Groove comes from drums/bass layback, not vocal drift.
}

}  // namespace midisketch
