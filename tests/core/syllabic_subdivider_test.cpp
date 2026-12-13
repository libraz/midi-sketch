/**
 * @file syllabic_subdivider_test.cpp
 * @brief Unit tests for syllabic subdivision (同音分割) functions.
 */

#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "core/basic_types.h"
#include "core/note_source.h"
#include "core/timing_constants.h"
#include "test_helpers/note_event_test_helper.h"
#include "track/vocal/syllabic_subdivision.h"

namespace midisketch {

namespace {

// Helper to create a NoteEvent
NoteEvent makeNote(Tick start, Tick duration, uint8_t pitch, uint8_t velocity = 80) {
  return NoteEventTestHelper::create(start, duration, pitch, velocity);
}

}  // namespace

// ============================================================================
// calcEffectiveSubRatio tests
// ============================================================================

TEST(SyllabicSubRatioTest, ZeroBaseReturnsZero) {
  EXPECT_FLOAT_EQ(calcEffectiveSubRatio(0.0f, 120, false), 0.0f);
}

TEST(SyllabicSubRatioTest, LowBpmHalvesRatio) {
  float result = calcEffectiveSubRatio(0.2f, 60, false);
  EXPECT_FLOAT_EQ(result, 0.2f * 0.5f);  // 0.1
}

TEST(SyllabicSubRatioTest, MidBpmFullRatio) {
  float result = calcEffectiveSubRatio(0.2f, 120, false);
  EXPECT_FLOAT_EQ(result, 0.2f * 1.0f);  // 0.2
}

TEST(SyllabicSubRatioTest, HighBpmIncreasesRatio) {
  float result = calcEffectiveSubRatio(0.2f, 160, false);
  EXPECT_FLOAT_EQ(result, 0.2f * 1.3f);  // 0.26
}

TEST(SyllabicSubRatioTest, VeryHighBpmCapped) {
  float result = calcEffectiveSubRatio(0.2f, 200, false);
  EXPECT_FLOAT_EQ(result, 0.2f * 1.3f);  // Capped at 1.3
}

TEST(SyllabicSubRatioTest, MoraTimedUsesTheSamePostProcessRatio) {
  float result = calcEffectiveSubRatio(0.2f, 120, true);
  EXPECT_FLOAT_EQ(result, 0.2f);  // Mora rhythm is selected before this pass.
}

TEST(SyllabicSubRatioTest, OutputCappedAtHalf) {
  // Very high base + high BPM should still be capped at 0.5
  float result = calcEffectiveSubRatio(0.5f, 160, false);
  EXPECT_LE(result, 0.5f);
}

TEST(SyllabicSubRatioTest, BpmInterpolation90) {
  float result = calcEffectiveSubRatio(0.2f, 90, false);
  // bpm_factor = 0.5 + (90-80)*0.0125 = 0.625
  EXPECT_NEAR(result, 0.2f * 0.625f, 0.001f);
}

TEST(SyllabicSubRatioTest, BpmInterpolation140) {
  float result = calcEffectiveSubRatio(0.2f, 140, false);
  // bpm_factor = 1.0 + (140-120)*0.0075 = 1.15
  EXPECT_NEAR(result, 0.2f * 1.15f, 0.001f);
}

// ============================================================================
// subdivideSyllabic tests
// ============================================================================

TEST(SyllabicSubdivideTest, EmptyInputReturnsEmpty) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> empty;
  auto result = subdivideSyllabic(empty, 0.5f, 120, 120.0f, rng);
  EXPECT_TRUE(result.empty());
}

TEST(SyllabicSubdivideTest, ZeroRatioPassthrough) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER * 2, 72),
  };
  auto result = subdivideSyllabic(notes, 0.0f, 120, 120.0f, rng);
  ASSERT_EQ(result.size(), 2u);
}

TEST(SyllabicSubdivideTest, ShortNotesNotSubdivided) {
  std::mt19937 rng(42);
  // Two eighth notes (< quarter note threshold)
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER / 2, 72),
      makeNote(TICK_QUARTER / 2, TICK_QUARTER / 2, 72),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);
  ASSERT_EQ(result.size(), 2u);
}

TEST(SyllabicSubdivideTest, LastNoteNotSubdivided) {
  std::mt19937 rng(42);
  // Single long note (last = only note → not subdivided)
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 4, 72),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);
  ASSERT_EQ(result.size(), 1u);
}

TEST(SyllabicSubdivideTest, NoteBeforeRestNotSubdivided) {
  std::mt19937 rng(42);
  // Half note followed by a rest gap, then another note
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72),
      makeNote(TICK_QUARTER * 3, TICK_QUARTER, 74),  // Gap of 1 quarter
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);
  ASSERT_EQ(result.size(), 2u);  // No subdivision due to gap
}

TEST(SyllabicSubdivideTest, TwoSplitCorrect) {
  std::mt19937 rng(42);
  // Half note (960 ticks) followed immediately by another note → eligible
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  // ratio=1.0 guarantees subdivision
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  // Should have 3+ notes (2 from split + 1 original second note)
  ASSERT_GE(result.size(), 3u);

  // All subdivided notes should have same pitch as original
  EXPECT_EQ(result[0].note, 72);
  EXPECT_EQ(result[1].note, 72);

  // Total duration of subdivided notes should equal original
  Tick total_dur = 0;
  for (size_t i = 0; i < result.size() - 1; ++i) {
    if (result[i].note == 72) {
      total_dur += result[i].duration;
    }
  }
  EXPECT_EQ(total_dur, TICK_QUARTER * 2);

  // Last note should be the original second note
  EXPECT_EQ(result.back().note, 74);
  EXPECT_EQ(result.back().start_tick, TICK_QUARTER * 2);
}

