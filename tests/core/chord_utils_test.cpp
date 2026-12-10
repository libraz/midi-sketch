/**
 * @file chord_utils_test.cpp
 * @brief Tests for chord utilities.
 */

#include "core/chord_utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <set>
#include <vector>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/chord_progression_tracker.h"
#include "core/pitch_utils.h"
#include "core/timing_constants.h"

namespace midisketch {
namespace {

// ============================================================================
// Constants Tests
// ============================================================================

TEST(ChordUtilsTest, ScaleConstants) {
  // SCALE from pitch_utils.h defines major scale intervals
  EXPECT_EQ(SCALE[0], 0);   // C
  EXPECT_EQ(SCALE[1], 2);   // D
  EXPECT_EQ(SCALE[2], 4);   // E
  EXPECT_EQ(SCALE[3], 5);   // F
  EXPECT_EQ(SCALE[4], 7);   // G
  EXPECT_EQ(SCALE[5], 9);   // A
  EXPECT_EQ(SCALE[6], 11);  // B
}

// ============================================================================
// ChordTones Tests
// ============================================================================

TEST(ChordUtilsTest, GetChordTonesIMajor) {
  // I chord in C major = C major triad = C, E, G
  ChordTones ct = getChordTones(0);
  EXPECT_GE(ct.count, 3u);

  // Check root (C = 0) and third (E = 4) and fifth (G = 7)
  bool has_c = false, has_e = false, has_g = false;
  for (uint8_t i = 0; i < ct.count; ++i) {
    if (ct.pitch_classes[i] == 0) has_c = true;
    if (ct.pitch_classes[i] == 4) has_e = true;
    if (ct.pitch_classes[i] == 7) has_g = true;
  }
  EXPECT_TRUE(has_c);
  EXPECT_TRUE(has_e);
  EXPECT_TRUE(has_g);
}

TEST(ChordUtilsTest, GetChordTonesIVMajor) {
  // IV chord in C major = F major triad = F, A, C
  ChordTones ct = getChordTones(3);
  EXPECT_GE(ct.count, 3u);

  // Check root (F = 5) and third (A = 9) and fifth (C = 0)
  bool has_f = false, has_a = false, has_c = false;
  for (uint8_t i = 0; i < ct.count; ++i) {
    if (ct.pitch_classes[i] == 5) has_f = true;
    if (ct.pitch_classes[i] == 9) has_a = true;
    if (ct.pitch_classes[i] == 0) has_c = true;
  }
  EXPECT_TRUE(has_f);
  EXPECT_TRUE(has_a);
  EXPECT_TRUE(has_c);
}

TEST(ChordUtilsTest, GetChordTonesVMajor) {
  // V chord in C major = G major triad = G, B, D
  ChordTones ct = getChordTones(4);
  EXPECT_GE(ct.count, 3u);

  // Check root (G = 7) and third (B = 11) and fifth (D = 2)
  bool has_g = false, has_b = false, has_d = false;
  for (uint8_t i = 0; i < ct.count; ++i) {
    if (ct.pitch_classes[i] == 7) has_g = true;
    if (ct.pitch_classes[i] == 11) has_b = true;
    if (ct.pitch_classes[i] == 2) has_d = true;
  }
  EXPECT_TRUE(has_g);
  EXPECT_TRUE(has_b);
  EXPECT_TRUE(has_d);
}

TEST(ChordUtilsTest, GetChordTonesViMinor) {
  // vi chord in C major = A minor triad = A, C, E
  ChordTones ct = getChordTones(5);
  EXPECT_GE(ct.count, 3u);

  // Check root (A = 9) and third (C = 0) and fifth (E = 4)
  bool has_a = false, has_c = false, has_e = false;
  for (uint8_t i = 0; i < ct.count; ++i) {
    if (ct.pitch_classes[i] == 9) has_a = true;
    if (ct.pitch_classes[i] == 0) has_c = true;
    if (ct.pitch_classes[i] == 4) has_e = true;
  }
  EXPECT_TRUE(has_a);
  EXPECT_TRUE(has_c);
  EXPECT_TRUE(has_e);
}

TEST(ChordUtilsTest, GetChordTonesUnusedSlotsFilled) {
  ChordTones ct = getChordTones(0);
  // Unused slots should be -1
  for (uint8_t i = ct.count; i < 5; ++i) {
    EXPECT_EQ(ct.pitch_classes[i], -1);
  }
}

// ============================================================================
// getChordTonePitchClasses Tests
// ============================================================================

TEST(ChordUtilsTest, GetChordTonePitchClassesIMajor) {
  std::vector<int> pcs = getChordTonePitchClasses(0);
  EXPECT_GE(pcs.size(), 3u);

  // Should contain C=0, E=4, G=7
  EXPECT_NE(std::find(pcs.begin(), pcs.end(), 0), pcs.end());
  EXPECT_NE(std::find(pcs.begin(), pcs.end(), 4), pcs.end());
  EXPECT_NE(std::find(pcs.begin(), pcs.end(), 7), pcs.end());
}

TEST(ChordUtilsTest, GetChordTonePitchClassesNegativeDegree) {
  // Negative degree should be normalized
  std::vector<int> pcs = getChordTonePitchClasses(-1);  // Same as degree 6 (vii)
  EXPECT_GE(pcs.size(), 3u);
}

// ============================================================================
// nearestChordTonePitch Tests
// ============================================================================

TEST(ChordUtilsTest, NearestChordTonePitchExact) {
  // C4 (60) is already a chord tone of I chord
  int result = nearestChordTonePitch(60, 0);
  EXPECT_EQ(result, 60);
}

TEST(ChordUtilsTest, NearestChordTonePitchClose) {
  // C#4 (61) should snap to C4 (60) or E4 (64) for I chord
  int result = nearestChordTonePitch(61, 0);
  EXPECT_TRUE(result == 60 || result == 64);
}

TEST(ChordUtilsTest, NearestChordTonePitchOctave) {
  // C5 (72) is a chord tone of I chord
  int result = nearestChordTonePitch(72, 0);
  EXPECT_EQ(result, 72);
}

TEST(ChordUtilsTest, NearestChordTonePitchDifferentOctave) {
  // B4 (71) should snap to G4 (67) or C5 (72) for I chord
  int result = nearestChordTonePitch(71, 0);
  EXPECT_TRUE(result == 67 || result == 72);
}

// ============================================================================
// nearestChordToneWithinInterval Tests
// ============================================================================

TEST(ChordUtilsTest, NearestChordToneWithinIntervalBasic) {
  // Target C4 (60), prev E4 (64), max interval 5, I chord
  // E4 is also a chord tone (3rd of I), and staying on E4 is more singable
  // (dist_to_prev = 0 gets highest bonus for stepwise motion preference)
  int result = nearestChordToneWithinInterval(60, 64, 0, 5, 48, 84, nullptr);
  EXPECT_EQ(result, 64);  // Prefer staying on current chord tone for singability
}

TEST(ChordUtilsTest, NearestChordToneWithinIntervalConstrained) {
  // Target far away, prev E4 (64), max interval 2, I chord
  int result = nearestChordToneWithinInterval(80, 64, 0, 2, 48, 84, nullptr);
  // Should stay at E4 (64) since no chord tone is within 2 semitones
  // Actually E4 (64) is a chord tone of I chord
  EXPECT_EQ(result, 64);
}

TEST(ChordUtilsTest, NearestChordToneWithinIntervalNoPrev) {
  // No previous pitch, should just find nearest to target
  int result = nearestChordToneWithinInterval(61, -1, 0, 5, 48, 84, nullptr);
  // Should snap to nearest chord tone (C4=60 or E4=64)
  EXPECT_TRUE(result == 60 || result == 64);
}

TEST(ChordUtilsTest, NearestChordToneWithinIntervalWithTessitura) {
  TessituraRange t{60, 72, 66, 55, 77};

  // Target G4 (67), prev E4 (64), max interval 7, I chord
  // Both E4 and G4 are chord tones and within tessitura
  // E4 is preferred for singability (staying on prev pitch)
  int result = nearestChordToneWithinInterval(67, 64, 0, 7, 48, 84, &t);
  EXPECT_EQ(result, 64);  // Prefer staying on current chord tone
}

TEST(ChordUtilsTest, NearestChordToneWithinIntervalRespectsBounds) {
  // Target way below range
  int result = nearestChordToneWithinInterval(30, 60, 0, 12, 48, 84, nullptr);
  // Should be within range [48, 84]
  EXPECT_GE(result, 48);
  EXPECT_LE(result, 84);
}

TEST(ChordUtilsTest, NearestChordToneWithinIntervalDifferentChord) {
  // V chord = G, B, D
  // Target G4 (67), prev D4 (62), max interval 7
  // D4 is also a chord tone (5th of V), staying on D4 is more singable
  int result = nearestChordToneWithinInterval(67, 62, 4, 7, 48, 84, nullptr);
  EXPECT_EQ(result, 62);  // Prefer staying on current chord tone for singability
}

// ============================================================================
// findNearestChordToneInRange Tests
// ============================================================================

TEST(FindNearestChordToneInRangeTest, NearestToNonChordTone) {
  // C#4 (61) is not a chord tone of I (C, E, G)
  // Nearest chord tones: C4 (60, dist=1) or E4 (64, dist=3)
  int result = findNearestChordToneInRange(61, 0, 48, 84);
  EXPECT_EQ(result, 60);  // C4 is closest
}

TEST(FindNearestChordToneInRangeTest, ExactChordTone) {
  // C4 (60) is already a chord tone of I chord
  int result = findNearestChordToneInRange(60, 0, 48, 84);
  EXPECT_EQ(result, 60);
}

TEST(FindNearestChordToneInRangeTest, RangeForcesHigherTone) {
  // C4 (60) is a chord tone but range_low=64 excludes it
  // Lowest chord tone in range: E4 (64)
  int result = findNearestChordToneInRange(60, 0, 64, 84);
  EXPECT_EQ(result, 64);
}

TEST(FindNearestChordToneInRangeTest, VChordRootIsChordTone) {
  // G4 (67) is root of V chord (G, B, D)
  int result = findNearestChordToneInRange(67, 4, 48, 84);
  EXPECT_EQ(result, 67);
}

TEST(FindNearestChordToneInRangeTest, NearestVChordTone) {
  // G#4 (68) is not a chord tone of V (G=7, B=11, D=2)
  // Nearest: G4 (67, dist=1) or B4 (71, dist=3)
  int result = findNearestChordToneInRange(68, 4, 48, 84);
  EXPECT_EQ(result, 67);  // G4 is closest
}

TEST(FindNearestChordToneInRangeTest, ResultWithinRange) {
  // Verify result is always within [range_low, range_high]
  for (int degree = 0; degree < 7; ++degree) {
    for (int pitch = 48; pitch <= 84; ++pitch) {
      int result = findNearestChordToneInRange(pitch, static_cast<int8_t>(degree), 48, 84);
      EXPECT_GE(result, 48) << "degree=" << degree << " pitch=" << pitch;
      EXPECT_LE(result, 84) << "degree=" << degree << " pitch=" << pitch;
    }
  }
}

// ============================================================================
// Borrowed-chord root correctness (regression tests)
// ============================================================================
//
// Confirmed degree -> root semitone (C major) and chord-tone pitch-class sets
// via degreeToSemitone() and buildChord() in chord.cpp:
//
//   Degree  Name    root_pc  Quality  Intervals  ChordTones (PCs)
//   0       I       0  (C)   Major    0,4,7      {0,4,7}
//   1       ii      2  (D)   Minor    0,3,7      {2,5,9}
//   2       iii     4  (E)   Minor    0,3,7      {4,7,11}
//   3       IV      5  (F)   Major    0,4,7      {5,9,0}
//   4       V       7  (G)   Major    0,4,7      {7,11,2}
//   5       vi      9  (A)   Minor    0,3,7      {9,0,4}
//   6       vii     11 (B)   Dim      0,3,6      {11,2,5}
//   8       bVI     8  (Ab)  Major    0,4,7      {8,0,3}
//   10      bVII    10 (Bb)  Major    0,4,7      {10,2,5}
//   11      bIII    3  (Eb)  Major    0,4,7      {3,7,10}
//   12      iv      5  (F)   Minor    0,3,7      {5,8,0}
//   13      bII     1  (Db)  Major    0,4,7      {1,5,8}
//   14      #IVdim  6  (F#)  Dim      0,3,6      {6,9,0}

namespace {

// All chord degrees the codebase supports.
const std::vector<int8_t> kAllDegrees = {0, 1, 2, 3, 4, 5, 6, 8, 10, 11, 12, 13, 14};

std::set<int> toSet(const std::vector<int>& v) { return std::set<int>(v.begin(), v.end()); }

}  // namespace

TEST(ChordUtilsBorrowedTest, GetChordTonePitchClassesAllDiatonic) {
  // Diatonic degrees 0-6: verify unchanged, correct pitch-class sets.
  EXPECT_EQ(toSet(getChordTonePitchClasses(0)), (std::set<int>{0, 4, 7}));   // I  : C E G
  EXPECT_EQ(toSet(getChordTonePitchClasses(1)), (std::set<int>{2, 5, 9}));   // ii : D F A
  EXPECT_EQ(toSet(getChordTonePitchClasses(2)), (std::set<int>{4, 7, 11}));  // iii: E G B
  EXPECT_EQ(toSet(getChordTonePitchClasses(3)), (std::set<int>{5, 9, 0}));   // IV : F A C
  EXPECT_EQ(toSet(getChordTonePitchClasses(4)), (std::set<int>{7, 11, 2}));  // V  : G B D
  EXPECT_EQ(toSet(getChordTonePitchClasses(5)), (std::set<int>{9, 0, 4}));   // vi : A C E
  EXPECT_EQ(toSet(getChordTonePitchClasses(6)), (std::set<int>{11, 2, 5}));  // vii: B D F
}

TEST(ChordUtilsBorrowedTest, GetChordTonePitchClassesAllBorrowed) {
  // Borrowed degrees must use the correct chromatic root, not %7 collapse.
  EXPECT_EQ(toSet(getChordTonePitchClasses(8)), (std::set<int>{8, 0, 3}));    // bVI  : Ab C Eb
  EXPECT_EQ(toSet(getChordTonePitchClasses(10)), (std::set<int>{10, 2, 5}));  // bVII : Bb D F
  EXPECT_EQ(toSet(getChordTonePitchClasses(11)), (std::set<int>{3, 7, 10}));  // bIII : Eb G Bb
  EXPECT_EQ(toSet(getChordTonePitchClasses(12)), (std::set<int>{5, 8, 0}));   // iv   : F Ab C
  EXPECT_EQ(toSet(getChordTonePitchClasses(13)), (std::set<int>{1, 5, 8}));   // bII  : Db F Ab
  EXPECT_EQ(toSet(getChordTonePitchClasses(14)), (std::set<int>{6, 9, 0}));   // #IVdim: F# A C
}

TEST(ChordUtilsBorrowedTest, GetChordTonePitchClassesMatchesGetChordTones) {
  // getChordTonePitchClasses(d) must equal pitch classes of getChordTones(d)
  // for ALL supported degrees (root computation must be consistent).
  for (int8_t d : kAllDegrees) {
    ChordTones ct = getChordTones(d);
    std::vector<int> from_struct;
    for (uint8_t i = 0; i < ct.count; ++i) {
      from_struct.push_back(ct.pitch_classes[i]);
    }
    EXPECT_EQ(toSet(getChordTonePitchClasses(d)), toSet(from_struct))
        << "Mismatch for degree " << static_cast<int>(d);
  }
}

TEST(ChordUtilsBorrowedTest, GetAvailableTensionRootCorrectness) {
  // bIII root = Eb (3). 9th above Eb = F (5). Tensions must be rooted on Eb,
  // not on the wrong %7-collapsed root.
  auto tens_biii = getAvailableTensionPitchClasses(11);
  ASSERT_FALSE(tens_biii.empty());
  EXPECT_NE(std::find(tens_biii.begin(), tens_biii.end(), 5), tens_biii.end())
      << "bIII (Eb major) should expose 9th = F (5)";

  // bVII root = Bb (10). 9th above Bb = C (0).
  auto tens_bvii = getAvailableTensionPitchClasses(10);
  ASSERT_FALSE(tens_bvii.empty());
  EXPECT_NE(std::find(tens_bvii.begin(), tens_bvii.end(), 0), tens_bvii.end())
      << "bVII (Bb major) should expose 9th = C (0)";

  // bVI root = Ab (8). 9th above Ab = Bb (10).
  auto tens_bvi = getAvailableTensionPitchClasses(8);
  ASSERT_FALSE(tens_bvi.empty());
  EXPECT_NE(std::find(tens_bvi.begin(), tens_bvi.end(), 10), tens_bvi.end())
      << "bVI (Ab major) should expose 9th = Bb (10)";
}

TEST(ChordUtilsBorrowedTest, GuideToneViiSeventhIsADiatonic) {
  // vii (degree 6): guide tones are 3rd (D=2) and 7th. The diatonic 7th above
  // B in C major is A (9), giving Bm7b5 (half-diminished). Must NOT be Bb (10).
  auto guides = getGuideTonePitchClasses(6);
  ASSERT_EQ(guides.size(), 2u);
  EXPECT_NE(std::find(guides.begin(), guides.end(), 9), guides.end())
      << "vii guide 7th should be A (9), diatonic half-diminished";
  EXPECT_EQ(std::find(guides.begin(), guides.end(), 10), guides.end())
      << "vii guide 7th must NOT be Bb (10), which is non-diatonic";
  // 3rd of B dim = D (2)
  EXPECT_NE(std::find(guides.begin(), guides.end(), 2), guides.end());
}

TEST(ChordUtilsBorrowedTest, GuideToneDiatonicSevenths) {
  // I: 3rd=E(4), maj7=B(11)
  EXPECT_EQ(toSet(getGuideTonePitchClasses(0)), (std::set<int>{4, 11}));
  // IV: 3rd=A(9), maj7=E(4)
  EXPECT_EQ(toSet(getGuideTonePitchClasses(3)), (std::set<int>{9, 4}));
  // V: 3rd=B(11), min7=F(5)  -> G7
  EXPECT_EQ(toSet(getGuideTonePitchClasses(4)), (std::set<int>{11, 5}));
  // ii: 3rd=F(5), min7=C(0)  -> Dm7
  EXPECT_EQ(toSet(getGuideTonePitchClasses(1)), (std::set<int>{5, 0}));
}

TEST(ChordUtilsBorrowedTest, GuideToneBorrowedRootCorrectness) {
  // bIII (Eb major): 3rd = G (7). Root must be Eb, so 3rd is G not something else.
  auto g_biii = getGuideTonePitchClasses(11);
  ASSERT_EQ(g_biii.size(), 2u);
  EXPECT_NE(std::find(g_biii.begin(), g_biii.end(), 7), g_biii.end()) << "bIII 3rd should be G (7)";
}

// ============================================================================
// bothVoicesAreChordTones
// ============================================================================

TEST(ChordUtilsVoicingTest, BothVoicesInTheChord) {
  // Cmaj9: the ninth and the root are both tones of the chord being sounded.
  const ChordTones cmaj9{{0, 4, 7, 11, 2}, 5};
  EXPECT_TRUE(bothVoicesAreChordTones(72, 74, cmaj9)) << "C5 and D5 are the root and the ninth";
  EXPECT_TRUE(bothVoicesAreChordTones(74, 72, cmaj9))
      << "the answer cannot depend on which voice is named first";
}

TEST(ChordUtilsVoicingTest, OneVoiceOutsideTheChord) {
  // C7 has no D, so the same pair the ninth chord owns is one tone short here.
  const ChordTones c7{{0, 4, 7, 10, -1}, 4};
  EXPECT_FALSE(bothVoicesAreChordTones(72, 74, c7));
  EXPECT_FALSE(bothVoicesAreChordTones(74, 72, c7));
}

TEST(ChordUtilsVoicingTest, NeitherVoiceInTheChord) {
  const ChordTones c_major{{0, 4, 7, -1, -1}, 3};
  EXPECT_FALSE(bothVoicesAreChordTones(73, 75, c_major)) << "C#5 and D#5 are outside C major";
}

TEST(ChordUtilsVoicingTest, ComparesPitchClassesNotPitches) {
  const ChordTones c_major{{0, 4, 7, -1, -1}, 3};
  // Octave displacement does not take a voice out of the chord.
  EXPECT_TRUE(bothVoicesAreChordTones(36, 79, c_major)) << "C2 and G5 are the root and the fifth";
  EXPECT_TRUE(bothVoicesAreChordTones(60, 60, c_major)) << "a unison on a chord tone qualifies";
  EXPECT_FALSE(bothVoicesAreChordTones(36, 74, c_major)) << "D is a chord tone in no octave";
}

TEST(ChordUtilsVoicingTest, UnusedChordToneSlotsMatchNothing) {
  // A -1 slot inside the counted range must be stepped over rather than
  // compared: it is the absence of a tone, not a tone every pitch matches.
  const ChordTones with_gap{{0, -1, 7, -1, -1}, 3};
  EXPECT_TRUE(bothVoicesAreChordTones(60, 67, with_gap)) << "the scan continues past the gap";
  EXPECT_FALSE(bothVoicesAreChordTones(60, 64, with_gap)) << "E is not among the stated tones";

  const ChordTones all_unused{{-1, -1, -1, -1, -1}, 5};
  EXPECT_FALSE(bothVoicesAreChordTones(60, 62, all_unused));

  const ChordTones none{{-1, -1, -1, -1, -1}, 0};
  EXPECT_FALSE(bothVoicesAreChordTones(60, 62, none)) << "a chord with no tones excuses nothing";
}

TEST(ChordUtilsVoicingTest, ChordExcusesEveryFlaggedIntervalButTheSemitone) {
  // G7 owns the tritone between its third and its seventh: inside the chord it
  // is not a clash but the thing that makes it a dominant.
  const ChordTones g7{{7, 11, 2, 5, -1}, 4};
  EXPECT_TRUE(chordExcusesFlaggedPair(6, 59, 65, g7)) << "B3 and F4 are the third and the seventh";
  EXPECT_TRUE(chordExcusesFlaggedPair(18, 59, 77, g7)) << "the same pair a register apart";

  // Cmaj7 owns a B and the C above it. The whole step to the ninth is excused
  // and the semitone to the root is not.
  const ChordTones cmaj9{{0, 4, 7, 11, 2}, 5};
  EXPECT_TRUE(chordExcusesFlaggedPair(2, 72, 74, cmaj9)) << "the root and the ninth";
  EXPECT_TRUE(chordExcusesFlaggedPair(11, 72, 83, cmaj9)) << "the root and the seventh above it";
  EXPECT_FALSE(chordExcusesFlaggedPair(1, 71, 72, cmaj9))
      << "a minor 2nd beats audibly whichever voices state it";
  EXPECT_FALSE(chordExcusesFlaggedPair(13, 59, 72, cmaj9)) << "so does its compound";

  // One voice outside the chord is excused at no interval.
  EXPECT_FALSE(chordExcusesFlaggedPair(6, 59, 65, cmaj9)) << "Cmaj9 has no F";
  EXPECT_FALSE(chordExcusesFlaggedPair(2, 72, 70, cmaj9)) << "Cmaj9 has no Bb";
}

TEST(ChordUtilsVoicingTest, VoicingClusterAnswersOnTheSamePredicate) {
  const ChordTones cmaj9{{0, 4, 7, 11, 2}, 5};

  ASSERT_TRUE(bothVoicesAreChordTones(72, 74, cmaj9));
  EXPECT_FALSE(isVoicingCluster(72, 74, cmaj9))
      << "a whole step between two tones of the chord is the chord";

  ASSERT_TRUE(bothVoicesAreChordTones(71, 72, cmaj9));
  EXPECT_TRUE(isVoicingCluster(71, 72, cmaj9))
      << "a half step stays a cluster however the chord is spelled";

  const ChordTones c7{{0, 4, 7, 10, -1}, 4};
  ASSERT_FALSE(bothVoicesAreChordTones(72, 74, c7));
  EXPECT_TRUE(isVoicingCluster(72, 74, c7)) << "the same whole step over C7 has no ninth to be";
}

// ============================================================================
// chordOrTensionContains
// ============================================================================
//
// The question asked of a note that is already sounding: does the chord under
// it have a place for this pitch? A chord accounts for its own tones and for
// the tensions it makes available, and its own tones are the ones the timeline
// states there -- an extension registered over a bar is part of the chord being
// played, not a colour the bare scale degree can be asked about.

namespace {

Arrangement singleSection() {
  Section section(SectionType::A);
  section.name = "A";
  section.bars = 4;
  section.start_bar = 0;
  section.start_tick = 0;
  return Arrangement({section});
}

/// @brief A timeline over I - V - vi - IV, the chords these tests read.
ChordProgressionTracker fourChordPop() {
  ChordProgressionTracker tracker;
  tracker.initialize(singleSection(), getChordProgression(0), Mood::StraightPop);
  return tracker;
}

bool containsPitchClass(const std::vector<int>& pcs, int pitch_class) {
  return std::find(pcs.begin(), pcs.end(), pitch_class) != pcs.end();
}

bool isChordToneOf(int8_t degree, int pitch_class) {
  const ChordTones tones = getChordTones(degree);
  return std::find(tones.begin(), tones.end(), pitch_class) != tones.end();
}

}  // namespace

TEST(ChordOrTensionTest, ATonOfTheSoundingTriadBelongs) {
  const ChordProgressionTracker tracker = fourChordPop();
  ASSERT_EQ(tracker.getChordDegreeAt(0), 0) << "the fixture progression opens on I";

  // C, E and G are the chord being played; nothing else has to be consulted.
  EXPECT_TRUE(chordOrTensionContains(0, 0, tracker)) << "the root of I";
  EXPECT_TRUE(chordOrTensionContains(4, 0, tracker)) << "its third";
  EXPECT_TRUE(chordOrTensionContains(7, 0, tracker)) << "its fifth";
}

TEST(ChordOrTensionTest, ARegisteredExtensionIsPartOfTheChordItColours) {
  ChordProgressionTracker tracker = fourChordPop();
  const int8_t degree = tracker.getChordDegreeAt(0);
  ASSERT_EQ(degree, 0) << "the fixture progression opens on I";

  // C7 is a dominant seventh built on I, so its Bb is one of the chord's tones
  // even though no diatonic reading of the first degree produces one: the triad
  // has no Bb, and I offers a ninth and a thirteenth, not a flat seventh.
  constexpr int kFlatSeventh = 10;
  ASSERT_FALSE(isChordToneOf(degree, kFlatSeventh));
  ASSERT_FALSE(containsPitchClass(getAvailableTensionPitchClasses(degree), kFlatSeventh));
  ASSERT_FALSE(chordOrTensionContains(kFlatSeventh, 0, tracker))
      << "with no extension planned there is no Bb over I";

  tracker.registerChordExtension(0, TICKS_PER_BAR, ChordExtension::Dom7);

  EXPECT_TRUE(chordOrTensionContains(kFlatSeventh, 0, tracker))
      << "the tones have to come from the timeline, which carries the "
         "extension, and not from the scale degree, which cannot know of it";
}

TEST(ChordOrTensionTest, ATensionBelongsWithoutBeingAToneOfTheChord) {
  const ChordProgressionTracker tracker = fourChordPop();
  const int8_t degree = tracker.getChordDegreeAt(0);
  ASSERT_EQ(degree, 0) << "the fixture progression opens on I";

  // The ninth and the thirteenth are the colours I accepts. Neither is in the
  // triad, and a melody stating one over the chord is not stating a wrong note.
  for (int tension : {2, 9}) {
    ASSERT_FALSE(isChordToneOf(degree, tension))
        << "pitch class " << tension << " must not already be a chord tone";
    EXPECT_TRUE(chordOrTensionContains(tension, 0, tracker))
        << "pitch class " << tension << " is a tension I makes available";
  }
}

TEST(ChordOrTensionTest, APitchTheChordHasNoPlaceForDoesNotBelong) {
  const ChordProgressionTracker tracker = fourChordPop();
  ASSERT_EQ(tracker.getChordDegreeAt(0), 0) << "the fixture progression opens on I";

  // Db, F#, Ab and Bb over a plain C major: neither the chord nor a colour it
  // offers, and the predicate has to keep saying so, or every screen that asks
  // it stops raising anything at all.
  for (int pitch_class : {1, 6, 8, 10}) {
    EXPECT_FALSE(chordOrTensionContains(pitch_class, 0, tracker))
        << "pitch class " << pitch_class << " is neither a tone of I nor a tension over it";
  }
}

// ============================================================================
// snapToScaleUnlessChordOwns
// ============================================================================
//
// A chromatic pitch is moved into the key only when the chord sounding there
// has no place for it. The third of V/vi is G#: snapping it to G sings the
// minor third against the chord's major one.

TEST(ScaleSnapOwnershipTest, AChromaticToneTheRegisteredDominantOwnsIsKept) {
  ChordProgressionTracker tracker = fourChordPop();
  ASSERT_EQ(tracker.getChordDegreeAt(TICKS_PER_BAR), 4) << "the fixture's second bar is V";
  constexpr int kGSharp4 = 68;
  ASSERT_NE(snapToScaleUnlessChordOwns(kGSharp4, 0, TICKS_PER_BAR, tracker), kGSharp4)
      << "over a plain V nothing owns G#";

  constexpr int8_t kDominantOfVi = 2;  // E7 replaces V ahead of vi
  tracker.registerSecondaryDominant(TICKS_PER_BAR, 2 * TICKS_PER_BAR, kDominantOfVi);

  EXPECT_EQ(snapToScaleUnlessChordOwns(kGSharp4, 0, TICKS_PER_BAR, tracker), kGSharp4)
      << "G# is the third of the E7 sounding there";
}

TEST(ScaleSnapOwnershipTest, AChromaticToneNoChordOwnsIsStillSnapped) {
  const ChordProgressionTracker tracker = fourChordPop();
  constexpr Tick kFourthBar = 3 * TICKS_PER_BAR;
  ASSERT_EQ(tracker.getChordDegreeAt(kFourthBar), 3) << "the fixture's last bar is IV";
  constexpr int kFSharp4 = 66;
  EXPECT_EQ(snapToScaleUnlessChordOwns(kFSharp4, 0, kFourthBar, tracker),
            snapToNearestScaleTone(kFSharp4, 0))
      << "F# over IV is the chord's raised root, not one of its tones";
  constexpr int kE4 = 64;
  EXPECT_EQ(snapToScaleUnlessChordOwns(kE4, 0, kFourthBar, tracker), kE4)
      << "a scale tone is never moved";
}

// vi in C major is A minor, and the secondary dominant of ii replaces its third
// C with C#. C is still in the key, so a filter that asks only "is this pitch
// diatonic" prefers it -- and it is the one pitch the chord just moved away
// from.
TEST(AlteredChordToneTest, TheNaturalThirdContradictsTheChordThatRaisedIt) {
  constexpr int8_t kDegreeVi = 5;
  ChordTones altered = getChordTones(kDegreeVi);
  ASSERT_GE(altered.count, 2) << "a chord needs a third for this question to exist";
  ASSERT_EQ(altered.pitch_classes[1], 0) << "vi in C major has C as its third";
  altered.pitch_classes[1] = 1;  // The secondary dominant's raised third

  EXPECT_TRUE(contradictsAlteredChordTone(0, kDegreeVi, altered))
      << "the natural third is what the chord replaced";
  EXPECT_FALSE(contradictsAlteredChordTone(1, kDegreeVi, altered))
      << "the raised third is the chord itself";
  EXPECT_FALSE(contradictsAlteredChordTone(9, kDegreeVi, altered)) << "the root is untouched";
  EXPECT_FALSE(contradictsAlteredChordTone(4, kDegreeVi, altered)) << "the fifth is untouched";
}

TEST(AlteredChordToneTest, AnUnalteredChordContradictsNothing) {
  constexpr int8_t kDegreeVi = 5;
  const ChordTones plain = getChordTones(kDegreeVi);
  for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
    EXPECT_FALSE(contradictsAlteredChordTone(pitch_class, kDegreeVi, plain))
        << "pitch class " << pitch_class
        << ": with no tone replaced there is nothing for a pitch to contradict";
  }
}

TEST(AlteredChordToneTest, RespellingKeepsTheTriadAndCorrectsOnlyWhatMoved) {
  constexpr int8_t kDegreeVi = 5;
  ChordTones sounding = getChordTones(kDegreeVi);
  ASSERT_EQ(sounding.count, 3) << "vi in C major is a triad";
  const ChordTones plain = sounding;
  sounding.pitch_classes[1] = 1;  // The secondary dominant's raised third

  const ChordTones respelled = respellAlteredChordTones(kDegreeVi, sounding);
  EXPECT_EQ(respelled.count, plain.count) << "respelling states the triad, it does not extend it";
  EXPECT_EQ(respelled.pitch_classes[0], plain.pitch_classes[0]) << "the root did not move";
  EXPECT_EQ(respelled.pitch_classes[1], 1) << "the third is spelled as the chord spells it";
  EXPECT_EQ(respelled.pitch_classes[2], plain.pitch_classes[2]) << "the fifth did not move";
}

TEST(AlteredChordToneTest, ARespelledHelperSnapsToTheChordsOwnThird) {
  constexpr int8_t kDegreeVi = 5;
  ChordTones sounding = getChordTones(kDegreeVi);
  ASSERT_EQ(sounding.pitch_classes[1], 0) << "vi in C major has C as its third";
  sounding.pitch_classes[1] = 1;

  const ChordToneHelper plain(kDegreeVi);
  const ChordToneHelper altered(kDegreeVi, respellAlteredChordTones(kDegreeVi, sounding));

  // C4 is the third of vi as the key spells it and a semitone under the third
  // the chord actually states, so the two helpers have to disagree about it.
  EXPECT_TRUE(plain.isChordTone(60));
  EXPECT_FALSE(altered.isChordTone(60)) << "the chord moved away from this tone";
  EXPECT_TRUE(altered.isChordTone(61)) << "and states the one a semitone above instead";
  EXPECT_TRUE(altered.contradictsAlteration(0));
  EXPECT_FALSE(altered.contradictsAlteration(1));
  EXPECT_FALSE(plain.contradictsAlteration(0)) << "an unaltered chord replaced nothing";
  EXPECT_EQ(altered.nearestChordTone(60), 61) << "the nearest chord tone is the chord's own third";
}

TEST(AlteredChordToneTest, AnExtensionThatOnlyAddsATonePlaysNoPartInRespelling) {
  // A seventh or a ninth sits at an index the triad does not have, so it can
  // never displace one of its tones. Whether a line may reach for a tension is
  // a separate question from how the chord is spelled, and this keeps the two
  // from being answered together by accident.
  constexpr int8_t kDegreeI = 0;
  const ChordTones plain = getChordTones(kDegreeI);
  ChordTones with_seventh = plain;
  ASSERT_LT(with_seventh.count, with_seventh.pitch_classes.size());
  with_seventh.pitch_classes[with_seventh.count++] = 11;  // Maj7

  const ChordTones respelled = respellAlteredChordTones(kDegreeI, with_seventh);
  EXPECT_EQ(respelled.count, plain.count);
  for (uint8_t i = 0; i < plain.count; ++i) {
    EXPECT_EQ(respelled.pitch_classes[i], plain.pitch_classes[i]);
  }
  EXPECT_FALSE(contradictsAlteredChordTone(11, kDegreeI, with_seventh));
}

}  // namespace
}  // namespace midisketch
