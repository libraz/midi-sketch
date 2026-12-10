/**
 * @file melody_embellishment_test.cpp
 * @brief Tests for melodic embellishment system, including pentatonic modes.
 */

#include "core/melody_embellishment.h"

#include <gtest/gtest.h>

#include "test_helpers/note_event_test_helper.h"
#include "test_support/stub_harmony_context.h"
#include "track/track.h"

namespace midisketch {
namespace {

// ============================================================================
// PentatonicMode Enum Tests
// ============================================================================

TEST(PentatonicModeTest, EnumValuesExist) {
  // Verify all three modes are distinct values
  EXPECT_NE(static_cast<uint8_t>(PentatonicMode::Major),
            static_cast<uint8_t>(PentatonicMode::Minor));
  EXPECT_NE(static_cast<uint8_t>(PentatonicMode::Minor),
            static_cast<uint8_t>(PentatonicMode::Blues));
  EXPECT_NE(static_cast<uint8_t>(PentatonicMode::Major),
            static_cast<uint8_t>(PentatonicMode::Blues));
}

class BoundaryHarmonyContext : public test::StubHarmonyContext {
 public:
  int8_t getChordDegreeAt(Tick tick) const override {
    return tick < TICKS_PER_BAR ? 3 : 0;  // F -> C
  }
};

TEST(NCTTypeTest, SuspensionTypeExists) {
  EXPECT_NE(static_cast<uint8_t>(NCTType::Suspension), static_cast<uint8_t>(NCTType::Anticipation));
  EXPECT_NE(static_cast<uint8_t>(NCTType::Suspension), static_cast<uint8_t>(NCTType::Tension));
}

TEST(MelodicEmbellisherTest, GeneratesSuspensionAtChordBoundary) {
  std::vector<NoteEvent> skeleton;
  skeleton.push_back(NoteEventTestHelper::create(TICKS_PER_BAR - TICK_EIGHTH, TICK_EIGHTH, 65, 80));
  skeleton.push_back(NoteEventTestHelper::create(TICKS_PER_BAR, TICK_QUARTER, 64, 80));
  // The line goes on: a note that ends the line is a close and is never split.
  skeleton.push_back(
      NoteEventTestHelper::create(TICKS_PER_BAR + TICK_QUARTER, TICK_QUARTER, 62, 80));

  EmbellishmentConfig config;
  config.chord_tone_ratio = 0.0f;
  config.passing_tone_ratio = 0.0f;
  config.neighbor_tone_ratio = 0.0f;
  config.appoggiatura_ratio = 0.0f;
  config.anticipation_ratio = 0.0f;
  config.suspension_ratio = 1.0f;
  config.syncopation_level = 0.0f;
  config.max_consecutive_ncts = 4;

  BoundaryHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(7);

  auto result = MelodicEmbellisher::embellish(skeleton, config, harmony, 0, rng);

  ASSERT_EQ(result.size(), 4u);
  EXPECT_EQ(result[0].note, 65);
  EXPECT_EQ(result[1].start_tick, TICKS_PER_BAR);
  EXPECT_EQ(result[1].note, 65);
  EXPECT_EQ(result[2].note, 64);
  EXPECT_EQ(result[1].start_tick + result[1].duration, result[2].start_tick);
  EXPECT_EQ(result[3].note, 62);
}

TEST(MelodicEmbellisherTest, PassingToneDoesNotFillProtectedBreathRange) {
  std::vector<NoteEvent> skeleton = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 60, 80),
      NoteEventTestHelper::create(TICK_HALF, TICK_QUARTER, 67, 80),
  };
  EmbellishmentConfig config;
  config.chord_tone_ratio = 0.0f;
  config.passing_tone_ratio = 1.0f;
  config.neighbor_tone_ratio = 0.0f;
  config.appoggiatura_ratio = 0.0f;
  config.anticipation_ratio = 0.0f;
  config.suspension_ratio = 0.0f;

  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  std::mt19937 rng(42);
  const std::vector<std::pair<Tick, Tick>> breath_ranges = {{TICK_QUARTER, TICK_HALF}};

