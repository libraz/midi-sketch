/**
 * @file section_dynamics_test.cpp
 * @brief The drive control reaches the drum kit's groove pocket on its own.
 */

#include <gtest/gtest.h>

#include <vector>

#include "core/generator.h"
#include "core/midi_track.h"
#include "core/mood_utils.h"
#include "core/post_processor.h"
#include "test_support/generator_test_fixture.h"

namespace midisketch {
namespace {

// ============================================================================
// Drive reaches the kit on its own
// ============================================================================

class DriveTimingTest : public test::GeneratorTestFixture {
 protected:
  void SetUp() override {
    test::GeneratorTestFixture::SetUp();
    // Traditional declares no drum style hint, so the groove profile follows the
    // mood and can be reproduced outside the pipeline.
    params_.blueprint_id = 0;
    params_.drums_enabled = true;
    params_.seed = 12345;
    params_.bpm = 0;
    params_.humanize = false;
  }

  std::vector<Tick> drumOnsets() const {
    std::vector<Tick> onsets;
    for (const auto& note : song().drums().notes()) onsets.push_back(note.start_tick);
    return onsets;
  }

  /// @brief Share of drum hits sitting exactly on the sixteenth-note grid.
  ///
  /// The kit is written on the grid, so this reads whether a groove pocket was
  /// applied at all. It survives the fact that drive also changes what the
  /// generator writes: the count of hits may differ, the share still answers
  /// the question.
  float onGridShare() const {
    const auto& notes = song().drums().notes();
    if (notes.empty()) return 0.0f;
    int on_grid = 0;
    for (const auto& note : notes) on_grid += (note.start_tick % TICK_SIXTEENTH == 0);
    return static_cast<float>(on_grid) / static_cast<float>(notes.size());
  }
};

TEST_F(DriveTimingTest, DriveMovesTheKitWithoutHumanize) {
  params_.drive_feel = 50;
  generate();
  ASSERT_FALSE(song().drums().notes().empty());
  float neutral_share = onGridShare();

  params_.drive_feel = 100;
  generate();
  float driving_share = onGridShare();

  EXPECT_FLOAT_EQ(neutral_share, 1.0f) << "neutral drive should leave the kit on the grid";
  EXPECT_LT(driving_share, 0.9f) << "--drive did not reach the drum kit without --humanize";
}

TEST_F(DriveTimingTest, NeutralDriveWithoutHumanizeLeavesTheKitOnTheGrid) {
  // Nothing was asked for, so nothing moves: the pocket is skipped entirely
  // rather than applied at some default strength.
  params_.drive_feel = 50;
  generate();
  std::vector<Tick> neutral = drumOnsets();
  ASSERT_FALSE(neutral.empty());

  MidiTrack copy;
  for (const auto& note : song().drums().notes()) copy.addNote(note);
  MidiTrack bass_copy;
  MidiTrack vocal_copy;
  PostProcessor::applyMicroTimingOffsets(vocal_copy, bass_copy, copy, nullptr, params_.drive_feel,
                                         params_.vocal_style, getMoodDrumStyle(params_.mood),
                                         /*humanize_timing=*/0.0f, params_.paradigm);
  for (size_t i = 0; i < neutral.size(); ++i) {
    EXPECT_EQ(copy.notes()[i].start_tick, neutral[i]);
  }
}

TEST_F(DriveTimingTest, TheGroovePocketIsAppliedExactlyOnce) {
  // A pass that both switches on with --humanize and stands on its own is easy
  // to end up calling twice. The shipped output must match one application of
  // the offsets, not two.
  params_.drive_feel = 50;
  generate();
  MidiTrack unshifted;  // neutral drive + no humanize applies no pocket at all
  for (const auto& note : song().drums().notes()) unshifted.addNote(note);

  params_.humanize = true;
  generate();
  std::vector<Tick> shipped = drumOnsets();

  MidiTrack bass_copy;
  MidiTrack vocal_copy;
  PostProcessor::applyMicroTimingOffsets(
      vocal_copy, bass_copy, unshifted, nullptr, params_.drive_feel, params_.vocal_style,
      getMoodDrumStyle(params_.mood), params_.humanize_timing, params_.paradigm);

  ASSERT_EQ(unshifted.notes().size(), shipped.size());
  for (size_t i = 0; i < shipped.size(); ++i) {
    EXPECT_EQ(unshifted.notes()[i].start_tick, shipped[i])
        << "note " << i << " moved by something other than one application of the pocket";
  }
}

}  // namespace
}  // namespace midisketch
