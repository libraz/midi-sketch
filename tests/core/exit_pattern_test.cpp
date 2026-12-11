/**
 * @file exit_pattern_test.cpp
 * @brief Tests for ExitPattern section ending behavior.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <vector>

#include "core/midi_track.h"
#include "core/post_processor.h"
#include "core/section_types.h"
#include "core/structure.h"
#include "core/timing_constants.h"
#include "test_support/stub_harmony_context.h"

namespace midisketch {
namespace {

// Helper to create a section with specific exit pattern
Section makeSection(SectionType type, uint8_t bars, Tick start_tick, ExitPattern exit_pattern) {
  Section section(type);
  section.name = "Test";
  section.bars = bars;
  section.start_bar = start_tick / TICKS_PER_BAR;
  section.start_tick = start_tick;
  section.exit_pattern = exit_pattern;
  return section;
}

// Helper to populate a track with evenly spaced notes across a section
void fillTrackWithNotes(MidiTrack& track, Tick section_start, uint8_t bars, uint8_t velocity = 100,
                        Tick note_spacing = TICKS_PER_BEAT) {
  Tick section_end = section_start + bars * TICKS_PER_BAR;
  for (Tick tick = section_start; tick < section_end; tick += note_spacing) {
    track.addNote(NoteEventBuilder::create(tick, TICKS_PER_BEAT / 2, 60, velocity));
  }
}

// ============================================================================
// ExitPattern::None - No change
// ============================================================================

TEST(ExitPatternTest, NoneDoesNotModifyNotes) {
  MidiTrack track;
  Section section = makeSection(SectionType::A, 4, 0, ExitPattern::None);
  fillTrackWithNotes(track, 0, 4);

  // Capture original state
  auto original_notes = track.notes();

  PostProcessor::applyExitPattern(track, section);

  // Verify nothing changed
  ASSERT_EQ(track.notes().size(), original_notes.size());
  for (size_t idx = 0; idx < track.notes().size(); ++idx) {
    EXPECT_EQ(track.notes()[idx].velocity, original_notes[idx].velocity);
    EXPECT_EQ(track.notes()[idx].duration, original_notes[idx].duration);
    EXPECT_EQ(track.notes()[idx].start_tick, original_notes[idx].start_tick);
  }
}

// ============================================================================
// ExitPattern::Fadeout - Velocity decrease in last 2 bars
// ============================================================================

TEST(ExitPatternTest, FadeoutDecreasesVelocityInLastTwoBars) {
  MidiTrack track;
  constexpr uint8_t kBars = 8;
  Section section = makeSection(SectionType::Bridge, kBars, 0, ExitPattern::Fadeout);
  fillTrackWithNotes(track, 0, kBars, 100);

  PostProcessor::applyExitPattern(track, section);

  Tick fade_start = (kBars - 2) * TICKS_PER_BAR;
  Tick section_end = kBars * TICKS_PER_BAR;

  for (const auto& note : track.notes()) {
    if (note.start_tick < fade_start) {
      // Notes before fade zone should be unchanged
      EXPECT_EQ(note.velocity, 100) << "Note at tick " << note.start_tick << " should be unchanged";
    } else if (note.start_tick > fade_start && note.start_tick < section_end) {
      // Notes after the fade start (not exactly at the boundary) should be reduced.
      // The note exactly at fade_start has progress=0 so multiplier=1.0.
      EXPECT_LT(note.velocity, 100)
          << "Note at tick " << note.start_tick << " should have reduced velocity";
      EXPECT_GE(note.velocity, 1) << "Note at tick " << note.start_tick << " should not be zero";
    }
  }
}

TEST(ExitPatternTest, FadeoutVelocityDecreasesProgressively) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::Bridge, kBars, 0, ExitPattern::Fadeout);
  fillTrackWithNotes(track, 0, kBars, 100);

  PostProcessor::applyExitPattern(track, section);

  Tick fade_start = (kBars - 2) * TICKS_PER_BAR;

  // Collect velocities in the fade zone and verify they decrease
  uint8_t prev_vel = 127;
  for (const auto& note : track.notes()) {
    if (note.start_tick >= fade_start) {
      EXPECT_LE(note.velocity, prev_vel)
          << "Velocity should decrease progressively at tick " << note.start_tick;
      prev_vel = note.velocity;
    }
  }
  EXPECT_LT(track.notes().back().velocity, 100) << "The fade reaches the last note";
}

// An outro that closes on a held strike is brought down by the ritardando alone,
// so the exit fade leaves it as written; an outro of one bar has no such bar.
TEST(ExitPatternTest, FadeoutStandsDownOnAnOutroWithAnEndingBar) {
  for (uint8_t bars : {uint8_t{2}, uint8_t{4}, uint8_t{8}}) {
    MidiTrack track;
    Section section = makeSection(SectionType::Outro, bars, 0, ExitPattern::Fadeout);
    ASSERT_TRUE(hasEndingBar(section));
    fillTrackWithNotes(track, 0, bars, 100);

    PostProcessor::applyExitPattern(track, section);

    for (const auto& note : track.notes()) {
      EXPECT_EQ(note.velocity, 100) << static_cast<int>(bars) << " bars, tick " << note.start_tick;
    }
  }

  MidiTrack track;
  Section one_bar = makeSection(SectionType::Outro, 1, 0, ExitPattern::Fadeout);
  ASSERT_FALSE(hasEndingBar(one_bar));
  fillTrackWithNotes(track, 0, 1, 100);
  PostProcessor::applyExitPattern(track, one_bar);
  EXPECT_LT(track.notes().back().velocity, 100);
}

// ============================================================================
// ExitPattern::FinalHit - the hit belongs to applyEnhancedFinalHit
// ============================================================================

// The per-track exit pattern cannot tell the hit from a pickup or the band from
// the singer, so it writes nothing: every note leaves it as written, the final
// beat's included.
TEST(ExitPatternTest, FinalHitLeavesEveryNoteAsWritten) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::Chorus, kBars, 0, ExitPattern::FinalHit);
  fillTrackWithNotes(track, 0, kBars, 80, TICK_EIGHTH);
  const auto written = track.notes();

  PostProcessor::applyExitPattern(track, section);

  ASSERT_EQ(track.notes().size(), written.size());
  for (size_t idx = 0; idx < written.size(); ++idx) {
    EXPECT_EQ(track.notes()[idx].start_tick, written[idx].start_tick);
    EXPECT_EQ(track.notes()[idx].duration, written[idx].duration);
    EXPECT_EQ(track.notes()[idx].velocity, written[idx].velocity)
        << "note at tick " << written[idx].start_tick;
  }
}

// ============================================================================
// ExitPattern::CutOff - Silence before section boundary
// ============================================================================

TEST(ExitPatternTest, CutOffRemovesNotesInLastBeat) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::A, kBars, 0, ExitPattern::CutOff);
  fillTrackWithNotes(track, 0, kBars, 80);

  size_t original_count = track.notes().size();
  PostProcessor::applyExitPattern(track, section);

  // Should have fewer notes (last beat notes removed)
  EXPECT_LT(track.notes().size(), original_count);

  // No notes should start in the last beat
  Tick cutoff = kBars * TICKS_PER_BAR - TICKS_PER_BEAT;
  for (const auto& note : track.notes()) {
    EXPECT_LT(note.start_tick, cutoff)
        << "Note at tick " << note.start_tick << " should have been removed";
  }
}

TEST(ExitPatternTest, CutOffTruncatesNotesExtendingPastCutoff) {
  MidiTrack track;
  constexpr uint8_t kBars = 2;
  Section section = makeSection(SectionType::A, kBars, 0, ExitPattern::CutOff);

  Tick cutoff = kBars * TICKS_PER_BAR - TICKS_PER_BEAT;

  // Add a note that extends past the cutoff point
  Tick note_start = cutoff - TICKS_PER_BEAT;  // 1 beat before cutoff
  Tick long_duration = TICKS_PER_BEAT * 3;    // Extends well past cutoff
  track.addNote(NoteEventBuilder::create(note_start, long_duration, 60, 80));

  PostProcessor::applyExitPattern(track, section);

  ASSERT_EQ(track.notes().size(), 1u);
  EXPECT_EQ(track.notes()[0].start_tick, note_start);
  // Duration should be truncated to end at cutoff
  EXPECT_EQ(track.notes()[0].duration, cutoff - note_start);
}

TEST(ExitPatternTest, CutOffDoesNotAffectOtherSections) {
  MidiTrack track;
  // Section starts at bar 4 (tick 7680)
  Tick section_start = 4 * TICKS_PER_BAR;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::A, kBars, section_start, ExitPattern::CutOff);

  // Add notes before this section (should not be affected)
  track.addNote(NoteEventBuilder::create(0, TICKS_PER_BEAT, 60, 80));
  track.addNote(NoteEventBuilder::create(TICKS_PER_BEAT, TICKS_PER_BEAT, 62, 80));

  // Add notes in this section
  fillTrackWithNotes(track, section_start, kBars, 80);

  size_t notes_before_section = 2;
  PostProcessor::applyExitPattern(track, section);

  // Notes before section should still exist
  size_t count_before = 0;
  for (const auto& note : track.notes()) {
    if (note.start_tick < section_start) {
      count_before++;
    }
  }
  EXPECT_EQ(count_before, notes_before_section);
}

// ============================================================================
// ExitPattern::Sustain - Extend notes to section boundary
// ============================================================================

TEST(ExitPatternTest, SustainExtendsNotesInLastBar) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::B, kBars, 0, ExitPattern::Sustain);

  Tick section_end = kBars * TICKS_PER_BAR;
  Tick last_bar_start = section_end - TICKS_PER_BAR;
  Tick second_note_start = last_bar_start + TICKS_PER_BEAT * 2;

  // Add a note at the beginning of the last bar with short duration
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT / 2, 60, 80));
  // Add a note later in the last bar
  track.addNote(NoteEventBuilder::create(second_note_start, TICKS_PER_BEAT / 2, 64, 80));

  PostProcessor::applyExitPattern(track, section);

  // First note should extend to the start of the second note (not section end)
  // to prevent overlap between sequential notes
  EXPECT_EQ(track.notes()[0].duration, second_note_start - last_bar_start);
  // Second (last) note should extend to section end
  EXPECT_EQ(track.notes()[1].duration, section_end - second_note_start);
}

// A strummed chord rakes its voices a few ticks apart and is one attack: each
// voice is held to the next chord, not cut at the next voice of its own strum.
TEST(ExitPatternTest, SustainHoldsAStrumAsOneAttack) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::B, kBars, 0, ExitPattern::Sustain);
  const Tick last_bar_start = kBars * TICKS_PER_BAR - TICKS_PER_BAR;
  const Tick next_chord = last_bar_start + TICKS_PER_BAR / 2;
  const uint8_t voices[] = {52, 55, 60, 64};
  for (Tick at : {last_bar_start, next_chord}) {
    for (size_t idx = 0; idx < std::size(voices); ++idx) {
      track.addNote(NoteEventBuilder::create(at + idx * kStringRakeTicks, TICKS_PER_BEAT / 2,
                                             voices[idx], 80));
    }
  }

  PostProcessor::applyExitPattern(track, section);

  ASSERT_EQ(track.notes().size(), 2 * std::size(voices));
  for (const auto& note : track.notes()) {
    const Tick end = note.start_tick + note.duration;
    EXPECT_EQ(end, note.start_tick < next_chord ? next_chord : kBars * TICKS_PER_BAR)
        << "voice at tick " << note.start_tick;
  }
}

TEST(ExitPatternTest, SustainStopsShortOfTheVocalsOwnPitch) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::B, kBars, 0, ExitPattern::Sustain);
  const Tick last_bar_start = kBars * TICKS_PER_BAR - TICKS_PER_BAR;

  // One chord voice on the vocal's pitch, one clear of it.
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT / 2, 72, 80));
  track.addNote(NoteEventBuilder::create(last_bar_start, TICKS_PER_BEAT / 2, 64, 80));

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setHighestPitchForTrack(72);
  harmony.setLowestPitchForTrack(72);

  PostProcessor::applyExitPattern(track, section, &harmony, TrackRole::Chord);

  ASSERT_EQ(track.notes().size(), 2u);
  EXPECT_EQ(track.notes()[0].duration, TICKS_PER_BEAT / 2)
      << "an extension must not reach the vocal's own pitch";
  EXPECT_GT(track.notes()[1].duration, TICKS_PER_BEAT / 2);
}

TEST(ExitPatternTest, SustainDoesNotAffectNotesBeforeLastBar) {
  MidiTrack track;
  constexpr uint8_t kBars = 4;
  Section section = makeSection(SectionType::B, kBars, 0, ExitPattern::Sustain);

  Tick original_duration = TICKS_PER_BEAT / 2;
  // Add a note in bar 1 (not last bar)
  track.addNote(NoteEventBuilder::create(0, original_duration, 60, 80));

  PostProcessor::applyExitPattern(track, section);

  // Note not in last bar should be unchanged
  EXPECT_EQ(track.notes()[0].duration, original_duration);
}

// ============================================================================
// applyAllExitPatterns - Integration
// ============================================================================

TEST(ExitPatternTest, ApplyAllExitPatternsProcessesMultipleSections) {
  MidiTrack track1, track2;
  std::vector<MidiTrack*> tracks = {&track1, &track2};

  // Two sections: one with None, one with Fadeout
  std::vector<Section> sections;
  sections.push_back(makeSection(SectionType::A, 4, 0, ExitPattern::None));
  sections.push_back(makeSection(SectionType::Bridge, 4, 4 * TICKS_PER_BAR, ExitPattern::Fadeout));

  // Fill both tracks across both sections
  fillTrackWithNotes(track1, 0, 8, 100);
  fillTrackWithNotes(track2, 0, 8, 100);

  PostProcessor::applyAllExitPatterns(tracks, sections);

  // Check that notes in the second section's last 2 bars have reduced velocity
  Tick fade_start_tick = 4 * TICKS_PER_BAR + 2 * TICKS_PER_BAR;  // bars 6-7
  bool found_reduced = false;
  for (const auto& note : track1.notes()) {
    if (note.start_tick >= fade_start_tick) {
      if (note.velocity < 100) {
        found_reduced = true;
      }
    }
  }
  EXPECT_TRUE(found_reduced) << "Fadeout should reduce velocity in last 2 bars";
}

TEST(ExitPatternTest, ApplyAllSkipsSectionsWithNonePattern) {
  MidiTrack track;
  std::vector<MidiTrack*> tracks = {&track};

  std::vector<Section> sections;
  sections.push_back(makeSection(SectionType::A, 4, 0, ExitPattern::None));

  fillTrackWithNotes(track, 0, 4, 100);
  auto original_notes = track.notes();

  PostProcessor::applyAllExitPatterns(tracks, sections);

  // Nothing should change
  ASSERT_EQ(track.notes().size(), original_notes.size());
  for (size_t idx = 0; idx < track.notes().size(); ++idx) {
    EXPECT_EQ(track.notes()[idx].velocity, original_notes[idx].velocity);
  }
}

// ============================================================================
// Structure-level exit pattern assignment tests
// ============================================================================

TEST(ExitPatternAssignmentTest, OutroGetsFadeout) {
  auto sections = buildStructure(StructurePattern::FullPop);
  // FullPop: Intro(4) A(8) B(8) Chorus(8) A(8) B(8) Chorus(8) Outro(4)

  // Find the Outro section
  const Section* outro = nullptr;
  for (const auto& section : sections) {
    if (section.type == SectionType::Outro) {
      outro = &section;
    }
  }
  ASSERT_NE(outro, nullptr) << "FullPop should have an Outro section";
  EXPECT_EQ(outro->exit_pattern, ExitPattern::Fadeout);
}

TEST(ExitPatternAssignmentTest, BSectionBeforeChorusGetsSustain) {
  auto sections = buildStructure(StructurePattern::StandardPop);
  // StandardPop: A(8) B(8) Chorus(8)

  // B section is at index 1, followed by Chorus at index 2
  ASSERT_GE(sections.size(), 3u);
  EXPECT_EQ(sections[1].type, SectionType::B);
  EXPECT_EQ(sections[2].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].exit_pattern, ExitPattern::Sustain);
}

TEST(ExitPatternAssignmentTest, LastChorusGetsFinalHit) {
  auto sections = buildStructure(StructurePattern::FullPop);
  // FullPop: Intro(4) A(8) B(8) Chorus(8) A(8) B(8) Chorus(8) Outro(4)

  // Find the last Chorus
  const Section* last_chorus = nullptr;
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) {
      last_chorus = &section;
    }
  }
  ASSERT_NE(last_chorus, nullptr);
  EXPECT_EQ(last_chorus->exit_pattern, ExitPattern::FinalHit);
}

TEST(ExitPatternAssignmentTest, NonSpecialSectionsGetNone) {
  auto sections = buildStructure(StructurePattern::StandardPop);
  // StandardPop: A(8) B(8) Chorus(8)

  // A section at index 0 should have None
  ASSERT_GE(sections.size(), 1u);
  EXPECT_EQ(sections[0].type, SectionType::A);
  EXPECT_EQ(sections[0].exit_pattern, ExitPattern::None);
}

TEST(ExitPatternAssignmentTest, FirstChorusNotFinalHitWhenNotLast) {
  auto sections = buildStructure(StructurePattern::FullPop);
  // FullPop: Intro(4) A(8) B(8) Chorus(8) A(8) B(8) Chorus(8) Outro(4)
  // First Chorus is at index 3

  // Find the first Chorus
  const Section* first_chorus = nullptr;
  for (const auto& section : sections) {
    if (section.type == SectionType::Chorus) {
      first_chorus = &section;
      break;
    }
  }
  ASSERT_NE(first_chorus, nullptr);
  // First Chorus should NOT have FinalHit (only last Chorus gets it)
  EXPECT_NE(first_chorus->exit_pattern, ExitPattern::FinalHit);
}

TEST(ExitPatternAssignmentTest, SingleChorusGetsFinalHit) {
  auto sections = buildStructure(StructurePattern::DirectChorus);
  // DirectChorus: A(8) Chorus(8)

  ASSERT_GE(sections.size(), 2u);
  EXPECT_EQ(sections[1].type, SectionType::Chorus);
  EXPECT_EQ(sections[1].exit_pattern, ExitPattern::FinalHit);
}

// ============================================================================
// Edge cases
// ============================================================================

TEST(ExitPatternTest, EmptyTrackHandledGracefully) {
  MidiTrack track;
  Section section = makeSection(SectionType::Outro, 4, 0, ExitPattern::Fadeout);

  // Should not crash
  PostProcessor::applyExitPattern(track, section);
  EXPECT_TRUE(track.notes().empty());
}

TEST(ExitPatternTest, SingleBarSectionFadeout) {
  MidiTrack track;
  // Section with only 1 bar - fadeout should use min(bars, 2) = 1 bar
  Section section = makeSection(SectionType::Outro, 1, 0, ExitPattern::Fadeout);
  fillTrackWithNotes(track, 0, 1, 100);

  PostProcessor::applyExitPattern(track, section);

  // All notes should be in the fade zone (since only 1 bar)
  // The first note at tick 0 should still be at or near 100 (start of fade)
  // but subsequent notes should decrease
  EXPECT_GE(track.notes().size(), 1u);
  // At least the last note should have reduced velocity
  if (track.notes().size() > 1) {
    EXPECT_LT(track.notes().back().velocity, 100);
  }
}

}  // namespace
}  // namespace midisketch

// ============================================================================
// Vocal breath, FinalHit bass root and drum hands
// ============================================================================

#include "track/drums/drum_constants.h"

namespace midisketch {
namespace {

TEST(ExitPatternVocalTest, SustainLeavesTheVocalAndItsBreathAlone) {
  // The vocal owns its section-end sustain, which keeps the breath before the
  // next section; the exit Sustain extends the backing tracks only.
  MidiTrack vocal, chord;
  std::vector<MidiTrack*> tracks = {&vocal, &chord};
  const std::vector<TrackRole> roles = {TrackRole::Vocal, TrackRole::Chord};
  std::vector<Section> sections = {makeSection(SectionType::B, 4, 0, ExitPattern::Sustain)};
  const Tick last_bar = 3 * TICKS_PER_BAR;
  vocal.addNote(NoteEventBuilder::create(last_bar, TICKS_PER_BEAT, 67, 90));
  chord.addNote(NoteEventBuilder::create(last_bar, TICKS_PER_BEAT, 60, 90));

  PostProcessor::applyAllExitPatterns(tracks, roles, sections, false, nullptr);

  ASSERT_EQ(vocal.notes().size(), 1u);
  EXPECT_EQ(vocal.notes()[0].duration, TICKS_PER_BEAT);
  ASSERT_EQ(chord.notes().size(), 1u);
  EXPECT_GT(chord.notes()[0].duration, TICKS_PER_BEAT);
}

TEST(ExitPatternFinalHitTest, AddedBassIsTheRootOfTheFinalChord) {
  // A song ending on V gets its final-hit bass on G, not on the tonic.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(4);
  harmony.setChordTones({7, 11, 2});
  const Section section = makeSection(SectionType::Chorus, 4, 0, ExitPattern::FinalHit);

  MidiTrack bass;
  PostProcessor::applyEnhancedFinalHit(&bass, nullptr, nullptr, section, harmony,
                                       [](Tick tick) { return tick; });

  const Tick final_beat = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;
  size_t on_final_beat = 0;
  for (const auto& note : bass.notes()) {
    if (note.start_tick != final_beat) continue;
    ++on_final_beat;
    EXPECT_EQ(note.note % 12, 7) << "final-hit bass " << int(note.note) << " is not the root G";
  }
  ASSERT_EQ(on_final_beat, 1u);
}

TEST(ExitPatternFinalHitTest, FinalCrashTakesTheTimekeepingHand) {
  // Snare, hi-hat and crash on one tick ask for three hands; the crash replaces
  // the timekeeping stroke, as the kit's own section-entry accent does.
  test::StubHarmonyContext harmony;
  const Section section = makeSection(SectionType::Chorus, 4, 0, ExitPattern::FinalHit);
  const Tick final_beat = 4 * TICKS_PER_BAR - TICKS_PER_BEAT;

  MidiTrack drums_track;
  drums_track.addNote(NoteEventBuilder::create(final_beat, TICK_EIGHTH, drums::SD, 90));
  drums_track.addNote(NoteEventBuilder::create(final_beat, TICK_EIGHTH, drums::OHH, 80));
  drums_track.addNote(NoteEventBuilder::create(final_beat, TICK_EIGHTH, drums::RIDE, 80));
  drums_track.addNote(
      NoteEventBuilder::create(final_beat - TICK_EIGHTH, TICK_EIGHTH, drums::CHH, 70));

  PostProcessor::applyEnhancedFinalHit(nullptr, &drums_track, nullptr, section, harmony,
                                       [](Tick tick) { return tick; });

  bool crash = false;
  int hands = 0;
  bool earlier_hat = false;
  for (const auto& note : drums_track.notes()) {
    if (note.start_tick == final_beat - TICK_EIGHTH && note.note == drums::CHH) earlier_hat = true;
    if (note.start_tick != final_beat) continue;
    if (note.note == drums::CRASH) crash = true;
    if (note.note == drums::SD || note.note == drums::CRASH || note.note == drums::CHH ||
        note.note == drums::OHH || note.note == drums::RIDE) {
      ++hands;
    }
  }
  ASSERT_TRUE(crash);
  EXPECT_LE(hands, 2);
  EXPECT_TRUE(earlier_hat) << "only the stroke on the crash's own tick yields";
}

}  // namespace
}  // namespace midisketch