TEST(SyllabicSubdivideTest, SplitPartsKeepTheVelocity) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  ASSERT_GE(result.size(), 3u);
  for (const auto& note : result) {
    EXPECT_EQ(note.velocity, 80);
  }
}

TEST(SyllabicSubdivideTest, GridQuantization) {
  std::mt19937 rng(42);
  // Nine sixteenths: half of it or a quarter of it is off the grid unless floored.
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_SIXTEENTH * 9, 72, 80),
      makeNote(TICK_SIXTEENTH * 9, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  // A note on the 16th grid is cut into pieces that start and end on it.
  size_t pieces = 0;
  for (const auto& note : result) {
    if (note.note != 72) continue;
    ++pieces;
    EXPECT_EQ(note.start_tick % TICK_SIXTEENTH, 0u) << "piece at " << note.start_tick;
    EXPECT_EQ(note.duration % TICK_SIXTEENTH, 0u) << "piece at " << note.start_tick;
  }
  EXPECT_GE(pieces, 2u);
}

TEST(SyllabicSubdivideTest, AnOffGridNoteKeepsItsOwnGrid) {
  std::mt19937 rng(42);
  // A 32nd-grid note, as a style that writes 32nds produces.
  std::vector<NoteEvent> notes = {
      makeNote(TICK_32ND, TICK_SIXTEENTH * 9, 72, 80),
      makeNote(TICK_32ND + TICK_SIXTEENTH * 9, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  // The pieces step by 16th multiples from the note's own onset, and the last
  // one ends where the note ended.
  std::vector<NoteEvent> pieces;
  for (const auto& note : result) {
    if (note.note == 72) pieces.push_back(note);
  }
  ASSERT_GE(pieces.size(), 2u);
  for (size_t i = 0; i < pieces.size(); ++i) {
    EXPECT_EQ(pieces[i].start_tick % TICK_SIXTEENTH, TICK_32ND) << "piece " << i;
    if (i + 1 < pieces.size()) {
      EXPECT_EQ(pieces[i].duration % TICK_SIXTEENTH, 0u) << "piece " << i;
    }
  }
  EXPECT_EQ(pieces.back().start_tick + pieces.back().duration, TICK_32ND + TICK_SIXTEENTH * 9);
}

#ifdef MIDISKETCH_NOTE_PROVENANCE
TEST(SyllabicSubdivideTest, ProvenanceSet) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  for (size_t i = 0; i < result.size() - 1; ++i) {
    if (result[i].note == 72) {
      EXPECT_EQ(result[i].prov_source, static_cast<uint8_t>(NoteSource::SyllabicSub));
    }
  }
}
#endif

TEST(SyllabicSubdivideTest, HighBpmMinDurationRespected) {
  std::mt19937 rng(42);
  // At 180 BPM with min_ms=120, min_ticks = 120/1000 * (180/60) * 480 = 172.8 → 172
  // A quarter note (480 ticks) should still be splittable into 2 (240 each)
  // But an eighth note (240 ticks) should not
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER, 72, 80),
      makeNote(TICK_QUARTER, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 180, 120.0f, rng);

  // All note durations should respect min duration
  Tick min_ticks = static_cast<Tick>(120.0f / 1000.0f * (180.0f / 60.0f) * TICKS_PER_BEAT);
  for (const auto& note : result) {
    if (note.note == 72) {
      EXPECT_GE(note.duration, min_ticks)
          << "Note duration " << note.duration << " below min " << min_ticks;
    }
  }
}

TEST(SyllabicSubdivideTest, SplitPartsCarryTheMarker) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  ASSERT_GE(result.size(), 3u);
  for (size_t i = 0; i + 1 < result.size(); ++i) {
    EXPECT_TRUE(result[i].is_syllabic_subdivision);
  }
  EXPECT_FALSE(result.back().is_syllabic_subdivision);
}

TEST(SyllabicSubdivideTest, WordFinalNoteIsLeftWhole) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  notes[0].ends_word_group = true;
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  ASSERT_EQ(result.size(), 2u);
  EXPECT_EQ(result[0].duration, TICK_QUARTER * 2);
  EXPECT_FALSE(result[0].is_syllabic_subdivision);
}

TEST(SyllabicSubdivideTest, TernaryTemplateNoteIsLeftWhole) {
  std::mt19937 rng(42);
  std::vector<NoteEvent> notes = {
      makeNote(0, TICK_QUARTER * 2, 72, 80),
      makeNote(TICK_QUARTER * 2, TICK_QUARTER, 74, 80),
  };
  notes[0].ternary_grid = true;
  auto result = subdivideSyllabic(notes, 1.0f, 120, 120.0f, rng);

  ASSERT_EQ(result.size(), 2u);
  EXPECT_EQ(result[0].duration, TICK_QUARTER * 2);
  EXPECT_FALSE(result[0].is_syllabic_subdivision);
}

}  // namespace midisketch
