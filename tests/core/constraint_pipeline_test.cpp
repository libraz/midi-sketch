/**
 * @file constraint_pipeline_test.cpp
 * @brief Tests for melody constraint pipeline functions.
 *
 * Tests clampToChordBoundary, clampToPhraseBoundary, findChordToneInDirection, applyAllDurationConstraints,
 * absorbShortFinalNote.
 */

#include "track/melody/constraint_pipeline.h"

#include <gtest/gtest.h>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/harmony_context.h"
#include "core/timing_constants.h"
#include "test_helpers/note_event_test_helper.h"
#include "test_support/stub_harmony_context.h"

using namespace midisketch;
using namespace midisketch::melody;

// ============================================================================
// clampToPhraseBoundary Tests
// ============================================================================

TEST(ConstraintPipelineTest, ClampToPhrase_NoteWithinBoundary) {
  // Note: start=0, duration=480, phrase_end=960 => no clamp needed
  Tick result = clampToPhraseBoundary(0, 480, 960);
  EXPECT_EQ(result, 480u);
}

TEST(ConstraintPipelineTest, ClampToPhrase_NoteExceedsBoundary) {
  // Note: start=480, duration=960, phrase_end=960
  // note_end = 1440 > 960, so clamp: 960 - 480 = 480
  Tick result = clampToPhraseBoundary(480, 960, 960);
  EXPECT_EQ(result, 480u);
}

TEST(ConstraintPipelineTest, ClampToPhrase_NoteExactlyAtBoundary) {
  // Note: start=0, duration=960, phrase_end=960
  // note_end = 960 = phrase_end, so no clamp (<=)
  Tick result = clampToPhraseBoundary(0, 960, 960);
  EXPECT_EQ(result, 960u);
}

TEST(ConstraintPipelineTest, ClampToPhrase_TooCloseForMinDuration) {
  // Note: start=950, duration=480, phrase_end=960
  // new_duration = 960 - 950 = 10, which < TICK_SIXTEENTH (120)
  // Keep original
  Tick result = clampToPhraseBoundary(950, 480, 960);
  EXPECT_EQ(result, 480u);
}

TEST(ConstraintPipelineTest, ClampToPhrase_PhraseEndBeforeStart) {
  // Edge case: phrase_end <= note_start
  Tick result = clampToPhraseBoundary(960, 480, 480);
  EXPECT_EQ(result, 480u);  // Unchanged
}

// ============================================================================
// clampToChordBoundary Tests (with real HarmonyContext)
// ============================================================================

class ChordBoundaryClampTest : public ::testing::Test {
 protected:
  void SetUp() override {
    Section chorus(SectionType::Chorus);
    chorus.start_tick = 0;
    chorus.bars = 8;
    chorus.name = "Chorus";
    arrangement_ = Arrangement({chorus});
    progression_ = getChordProgression(0);  // I-V-vi-IV
    harmony_.initialize(arrangement_, progression_, Mood::StraightPop);
  }

  Arrangement arrangement_;
  ChordProgression progression_;
  HarmonyContext harmony_;
};

TEST_F(ChordBoundaryClampTest, NoBoundary_ReturnsOriginal) {
  // Short note within bar 1 (I chord) - no boundary crossing
  Tick result = clampToChordBoundary(0, 480, harmony_, 65);  // F4
  EXPECT_EQ(result, 480u);
}

TEST_F(ChordBoundaryClampTest, PitchZero_ReturnsOriginal) {
  Tick result = clampToChordBoundary(0, 1920, harmony_, 0);
  EXPECT_EQ(result, 1920u);
}

TEST_F(ChordBoundaryClampTest, ChordToneInNextChord_NoClip) {
  // G4 (67) is chord tone in both I and V
  // Note: start=960, duration=1920, crosses boundary at 1920
  Tick result = clampToChordBoundary(960, 1920, harmony_, 67);
  EXPECT_EQ(result, 1920u);  // G is chord tone in V, no clip
}

TEST_F(ChordBoundaryClampTest, NonChordTone_Clips) {
  // F4 (65) is NonChordTone in V(G-B-D)
  // Note: start=960, duration=1920, crosses boundary at 1920
  Tick result = clampToChordBoundary(960, 1920, harmony_, 65);
  EXPECT_LT(result, 1920u);  // Should be clipped
}

// ============================================================================
// findChordToneInDirection Tests
// ============================================================================

TEST(ConstraintPipelineTest, FindChordTone_Ascending) {
  // From C4 (60), chord I (degree 0 = C-E-G), ascending
  int result = findChordToneInDirection(60, 0, 1, 48, 84);
  EXPECT_GT(result, 60);
  // Should be E4 (64) or G4 (67) - nearest ascending chord tone
  int pc = result % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7);
}

TEST(ConstraintPipelineTest, FindChordTone_Descending) {
  // From G4 (67), chord I (degree 0 = C-E-G), descending
  int result = findChordToneInDirection(67, 0, -1, 48, 84);
  EXPECT_LT(result, 67);
  int pc = result % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7);
}

TEST(ConstraintPipelineTest, FindChordTone_NearestWhenNoDirection) {
  // Direction 0: nearest chord tone (could be up or down)
  int result = findChordToneInDirection(61, 0, 0, 48, 84);
  int pc = result % 12;
  EXPECT_TRUE(pc == 0 || pc == 4 || pc == 7);
  // C#4 (61) -> nearest should be C4 (60) (dist=1) rather than E4 (64) (dist=3)
  EXPECT_EQ(result, 60);
}