  auto result = MelodicEmbellisher::embellish(skeleton, config, harmony, 0, rng, breath_ranges);

  for (const auto& note : result) {
    const Tick note_end = note.start_tick + note.duration;
    EXPECT_FALSE(note.start_tick < TICK_HALF && note_end > TICK_QUARTER)
        << "No ornament may enter the protected breath range";
  }
}

// Every figure that splits a note honours the protected phrase close, not only
// the two that insert a separate note. Each case first shows the figure fires
// on its fixture, so the protected run cannot pass by the figure never firing.
TEST(MelodicEmbellisherTest, SplittingFiguresLeaveAProtectedCloseUnsplit) {
  enum class Figure { Suspension, Neighbor, Appoggiatura };
  for (Figure figure : {Figure::Suspension, Figure::Neighbor, Figure::Appoggiatura}) {
    SCOPED_TRACE(static_cast<int>(figure));
    std::vector<NoteEvent> skeleton;
    if (figure == Figure::Suspension) {
      skeleton.push_back(
          NoteEventTestHelper::create(TICKS_PER_BAR - TICK_EIGHTH, TICK_EIGHTH, 65, 80));
      skeleton.push_back(NoteEventTestHelper::create(TICKS_PER_BAR, TICK_QUARTER, 64, 80));
    } else if (figure == Figure::Neighbor) {
      skeleton.push_back(NoteEventTestHelper::create(TICK_QUARTER, TICK_HALF, 64, 80));
    } else {
      skeleton.push_back(NoteEventTestHelper::create(TICKS_PER_BAR, TICK_HALF, 64, 80));
    }
    const NoteEvent target = skeleton.back();
    // The line goes on past the target, so only the range below protects it.
    skeleton.push_back(
        NoteEventTestHelper::create(target.start_tick + target.duration, TICK_QUARTER, 62, 80));

    EmbellishmentConfig config;
    config.chord_tone_ratio = 0.0f;
    config.passing_tone_ratio = 0.0f;
    config.anticipation_ratio = 0.0f;
    config.suspension_ratio = figure == Figure::Suspension ? 1.0f : 0.0f;
    config.neighbor_tone_ratio = figure == Figure::Neighbor ? 1.0f : 0.0f;
    config.appoggiatura_ratio = figure == Figure::Appoggiatura ? 1.0f : 0.0f;
    config.syncopation_level = 0.0f;
    config.max_consecutive_ncts = 4;

    BoundaryHarmonyContext harmony;
    harmony.setAllPitchesSafe(true);
    std::mt19937 free_rng(7);
    auto free_result = MelodicEmbellisher::embellish(skeleton, config, harmony, 0, free_rng);
    ASSERT_GT(free_result.size(), skeleton.size()) << "fixture must let the figure fire";

    const std::vector<std::pair<Tick, Tick>> close = {
        {target.start_tick, target.start_tick + target.duration}};
    std::mt19937 rng(7);
    auto result = MelodicEmbellisher::embellish(skeleton, config, harmony, 0, rng, close);
    EXPECT_EQ(result.size(), skeleton.size()) << "a protected close must stay one note";
  }
}

