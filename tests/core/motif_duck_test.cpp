#include <gtest/gtest.h>

#include "core/midi_track.h"
#include "core/timing_constants.h"
#include "core/track_separation.h"
#include "test_helpers/note_event_test_helper.h"
#include "test_support/stub_harmony_context.h"

namespace midisketch {
namespace {

MidiTrack barOf(Tick bar_start, uint8_t pitch, uint8_t velocity) {
  MidiTrack track;
  for (Tick beat = 0; beat < 4; ++beat) {
    track.addNote(NoteEventBuilder::create(bar_start + beat * TICKS_PER_BEAT, TICKS_PER_BEAT, pitch,
                                           velocity));
  }
  return track;
}

}  // namespace

// The lead outranks the riff by role. A riff note a minor third under the lead
// is accompaniment however hard it is played, and one a whole step or less under
// it competes however softly.
TEST(DuckMotifUnderLeadTest, RoleNotLoudnessDecidesWhichNotesCompete) {
  test::StubHarmonyContext harmony;
  MidiTrack vocal;
  vocal.addNote(NoteEventBuilder::create(0, 2 * TICKS_PER_BAR, 72, 40));

  MidiTrack motif = barOf(0, 69, 127);
  const MidiTrack soft = barOf(TICKS_PER_BAR, 71, 20);
  for (const auto& note : soft.notes()) motif.addNote(note);

  duckMotifUnderLead(motif, vocal, harmony);

  for (const auto& note : motif.notes()) {
    if (note.start_tick < TICKS_PER_BAR) {
      EXPECT_EQ(note.note, 69) << "a loud riff a third under the lead was ducked at "
                               << note.start_tick;
    } else {
      EXPECT_EQ(note.note, 59) << "a soft riff a half step under the lead stayed at "
                               << note.start_tick;
    }
  }
}

}  // namespace midisketch
