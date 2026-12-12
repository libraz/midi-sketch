/**
 * @file guitar_collision_test.cpp
 * @brief Tests for role-aware passing-tone tolerance and guitar voicing safety.
 *
 * Background: Guitar strums and power chords are sustained vertical harmony,
 * not melodic passing tones. Before the role-aware fix, the duration-aware
 * passing-tone exemption (isToleratedPassingTone) tolerated brief M2/m2 overlaps
 * even for guitar chordal hits, so unresolved Guitar/Motif/Aux/Chord major-2nd
 * clashes slipped through. These tests verify:
 *   1. isSustainedHarmonicRole / isToleratedPassingTone role-awareness.
 *   2. Guitar power-chord pitch builder respects kGuitarHigh (via output range).
 *   3. No sustained clash involving Guitar, judged by the generation rule, in
 *      guitar-enabled MelodyDriven blueprints.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "core/chord_utils.h"
#include "core/generator.h"
#include "core/i_harmony_context.h"
#include "core/preset_data.h"
#include "core/preset_types.h"
#include "core/section_types.h"
#include "core/song.h"
#include "core/structure.h"
#include "core/timing_constants.h"
#include "core/track_collision_detector.h"
#include "test_helpers/note_event_test_helper.h"
#include "test_support/collision_test_helper.h"
#include "test_support/generator_test_fixture.h"
#include "test_support/stub_harmony_context.h"
#include "test_support/test_helpers.h"

namespace midisketch {
namespace {

using test::CollisionTestHelper;

// Practical guitar strum range (mirrors guitar.cpp kGuitarLow/kGuitarHigh).
constexpr uint8_t kGuitarLow = 40;   // E2
constexpr uint8_t kGuitarHigh = 76;  // E5

// ============================================================================
// Role-aware passing-tone tolerance — unit tests
// ============================================================================

TEST(GuitarRoleAwareToleranceTest, SustainedHarmonicRoleIdentification) {
  EXPECT_TRUE(isSustainedHarmonicRole(TrackRole::Guitar));
  EXPECT_TRUE(isSustainedHarmonicRole(TrackRole::Chord));
  EXPECT_FALSE(isSustainedHarmonicRole(TrackRole::Vocal));
  EXPECT_FALSE(isSustainedHarmonicRole(TrackRole::Motif));
  EXPECT_FALSE(isSustainedHarmonicRole(TrackRole::Aux));
  EXPECT_FALSE(isSustainedHarmonicRole(TrackRole::Arpeggio));
  EXPECT_FALSE(isSustainedHarmonicRole(TrackRole::Bass));
}

TEST(GuitarRoleAwareToleranceTest, DefaultRolesPreserveMelodicTolerance) {
  // Backward-compatible defaults (melodic): a brief weak-beat M2 is tolerated.
  EXPECT_TRUE(isToleratedPassingTone(2, 120, 62, 60, /*note_start=*/480));
}

TEST(GuitarRoleAwareToleranceTest, GuitarCandidateDisablesTolerance) {
  // Same brief weak-beat M2, but the candidate is a sustained guitar hit:
  // tolerance must NOT apply.
  EXPECT_FALSE(isToleratedPassingTone(2, 120, 62, 60, /*note_start=*/480,
                                      /*candidate_role=*/TrackRole::Guitar,
                                      /*existing_role=*/TrackRole::Motif));
}

TEST(GuitarRoleAwareToleranceTest, GuitarExistingDisablesTolerance) {
  // Symmetric case: the already-registered note is a sustained guitar hit.
  EXPECT_FALSE(isToleratedPassingTone(2, 120, 62, 60, /*note_start=*/480,
                                      /*candidate_role=*/TrackRole::Motif,
                                      /*existing_role=*/TrackRole::Guitar));
}

TEST(GuitarRoleAwareToleranceTest, ChordRoleDisablesTolerance) {
  EXPECT_FALSE(isToleratedPassingTone(2, 120, 62, 60, /*note_start=*/480,
                                      /*candidate_role=*/TrackRole::Chord,
                                      /*existing_role=*/TrackRole::Motif));
}

TEST(GuitarRoleAwareToleranceTest, MelodicPairKeepsTolerance) {
  // Motif vs Aux (both melodic) keeps the passing-tone exemption (intent of
  // commit 8aa0563 preserved).
  EXPECT_TRUE(isToleratedPassingTone(2, 120, 62, 60, /*note_start=*/480,
                                     /*candidate_role=*/TrackRole::Motif,
                                     /*existing_role=*/TrackRole::Aux));
}