// A note followed by a beat or more of silence, or by nothing, closes a line
// the phrase plan does not know about and stays one note; the same note with
// the line going straight on is split, so the close is what holds it.
TEST(MelodicEmbellisherTest, ANoteBeforeABeatOfSilenceIsAClose) {
  EmbellishmentConfig config;
  config.chord_tone_ratio = 0.0f;
  config.passing_tone_ratio = 0.0f;
  config.anticipation_ratio = 0.0f;
  config.suspension_ratio = 0.0f;
  config.neighbor_tone_ratio = 1.0f;
  config.appoggiatura_ratio = 0.0f;
  config.syncopation_level = 0.0f;
  config.max_consecutive_ncts = 4;
  BoundaryHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);

  const NoteEvent target = NoteEventTestHelper::create(TICK_QUARTER, TICK_HALF, 64, 80);
  const Tick target_end = target.start_tick + target.duration;
  auto run = [&](std::vector<NoteEvent> skeleton) {
    std::mt19937 rng(7);
    return MelodicEmbellisher::embellish(skeleton, config, harmony, 0, rng);
  };
  auto target_pieces = [&](const std::vector<NoteEvent>& result) {
    int pieces = 0;
    for (const auto& note : result) {
      if (note.start_tick >= target.start_tick && note.start_tick < target_end) ++pieces;
    }
    return pieces;
  };

  const auto goes_on = run({target, NoteEventTestHelper::create(target_end, TICK_QUARTER, 62, 80)});
  ASSERT_GT(target_pieces(goes_on), 1) << "fixture must let the figure fire";

  const auto silence =
      run({target, NoteEventTestHelper::create(target_end + TICKS_PER_BEAT, TICK_QUARTER, 62, 80)});
  EXPECT_EQ(target_pieces(silence), 1) << "a beat of silence after it makes the note a close";

  const auto last = run({target});
  EXPECT_EQ(target_pieces(last), 1) << "the last note is a close";
}

// ============================================================================
// EmbellishmentConfig Tests
// ============================================================================

TEST(EmbellishmentConfigTest, DefaultPrefersPentatonic) {
  EmbellishmentConfig config;
  EXPECT_TRUE(config.prefer_pentatonic);
}

// ============================================================================
// isInPentatonic Tests (broadened to accept major + minor pentatonic)
// ============================================================================

TEST(IsInPentatonicTest, MajorPentatonicNotesAccepted) {
  // C major pentatonic: C(0), D(2), E(4), G(7), A(9)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(0, 0));  // C
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(2, 0));  // D
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(4, 0));  // E
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(7, 0));  // G
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(9, 0));  // A
}

TEST(IsInPentatonicTest, MinorPentatonicNotesAccepted) {
  // C minor pentatonic: C(0), Eb(3), F(5), G(7), Bb(10)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(0, 0));   // C (shared)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(3, 0));   // Eb
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(5, 0));   // F
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(7, 0));   // G (shared)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(10, 0));  // Bb
}

TEST(IsInPentatonicTest, NonPentatonicNotesRejected) {
  // Notes not in either major or minor pentatonic of C:
  // Major penta: 0,2,4,7,9  Minor penta: 0,3,5,7,10
  // Union: 0,2,3,4,5,7,9,10
  // Rejected: 1(Db), 6(F#), 8(Ab), 11(B)
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonic(1, 0));   // Db
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonic(6, 0));   // F#
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonic(8, 0));   // Ab
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonic(11, 0));  // B
}

TEST(IsInPentatonicTest, KeyOffsetWorks) {
  // D major pentatonic (key_offset=2): D(2), E(4), F#(6), A(9), B(11)
  // In absolute pitch classes: 2,4,6,9,11
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(2, 2));   // D (root)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(4, 2));   // E
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(6, 2));   // F#
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(9, 2));   // A
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonic(11, 2));  // B
}

// ============================================================================
// isInPentatonicMode Tests
// ============================================================================

TEST(IsInPentatonicModeTest, MajorModeMatchesMajorPentatonic) {
  // C major pentatonic: C(0), D(2), E(4), G(7), A(9)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(0, 0, PentatonicMode::Major));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(2, 0, PentatonicMode::Major));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(4, 0, PentatonicMode::Major));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(7, 0, PentatonicMode::Major));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(9, 0, PentatonicMode::Major));

  // Not in major pentatonic
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(1, 0, PentatonicMode::Major));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(3, 0, PentatonicMode::Major));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(5, 0, PentatonicMode::Major));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(6, 0, PentatonicMode::Major));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(10, 0, PentatonicMode::Major));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(11, 0, PentatonicMode::Major));
}