TEST(ConstraintPipelineTest, FindChordTone_RespectsMaxInterval) {
  // From C4 (60), ascending, max_interval = 3 => can only reach up to 63
  // Chord tones: C(0), E(4), G(7). E4 = 64 is 4 semitones away (> 3).
  int result = findChordToneInDirection(60, 0, 1, 48, 84, 3);
  // No chord tone within 3 semitones ascending from 60 (next is E4=64, 4 away)
  EXPECT_EQ(result, 60);  // Falls back to current pitch
}

TEST(ConstraintPipelineTest, FindChordTone_RespectsVocalRange) {
  // From C6 (84), ascending, but vocal_high = 84
  int result = findChordToneInDirection(84, 0, 1, 48, 84);
  EXPECT_EQ(result, 84);  // Can't go higher
}

TEST(ConstraintPipelineTest, FindChordTone_DifferentChord) {
  // Chord V (degree 4) = G-B-D: pitch classes 7, 11, 2
  int result = findChordToneInDirection(65, 4, 1, 48, 84);
  EXPECT_GT(result, 65);
  int pc = result % 12;
  EXPECT_TRUE(pc == 7 || pc == 11 || pc == 2);
}

// ============================================================================
// applyAllDurationConstraints Tests
// ============================================================================

TEST_F(ChordBoundaryClampTest, AllConstraints_CombinesCorrectly) {
  // Note within bar, not crossing chord boundary, within phrase
  Tick result = applyAllDurationConstraints(0, TICK_QUARTER, harmony_, TICK_WHOLE * 4, 60);

  // No chord boundary clip, within phrase
  EXPECT_EQ(result, 480u);
}

TEST_F(ChordBoundaryClampTest, AllConstraints_PhraseClampTakesPriority) {
  // Note near phrase end: start=900, duration=480, phrase_end=960.
  // Phrase clamp: 960-900=60 < TICK_SIXTEENTH, so the original length is kept.
  Tick result = applyAllDurationConstraints(900, TICK_QUARTER, harmony_, 960, 60);
  // clampToPhraseBoundary: 900+480=1380 > 960, new_dur=60 < 120 => keep 480
  EXPECT_EQ(result, 480u);
}

// ============================================================================
// absorbShortFinalNote Tests
// ============================================================================

namespace {

std::vector<NoteEvent> shortEnding() {
  // The and of four held an eighth triplet, then beat two of the next bar just under a quarter.
  return {NoteEventTestHelper::create(TICKS_PER_BAR - TICK_EIGHTH, TICK_EIGHTH_TRIPLET, 64, 80),
          NoteEventTestHelper::create(TICKS_PER_BAR + TICK_QUARTER, TICK_QUARTER - 10, 64, 80)};
}

ChordBoundaryInfo barLineChange(CrossBoundarySafety safety, Tick safe_duration) {
  ChordBoundaryInfo info;
  info.boundary_tick = TICKS_PER_BAR;
  info.overlap_ticks = TICK_QUARTER * 2;
  info.safety = safety;
  info.safe_duration = safe_duration;
  return info;
}

}  // namespace

TEST(ConstraintPipelineTest, AbsorbShortFinalNote_KeepsANoteThePreviousCannotReach) {
  auto notes = shortEnding();
  const std::vector<NoteEvent> written = notes;
  test::StubHarmonyContext harmony;
  // The previous note can be held only to the bar line, short of the final note.
  harmony.setChordBoundaryInfo(barLineChange(CrossBoundarySafety::NonChordTone, TICK_EIGHTH));

  EXPECT_FALSE(absorbShortFinalNote(notes, harmony));
  ASSERT_EQ(notes.size(), 2u);
  EXPECT_EQ(notes[0].duration, written[0].duration);
  EXPECT_EQ(notes[1].start_tick, written[1].start_tick);
  EXPECT_EQ(notes[1].duration, written[1].duration);
}

TEST(ConstraintPipelineTest, AbsorbShortFinalNote_FoldsANoteThePreviousReaches) {
  auto notes = shortEnding();
  const Tick end = notes[1].start_tick + notes[1].duration;
  test::StubHarmonyContext harmony;
  harmony.setChordBoundaryInfo(barLineChange(CrossBoundarySafety::ChordTone, 0));

  EXPECT_TRUE(absorbShortFinalNote(notes, harmony));
  ASSERT_EQ(notes.size(), 1u);
  EXPECT_EQ(notes[0].start_tick + notes[0].duration, end);
}

TEST(ConstraintPipelineTest, AbsorbShortFinalNote_DropsANoteThePreviousCannotExtendToward) {
  auto notes = shortEnding();
  const Tick prev_duration = notes[0].duration;
  test::StubHarmonyContext harmony;
  harmony.setChordBoundaryInfo(barLineChange(CrossBoundarySafety::NonChordTone, prev_duration));

  EXPECT_TRUE(absorbShortFinalNote(notes, harmony));
  ASSERT_EQ(notes.size(), 1u);
  EXPECT_EQ(notes[0].duration, prev_duration);
}
