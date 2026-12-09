/**
 * @file rewrite_pitch_guard_test.cpp
 * @brief Tests for where a late pass may move a pitch.
 *
 * The guard is the only harmony check a post-generation rewrite still runs, so
 * it has to judge the chord the timeline registered, extension included: a
 * suspension displaces the third, and a registered major seventh is the
 * chord's own tone rather than its avoid note.
 */

#include "core/rewrite_pitch_guard.h"

#include <gtest/gtest.h>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/harmony_context.h"
#include "core/timing_constants.h"

namespace midisketch {
namespace {

class RewritePitchGuardTest : public ::testing::Test {
 protected:
  void SetUp() override {
    Section section(SectionType::A);
    section.name = "A";
    section.bars = 4;
    section.start_bar = 0;
    section.start_tick = 0;
    harmony_.initialize(Arrangement({section}), getChordProgression(0), Mood::StraightPop);
    ASSERT_EQ(harmony_.getChordDegreeAt(0), 0) << "the first bar must sound I";
  }

  HarmonyContext harmony_;
};

TEST_F(RewritePitchGuardTest, ClampMovesOffTheThirdASuspensionDisplaced) {
  harmony_.registerChordReplacement(0, TICKS_PER_BAR, 0, ChordExtension::Sus4, false);

  const uint8_t landed = clampScalePitchAvoidingChord(64, 0, harmony_, 48, 84);  // E4 over Csus4
  EXPECT_NE(landed % 12, 4) << "landed on the third the sus4 displaced";
  EXPECT_EQ(clampScalePitchAvoidingChord(65, 0, harmony_, 48, 84), 65)
      << "the sus4's own fourth was moved";
}

TEST_F(RewritePitchGuardTest, ClampKeepsTheSeventhARegisteredMaj7Owns) {
  harmony_.registerChordReplacement(0, TICKS_PER_BAR, 0, ChordExtension::Maj7, false);

  EXPECT_EQ(clampScalePitchAvoidingChord(71, 0, harmony_, 48, 84), 71)
      << "B4 moved off Cmaj7, whose seventh it is";
}

TEST_F(RewritePitchGuardTest, SpanSeesASuspensionArriveOnTheSameDegree) {
  const Tick sus_start = 2 * TICKS_PER_BEAT;
  harmony_.registerChordReplacement(sus_start, TICKS_PER_BAR, 0, ChordExtension::Sus4, false);
  ASSERT_EQ(harmony_.getChordDegreeAt(sus_start), 0);

  EXPECT_FALSE(isAvoidNoteOverSpan(64, 0, sus_start, harmony_)) << "E4 over plain C is its third";
  EXPECT_TRUE(isAvoidNoteOverSpan(64, 0, TICKS_PER_BAR, harmony_))
      << "E4 held into Csus4 was not judged against the suspension";
}

}  // namespace
}  // namespace midisketch