TEST(IsInPentatonicModeTest, MinorModeMatchesMinorPentatonic) {
  // C minor pentatonic: C(0), Eb(3), F(5), G(7), Bb(10)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(0, 0, PentatonicMode::Minor));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(3, 0, PentatonicMode::Minor));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(5, 0, PentatonicMode::Minor));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(7, 0, PentatonicMode::Minor));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(10, 0, PentatonicMode::Minor));

  // Not in minor pentatonic
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(1, 0, PentatonicMode::Minor));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(2, 0, PentatonicMode::Minor));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(4, 0, PentatonicMode::Minor));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(6, 0, PentatonicMode::Minor));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(9, 0, PentatonicMode::Minor));
}

TEST(IsInPentatonicModeTest, BluesModeMatchesBluesScale) {
  // C blues scale: C(0), Eb(3), F(5), F#(6), G(7), Bb(10)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(0, 0, PentatonicMode::Blues));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(3, 0, PentatonicMode::Blues));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(5, 0, PentatonicMode::Blues));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(6, 0, PentatonicMode::Blues));  // Blue note
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(7, 0, PentatonicMode::Blues));
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(10, 0, PentatonicMode::Blues));

  // Not in blues scale
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(1, 0, PentatonicMode::Blues));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(2, 0, PentatonicMode::Blues));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(4, 0, PentatonicMode::Blues));
  EXPECT_FALSE(MelodicEmbellisher::isInPentatonicMode(9, 0, PentatonicMode::Blues));
}

TEST(IsInPentatonicModeTest, KeyOffsetWorksForAllModes) {
  // G major pentatonic (key_offset=7): G(7), A(9), B(11), D(2), E(4)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(7, 7, PentatonicMode::Major));   // G (root)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(9, 7, PentatonicMode::Major));   // A
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(11, 7, PentatonicMode::Major));  // B
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(2, 7, PentatonicMode::Major));   // D
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(4, 7, PentatonicMode::Major));   // E

  // G minor pentatonic (key_offset=7): G(7), Bb(10), C(0), D(2), F(5)
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(7, 7, PentatonicMode::Minor));   // G
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(10, 7, PentatonicMode::Minor));  // Bb
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(0, 7, PentatonicMode::Minor));   // C
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(2, 7, PentatonicMode::Minor));   // D
  EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(5, 7, PentatonicMode::Minor));   // F

  // G blues (key_offset=7): G(7), Bb(10), C(0), Db(1), D(2), F(5)
  EXPECT_TRUE(
      MelodicEmbellisher::isInPentatonicMode(1, 7, PentatonicMode::Blues));  // Db (blue note)
}

// ============================================================================
// getConfigForMood Tests - Pentatonic Mode Assignment
// ============================================================================

TEST(GetConfigForMoodTest, PentatonicSteppingFollowsTheMoodFamily) {
  EXPECT_TRUE(MelodicEmbellisher::getConfigForMood(Mood::BrightUpbeat).prefer_pentatonic);
  EXPECT_TRUE(MelodicEmbellisher::getConfigForMood(Mood::Ballad).prefer_pentatonic);
  EXPECT_TRUE(MelodicEmbellisher::getConfigForMood(Mood::StraightPop).prefer_pentatonic);
  // Dark and jazz moods step through the full scale and take chromatic approaches.
  EXPECT_FALSE(MelodicEmbellisher::getConfigForMood(Mood::DarkPop).prefer_pentatonic);
  EXPECT_FALSE(MelodicEmbellisher::getConfigForMood(Mood::CityPop).prefer_pentatonic);
}

// ============================================================================
// Scale Content Verification Tests
// ============================================================================

TEST(ScaleContentTest, MajorPentatonicHasFiveNotes) {
  int count = 0;
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    if (MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Major)) {
      ++count;
    }
  }
  EXPECT_EQ(count, 5);
}

TEST(ScaleContentTest, MinorPentatonicHasFiveNotes) {
  int count = 0;
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    if (MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Minor)) {
      ++count;
    }
  }
  EXPECT_EQ(count, 5);
}

TEST(ScaleContentTest, BluesScaleHasSixNotes) {
  int count = 0;
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    if (MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Blues)) {
      ++count;
    }
  }
  EXPECT_EQ(count, 6);
}

