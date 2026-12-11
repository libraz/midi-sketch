/**
 * @file post_processor_humanization.cpp
 * @brief PostProcessor humanization and timing offset methods.
 *
 * Contains: fixVocalOverlaps, applyMicroTimingOffsets.
 */

#include <algorithm>
#include <limits>

#include "core/note_timeline_utils.h"
#include "core/post_processor.h"
#include "core/timing_constants.h"
#include "core/timing_offset_calculator.h"

namespace midisketch {

void PostProcessor::fixVocalOverlaps(MidiTrack& vocal_track) {
  auto& vocal_notes = vocal_track.notes();
  if (vocal_notes.size() <= 1) {
    return;
  }

  // Use NoteTimeline utilities for overlap fixing
  NoteTimeline::sortByStartTick(vocal_notes);
  NoteTimeline::fixOverlaps(vocal_notes);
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
