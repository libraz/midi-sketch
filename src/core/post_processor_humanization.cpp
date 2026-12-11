/**
 * @file post_processor_humanization.cpp
 * @brief PostProcessor vocal overlap repair.
 *
 * Contains: fixVocalOverlaps.
 */

#include "core/note_timeline_utils.h"
#include "core/post_processor.h"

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

}  // namespace midisketch