TEST(ScaleContentTest, BluesScaleIsSupersetOfMinorPentatonic) {
  // Every note in minor pentatonic should also be in blues scale
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    if (MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Minor)) {
      EXPECT_TRUE(MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Blues))
          << "Pitch class " << pitch_class << " is in minor pentatonic but not blues scale";
    }
  }
}

TEST(ScaleContentTest, BroadenedPentatonicIsUnionOfMajorAndMinor) {
  // isInPentatonic should accept the union of major and minor pentatonic
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    bool in_major = MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Major);
    bool in_minor = MelodicEmbellisher::isInPentatonicMode(pitch_class, 0, PentatonicMode::Minor);
    bool in_broad = MelodicEmbellisher::isInPentatonic(pitch_class, 0);

    EXPECT_EQ(in_broad, in_major || in_minor) << "Mismatch for pitch class " << pitch_class;
  }
}

// ============================================================================
// Beat Strength Tests (existing function, ensure it still works)
// ============================================================================

TEST(BeatStrengthTest, Beat1IsStrong) {
  EXPECT_EQ(MelodicEmbellisher::getBeatStrength(0), BeatStrength::Strong);
}

TEST(BeatStrengthTest, Beat3IsStrong) {
  // Beat 3 at tick 960 (TICKS_PER_BEAT * 2 = 480 * 2 = 960)
  EXPECT_EQ(MelodicEmbellisher::getBeatStrength(960), BeatStrength::Strong);
}

TEST(BeatStrengthTest, Beat2IsMedium) {
  // Beat 2 at tick 480
  EXPECT_EQ(MelodicEmbellisher::getBeatStrength(480), BeatStrength::Medium);
}

TEST(BeatStrengthTest, OffBeatIsWeak) {
  // 8th note off-beat at tick 240 (TICK_EIGHTH = 240)
  EXPECT_EQ(MelodicEmbellisher::getBeatStrength(240), BeatStrength::Weak);
}

// ============================================================================
// "Setsunai" Expression Enhancement Tests
// ============================================================================

TEST(SetsunaiExpressionTest, BalladMoodHasIncreasedTensionRatio) {
  auto config = MelodicEmbellisher::getConfigForMood(Mood::Ballad);
  EXPECT_TRUE(config.enable_tensions);
  EXPECT_FLOAT_EQ(config.tension_ratio, 0.06f)
      << "Ballad tension_ratio should be 0.06 for richer emotional color";
}

TEST(SetsunaiExpressionTest, SentimentalMoodHasIncreasedTensionRatio) {
  auto config = MelodicEmbellisher::getConfigForMood(Mood::Sentimental);
  EXPECT_TRUE(config.enable_tensions);
  EXPECT_FLOAT_EQ(config.tension_ratio, 0.06f);
}

TEST(SetsunaiExpressionTest, BridgeSectionBoostsAppoggiatura) {
  auto config = MelodicEmbellisher::getConfigForMood(Mood::Ballad);
  config.adjustForSection(SectionType::Bridge);

  // Bridge applies 1.3x to appoggiatura before the general NCT scaling
  // The exact value depends on nct_multiplier (1.4x) but appoggiatura
  // should be relatively higher than other NCTs after bridge adjustment
  EXPECT_GT(config.appoggiatura_ratio, 0.0f)
      << "Bridge appoggiatura should remain positive after adjustment";

  // Verify bridge gives higher appoggiatura than verse
  auto verse_config = MelodicEmbellisher::getConfigForMood(Mood::Ballad);
  verse_config.adjustForSection(SectionType::A);
  EXPECT_GT(config.appoggiatura_ratio, verse_config.appoggiatura_ratio)
      << "Bridge appoggiatura should be higher than verse appoggiatura";
}

TEST(SetsunaiExpressionTest, EmotionalPopSameTensionAsBallad) {
  auto ballad = MelodicEmbellisher::getConfigForMood(Mood::Ballad);
  auto emotional = MelodicEmbellisher::getConfigForMood(Mood::EmotionalPop);
  EXPECT_FLOAT_EQ(ballad.tension_ratio, emotional.tension_ratio);
}

}  // namespace
}  // namespace midisketch
