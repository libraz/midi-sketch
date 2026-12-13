/**
 * @file vocal_chord_boundary_clip_test.cpp
 * @brief Tests for the clip that ends a vocal note at a chord change its pitch
 *        does not fit.
 */

#include <gtest/gtest.h>

#include <optional>

#include "core/basic_types.h"
#include "core/timing_constants.h"
#include "core/track_clash_gates.h"
#include "test_support/stub_harmony_context.h"

namespace midisketch {
namespace {

constexpr uint8_t kPitch = 64;
constexpr Tick kStart = 1440;
constexpr Tick kDuration = TICK_HALF;

/// A note crossing a change at 1920 by a quarter, as a non-chord tone.
ChordBoundaryInfo crossingAsNonChordTone() {
  ChordBoundaryInfo info;
  info.boundary_tick = 1920;
  info.overlap_ticks = TICK_QUARTER;
  info.next_degree = 3;
  info.safety = CrossBoundarySafety::NonChordTone;
  info.safe_duration = TICK_QUARTER;
  return info;
}

std::optional<Tick> clipWith(const ChordBoundaryInfo& info) {
  test::StubHarmonyContext harmony;
  harmony.setChordBoundaryInfo(info);
  return vocalChordBoundaryClip(harmony, kPitch, kStart, kDuration);
}

}  // namespace

TEST(VocalChordBoundaryClipTest, ANonChordToneHeldIntoTheChangeEndsAtTheBoundary) {
  EXPECT_EQ(clipWith(crossingAsNonChordTone()), std::optional<Tick>(TICK_QUARTER));
}

TEST(VocalChordBoundaryClipTest, AnAvoidNoteHeldIntoTheChangeEndsAtTheBoundary) {
  ChordBoundaryInfo info = crossingAsNonChordTone();
  info.safety = CrossBoundarySafety::AvoidNote;
  EXPECT_EQ(clipWith(info), std::optional<Tick>(TICK_QUARTER));
}

TEST(VocalChordBoundaryClipTest, ANoteThatReachesNoChangeIsLeftAlone) {
  ChordBoundaryInfo info = crossingAsNonChordTone();
  info.boundary_tick = 0;
  EXPECT_EQ(clipWith(info), std::nullopt);
}

TEST(VocalChordBoundaryClipTest, ATouchPastTheChangeIsLeftAlone) {
  ChordBoundaryInfo info = crossingAsNonChordTone();
  info.overlap_ticks = 19;
  EXPECT_EQ(clipWith(info), std::nullopt) << "under 20 ticks past the change is not a held note";
  info.overlap_ticks = 20;
  EXPECT_EQ(clipWith(info), std::optional<Tick>(TICK_QUARTER)) << "20 ticks is";
}

TEST(VocalChordBoundaryClipTest, APitchTheNextChordOwnsIsLeftAlone) {
  for (CrossBoundarySafety safety : {CrossBoundarySafety::ChordTone, CrossBoundarySafety::Tension,
                                     CrossBoundarySafety::NoBoundary}) {
    ChordBoundaryInfo info = crossingAsNonChordTone();
    info.safety = safety;
    EXPECT_EQ(clipWith(info), std::nullopt) << "safety " << static_cast<int>(safety);
  }
}

TEST(VocalChordBoundaryClipTest, ANoteStartingTooCloseToTheChangeIsLeftAlone) {
  ChordBoundaryInfo info = crossingAsNonChordTone();
  info.safe_duration = TICK_SIXTEENTH - 1;
  EXPECT_EQ(clipWith(info), std::nullopt) << "less than a 16th would be left";
  info.safe_duration = TICK_SIXTEENTH;
  EXPECT_EQ(clipWith(info), std::optional<Tick>(TICK_SIXTEENTH)) << "a 16th is enough";
}

}  // namespace midisketch