// Integration with the detector: a sustained guitar candidate against a held
// chord note must be reported as dissonant even for a short M2 overlap.
TEST(GuitarRoleAwareToleranceTest, DetectorRejectsSustainedGuitarM2) {
  TrackCollisionDetector detector;
  detector.registerNote(/*start=*/0, /*dur=*/1920, /*pitch=*/60, TrackRole::Chord);

  // Guitar candidate D4 (M2) for 120 ticks at a weak beat would have been
  // tolerated as a "passing tone"; with role-awareness it is rejected.
  EXPECT_FALSE(detector.isConsonantWithOtherTracks(62, 480, 120, /*exclude=*/TrackRole::Guitar));

  // A Motif candidate against the held CHORD note is also rejected: the
  // existing note's role now participates in the exemption, and a sustained
  // chord voicing is vertical harmony (counted by the dissonance analyzer)
  // regardless of which side moved.
  EXPECT_FALSE(detector.isConsonantWithOtherTracks(62, 480, 120, /*exclude=*/TrackRole::Motif));

  // Between two melodic tracks the brief passing tone is still tolerated.
  TrackCollisionDetector melodic;
  melodic.registerNote(/*start=*/0, /*dur=*/1920, /*pitch=*/60, TrackRole::Aux);
  EXPECT_TRUE(melodic.isConsonantWithOtherTracks(62, 480, 120, /*exclude=*/TrackRole::Motif));
}

// ============================================================================
// Generation-based tests
// ============================================================================

class GuitarCollisionGenTest : public test::GeneratorTestFixture {
 protected:
  void SetUp() override {
    GeneratorTestFixture::SetUp();
    params_.guitar_enabled = true;
    params_.drums_enabled = true;
    params_.arpeggio_enabled = true;
  }

  static Tick totalTicks(const Song& song) {
    Tick total = 0;
    for (const auto& sec : song.arrangement().sections()) {
      total = std::max(total, sec.endTick());
    }
    return total;
  }
};

// Power-chord (and all guitar) notes must stay within the practical strum range,
// verifying the kGuitarHigh bound check on the power-chord 5th.
TEST_F(GuitarCollisionGenTest, GuitarNotesWithinPracticalRange) {
  // Anthem = Overdriven guitar = power chords.
  params_.mood = Mood::Anthem;
  for (uint32_t seed : {42u, 1234u, 9999u}) {
    params_.seed = seed;
    Generator gen;
    gen.generate(params_);

    const auto& guitar = gen.getSong().guitar();
    ASSERT_FALSE(guitar.notes().empty()) << "seed " << seed;
    for (const auto& note : guitar.notes()) {
      EXPECT_GE(note.note, kGuitarLow)
          << "seed " << seed << " note " << static_cast<int>(note.note) << " below range";
      EXPECT_LE(note.note, kGuitarHigh)
          << "seed " << seed << " note " << static_cast<int>(note.note) << " above range";
    }
  }
}

struct SustainedClashCount {
  int pairs = 0;    ///< Overlaps of an eighth or longer that were judged
  int clashes = 0;  ///< Of those, the ones the generation rule calls a clash
};

// Judge every sustained (>= eighth-note overlap) pair between two tracks with
// isClashingPair, the verdict generation itself asks, against the song's chord
// timeline. Brief overlaps are left out as possible passing tones.
static SustainedClashCount countSustainedClashes(const MidiTrack& a, TrackRole role_a,
                                                 const MidiTrack& b, TrackRole role_b,
                                                 const IChordLookup& chords) {
  constexpr Tick kSustainedOverlap = TICK_EIGHTH;  // 240 ticks
  SustainedClashCount count;
  for (const auto& na : a.notes()) {
    const Tick end_a = na.start_tick + na.duration;
    for (const auto& nb : b.notes()) {
      const Tick end_b = nb.start_tick + nb.duration;
      if (na.start_tick >= end_b || nb.start_tick >= end_a) continue;
      const Tick overlap_start =
          std::max(static_cast<Tick>(na.start_tick), static_cast<Tick>(nb.start_tick));
      if (std::min(end_a, end_b) - overlap_start < kSustainedOverlap) continue;
      count.pairs++;
      if (isClashingPair(na.note, role_a, nb.note, role_b, &chords, overlap_start, overlap_start)) {
        count.clashes++;
      }
    }
  }
  return count;
}

// The counter bites where the rule does and nowhere else: a second the chord does
// not own and a minor second or ninth are counted; a second between two tones
// of the chord and a major ninth are not.
TEST(GuitarSustainedClashCountTest, CountsWhatTheRuleCalls) {
  test::StubHarmonyContext harmony;
  harmony.setChordTones({0, 4, 7, 11});  // Cmaj7

  auto single = [](uint8_t pitch) {
    MidiTrack track;
    track.addNote(NoteEventTestHelper::create(0, TICK_QUARTER, pitch, 80));
    return track;
  };
  auto clashes = [&](uint8_t a, uint8_t b) {
    return countSustainedClashes(single(a), TrackRole::Guitar, single(b), TrackRole::Motif, harmony)
        .clashes;
  };

  // D against C: a major second, and D is not a tone of Cmaj7.
  EXPECT_EQ(clashes(62, 60), 1);
  // B against C: a minor second between the seventh and the root of Cmaj7.
  EXPECT_EQ(clashes(59, 60), 1);
  // C# a minor ninth above C.
  EXPECT_EQ(clashes(73, 60), 1);
  // D a major ninth above C is a chord extension.
  EXPECT_EQ(clashes(74, 60), 0);
  // D against C under a chord holding both is that chord.
  harmony.setChordTones({2, 6, 9, 0});  // D7
  EXPECT_EQ(clashes(60, 62), 0);
}

