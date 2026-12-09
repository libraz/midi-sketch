/**
 * @file chord_theory_improvements_test.cpp
 * @brief Tests for chord-theory correctness improvements:
 *  - checkPassingDiminished() suppression based on current chord context
 *  - reharmonizeForSection() neighbor-aware IV->ii gating
 *  - isAvoidNoteWithContext() Maj7 chord-tone exemption
 */

#include <gtest/gtest.h>

#include <random>
#include <string>

#include "core/chord.h"
#include "core/chord_extension_planner.h"
#include "core/pitch_utils.h"

namespace midisketch {
namespace {

// ============================================================================
// checkPassingDiminished suppression
// ============================================================================

// Baseline: a genuine chord change in a B section inserts a passing diminished.
TEST(PassingDiminishedTest, InsertsOnGenuineChangeInBSection) {
  // I (0) -> V (4) in B section: chromatic approach below V (G) is F#dim.
  auto info = checkPassingDiminished(0, 4, SectionType::B);
  EXPECT_TRUE(info.should_insert);
  EXPECT_TRUE(info.chord.is_diminished);
  // Root one half-step below V's root (G=7) -> F#=6.
  EXPECT_EQ(info.root_semitone, 6);
}

// No chord change (current == next): nothing to resolve into, suppress.
TEST(PassingDiminishedTest, SuppressedWhenSameDegree) {
  auto info = checkPassingDiminished(3, 3, SectionType::B);
  EXPECT_FALSE(info.should_insert);
}

// Current chord already diminished (vii° = 6): stacking another dim is muddy.
TEST(PassingDiminishedTest, SuppressedWhenCurrentIsViiDim) {
  auto info = checkPassingDiminished(6, 0, SectionType::B);
  EXPECT_FALSE(info.should_insert);
}

// Current chord is #IVdim (14): also a diminished chord -> suppress.
TEST(PassingDiminishedTest, SuppressedWhenCurrentIsSharpIVDim) {
  auto info = checkPassingDiminished(14, 4, SectionType::B);
  EXPECT_FALSE(info.should_insert);
}

// Passing-dim root coincides with the current chord root -> no bass motion,
// suppress. Current bVII (10 = Bb); next target whose root-1 == Bb is B/vii°
// region. next vii° (6 = B): one half-step below B is Bb(10) == current root.
TEST(PassingDiminishedTest, SuppressedWhenPassingRootEqualsCurrentRoot) {
  auto info = checkPassingDiminished(10, 6, SectionType::B);
  EXPECT_FALSE(info.should_insert);
}

// Non-B sections never insert (gate preserved).
TEST(PassingDiminishedTest, SuppressedOutsideBSection) {
  EXPECT_FALSE(checkPassingDiminished(0, 4, SectionType::A).should_insert);
  EXPECT_FALSE(checkPassingDiminished(0, 4, SectionType::Chorus).should_insert);
}

// ============================================================================
// reharmonizeForSection IV->ii gating
// ============================================================================

// With no neighbor context (legacy default), IV->ii still applies in A section.
TEST(ReharmonizationTest, LegacyDefaultSubstitutesIVtoII) {
  auto r = reharmonizeForSection(3, SectionType::A, /*is_minor=*/false,
                                 /*is_dominant=*/false, /*enable_7th=*/true);
  EXPECT_EQ(r.degree, 1);  // IV -> ii
}

// Cadential IV (resolving to V) is preserved.
TEST(ReharmonizationTest, CadentialIVtoVPreserved) {
  auto r = reharmonizeForSection(3, SectionType::A, false, false, true,
                                 /*next_degree=*/4, /*prev_degree=*/0);
  EXPECT_EQ(r.degree, 3);  // IV kept (subdominant -> dominant cadence)
}

// Plagal IV (resolving to I) is preserved.
TEST(ReharmonizationTest, PlagalIVtoIPreserved) {
  auto r = reharmonizeForSection(3, SectionType::A, false, false, true,
                                 /*next_degree=*/0, /*prev_degree=*/5);
  EXPECT_EQ(r.degree, 3);  // IV kept (plagal IV -> I)
}

// Adjacent ii (next chord is ii) -> keep IV to avoid consecutive ii.
TEST(ReharmonizationTest, AdjacentNextIIPreservesIV) {
  auto r = reharmonizeForSection(3, SectionType::A, false, false, true,
                                 /*next_degree=*/1, /*prev_degree=*/0);
  EXPECT_EQ(r.degree, 3);
}

// Adjacent ii (previous chord is ii) -> keep IV.
TEST(ReharmonizationTest, AdjacentPrevIIPreservesIV) {
  auto r = reharmonizeForSection(3, SectionType::A, false, false, true,
                                 /*next_degree=*/5, /*prev_degree=*/1);
  EXPECT_EQ(r.degree, 3);
}

// Non-cadential, non-adjacent context with neighbors: substitution still applies
// (e.g. IV moving to vi).
TEST(ReharmonizationTest, NonCadentialStillSubstitutes) {
  auto r = reharmonizeForSection(3, SectionType::A, false, false, true,
                                 /*next_degree=*/5, /*prev_degree=*/0);
  EXPECT_EQ(r.degree, 1);  // IV -> ii
}

// Non-IV degrees are never substituted in A section.
TEST(ReharmonizationTest, NonIVUnchanged) {
  auto r = reharmonizeForSection(0, SectionType::A, false, false, true, 4, 5);
  EXPECT_EQ(r.degree, 0);
}

// ============================================================================
// isAvoidNoteWithContext Maj7 exemption
// ============================================================================

// B (pc 11) over C (root pc 0), I chord: M7 interval = 11.
// Default behavior (extension unknown): treated as avoid.
TEST(AvoidNoteMaj7Test, MajorSeventhAvoidedByDefault) {
  // chord_root pitch class 0 (C), degree 0 (I tonic).
  EXPECT_TRUE(isAvoidNoteWithContext(/*pitch=*/71, /*chord_root=*/60, /*is_minor=*/false,
                                     /*chord_degree=*/0));
}

// Same note over CMaj7: the major 7th IS a chord tone -> not avoid.
TEST(AvoidNoteMaj7Test, MajorSeventhExemptOnMaj7) {
  EXPECT_FALSE(isAvoidNoteWithContext(/*pitch=*/71, /*chord_root=*/60, /*is_minor=*/false,
                                      /*chord_degree=*/0, ChordExtension::Maj7));
}

// Maj7 only affects interval 11. A genuine avoid note (minor 2nd on a tonic
// chord) is still flagged over a Maj7.
TEST(AvoidNoteMaj7Test, OtherAvoidNotesUnaffectedByMaj7) {
  // C#(61) over C(60) tonic = minor 2nd (interval 1) -> avoid regardless.
  EXPECT_TRUE(isAvoidNoteWithContext(61, 60, false, 0, ChordExtension::Maj7));
}

// A sus chord has no third: E over Csus4 is the displaced third against F,
// while the F a plain tonic avoids is the sus4's own tone.
TEST(AvoidNoteMaj7Test, SusDisplacesTheThird) {
  EXPECT_FALSE(isAvoidNoteWithContext(64, 60, false, 0));
  EXPECT_TRUE(isAvoidNoteWithContext(64, 60, false, 0, ChordExtension::Sus4));
  EXPECT_TRUE(isAvoidNoteWithContext(64, 60, false, 0, ChordExtension::Sus2));
  EXPECT_TRUE(isAvoidNoteWithContext(65, 60, false, 0));
  EXPECT_FALSE(isAvoidNoteWithContext(65, 60, false, 0, ChordExtension::Sus4));
  // Am sus4: the minor third C is displaced as well.
  EXPECT_TRUE(isAvoidNoteWithContext(72, 69, true, 5, ChordExtension::Sus4));
}

// ============================================================================
// Chord extension family independence
// ============================================================================

// A high sus probability must not consume the range a separate seventh
// probability is measured against.
TEST(ChordExtensionPlannerTest, SusProbabilityDoesNotStarveSevenths) {
  ChordExtensionParams params;
  params.enable_sus = true;
  params.enable_7th = true;
  params.sus_probability = 0.40f;
  params.seventh_probability = 0.30f;

  std::mt19937 rng(20260903);
  int sevenths = 0;
  int suspensions = 0;
  constexpr int kTrials = 400;
  for (int trial = 0; trial < kTrials; ++trial) {
    // Bar 0 of a Chorus is both a suspension context and a seventh context, so
    // the two families compete for the same slot.
    ChordExtension extension =
        selectChordExtension(/*degree=*/0, SectionType::Chorus, /*bar_in_section=*/0,
                             /*section_bars=*/8, params, rng);
    if (isSusExtension(extension)) ++suspensions;
    if (extension == ChordExtension::Maj7 || extension == ChordExtension::Min7 ||
        extension == ChordExtension::Dom7) {
      ++sevenths;
    }
  }

  EXPECT_GT(suspensions, 0);
  EXPECT_GT(sevenths, kTrials / 10)
      << "sevenths appeared " << sevenths << " times in " << kTrials
      << " trials; a 0.30 seventh probability behind a 0.40 sus probability must "
         "not collapse to the sliver of one shared roll";
}

// Whatever colour the planner and the chorus reharmonization choose, the
// chord keeps the third and fifth its degree names: a diminished degree never
// becomes B D F A# or loses its diminished fifth to a suspension.
TEST(ChordExtensionPlannerTest, EveryDegreeKeepsTheTriadItNames) {
  ChordExtensionParams params;
  params.enable_sus = true;
  params.enable_7th = true;
  params.enable_9th = true;
  params.sus_probability = 0.5f;
  params.seventh_probability = 0.5f;
  params.ninth_probability = 0.5f;

  auto expectFits = [](int8_t degree, ChordExtension extension, const char* source) {
    const Chord triad = getChordNotes(degree);
    const Chord chord = getExtendedChord(degree, extension);
    const std::string where = std::string(source) + " degree " + std::to_string(degree) + " " +
                              chordExtensionToString(extension);
    EXPECT_EQ(chord.intervals[2], triad.intervals[2]) << where << " changed the fifth";
    if (getChordQuality(degree) != ChordQuality::Major) {
      EXPECT_NE(extension, ChordExtension::Maj7) << where;
      EXPECT_NE(extension, ChordExtension::Maj9) << where;
    }
    if (getChordQuality(degree) == ChordQuality::Diminished) {
      EXPECT_EQ(chord.intervals[1], 3) << where;
      for (uint8_t i = 0; i < chord.note_count; ++i) {
        EXPECT_NE(chord.intervals[i], 11) << where << " put a major seventh on a diminished triad";
        EXPECT_NE(chord.intervals[i], 14) << where << " put a ninth on a diminished triad";
      }
    }
  };

  size_t diminished_draws = 0;
  for (const ChordDegreeInfo& row : getChordDegreeTable()) {
    std::mt19937 rng(20261023);
    for (SectionType section : {SectionType::A, SectionType::B, SectionType::Chorus}) {
      for (int bar = 0; bar < 8; ++bar) {
        for (int trial = 0; trial < 20; ++trial) {
          expectFits(row.degree, selectChordExtension(row.degree, section, bar, 8, params, rng),
                     "planner");
          if (row.quality == ChordQuality::Diminished) ++diminished_draws;
        }
      }
      const bool is_minor = row.quality == ChordQuality::Minor;
      expectFits(row.degree,
                 reharmonizeForSection(row.degree, section, is_minor, row.degree == 4).extension,
                 "reharmonization");
    }
  }
  ASSERT_GT(diminished_draws, 0u);
  EXPECT_EQ(fitExtensionToDegree(6, ChordExtension::Maj7), ChordExtension::Min7);
  EXPECT_EQ(fitExtensionToDegree(14, ChordExtension::Maj9), ChordExtension::Min7);
  EXPECT_EQ(fitExtensionToDegree(6, ChordExtension::Dom7), ChordExtension::Dom7)
      << "B7, the secondary dominant of iii, rebuilds the degree on purpose";
  // Every row: a major seventh only where the table says major.
  for (const ChordDegreeInfo& row : getChordDegreeTable()) {
    const bool major = row.quality == ChordQuality::Major;
    for (ChordExtension extension : {ChordExtension::Maj7, ChordExtension::Maj9}) {
      const ChordExtension fitted = fitExtensionToDegree(row.degree, extension);
      EXPECT_EQ(fitted == ChordExtension::Maj7 || fitted == ChordExtension::Maj9, major)
          << "degree " << static_cast<int>(row.degree) << " " << chordExtensionToString(extension);
    }
  }
  EXPECT_EQ(fitExtensionToDegree(5, ChordExtension::Maj7), ChordExtension::Min7) << "Am7, not AmM7";
  EXPECT_EQ(fitExtensionToDegree(10, ChordExtension::Maj7), ChordExtension::Maj7);
  EXPECT_EQ(fitExtensionToDegree(8, ChordExtension::Maj9), ChordExtension::Maj9);
}

}  // namespace
}  // namespace midisketch