// Integration: guitar-enabled MelodyDriven blueprints (4=IdolStandard) have no
// sustained clash involving the guitar.
TEST_F(GuitarCollisionGenTest, IdolStandardGuitarSustainedClashesLow) {
  params_.blueprint_id = 4;        // IdolStandard (MelodyDriven)
  params_.mood = Mood::LightRock;  // Clean guitar = strum (sustained hits)

  for (uint32_t seed : {42u, 1234u}) {
    params_.seed = seed;
    Generator gen;
    gen.generate(params_);

    const auto& song = gen.getSong();
    ASSERT_TRUE(test::hasNotes(song.guitar(), "guitar")) << "seed=" << seed;

    const auto& harmony = gen.getHarmonyContext();
    int pairs = 0;
    int clashes = 0;
    for (const auto& [other, role] :
         {std::pair<const MidiTrack*, TrackRole>{&song.motif(), TrackRole::Motif},
          {&song.aux(), TrackRole::Aux},
          {&song.chord(), TrackRole::Chord}}) {
      const auto count =
          countSustainedClashes(song.guitar(), TrackRole::Guitar, *other, role, harmony);
      pairs += count.pairs;
      clashes += count.clashes;
    }

    EXPECT_GT(pairs, 0) << "bp=4 seed=" << seed << " judged no sustained guitar pair";
    EXPECT_EQ(clashes, 0) << "bp=4 seed=" << seed << " sustained guitar clashes: " << clashes;
  }
}

// Count close m2/M2 clashes between guitar and another track using the
// role-aware CollisionTestHelper snapshot path. The role-aware tolerance
// targets sustained seconds specifically; tritones and major sevenths are
// context-sensitive harmony colors and are checked elsewhere.
//
// A major second between two tones of the chord being sounded is not one of
// these: it is the distance a seventh sits from its root, so a guitar doubling
// a seventh chord states one by construction. That is chordExcusesFlaggedPair's
// question, the same one the sweeps and the report ask, and counting raw
// intervals here instead made a guitar that follows the harmony look worse than
// one that ignores it. The minor second is excused by nothing.
static size_t countCloseGuitarClashes(const CollisionTestHelper& helper,
                                      const IHarmonyContext& harmony, TrackRole other, Tick total) {
  auto clashes = helper.findClashesBetween(TrackRole::Guitar, other, total);
  size_t close = 0;
  for (const auto& c : clashes) {
    if (c.interval_semitones != 1 && c.interval_semitones != 2) continue;
    const Tick overlap_start = std::max(c.note_a.start, c.note_b.start);
    if (chordExcusesFlaggedPair(c.interval_semitones, c.note_a.pitch, c.note_b.pitch,
                                harmony.getChordTonesAt(overlap_start))) {
      continue;
    }
    close++;
  }
  return close;
}

// Same assertion via the role-aware CollisionTestHelper (snapshot path), which
// now surfaces sustained Guitar close-interval clashes correctly.
TEST_F(GuitarCollisionGenTest, IdolStandardSnapshotGuitarClashesLow) {
  constexpr size_t kMaxClashes = 2;
  params_.blueprint_id = 4;
  params_.mood = Mood::LightRock;

  for (uint32_t seed : {42u, 1234u}) {
    params_.seed = seed;
    Generator gen;
    gen.generate(params_);

    ASSERT_TRUE(test::hasNotes(gen.getSong().guitar(), "guitar")) << "seed=" << seed;

    CollisionTestHelper helper(gen.getHarmonyContext());
    Tick total = totalTicks(gen.getSong());

    EXPECT_LE(countCloseGuitarClashes(helper, gen.getHarmonyContext(), TrackRole::Motif, total),
              kMaxClashes)
        << "bp=4 seed=" << seed << " Guitar/Motif close clashes";
    EXPECT_LE(countCloseGuitarClashes(helper, gen.getHarmonyContext(), TrackRole::Aux, total),
              kMaxClashes)
        << "bp=4 seed=" << seed << " Guitar/Aux close clashes";
    EXPECT_LE(countCloseGuitarClashes(helper, gen.getHarmonyContext(), TrackRole::Chord, total),
              kMaxClashes)
        << "bp=4 seed=" << seed << " Guitar/Chord close clashes";
  }
}

}  // namespace
}  // namespace midisketch
