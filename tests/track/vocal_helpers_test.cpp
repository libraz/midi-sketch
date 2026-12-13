/**
 * @file vocal_helpers_test.cpp
 * @brief Unit tests for vocal helper functions.
 */

#include "track/vocal/vocal_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#include "core/arrangement.h"
#include "core/chord.h"
#include "core/chord_utils.h"
#include "core/harmony_context.h"
#include "core/melody_templates.h"
#include "core/midi_track.h"
#include "core/note_source.h"
#include "core/note_timeline_utils.h"
#include "core/pitch_monotony_tracker.h"
#include "core/pitch_utils.h"
#include "core/post_processor.h"
#include "core/preset_data.h"
#include "core/rhythm_sync_lead.h"
#include "core/section_types.h"
#include "core/timing_constants.h"
#include "core/track_clash_gates.h"
#include "core/track_separation.h"
#include "core/types.h"
#include "test_helpers/note_event_test_helper.h"
#include "test_support/stub_harmony_context.h"
#include "track/melody/melody_utils.h"
#include "track/vocal/melody_designer.h"
#include "track/vocal/phrase_plan.h"
#include "track/vocal/phrase_planner.h"
#include "track/vocal/vocal_post_process.h"

namespace midisketch {
namespace {

TEST(RegisterShiftTest, LaterVerseDoesNotReceiveProgressiveLift) {
  StyleMelodyParams params;
  params.verse_register_shift = -2;

  EXPECT_EQ(getRegisterShift(SectionType::A, params, 1), -2);
  EXPECT_EQ(getRegisterShift(SectionType::A, params, 2), -2);
  EXPECT_EQ(getRegisterShift(SectionType::A, params, 4), -2);
}

TEST(RegisterShiftTest, LaterChorusReceivesProgressiveLift) {
  StyleMelodyParams params;
  params.chorus_register_shift = 5;

  EXPECT_EQ(getRegisterShift(SectionType::Chorus, params, 1), 5);
  EXPECT_EQ(getRegisterShift(SectionType::Chorus, params, 2), 7);
  EXPECT_EQ(getRegisterShift(SectionType::Chorus, params, 4), 9);
}

TEST(ConsecutiveSameNoteTest, HookSectionsKeepTheirOwnRepetitionWhateverTheStyle) {
  // Choruses open on repeated notes, so the hook sections hold their own value
  // even under a style that keeps the rest of the song from repeating.
  StyleMelodyParams params;
  for (float style_value :
       {getVocalStylePresetData(VocalStylePreset::UltraVocaloid).consecutive_same_note_prob, 0.6f,
        1.0f}) {
    params.consecutive_same_note_prob = style_value;
    EXPECT_FLOAT_EQ(getConsecutiveSameNoteProb(SectionType::Chorus, params), 0.75f);
    EXPECT_FLOAT_EQ(getConsecutiveSameNoteProb(SectionType::B, params), 0.65f);
    EXPECT_FLOAT_EQ(getConsecutiveSameNoteProb(SectionType::A, params), style_value);
  }
}

// A legato eighth-note line over two bars, one breath between the bars.
std::vector<NoteEvent> makeThinnableLine() {
  std::vector<NoteEvent> notes;
  for (int bar = 0; bar < 2; ++bar) {
    for (int eighth = 0; eighth < 7; ++eighth) {
      const Tick start = bar * TICKS_PER_BAR + eighth * TICK_EIGHTH;
      notes.push_back(NoteEventTestHelper::create(start, TICK_EIGHTH,
                                                  static_cast<uint8_t>(60 + eighth % 5), 90));
    }
  }
  return notes;
}

TEST(ThinToDensityTest, ALowerDensityKeepsTheTuneWithFewerOnsets) {
  const std::vector<NoteEvent> before = makeThinnableLine();
  std::vector<NoteEvent> notes = before;
  thinToDensity(notes, 60, 100, 0);

  ASSERT_LT(notes.size(), before.size()) << "a 40% lower density must drop onsets";
  EXPECT_GE(notes.size(), before.size() * 6 / 10);
  std::map<Tick, uint8_t> written;
  for (const auto& note : before) written[note.start_tick] = note.note;
  for (const auto& note : notes) {
    auto it = written.find(note.start_tick);
    ASSERT_NE(it, written.end()) << "thinning must not move an onset";
    EXPECT_EQ(note.note, it->second) << "thinning must not change a pitch";
  }
  // Downbeats, phrase starts and phrase ends are kept.
  for (Tick kept : {Tick{0}, Tick{6 * TICK_EIGHTH}, Tick{TICKS_PER_BAR},
                    Tick{TICKS_PER_BAR + 6 * TICK_EIGHTH}}) {
    EXPECT_TRUE(std::any_of(notes.begin(), notes.end(),
                            [kept](const NoteEvent& n) { return n.start_tick == kept; }))
        << "tick " << kept;
  }
  // The line still sounds through every dropped onset.
  for (size_t i = 0; i + 1 < notes.size(); ++i) {
    if (notes[i + 1].start_tick % TICKS_PER_BAR == 0) continue;
    EXPECT_EQ(notes[i].start_tick + notes[i].duration, notes[i + 1].start_tick) << "note " << i;
  }
}

TEST(ThinToDensityTest, AnEqualOrHigherDensityLeavesThePhraseAlone) {
  const std::vector<NoteEvent> before = makeThinnableLine();
  for (uint8_t density : {uint8_t{100}, uint8_t{90}}) {
    std::vector<NoteEvent> notes = before;
    thinToDensity(notes, density, 90, 0);
    ASSERT_EQ(notes.size(), before.size()) << "density " << static_cast<int>(density);
  }
}

TEST(ThinToDensityTest, TheHookAChorusOpensOnIsNeverThinned) {
  // An ochisabi chorus still opens on its hook; only the bars after it thin.
  const std::vector<NoteEvent> before = makeThinnableLine();
  std::vector<NoteEvent> notes = before;
  thinToDensity(notes, 60, 100, TICKS_PER_BAR);

  ASSERT_LT(notes.size(), before.size()) << "the bars past the hook must still thin";
  size_t head_before = 0;
  size_t head_after = 0;
  for (const auto& note : before) head_before += note.start_tick < TICKS_PER_BAR ? 1 : 0;
  for (const auto& note : notes) head_after += note.start_tick < TICKS_PER_BAR ? 1 : 0;
  EXPECT_EQ(head_after, head_before);
}

TEST(ThinToDensityTest, RunNotesAreNeverDropped) {
  std::vector<NoteEvent> notes = makeThinnableLine();
  for (auto& note : notes) note.is_syllabic_subdivision = true;
  const size_t before = notes.size();
  thinToDensity(notes, 40, 100, 0);
  EXPECT_EQ(notes.size(), before);
}

TEST(NonChordToneLegalityTest, SuspensionMayRemainAccentedAtBoundary) {
  EXPECT_TRUE(isLegalSuspensionTone(65, 65, 64, 0, TICK_EIGHTH, 0));
  EXPECT_TRUE(isLegalNonChordTone(65, 65, 64, 0, TICK_EIGHTH, 0));

  EXPECT_FALSE(isLegalSuspensionTone(65, 65, 64, TICK_EIGHTH, TICK_EIGHTH, 0))
      << "Suspensions should be accented, not off-beat passing tones.";
  EXPECT_FALSE(isLegalSuspensionTone(65, 65, 67, 0, TICK_EIGHTH, 0))
      << "Suspensions must resolve downward by step.";
}

TEST(VocalPostProcessTest, BreakSameDirectionLeapChainsFoldsThirdLeap) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);

  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_EIGHTH, 60, 90),
      NoteEventTestHelper::create(TICK_EIGHTH, TICK_EIGHTH, 64, 90),
      NoteEventTestHelper::create(TICK_EIGHTH * 2, TICK_EIGHTH, 67, 90),
      NoteEventTestHelper::create(TICK_EIGHTH * 3, TICK_EIGHTH, 71, 90),
  };

  breakSameDirectionLeapChains(notes, harmony, 57, 86);

  ASSERT_EQ(notes.size(), 4u);
  EXPECT_LT(std::abs(static_cast<int>(notes[3].note) - static_cast<int>(notes[2].note)), 3)
      << "The third same-direction leap should be folded into step/repeat motion.";
}

TEST(VocalPostProcessTest, SamePitchRunDoesNotCrossLongRest) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);

  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_SIXTEENTH, 60, 90),
      NoteEventTestHelper::create(TICK_SIXTEENTH, TICK_SIXTEENTH, 60, 90),
      NoteEventTestHelper::create(TICK_SIXTEENTH * 2, TICK_SIXTEENTH, 60, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR, TICK_SIXTEENTH, 60, 90),
  };

  breakConsecutiveSamePitch(notes, harmony, 57, 86, 3);

  for (const auto& note : notes) {
    EXPECT_EQ(note.note, 60)
        << "A same-pitch note after a rest longer than one beat starts a new streak.";
  }
}

// ============================================================================
// removeOverlaps Tests
// ============================================================================

class RemoveOverlapsTest : public ::testing::Test {
 protected:
  std::vector<NoteEvent> createNotes(
      std::initializer_list<std::tuple<Tick, Tick, uint8_t>> notes_data) {
    std::vector<NoteEvent> notes;
    for (const auto& [start, duration, pitch] : notes_data) {
      NoteEvent note = NoteEventTestHelper::create(start, duration, pitch, 80);
      notes.push_back(note);
    }
    return notes;
  }
};

TEST_F(RemoveOverlapsTest, NoOverlapNoChange) {
  // Notes with no overlap should remain unchanged
  auto notes = createNotes({
      {0, 240, 60},    // 0-240
      {240, 240, 62},  // 240-480 (no overlap)
      {480, 240, 64},  // 480-720 (no overlap)
  });

  NoteTimeline::fixOverlapsWithMinDuration(notes, TICK_SIXTEENTH);

  EXPECT_EQ(notes[0].duration, 240u);
  EXPECT_EQ(notes[1].duration, 240u);
  EXPECT_EQ(notes[2].duration, 240u);
}

TEST_F(RemoveOverlapsTest, OverlapTrimmedToAvailableSpace) {
  // When overlap requires trimming below minimum, truncate to available space
  // to ensure no overlaps (overlap-free is higher priority than min duration)
  auto notes = createNotes({
      {0, 480, 60},   // 0-480, overlaps with next
      {60, 240, 62},  // 60-300, gap is only 60 ticks (< 120)
  });

  NoteTimeline::fixOverlapsWithMinDuration(notes, TICK_SIXTEENTH);  // min_duration = 120

  // Gap of 60 is less than minimum 120, but we still truncate to prevent overlap
  EXPECT_EQ(notes[0].duration, 60u) << "Duration should be trimmed to available space";
  EXPECT_LE(notes[0].start_tick + notes[0].duration, notes[1].start_tick)
      << "No overlap should remain";
}

TEST_F(RemoveOverlapsTest, OverlapTrimmedWhenAboveMinimum) {
  // When overlap can be resolved while staying above minimum, trim the note
  auto notes = createNotes({
      {0, 480, 60},    // 0-480, overlaps with next
      {240, 240, 62},  // 240-480, gap is 240 ticks (>= 120)
  });

  NoteTimeline::fixOverlapsWithMinDuration(notes, TICK_SIXTEENTH);

  // Gap of 240 is >= minimum 120, so duration should be trimmed
  EXPECT_EQ(notes[0].duration, 240u) << "Duration should be trimmed to prevent overlap";
  EXPECT_EQ(notes[0].start_tick + notes[0].duration, notes[1].start_tick);
}

TEST_F(RemoveOverlapsTest, MinDurationParameterRespected) {
  // Test that different min_duration values are respected for non-overlapping notes
  auto notes1 = createNotes({
      {0, 50, 60},     // Short note (50 ticks, < 120 min)
      {200, 240, 62},  // gap is 150 ticks (plenty of space)
  });

  // With min_duration = 120, short note should be extended
  NoteTimeline::fixOverlapsWithMinDuration(notes1, 120);
  EXPECT_EQ(notes1[0].duration, 120u) << "Should extend to min_duration when space available";

  auto notes2 = createNotes({
      {0, 50, 60},     // Short note (50 ticks, < 60 min)
      {200, 240, 62},  // gap is 150 ticks
  });

  // With min_duration = 60 (UltraVocaloid), short note should be extended to 60
  NoteTimeline::fixOverlapsWithMinDuration(notes2, 60);
  EXPECT_EQ(notes2[0].duration, 60u) << "Should extend to min_duration of 60";
}

TEST_F(RemoveOverlapsTest, UltraVocaloidAllows32ndNotes) {
  // UltraVocaloid style allows 32nd notes (60 ticks)
  auto notes = createNotes({
      {0, 120, 60},   // 0-120
      {60, 120, 62},  // 60-180, overlap of 60 ticks
  });

  NoteTimeline::fixOverlapsWithMinDuration(notes, TICK_32ND);  // min_duration = 60 (32nd note)

  // Gap is exactly 60, which equals min_duration, so it should be trimmed
  EXPECT_EQ(notes[0].duration, 60u) << "32nd note duration should be allowed for UltraVocaloid";
}

TEST_F(RemoveOverlapsTest, ChainedOverlapsHandled) {
  // Multiple overlapping notes in sequence
  auto notes = createNotes({
      {0, 480, 60},    // 0-480
      {240, 480, 62},  // 240-720, overlaps with previous
      {480, 480, 64},  // 480-960, overlaps with previous (after adjustment)
  });

  NoteTimeline::fixOverlapsWithMinDuration(notes, TICK_SIXTEENTH);

  // Each note should end where the next begins
  EXPECT_LE(notes[0].start_tick + notes[0].duration, notes[1].start_tick);
  EXPECT_LE(notes[1].start_tick + notes[1].duration, notes[2].start_tick);
}

// ============================================================================
// Duration Underflow Prevention Tests
// ============================================================================

TEST(DurationUnderflowTest, TickSubtractionPatternSafety) {
  // This test documents the fix for the pattern:
  // Tick new_duration = a - b - c;
  // When (a - b) < c, this causes underflow in unsigned arithmetic.
  //
  // The fix is to check: if (a - b > c) before subtraction.

  constexpr Tick kChordChangeGap = 10;

  // Scenario: note starts very close to chord change
  Tick chord_change = 1000;
  Tick note_start = 995;  // Only 5 ticks before chord change

  // OLD (buggy) code would do:
  // Tick new_duration = chord_change - note_start - kChordChangeGap;
  // = 1000 - 995 - 10 = 5 - 10 = -5 = 4294967291 (underflow!)

  // NEW (fixed) code:
  Tick time_to_chord = chord_change - note_start;  // = 5
  Tick new_duration = 0;
  if (time_to_chord > kChordChangeGap) {
    new_duration = time_to_chord - kChordChangeGap;
  }

  // The duration should NOT be assigned if it would underflow
  EXPECT_EQ(new_duration, 0u) << "Should not compute duration when it would underflow";
  EXPECT_LT(time_to_chord, kChordChangeGap)
      << "time_to_chord < gap, so no subtraction should occur";
}

// ============================================================================
// Chord-tone identity and non-chord-tone legality
// ============================================================================

/// @brief Minimal chord lookup that reports one chord for every tick.
///
/// The generation stubs answer isSecondaryDominantAt() with a constant false,
/// which is precisely the case these tests need to vary.
class FixedChordLookup : public IChordLookup {
 public:
  FixedChordLookup(int8_t degree, std::vector<int> tones, bool secondary_dominant)
      : degree_(degree), tones_(std::move(tones)), secondary_dominant_(secondary_dominant) {}

  int8_t getChordDegreeAt(Tick /*tick*/) const override { return degree_; }

  ChordTones getChordTonesAt(Tick /*tick*/) const override {
    ChordTones result{};
    result.pitch_classes.fill(-1);
    result.count = static_cast<uint8_t>(std::min<size_t>(tones_.size(), 5));
    std::copy_n(tones_.begin(), result.count, result.pitch_classes.begin());
    return result;
  }

  Tick getNextChordChangeTick(Tick /*after*/) const override { return 0; }

  bool isSecondaryDominantAt(Tick /*tick*/) const override { return secondary_dominant_; }

 private:
  int8_t degree_;
  std::vector<int> tones_;
  bool secondary_dominant_;
};

/// @brief Two chords in sequence, so a resolution can land on a different one.
class TwoChordLookup : public IChordLookup {
 public:
  TwoChordLookup(int8_t first_degree, std::vector<int> first_tones, bool first_is_secondary,
                 int8_t second_degree, std::vector<int> second_tones, Tick boundary)
      : first_(first_degree, std::move(first_tones), first_is_secondary),
        second_(second_degree, std::move(second_tones), false),
        boundary_(boundary) {}

  int8_t getChordDegreeAt(Tick tick) const override { return at(tick).getChordDegreeAt(tick); }
  ChordTones getChordTonesAt(Tick tick) const override { return at(tick).getChordTonesAt(tick); }
  Tick getNextChordChangeTick(Tick after) const override {
    return after < boundary_ ? boundary_ : 0;
  }
  bool isSecondaryDominantAt(Tick tick) const override {
    return at(tick).isSecondaryDominantAt(tick);
  }

 private:
  const FixedChordLookup& at(Tick tick) const { return tick < boundary_ ? first_ : second_; }

  FixedChordLookup first_;
  FixedChordLookup second_;
  Tick boundary_;
};

std::vector<int> toVector(const ChordTones& tones) {
  std::vector<int> result(tones.begin(), tones.end());
  std::sort(result.begin(), result.end());
  return result;
}

TEST(VocalChordToneIdentityTest, DiatonicTriadPassesThroughUnchanged) {
  FixedChordLookup harmony(0, {0, 4, 7}, false);
  EXPECT_EQ(toVector(melody::vocalChordTonesAt(harmony, 0)), (std::vector<int>{0, 4, 7}));
}

TEST(VocalChordToneIdentityTest, SecondaryDominantDropsItsChromaticThird) {
  // V/vi on the iii degree sounds E7 (E G# B D). The vocal stays diatonic, so
  // the raised third is unavailable and the line must retreat to root/5th/b7.
  FixedChordLookup harmony(2, {4, 8, 11, 2}, true);
  EXPECT_EQ(toVector(melody::vocalChordTonesAt(harmony, 0)), (std::vector<int>{2, 4, 11}));
}

TEST(VocalChordToneIdentityTest, SecondaryDominantDropsTheUnalteredThirdToo) {
  // When the lookup only knows the diatonic triad under a registered secondary
  // dominant, keeping its third would sound the minor quality against the major
  // one the accompaniment plays. Root and fifth are what both chords share.
  FixedChordLookup harmony(2, {4, 7, 11}, true);
  EXPECT_EQ(toVector(melody::vocalChordTonesAt(harmony, 0)), (std::vector<int>{4, 11}));
}

TEST(VocalChordToneIdentityTest, SecondaryDominantOnAMajorDegreeKeepsItsThird) {
  // V/IV is built on I, whose third is already major: the alteration is the
  // seventh, not the third. Dropping the third here would strip the chord of
  // its quality for no reason.
  FixedChordLookup registered(0, {0, 4, 7, 10}, true);
  EXPECT_EQ(toVector(melody::vocalChordTonesAt(registered, 0)), (std::vector<int>{0, 4, 7}));

  FixedChordLookup triad_only(0, {0, 4, 7}, true);
  EXPECT_EQ(toVector(melody::vocalChordTonesAt(triad_only, 0)), (std::vector<int>{0, 4, 7}));
}

TEST(VocalToneLegalityTest, AccentedNonChordToneResolvingDownIsAdmitted) {
  FixedChordLookup harmony(0, {0, 4, 7}, false);  // C major triad
  melody::MelodicNeighborhood n;
  n.prev_pitch = 67;  // G4
  n.next_pitch = 64;  // E4, a chord tone
  n.start = 0;        // bar downbeat: the accent an appoggiatura needs
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;

  EXPECT_EQ(melody::classifyVocalTone(harmony, 65, n), melody::ToneLegality::Appoggiatura)
      << "F over C resolving down to E on a downbeat is the ballad appoggiatura";
}

TEST(VocalToneLegalityTest, AccentedNonChordToneResolvingUpIsNotAdmitted) {
  // The mirror image of the figure above, and deliberately not licensed. An
  // ascending dissonance that is weak, short and approached by step is already
  // a neighbour tone, so admitting the rise here would add only the accented,
  // long and leap-approached ones. Doing that was measured across the corpus:
  // the melody kept more of its steps, but the chord-tone discipline the rest
  // of the arrangement stands on went with them -- a zero tension budget no
  // longer held, the chord track's suspensions stopped resolving, and the
  // guitar sounded avoid notes. Restricting the rise to the accented, short
  // figure that the name would imply changed which of those broke, not how
  // many.
  //
  // The example is the fourth over a major triad rising to the fifth. A 9th
  // rising to the third is no longer an example of anything: it is a colour
  // the chord takes whether it resolves or not, and an avoid note is the one
  // non-chord tone no colour budget can license.
  FixedChordLookup harmony(0, {0, 4, 7}, false);  // C major triad
  melody::MelodicNeighborhood n;
  n.prev_pitch = 72;  // C5, reached by leap
  n.next_pitch = 67;  // G4, a chord tone a step above
  n.start = 0;        // bar downbeat
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;

  EXPECT_EQ(melody::classifyVocalTone(harmony, 65, n), melody::ToneLegality::Illegal);
}

/// @brief A single chord with a song-level vocal tension usage.
class ColourBudgetLookup : public FixedChordLookup {
 public:
  ColourBudgetLookup(int8_t degree, std::vector<int> tones, float usage)
      : FixedChordLookup(degree, std::move(tones), false), usage_(usage) {}
  float getVocalTensionUsage() const override { return usage_; }

 private:
  float usage_;
};

/// @brief An accented, leap-approached quarter that no figure licenses.
melody::MelodicNeighborhood unfiguredQuarter(int prev, int next) {
  melody::MelodicNeighborhood n;
  n.prev_pitch = prev;
  n.next_pitch = next;
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;
  return n;
}

TEST(VocalToneLegalityTest, ColourTonesAreAdmittedWithoutAFigure) {
  // The add9 / add6 / maj7 colour a pop melody holds on a downbeat: none of
  // them resolves, all of them are the chord.
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 1.0f);
  for (int pitch : {62, 69, 71}) {  // D, A, B over C
    EXPECT_EQ(melody::classifyVocalTone(c_major, pitch, unfiguredQuarter(55, 79)),
              melody::ToneLegality::ColourTone)
        << "pitch " << pitch;
  }
  const ColourBudgetLookup a_minor(5, {9, 0, 4}, 1.0f);
  for (int pitch : {71, 62, 67}) {  // B, D, G over Am
    EXPECT_EQ(melody::classifyVocalTone(a_minor, pitch, unfiguredQuarter(55, 79)),
              melody::ToneLegality::ColourTone)
        << "pitch " << pitch;
  }
}

/// @brief How many of 64 unfigured quarters at `pitch` over `harmony` are kept as a colour.
int coloursKeptOf64(const IChordLookup& harmony, int pitch) {
  int kept = 0;
  for (int k = 0; k < 64; ++k) {
    melody::MelodicNeighborhood n = unfiguredQuarter(55, 79);
    n.start = TICKS_PER_BAR + static_cast<Tick>(k) * TICK_QUARTER;
    n.next_start = n.start + TICK_QUARTER;
    if (melody::classifyVocalTone(harmony, pitch, n) == melody::ToneLegality::ColourTone) ++kept;
  }
  return kept;
}

TEST(VocalToneLegalityTest, ColoursTheWritersUnderOfferAreKeptWheneverOffered) {
  // The 9th and 13th over a major chord and the 11th over a minor one are sung
  // by the reference vocals more often than ours could reach even if every
  // offer were kept, so at the calibration usage none of them is refused.
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 0.2f);
  EXPECT_EQ(coloursKeptOf64(c_major, 62), 64) << "the 9th over I";
  EXPECT_EQ(coloursKeptOf64(c_major, 69), 64) << "the 13th over I";
  const ColourBudgetLookup g_major(4, {7, 11, 2}, 0.2f);
  EXPECT_EQ(coloursKeptOf64(g_major, 69), 64) << "the 9th over V";
  const ColourBudgetLookup a_minor(5, {9, 0, 4}, 0.2f);
  EXPECT_EQ(coloursKeptOf64(a_minor, 62), 64) << "the 11th over vi";
  // The 9th over a minor chord is already sung at the references' rate, and
  // the minor seventh is no colour lever: both are still drawn.
  EXPECT_LT(coloursKeptOf64(a_minor, 71), 64) << "the 9th over vi";
  EXPECT_LT(coloursKeptOf64(a_minor, 67), 64) << "the minor seventh over vi";
}

TEST(VocalToneLegalityTest, AColourIsDecidedAlikeInEveryRestatementOfItsLine) {
  // Two choruses over the same progression with a verse between them: a colour
  // the first chorus keeps or refuses is kept or refused at the same place in
  // the second, or the restated line is a different tune.
  auto section = [](SectionType type, Tick start) {
    Section sec(type);
    sec.bars = 8;
    sec.start_tick = start;
    return sec;
  };
  constexpr Tick kSectionTicks = 8 * TICKS_PER_BAR;
  const Arrangement arrangement({section(SectionType::Chorus, 0),
                                 section(SectionType::A, kSectionTicks),
                                 section(SectionType::Chorus, 2 * kSectionTicks)});
  HarmonyContext harmony;
  harmony.initialize(arrangement, getChordProgression(0), Mood::StraightPop);
  harmony.registerVocalTensionUsage(0.2f);

  int compared = 0, kept = 0, refused = 0;
  for (Tick tick = 0; tick < kSectionTicks; tick += TICK_QUARTER) {
    const Tick restated = tick + 2 * kSectionTicks;
    ASSERT_EQ(harmony.getChordDegreeAt(tick), harmony.getChordDegreeAt(restated));
    const int root = degreeToSemitone(harmony.getChordDegreeAt(tick));
    for (int above_root : {2, 10}) {  // the 9th, and the seventh a minor chord draws
      const int pitch = 60 + ((root + above_root) % 12 + 12) % 12;
      melody::MelodicNeighborhood first = unfiguredQuarter(55, 79);
      first.start = tick;
      first.next_start = tick + TICK_QUARTER;
      melody::MelodicNeighborhood again = first;
      again.start = restated;
      again.next_start = restated + TICK_QUARTER;
      const bool first_kept =
          melody::classifyVocalTone(harmony, pitch, first) == melody::ToneLegality::ColourTone;
      const bool again_kept =
          melody::classifyVocalTone(harmony, pitch, again) == melody::ToneLegality::ColourTone;
      EXPECT_EQ(first_kept, again_kept) << "pitch " << pitch << " at tick " << tick;
      ++compared;
      (first_kept ? kept : refused)++;
    }
  }
  // Both answers occur, so the comparison reaches a live draw.
  EXPECT_GT(kept, 0);
  EXPECT_GT(refused, 0);
  EXPECT_EQ(compared, 64);
}

TEST(VocalToneLegalityTest, AvoidNotesAreNeverColours) {
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 1.0f);
  EXPECT_EQ(melody::classifyVocalTone(c_major, 65, unfiguredQuarter(55, 79)),
            melody::ToneLegality::Illegal)
      << "the fourth over a major triad";
  const ColourBudgetLookup a_minor(5, {9, 0, 4}, 1.0f);
  EXPECT_EQ(melody::classifyVocalTone(a_minor, 65, unfiguredQuarter(55, 79)),
            melody::ToneLegality::Illegal)
      << "the flat sixth over a minor triad";
  const ColourBudgetLookup e_minor(2, {4, 7, 11}, 1.0f);
  EXPECT_EQ(melody::classifyVocalTone(e_minor, 65, unfiguredQuarter(55, 79)),
            melody::ToneLegality::Illegal)
      << "the flat ninth over iii";
}

TEST(VocalToneLegalityTest, ZeroTensionUsageAdmitsNoColour) {
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 0.0f);
  EXPECT_EQ(melody::classifyVocalTone(c_major, 62, unfiguredQuarter(55, 79)),
            melody::ToneLegality::Illegal);
}

std::vector<PitchCandidate> candidatesAt(std::initializer_list<uint8_t> pitches) {
  std::vector<PitchCandidate> out;
  for (uint8_t p : pitches) {
    PitchCandidate c;
    c.pitch = p;
    out.push_back(c);
  }
  return out;
}

std::vector<int> pitchesOf(const std::vector<PitchCandidate>& candidates) {
  std::vector<int> out;
  for (const auto& c : candidates) out.push_back(c.pitch);
  return out;
}

// D is I's available ninth, E its third, F the fourth over a major triad (an avoid note).
TEST(HeldNoteCandidateTest, HeldNoteKeepsOnlyWhatTheChordOwns) {
  const FixedChordLookup c_major(0, {0, 4, 7}, false);
  const auto kept =
      melody::keepChordOwnedForHeldNote(candidatesAt({62, 64, 65}), 0, TICKS_PER_BEAT, c_major);
  EXPECT_EQ(pitchesOf(kept), (std::vector<int>{62, 64}));
}

TEST(HeldNoteCandidateTest, ShortNoteKeepsEveryCandidate) {
  const FixedChordLookup c_major(0, {0, 4, 7}, false);
  const auto kept =
      melody::keepChordOwnedForHeldNote(candidatesAt({62, 64, 65}), 0, TICKS_PER_BEAT / 2, c_major);
  EXPECT_EQ(pitchesOf(kept), (std::vector<int>{62, 64, 65}));
}

// A hook over Am asks to repeat E4 for a beat. The scorer alone prefers the
// step to F4 (a step outscores a repeat by more than a chord tone outscores a
// scale tone), so the asked pitch survives only through the held-note rule.
std::vector<PitchCandidate> heldRepeatCandidates() {
  std::vector<PitchCandidate> out;
  for (auto [pitch, chord_tone, root_or_fifth] :
       {std::tuple{64, true, true}, std::tuple{65, false, false}, std::tuple{62, false, false},
        std::tuple{67, false, false}, std::tuple{60, true, false}}) {
    PitchCandidate c{};
    c.pitch = static_cast<uint8_t>(pitch);
    c.interval_from_desired = static_cast<int8_t>(pitch - 64);
    c.is_chord_tone = chord_tone;
    c.is_root_or_fifth = root_or_fifth;
    c.is_scale_tone = true;
    out.push_back(c);
  }
  return out;
}

PitchSelectionHints heldRepeatHints(Tick duration) {
  PitchSelectionHints hints;
  hints.prev_pitch = 64;
  hints.note_duration = duration;
  hints.tessitura_center = 65;
  return hints;
}

TEST(AskedPitchSelectionTest, HeldSafeChordOwnedAskIsKept) {
  const FixedChordLookup a_minor(5, {9, 0, 4}, false);
  const auto hints = heldRepeatHints(TICKS_PER_BEAT);
  ASSERT_NE(selectBestCandidate(heldRepeatCandidates(), 64, hints), 64)
      << "the scorer alone must re-rank the ask away, or this test proves nothing";
  EXPECT_EQ(melody::selectAskedOrBestCandidate(heldRepeatCandidates(), 64, 0, TICKS_PER_BEAT,
                                               a_minor, hints),
            64);
}

TEST(AskedPitchSelectionTest, ShortAskIsScored) {
  const FixedChordLookup a_minor(5, {9, 0, 4}, false);
  const auto hints = heldRepeatHints(TICKS_PER_BEAT / 2);
  EXPECT_EQ(melody::selectAskedOrBestCandidate(heldRepeatCandidates(), 64, 0, TICKS_PER_BEAT / 2,
                                               a_minor, hints),
            selectBestCandidate(heldRepeatCandidates(), 64, hints));
}

TEST(AskedPitchSelectionTest, UnsafeAskIsScoredAmongOwnedCandidates) {
  const FixedChordLookup a_minor(5, {9, 0, 4}, false);
  auto candidates = heldRepeatCandidates();
  candidates.erase(candidates.begin());  // E4 collides: it is not offered
  const uint8_t chosen = melody::selectAskedOrBestCandidate(
      candidates, 64, 0, TICKS_PER_BEAT, a_minor, heldRepeatHints(TICKS_PER_BEAT));
  EXPECT_NE(chosen, 65) << "the flat sixth over Am";
  EXPECT_TRUE(chordOrTensionContains(chosen % 12, 0, a_minor))
      << "a held note lands on what the chord owns";
}

TEST(HeldNoteCandidateTest, HeldNoteWithNothingOwnedKeepsEveryCandidate) {
  const FixedChordLookup c_major(0, {0, 4, 7}, false);
  const auto kept =
      melody::keepChordOwnedForHeldNote(candidatesAt({65}), 0, TICKS_PER_BEAT, c_major);
  EXPECT_EQ(pitchesOf(kept), (std::vector<int>{65}));
}

TEST(VocalToneLegalityTest, AColourIsNeitherHeldPastABeatNorAPhraseEnd) {
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 1.0f);
  melody::MelodicNeighborhood held = unfiguredQuarter(55, 79);
  held.duration = TICK_HALF;
  EXPECT_EQ(melody::classifyVocalTone(c_major, 62, held), melody::ToneLegality::Illegal);
  EXPECT_EQ(melody::classifyVocalTone(c_major, 62, unfiguredQuarter(55, -1)),
            melody::ToneLegality::Illegal);
}

/// @brief G3, then `run` eighths of D4 from `start`, then G5: nothing licenses the D as a figure.
std::vector<NoteEvent> colourRunLine(Tick start, int run) {
  std::vector<NoteEvent> line;
  line.push_back(NoteEventTestHelper::create(start - TICK_QUARTER, TICK_QUARTER, 55, 90));
  for (int i = 0; i < run; ++i) {
    line.push_back(NoteEventTestHelper::create(start + i * TICK_EIGHTH, TICK_EIGHTH, 62, 90));
  }
  line.push_back(NoteEventTestHelper::create(start + run * TICK_EIGHTH, TICK_QUARTER, 79, 90));
  return line;
}

TEST(VocalToneLegalityTest, ARepeatedColourIsKeptOrRefusedWhole) {
  // A colour sung on a repeated syllable is one decision: the run is kept or
  // refused whole, and each articulation is judged by its own length, so a
  // run of eighths is not a held note. At half the full share the draw admits
  // some runs and refuses others, which is what makes the test non-vacuous.
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 0.2f * 0.5f);
  int kept = 0;
  int refused = 0;
  for (int k = 0; k < 64; ++k) {
    const Tick start = TICKS_PER_BAR + static_cast<Tick>(k) * TICK_EIGHTH;
    const auto line = colourRunLine(start, 2);
    const auto first = melody::classifyVocalTone(c_major, 62, melody::neighborhoodAt(line, 1));
    const auto second = melody::classifyVocalTone(c_major, 62, melody::neighborhoodAt(line, 2));
    EXPECT_EQ(first, second) << "run at tick " << start;
    (first == melody::ToneLegality::ColourTone ? kept : refused)++;
  }
  EXPECT_GT(kept, 0);
  EXPECT_GT(refused, 0);
}

/// @brief Am until `boundary`, then F, with a song-level vocal tension usage.
class AmThenFLookup : public TwoChordLookup {
 public:
  AmThenFLookup(Tick boundary, float usage)
      : TwoChordLookup(5, {9, 0, 4}, false, 3, {5, 9, 0}, boundary), usage_(usage) {}
  float getVocalTensionUsage() const override { return usage_; }

 private:
  float usage_;
};

TEST(VocalToneLegalityTest, ARunCrossingAChordChangeDecidesAgainOnTheNewChord) {
  // E E over Am are chord tones and never ask the draw; the E sung on into F
  // is F's major seventh, a colour, and decides as if the run began at the
  // change rather than inheriting the tick of articulations that never asked.
  int kept = 0;
  int refused = 0;
  for (int k = 0; k < 64; ++k) {
    const Tick change = TICKS_PER_BAR + static_cast<Tick>(k) * TICK_EIGHTH;
    const AmThenFLookup harmony(change, 0.1f);
    std::vector<NoteEvent> run_line = colourRunLine(change - 2 * TICK_EIGHTH, 3);
    std::vector<NoteEvent> lone_line = colourRunLine(change, 1);
    for (auto* line : {&run_line, &lone_line}) {
      for (auto& note : *line) {
        if (note.note == 62) note.note = 64;
      }
    }
    const auto in_run = melody::classifyVocalTone(harmony, 64, melody::neighborhoodAt(run_line, 3));
    const auto alone = melody::classifyVocalTone(harmony, 64, melody::neighborhoodAt(lone_line, 1));
    EXPECT_EQ(in_run, alone) << "chord change at tick " << change;
    (alone == melody::ToneLegality::ColourTone ? kept : refused)++;
  }
  EXPECT_GT(kept, 0);
  EXPECT_GT(refused, 0);
}

TEST(VocalToneLegalityTest, ASingleColourHeldPastABeatIsStillRefused) {
  const ColourBudgetLookup c_major(0, {0, 4, 7}, 1.0f);
  for (int k = 0; k < 16; ++k) {
    const Tick start = TICKS_PER_BAR + static_cast<Tick>(k) * TICK_EIGHTH;
    std::vector<NoteEvent> line = colourRunLine(start, 1);
    line[1].duration = TICK_HALF;
    line[2].start_tick = start + TICK_HALF;
    EXPECT_EQ(melody::classifyVocalTone(c_major, 62, melody::neighborhoodAt(line, 1)),
              melody::ToneLegality::Illegal)
        << "held D at tick " << start;
  }
}

TEST(VocalToneLegalityTest, NonChordToneThatLeapsAwayIsRejected) {
  FixedChordLookup harmony(0, {0, 4, 7}, false);
  melody::MelodicNeighborhood n;
  n.prev_pitch = 67;
  n.next_pitch = 72;  // leaps up instead of resolving down
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;

  EXPECT_EQ(melody::classifyVocalTone(harmony, 65, n), melody::ToneLegality::Illegal);
}

TEST(VocalToneLegalityTest, ChromaticNonChordToneIsRejectedEvenWhenItResolves) {
  FixedChordLookup harmony(0, {0, 4, 7}, false);
  melody::MelodicNeighborhood n;
  n.prev_pitch = 67;
  n.next_pitch = 64;
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;

  EXPECT_EQ(melody::classifyVocalTone(harmony, 66, n), melody::ToneLegality::Illegal)
      << "F# is outside the internal key and nothing licenses it";
}

TEST(VocalToneLegalityTest, AChromaticToneOfTheSoundingSecondaryDominantIsAChordTone) {
  // E7 (V/vi): G# is its third, the one tone outside the key.
  FixedChordLookup harmony(2, {4, 8, 11, 2}, true);
  melody::MelodicNeighborhood n;
  n.prev_pitch = 64;
  n.next_pitch = 69;
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;
  EXPECT_EQ(melody::classifyVocalTone(harmony, 68, n), melody::ToneLegality::ChordTone)
      << "G# over E7 is the chord, not a chromatic figure";

  n.next_pitch = -1;
  EXPECT_EQ(melody::classifyVocalTone(harmony, 68, n), melody::ToneLegality::ChordTone)
      << "a chord tone needs no resolution, so a phrase may end on it";

  FixedChordLookup subdominant(3, {5, 9, 0}, false);
  EXPECT_EQ(melody::classifyVocalTone(subdominant, 66, n), melody::ToneLegality::Illegal)
      << "F# over IV is owned by nothing";
}

TEST(VocalToneLegalityTest, CollisionAvoidanceKeepsTheFigureTheDesignerAdmits) {
  // The seam: a downbeat appoggiatura the melody designer deliberately keeps
  // must survive the collision-avoidance pass, which runs afterwards over the
  // whole section. Snapping it here collapses the figure onto its own
  // resolution pitch and the tension disappears.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(TICKS_PER_BAR - TICK_QUARTER, TICK_QUARTER, 67, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR, TICK_QUARTER, 65, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR + TICK_QUARTER, TICK_QUARTER, 64, 90),
  };

  applyCollisionAvoidanceWithIntervalConstraint(notes, harmony, 55, 79, SectionType::A, 12);

  EXPECT_EQ(notes[1].note, 65) << "The appoggiatura was snapped onto a chord tone";
  EXPECT_EQ(notes[2].note, 64) << "The resolution must stay where it was";
}

// ============================================================================
// Section transition pickup
// ============================================================================

TEST(TransitionLeadingToneTest, PickupIsScreenedAgainstThePitchItActuallyUses) {
  // The pickup pitch is a chord tone near the tessitura centre. Screening the
  // insertion against a differently-derived candidate rejected pickups that the
  // chosen pitch reaches comfortably.
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(4);
  harmony.setChordTones({7, 11, 2});  // V: G B D

  MelodyDesigner::SectionContext ctx;
  ctx.section_type = SectionType::A;  // standard leap allowance: 9 semitones
  ctx.section_start = 0;
  ctx.section_end = TICKS_PER_BAR;
  ctx.section_bars = 1;
  ctx.chord_degree = 4;
  ctx.key_offset = 0;
  ctx.vocal_low = 55;
  ctx.vocal_high = 84;
  ctx.max_leap_semitones = 12;
  ctx.tessitura = calculateTessitura(ctx.vocal_low, ctx.vocal_high);
  ctx.tessitura.center = 73;

  SectionTransition transition{SectionType::A, SectionType::Chorus, 0, 1, true};
  ctx.transition_to_next = &transition;

  // The last note ends right where the pickup starts, a whole step below the
  // chord tone the pickup will pick. tessitura.center - 1 is 11 semitones away
  // from it; the chord tone the pickup actually uses is 9, which is allowed.
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICKS_PER_BAR - TICK_SIXTEENTH, 62, 90),
  };

  designer.applyTransitionApproach(notes, ctx, harmony);

  ASSERT_EQ(notes.size(), 2u) << "The pickup was rejected on a pitch it never uses";
  EXPECT_EQ(notes.back().start_tick, ctx.section_end - TICKS_PER_BEAT / 4);
  EXPECT_LE(std::abs(static_cast<int>(notes.back().note) - 62), 9)
      << "The inserted pickup must itself respect the section leap allowance";
}

// ============================================================================
// Hook repetition counting
// ============================================================================

std::vector<NoteEvent> makeHookHead(uint8_t pitch) {
  std::vector<NoteEvent> notes;
  for (int i = 0; i < 8; ++i) {
    notes.push_back(NoteEventTestHelper::create(static_cast<Tick>(i) * TICK_EIGHTH, TICK_EIGHTH,
                                                static_cast<uint8_t>(pitch + (i % 3)), 90));
  }
  return notes;
}

TEST(HookRepetitionTest, ReplayedHooksAdvanceTheCounter) {
  // A repeated chorus is served from the phrase cache, so counting only
  // generated hooks left the counter stuck below every template threshold.
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  std::mt19937 rng(1234);
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  ASSERT_EQ(tmpl.betrayal_threshold, 3) << "This test needs a template that varies on the 3rd";

  EXPECT_EQ(designer.hookRepetitionCount(), 0);
  for (uint8_t expected = 1; expected <= 3; ++expected) {
    std::vector<NoteEvent> replayed = makeHookHead(67);
    designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79);
    EXPECT_EQ(designer.hookRepetitionCount(), expected);
  }
}

TEST(HookRepetitionTest, ThirdOccurrenceVariesWhileTheFirstTwoRepeatVerbatim) {
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  std::mt19937 rng(20260903);
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);

  const std::vector<NoteEvent> original = makeHookHead(67);
  std::vector<std::vector<NoteEvent>> heads;
  for (int occurrence = 0; occurrence < 3; ++occurrence) {
    std::vector<NoteEvent> replayed = original;
    designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79);
    heads.push_back(std::move(replayed));
  }

  auto sameAsOriginal = [&original](const std::vector<NoteEvent>& head) {
    if (head.size() != original.size()) return false;
    for (size_t i = 0; i < head.size(); ++i) {
      if (head[i].note != original[i].note || head[i].duration != original[i].duration) {
        return false;
      }
    }
    return true;
  };

  EXPECT_TRUE(sameAsOriginal(heads[0])) << "The first hook must repeat verbatim";
  EXPECT_TRUE(sameAsOriginal(heads[1])) << "The second hook must repeat verbatim";
  EXPECT_FALSE(sameAsOriginal(heads[2]))
      << "The third hook must depart from the first two: that departure is the "
         "tension the threshold exists to create";
}

TEST(HookRepetitionTest, ZeroThresholdNeverVaries) {
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  std::mt19937 rng(7);

  MelodyTemplate exact = getTemplate(MelodyTemplateId::RunUpTarget);
  exact.betrayal_threshold = 0;

  const std::vector<NoteEvent> original = makeHookHead(67);
  for (int occurrence = 0; occurrence < 6; ++occurrence) {
    std::vector<NoteEvent> replayed = original;
    EXPECT_FALSE(designer.replayHookOccurrence(exact, replayed, harmony, rng, 55, 79));
    for (size_t i = 0; i < replayed.size(); ++i) {
      EXPECT_EQ(replayed[i].note, original[i].note);
    }
  }
  EXPECT_EQ(designer.hookRepetitionCount(), 6)
      << "Occurrences are still counted; only the variation is disabled";
}

TEST(VocalToneLegalityTest, NoFigureLicensesTheUnalteredThirdUnderASecondaryDominant) {
  melody::MelodicNeighborhood n;
  n.prev_pitch = 74;  // D5
  n.next_pitch = 71;  // B4
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.next_start = TICK_QUARTER;

  // A7 (V/ii, built on vi) into V. The accompaniment plays C#, so a vocal C is
  // a cross relation -- yet it steps down onto B, a chord tone of the V it
  // resolves to, which is exactly the shape of a textbook appoggiatura. The
  // resolution must not be allowed to license this particular pitch.
  TwoChordLookup secondary(5, {9, 1, 4, 7}, true, 4, {7, 11, 2}, TICK_QUARTER);
  EXPECT_EQ(melody::classifyVocalTone(secondary, 72, n), melody::ToneLegality::Illegal)
      << "C has no licence while the C# of the secondary dominant sounds";

  // The identical figure with no secondary dominant sounding is admitted.
  TwoChordLookup plain(4, {7, 11, 2}, false, 4, {7, 11, 2}, TICK_QUARTER);
  EXPECT_EQ(melody::classifyVocalTone(plain, 72, n), melody::ToneLegality::Appoggiatura)
      << "C over V steps down to B, a chord tone: an ordinary appoggiatura";
}

// ============================================================================
// Section ceiling enforcement
// ============================================================================

/// @brief Harmony stub that rejects one specific pitch and accepts the rest.
class OnePitchBlockedHarmony : public test::StubHarmonyContext {
 public:
  explicit OnePitchBlockedHarmony(uint8_t blocked) : blocked_(blocked) {}

  bool isConsonantWithOtherTracks(uint8_t pitch, Tick /*start*/, Tick /*duration*/,
                                  TrackRole /*exclude*/,
                                  bool /*is_weak_beat*/ = false) const override {
    return pitch != blocked_;
  }

 private:
  uint8_t blocked_;
};

TEST(SectionCeilingTest, ClashAtTheCeilingStepsDownRatherThanDroppingAnOctave) {
  // The note has to come under the ceiling, and the pitch at the ceiling
  // clashes. Dropping to the octave below would trade a ceiling breach for a
  // 12-semitone hole -- a leap no section's bound allows -- and the note after
  // it would have to climb all the way back.
  OnePitchBlockedHarmony harmony(79);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  std::vector<NoteEvent> notes = {NoteEventTestHelper::create(0, TICK_QUARTER, 84, 90)};
  enforceSectionCeiling(notes, harmony, 55, 79);

  EXPECT_LE(notes[0].note, 79) << "The ceiling must be respected";
  EXPECT_GE(notes[0].note, 79 - 7) << "The replacement must stay within a 5th of the ceiling, "
                                      "not fall to the octave below";
  EXPECT_NE(notes[0].note, 79) << "The blocked pitch must not be kept when a consonant one exists";
  EXPECT_TRUE(isScaleTone(getPitchClass(notes[0].note))) << "The vocal stays diatonic";
}

TEST(SectionCeilingTest, NotesUnderTheCeilingAreLeftAlone) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  std::vector<NoteEvent> notes = {NoteEventTestHelper::create(0, TICK_QUARTER, 72, 90)};
  enforceSectionCeiling(notes, harmony, 55, 79);
  EXPECT_EQ(notes[0].note, 72);
}

// ============================================================================
// Leap bound resolution
// ============================================================================

TEST(LeapBoundTest, PrefersAChordToneInsideTheBound) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  melody::MelodicNeighborhood n;
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.prev_pitch = 60;  // C4
  n.next_pitch = 64;  // E4
  n.next_start = TICK_QUARTER;

  // The note sits an octave above its neighbour; the bound allows a fifth.
  const int fixed = melody::resolveLeapWithinBound(harmony, n, 72, 7, 55, 79);
  EXPECT_LE(std::abs(fixed - 60), 7) << "The bound must actually close";
  EXPECT_EQ(fixed % 12, 7) << "G4 is the chord tone nearest the pitch it had";
}

TEST(LeapBoundTest, FallsBackToALegalNonChordToneWhenNoChordToneFits) {
  // The chord's tones are all outside the window the bound leaves open, so a
  // chord-tone-only search would give up and leave the leap open. A figure the
  // shared rule admits is a better answer than an unsingable interval.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0});  // C only: 60 and 72 are the reachable octaves

  melody::MelodicNeighborhood n;
  n.start = TICK_EIGHTH;  // weak position, so a passing tone is admissible
  n.duration = TICK_EIGHTH;
  n.prev_pitch = 65;
  n.next_pitch = 67;
  n.next_start = TICK_EIGHTH * 2;

  const int fixed = melody::resolveLeapWithinBound(harmony, n, 79, 2, 55, 79);
  EXPECT_LE(std::abs(fixed - 65), 2) << "The bound must actually close";
  EXPECT_NE(fixed % 12, 0) << "No C is reachable inside the bound";
  EXPECT_NE(melody::classifyVocalTone(harmony, fixed, n), melody::ToneLegality::Illegal)
      << "The replacement still has to be a figure the shared rule admits";
}

TEST(LeapBoundTest, KeepsThePitchWhenNothingInsideTheBoundIsAdmissible) {
  // Every candidate collides with another track. An open leap is the lesser
  // problem: a clashing pitch breaks an invariant that outranks singability.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(false);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  melody::MelodicNeighborhood n;
  n.start = 0;
  n.duration = TICK_QUARTER;
  n.prev_pitch = 60;
  n.next_pitch = 64;
  n.next_start = TICK_QUARTER;

  EXPECT_EQ(melody::resolveLeapWithinBound(harmony, n, 79, 7, 55, 79), 79);
}

// ============================================================================
// Hold-burst marking
// ============================================================================

TEST(HoldBurstEntryTest, DensitySurgeIsAppliedExactlyOnce) {
  PlannedPhrase phrase;
  phrase.density_modifier = 1.0f;

  ASSERT_TRUE(PhrasePlanner::markHoldBurstEntry(phrase, SectionType::Chorus));
  EXPECT_TRUE(phrase.is_hold_burst_entry);
  const float after_first = phrase.density_modifier;
  const uint8_t target_after_first = phrase.target_note_count;
  EXPECT_GT(after_first, 1.0f) << "A burst phrase must actually get denser";

  EXPECT_FALSE(PhrasePlanner::markHoldBurstEntry(phrase, SectionType::Chorus))
      << "A phrase that is both the section climax and the post-hold entry would "
         "otherwise be boosted twice";
  EXPECT_FLOAT_EQ(phrase.density_modifier, after_first);
  EXPECT_EQ(phrase.target_note_count, target_after_first);
}

#ifdef MIDISKETCH_NOTE_PROVENANCE

/// A chord lookup that names a different degree in each bar, so a phrase moved
/// by a whole number of bars lands on a chord its source position did not name.
class BarWiseChordLookup : public IChordLookup {
 public:
  int8_t getChordDegreeAt(Tick tick) const override {
    static constexpr int8_t kDegrees[] = {0, 3, 4, 5};
    return kDegrees[(tick / TICKS_PER_BAR) % 4];
  }
  ChordTones getChordTonesAt(Tick tick) const override {
    return getChordTones(getChordDegreeAt(tick));
  }
  Tick getNextChordChangeTick(Tick after) const override {
    return ((after / TICKS_PER_BAR) + 1) * TICKS_PER_BAR;
  }
};

TEST(ShiftTimingTest, AReusedPhraseRecordsTheChordItNowSoundsOver) {
  // The recorded degree is the one field of a note's history that names a
  // position, and it is how a voice written against harmony that changed
  // underneath it is told apart from one that was not. A phrase replayed in a
  // later section carries that field to a bar it was never written for unless
  // the shift reads it again.
  BarWiseChordLookup harmony;
  constexpr Tick kStart = TICK_QUARTER;
  constexpr Tick kOffset = TICKS_PER_BAR * 2;

  NoteEvent note = NoteEventTestHelper::create(kStart, TICK_QUARTER, 60, 80);
  note.prov_chord_degree = harmony.getChordDegreeAt(kStart);
  note.prov_lookup_tick = kStart;
  note.prov_source = static_cast<uint8_t>(NoteSource::MelodyPhrase);

  // A corpus where both positions name the same chord could not tell the two
  // behaviours apart.
  ASSERT_NE(harmony.getChordDegreeAt(kStart), harmony.getChordDegreeAt(kStart + kOffset));

  const std::vector<NoteEvent> shifted = shiftTiming({note}, harmony, kOffset);

  ASSERT_EQ(shifted.size(), 1u);
  EXPECT_EQ(shifted[0].start_tick, kStart + kOffset);
  EXPECT_EQ(shifted[0].prov_lookup_tick, kStart + kOffset);
  EXPECT_EQ(shifted[0].prov_chord_degree, harmony.getChordDegreeAt(kStart + kOffset));
}

TEST(ShiftTimingTest, ATrackWithoutChordContextKeepsItsUnsetDegree) {
  // Drums and SE record -1 to say they have no chord context. Reading a degree
  // for them would replace "this note answers to no chord" with a chord it does
  // not answer to.
  BarWiseChordLookup harmony;
  NoteEvent note = NoteEventTestHelper::create(0, TICK_QUARTER, 36, 100);
  note.prov_chord_degree = -1;

  const std::vector<NoteEvent> shifted = shiftTiming({note}, harmony, TICKS_PER_BAR);

  ASSERT_EQ(shifted.size(), 1u);
  EXPECT_EQ(shifted[0].prov_chord_degree, -1);
}

#endif  // MIDISKETCH_NOTE_PROVENANCE

// ============================================================================
// Chorus head restatement
// ============================================================================

TEST(RestateChorusHeadTest, MidpointTakesTheOpeningPitchesOnSharedOnsets) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  const Tick mid = 4 * TICKS_PER_BAR;
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 72, 90),
      NoteEventTestHelper::create(TICK_QUARTER, TICK_QUARTER, 76, 90),
      NoteEventTestHelper::create(mid, TICK_QUARTER, 67, 90),
      NoteEventTestHelper::create(mid + TICK_QUARTER, TICK_QUARTER, 64, 90),
      NoteEventTestHelper::create(mid + TICK_HALF, TICK_QUARTER, 67, 90),
  };

  restateChorusHead(notes, 0, 8, harmony);

  EXPECT_EQ(notes[2].note, 72);
  EXPECT_EQ(notes[3].note, 76);
  EXPECT_EQ(notes[4].note, 67) << "An onset the opening does not have keeps its pitch";
}

TEST(RestateChorusHeadTest, PitchTheMidpointChordRefusesIsLeftAsGenerated) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  const Tick mid = 4 * TICKS_PER_BAR;
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 73, 90),  // chromatic: no figure admits it
      NoteEventTestHelper::create(mid, TICK_QUARTER, 72, 90),
  };

  restateChorusHead(notes, 0, 8, harmony);

  EXPECT_EQ(notes[1].note, 72);
}

TEST(RestateChorusHeadTest, ShortChorusIsLeftAlone) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 72, 90),
      NoteEventTestHelper::create(2 * TICKS_PER_BAR, TICK_QUARTER, 67, 90),
  };

  restateChorusHead(notes, 0, 4, harmony);

  EXPECT_EQ(notes[1].note, 67);
}

// ============================================================================
// Chorus head return
// ============================================================================

/// The stub with a chord per bar and places the other tracks refuse.
class ReturnHarmony : public test::StubHarmonyContext {
 public:
  ReturnHarmony() { setAllPitchesSafe(true); }
  void setBarDegree(int bar, int8_t degree) { bar_degree_[bar] = degree; }
  void refuse(Tick onset, uint8_t pitch) { refused_.emplace_back(onset, pitch); }
  void refuseEveryPitchAt(Tick onset) { refused_onsets_.push_back(onset); }

  int8_t getChordDegreeAt(Tick tick) const override {
    auto it = bar_degree_.find(static_cast<int>(tick / TICKS_PER_BAR));
    return it != bar_degree_.end() ? it->second : int8_t{0};
  }
  bool isConsonantWithOtherTracks(uint8_t pitch, Tick start, Tick /*duration*/,
                                  TrackRole /*exclude*/,
                                  bool /*is_weak_beat*/ = false) const override {
    if (std::find(refused_onsets_.begin(), refused_onsets_.end(), start) != refused_onsets_.end()) {
      return false;
    }
    return std::find(refused_.begin(), refused_.end(), std::make_pair(start, pitch)) ==
           refused_.end();
  }

 private:
  std::map<int, int8_t> bar_degree_;
  std::vector<std::pair<Tick, uint8_t>> refused_;
  std::vector<Tick> refused_onsets_;
};

constexpr Tick kReturnMid = 4 * TICKS_PER_BAR;
constexpr int kReturnMaxLeap = 7;
constexpr uint8_t kReturnLow = 55;
constexpr uint8_t kReturnHigh = 84;

/// An eight-bar chorus at tick 0 whose midpoint bars are not its head.
/// Head: C5 E5 G5- | E5 D5 C5-, or with @p chant_head a C5 chant then B4-.
/// Midpoint as composed: G4 A4 B4 C5- | D5- B4-. @p before_mid is the note the
/// return's first note has to join.
std::vector<NoteEvent> chorusWithoutAReturn(bool chant_head, uint8_t before_mid) {
  std::vector<NoteEvent> notes;
  auto add = [&notes](Tick start, Tick length, uint8_t pitch) {
    notes.push_back(NoteEventTestHelper::create(start, length, pitch, 90));
  };
  if (chant_head) {
    for (int k = 0; k < 4; ++k) {
      add(k * TICK_EIGHTH, TICK_EIGHTH, 72);
      notes.back().is_syllabic_subdivision = true;
    }
    add(TICK_HALF, TICK_HALF, 71);
  } else {
    add(0, TICK_QUARTER, 72);
    add(TICK_QUARTER, TICK_QUARTER, 76);
    add(TICK_HALF, TICK_HALF, 79);
  }
  add(TICKS_PER_BAR, TICK_QUARTER, 76);
  add(TICKS_PER_BAR + TICK_QUARTER, TICK_QUARTER, 74);
  add(TICKS_PER_BAR + TICK_HALF, TICK_HALF, 72);
  add(2 * TICKS_PER_BAR, TICKS_PER_BAR, 69);
  add(3 * TICKS_PER_BAR, TICKS_PER_BAR, before_mid);
  add(kReturnMid, TICK_EIGHTH, 67);
  add(kReturnMid + TICK_EIGHTH, TICK_EIGHTH, 69);
  add(kReturnMid + TICK_QUARTER, TICK_QUARTER, 71);
  add(kReturnMid + TICK_HALF, TICK_HALF, 72);
  add(kReturnMid + TICKS_PER_BAR, TICK_HALF, 74);
  add(kReturnMid + TICKS_PER_BAR + TICK_HALF, TICK_HALF, 71);
  add(6 * TICKS_PER_BAR, TICKS_PER_BAR, 72);
  return notes;
}

/// One sung note as (onset inside its bar, pitch, length).
using SungNote = std::tuple<Tick, int, Tick>;

std::vector<SungNote> barOf(const std::vector<NoteEvent>& line, int bar) {
  const Tick from = static_cast<Tick>(bar) * TICKS_PER_BAR;
  std::vector<SungNote> out;
  for (const auto& note : line) {
    if (note.start_tick >= from && note.start_tick < from + TICKS_PER_BAR) {
      out.emplace_back(note.start_tick - from, note.note, note.duration);
    }
  }
  return out;
}

void returnHead(std::vector<NoteEvent>& notes, const IHarmonyContext& harmony,
                const std::vector<NoteEvent>* locked_to = nullptr) {
  returnChorusHead(notes, 0, 8, harmony, locked_to, kReturnMaxLeap, kReturnLow, kReturnHigh);
}

TEST(ReturnChorusHeadTest, TheMidpointBarsBecomeTheHead) {
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  const std::vector<NoteEvent> composed = notes;

  returnHead(notes, harmony);

  EXPECT_EQ(barOf(notes, 4), barOf(composed, 0));
  EXPECT_EQ(barOf(notes, 5), barOf(composed, 1));
  for (int bar : {0, 1, 2, 3, 6, 7}) {
    EXPECT_EQ(barOf(notes, bar), barOf(composed, bar)) << "bar " << bar << " is not the return's";
  }
}

TEST(ReturnChorusHeadTest, AReturnedNoteClosesWhereTheHeadClosed) {
  // The midpoint's answer closed open on B4; the returned head closes on G5,
  // so the close moves with the pitch and the old one does not stay behind.
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  notes[2].phrase_close = PhraseClose::Closed;
  notes[10].phrase_close = PhraseClose::Open;

  returnHead(notes, harmony);

  auto closeAt = [&notes](Tick tick) {
    for (const auto& note : notes) {
      if (note.start_tick == tick) return note.phrase_close;
    }
    ADD_FAILURE() << "no note at tick " << tick;
    return PhraseClose::None;
  };
  EXPECT_EQ(closeAt(kReturnMid + TICK_QUARTER), PhraseClose::None);
  EXPECT_EQ(closeAt(kReturnMid + TICK_HALF), PhraseClose::Closed);
}

TEST(ReturnChorusHeadTest, ABarOverAnotherChordKeepsWhatWasComposed) {
  // The head's second bar was written over I and the midpoint's is over IV, so
  // its pitches answer a chord that is not sounding there: the listener keeps
  // the composed bar, rhythm included, and hears the hook in the first bar only.
  ReturnHarmony harmony;
  harmony.setBarDegree(5, 3);
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  const std::vector<NoteEvent> composed = notes;

  returnHead(notes, harmony);

  EXPECT_EQ(barOf(notes, 4), barOf(composed, 0));
  EXPECT_EQ(barOf(notes, 5), barOf(composed, 5));
}

TEST(ReturnChorusHeadTest, UnderALockedRhythmOnlyABarWithTheHeadsRhythmReturns) {
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  const std::vector<NoteEvent> composed = notes;
  // The rhythm the vocal is locked to strikes the midpoint's first bar
  // differently from the head's and its second bar the same.
  const std::vector<NoteEvent> axis = {
      NoteEventTestHelper::create(0, TICK_HALF, 60, 90),
      NoteEventTestHelper::create(TICK_HALF, TICK_HALF, 60, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR, TICKS_PER_BAR, 60, 90),
      NoteEventTestHelper::create(kReturnMid, TICK_QUARTER, 60, 90),
      NoteEventTestHelper::create(kReturnMid + TICK_QUARTER, TICK_HALF, 60, 90),
      NoteEventTestHelper::create(kReturnMid + TICKS_PER_BAR, TICKS_PER_BAR, 60, 90),
  };

  returnHead(notes, harmony, &axis);

  EXPECT_EQ(barOf(notes, 4), barOf(composed, 4));
  EXPECT_EQ(barOf(notes, 5), barOf(composed, 1));
}

TEST(ReturnChorusHeadTest, AHeadOpeningOnAChantReturnsAsOneRun) {
  // C4 before the midpoint is an octave under the chant, past the leap bound.
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(true, 60);

  returnHead(notes, harmony);

  const std::vector<SungNote> returned = barOf(notes, 4);
  ASSERT_EQ(returned.size(), 5u);
  const int chant = std::get<1>(returned[0]);
  EXPECT_NE(chant, 72) << "the chant kept a pitch its place refuses";
  EXPECT_LE(std::abs(chant - 60), kReturnMaxLeap);
  for (size_t k = 0; k < 4; ++k) {
    EXPECT_EQ(std::get<0>(returned[k]), k * TICK_EIGHTH);
    EXPECT_EQ(std::get<1>(returned[k]), chant) << "chant note " << k << " left the run";
  }
  for (const auto& note : notes) {
    if (note.start_tick >= kReturnMid && note.start_tick < kReturnMid + TICK_HALF) {
      EXPECT_TRUE(note.is_syllabic_subdivision);
    }
  }
}

TEST(ReturnChorusHeadTest, APitchAnotherTrackRefusesTakesAPlaceItAccepts) {
  ReturnHarmony harmony;
  harmony.refuse(kReturnMid + TICK_QUARTER, 76);
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  const std::vector<SungNote> head = barOf(notes, 0);

  returnHead(notes, harmony);

  const std::vector<SungNote> returned = barOf(notes, 4);
  ASSERT_EQ(returned.size(), head.size());
  EXPECT_EQ(returned[0], head[0]);
  EXPECT_EQ(returned[2], head[2]);
  EXPECT_EQ(std::get<0>(returned[1]), std::get<0>(head[1]));
  EXPECT_NE(std::get<1>(returned[1]), 76);
  EXPECT_TRUE(isScaleTone(std::get<1>(returned[1]) % 12));
  EXPECT_LE(std::abs(std::get<1>(returned[1]) - 76), 12);
}

TEST(ReturnChorusHeadTest, ANoteTheOtherTracksLeaveNoPlaceForIsLeftOut) {
  ReturnHarmony harmony;
  harmony.refuseEveryPitchAt(kReturnMid + TICK_QUARTER);
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  const std::vector<SungNote> head = barOf(notes, 0);

  returnHead(notes, harmony);

  EXPECT_EQ(barOf(notes, 4), (std::vector<SungNote>{head[0], head[2]}));
  EXPECT_EQ(barOf(notes, 5), barOf(notes, 1));
}

TEST(ReturnChorusHeadTest, ASeamWithNoPlaceKeepsTheComposedBar) {
  // G3 before the midpoint: nothing within the leap bound of it is also within
  // the bound of the head's second note, so the first bar cannot be seated.
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 55);
  const std::vector<NoteEvent> composed = notes;

  returnHead(notes, harmony);

  EXPECT_EQ(barOf(notes, 4), barOf(composed, 4));
  EXPECT_EQ(barOf(notes, 5), barOf(composed, 1));
}

TEST(ReturnChorusHeadTest, ANoteTheHeadSangLegallyIsAskedAgainWhereTheReturnSingsIt) {
  // The head passes C5 D5 E5 with D5 an eighth between two steps. Another track
  // refuses the return's C5, which moves to G4; D5 is then leapt into and
  // licenses nothing, though it is neither the return's first note nor its last.
  ReturnHarmony harmony;
  harmony.refuse(kReturnMid, 72);
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
  notes[1].note = 74;
  notes[1].duration = TICK_EIGHTH;
  notes.insert(notes.begin() + 2,
               NoteEventTestHelper::create(TICK_QUARTER + TICK_EIGHTH, TICK_EIGHTH, 76, 90));
  ASSERT_NE(melody::classifyVocalTone(harmony, 74, melody::neighborhoodAt(notes, 1)),
            melody::ToneLegality::Illegal);

  returnHead(notes, harmony);

  for (size_t idx = 0; idx < notes.size(); ++idx) {
    if (notes[idx].start_tick < kReturnMid || notes[idx].start_tick >= kReturnMid + TICK_WHOLE) {
      continue;
    }
    EXPECT_NE(
        melody::classifyVocalTone(harmony, notes[idx].note, melody::neighborhoodAt(notes, idx)),
        melody::ToneLegality::Illegal)
        << "pitch " << int{notes[idx].note} << " at " << notes[idx].start_tick - kReturnMid;
  }
  const std::vector<SungNote> head = barOf(notes, 0);
  const std::vector<SungNote> returned = barOf(notes, 4);
  ASSERT_EQ(returned.size(), head.size());
  for (size_t k = 0; k < head.size(); ++k) {
    EXPECT_EQ(std::get<0>(returned[k]), std::get<0>(head[k])) << "note " << k;
  }
}

TEST(ReturnChorusHeadTest, AShortChorusIsLeftAlone) {
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 72, 90),
      NoteEventTestHelper::create(2 * TICKS_PER_BAR, TICK_QUARTER, 67, 90),
  };

  returnChorusHead(notes, 0, 4, harmony, nullptr, kReturnMaxLeap, kReturnLow, kReturnHigh);

  ASSERT_EQ(notes.size(), 2u);
  EXPECT_EQ(notes[1].note, 67);
}

TEST(ReturnChorusHeadTest, TheBarThatAloneHoldsTheChorusPeakKeepsWhatWasComposed) {
  // The head tops out on G5. A midpoint bar climbing past it is the chorus's
  // climax, which the return may not take; the other midpoint bar still returns.
  // With the same note below the head's top the bar is an answer like any other.
  for (uint8_t climb : {uint8_t{81}, uint8_t{77}}) {
    ReturnHarmony harmony;
    std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);
    for (auto& note : notes) {
      if (note.start_tick == kReturnMid + TICKS_PER_BAR + TICK_HALF) note.note = climb;
    }
    const std::vector<NoteEvent> composed = notes;

    returnHead(notes, harmony);

    EXPECT_EQ(barOf(notes, 4), barOf(composed, 0)) << "climb " << int{climb};
    EXPECT_EQ(barOf(notes, 5), barOf(composed, climb > 79 ? 5 : 1)) << "climb " << int{climb};
  }
}

TEST(ReturnChorusHeadTest, TheReturnBeginsAPhrase) {
  // The same head and the same composed midpoint in choruses of 8, 12 and 16
  // bars. Bars 5 and 9 open a hook-and-answer pair and take the head; bar 7 of
  // a twelve-bar chorus is the third bar of its pair and keeps what was composed.
  for (uint8_t bars : {uint8_t{8}, uint8_t{12}, uint8_t{16}}) {
    const int mid = bars / 2;
    ReturnHarmony harmony;
    std::vector<NoteEvent> notes;
    for (int bar = 0; bar < bars; ++bar) {
      const Tick at = static_cast<Tick>(bar) * TICKS_PER_BAR;
      if (bar == 0) {
        notes.push_back(NoteEventTestHelper::create(at, TICK_HALF, 72, 90));
        notes.push_back(NoteEventTestHelper::create(at + TICK_HALF, TICK_HALF, 76, 90));
      } else if (bar == 1) {
        notes.push_back(NoteEventTestHelper::create(at, TICK_HALF, 74, 90));
        notes.push_back(NoteEventTestHelper::create(at + TICK_HALF, TICK_QUARTER, 72, 90));
      } else {
        notes.push_back(NoteEventTestHelper::create(at, TICK_QUARTER, 69, 90));
        notes.push_back(NoteEventTestHelper::create(at + TICK_QUARTER, TICK_HALF, 67, 90));
      }
    }
    const std::vector<NoteEvent> composed = notes;

    returnChorusHead(notes, 0, bars, harmony, nullptr, kReturnMaxLeap, kReturnLow, kReturnHigh);

    const bool returns = bars != 12;
    EXPECT_EQ(barOf(notes, mid), barOf(composed, returns ? 0 : mid)) << int{bars} << " bars";
    EXPECT_EQ(barOf(notes, mid + 1), barOf(composed, returns ? 1 : mid + 1))
        << int{bars} << " bars";
  }
}

TEST(RefrainReturnPickupTest, AnEntryAtTheRunCapRefusesItsOwnPitch) {
  // Target a whole step under a C5 entry over I: C5 is the nearest chord tone.
  // When the entry already opens a run at the cap, two more C5 would pass it,
  // so the pickup takes the next chord tone, G4.
  constexpr Tick kEntry = 8 * TICKS_PER_BAR + TICK_QUARTER;
  for (int run : {1, kVocalMaxSamePitchRun}) {
    ReturnHarmony harmony;
    std::vector<NoteEvent> notes;
    for (int k = 0; k < run; ++k) {
      notes.push_back(NoteEventTestHelper::create(kEntry + k * TICK_QUARTER, TICK_QUARTER, 72, 90));
    }
    notes.push_back(NoteEventTestHelper::create(kEntry + run * TICK_QUARTER, TICK_QUARTER, 74, 90));

    addRefrainReturnPickup(notes, 8 * TICKS_PER_BAR, harmony, kReturnLow, kReturnHigh,
                           kReturnMaxLeap);

    ASSERT_EQ(notes.size(), static_cast<size_t>(run) + 3) << "run " << run;
    EXPECT_EQ(notes[0].start_tick, kEntry - TICK_EIGHTH);
    EXPECT_EQ(notes[1].start_tick, kEntry - TICK_SIXTEENTH);
    EXPECT_EQ(notes[0].note, run == 1 ? 72 : 67) << "run " << run;
    EXPECT_EQ(notes[1].note, notes[0].note);
  }
}

TEST(RefrainReturnPickupTest, WithNoPitchEveryQuestionAcceptsNothingIsWritten) {
  constexpr Tick kEntry = 8 * TICKS_PER_BAR + TICK_QUARTER;
  ReturnHarmony harmony;
  harmony.refuseEveryPitchAt(kEntry - TICK_EIGHTH);
  std::vector<NoteEvent> notes = {NoteEventTestHelper::create(kEntry, TICK_QUARTER, 72, 90)};

  addRefrainReturnPickup(notes, 8 * TICKS_PER_BAR, harmony, kReturnLow, kReturnHigh,
                         kReturnMaxLeap);

  EXPECT_EQ(notes.size(), 1u);
}

#ifdef MIDISKETCH_NOTE_PROVENANCE
TEST(ReturnChorusHeadTest, AReturnedNoteSaysWhatItReplaced) {
  ReturnHarmony harmony;
  std::vector<NoteEvent> notes = chorusWithoutAReturn(false, 67);

  returnHead(notes, harmony);

  // The answer sang G4 on the downbeat the head sings C5 on.
  const auto first = std::find_if(notes.begin(), notes.end(), [](const NoteEvent& note) {
    return note.start_tick == kReturnMid;
  });
  ASSERT_NE(first, notes.end());
  ASSERT_EQ(first->transform_count, 1);
  EXPECT_EQ(first->transform_steps[0].type, TransformStepType::HookReturn);
  EXPECT_EQ(first->transform_steps[0].input_pitch, 67);
  EXPECT_EQ(first->transform_steps[0].output_pitch, 72);
  EXPECT_EQ(first->prov_original_pitch, 67);
  EXPECT_STREQ(transformStepTypeToString(TransformStepType::HookReturn), "hook_return");
}
#endif  // MIDISKETCH_NOTE_PROVENANCE

struct ReturnCase {
  const char* locked;  ///< none | same | differs (the first midpoint bar)
  const char* chord;   ///< same | differs (the second midpoint bar)
  const char* seam;    ///< joins | leap (into the first midpoint bar)
  const char* head;    ///< plain | chant
  const char* tracks;  ///< accept | refuse_pitch | refuse_tick
};

// Pairwise covering array over the five inputs (10 rows, every pair of values).
const ReturnCase kReturnCases[] = {
    {"same", "same", "joins", "chant", "accept"},
    {"differs", "differs", "leap", "plain", "accept"},
    {"same", "differs", "leap", "chant", "refuse_tick"},
    {"none", "same", "leap", "plain", "refuse_pitch"},
    {"none", "same", "joins", "plain", "refuse_tick"},
    {"differs", "same", "leap", "plain", "refuse_pitch"},
    {"same", "differs", "joins", "plain", "refuse_pitch"},
    {"differs", "differs", "joins", "chant", "refuse_tick"},
    {"none", "differs", "leap", "chant", "refuse_pitch"},
    {"none", "same", "joins", "chant", "accept"},
};

TEST(ReturnChorusHeadTest, EveryCombinationReturnsWholeBarsOrKeepsThem) {
  for (const ReturnCase& c : kReturnCases) {
    SCOPED_TRACE(std::string(c.locked) + "/" + c.chord + "/" + c.seam + "/" + c.head + "/" +
                 c.tracks);
    const auto is = [](const char* value, const char* expected) {
      return std::string(value) == expected;
    };
    const bool chant = is(c.head, "chant");
    ReturnHarmony harmony;
    if (is(c.chord, "differs")) harmony.setBarDegree(5, 3);
    if (is(c.tracks, "refuse_pitch")) harmony.refuse(kReturnMid + TICK_QUARTER, chant ? 72 : 76);
    if (is(c.tracks, "refuse_tick")) {
      harmony.refuseEveryPitchAt(kReturnMid + TICKS_PER_BAR + TICK_QUARTER);
    }
    std::vector<NoteEvent> notes = chorusWithoutAReturn(chant, is(c.seam, "leap") ? 55 : 67);
    const std::vector<NoteEvent> composed = notes;

    std::vector<NoteEvent> axis;
    for (int bar : {0, 1, 4, 5}) {
      const Tick at = static_cast<Tick>(bar) * TICKS_PER_BAR;
      axis.push_back(NoteEventTestHelper::create(at, TICK_HALF, 60, 90));
      const Tick second = (bar == 4 && is(c.locked, "differs")) ? TICK_QUARTER : TICK_HALF;
      axis.push_back(NoteEventTestHelper::create(at + second, TICK_QUARTER, 60, 90));
    }
    returnHead(notes, harmony, is(c.locked, "none") ? nullptr : &axis);

    // A midpoint bar is the head's bar, less a note the other tracks left no
    // place for, or it is the composed bar untouched.
    const bool expect_head[2] = {!is(c.locked, "differs") && is(c.seam, "joins"),
                                 is(c.chord, "same")};
    for (int bar = 0; bar < 2; ++bar) {
      const std::vector<SungNote> sung = barOf(notes, 4 + bar);
      if (!expect_head[bar]) {
        EXPECT_EQ(sung, barOf(composed, 4 + bar)) << "midpoint bar " << bar;
        continue;
      }
      const std::vector<SungNote> head = barOf(composed, bar);
      EXPECT_GE(sung.size() + 1, head.size()) << "midpoint bar " << bar;
      for (const SungNote& note : sung) {
        const bool head_onset = std::any_of(
            head.begin(), head.end(),
            [&note](const SungNote& entry) { return std::get<0>(entry) == std::get<0>(note); });
        EXPECT_TRUE(head_onset) << "midpoint bar " << bar << " sings an onset the head lacks";
      }
    }
    for (int bar : {0, 1, 2, 6, 7}) {
      EXPECT_EQ(barOf(notes, bar), barOf(composed, bar)) << "bar " << bar;
    }
    for (size_t idx = 0; idx < notes.size(); ++idx) {
      const NoteEvent& note = notes[idx];
      if (note.start_tick < kReturnMid || note.start_tick >= kReturnMid + 2 * TICKS_PER_BAR) {
        continue;
      }
      EXPECT_TRUE(harmony.isConsonantWithOtherTracks(note.note, note.start_tick, note.duration,
                                                     TrackRole::Vocal))
          << "tick " << note.start_tick;
      if (idx + 1 < notes.size()) {
        EXPECT_LE(note.start_tick + note.duration, notes[idx + 1].start_tick);
      }
    }
  }
}

// ============================================================================
// Non-chorus cap under the realized chorus peak
// ============================================================================

/// A verse phrase written over the chorus peak, followed by a chorus that peaks
/// at C5. The stub keeps five tones of the set it is given, so C to G are chord
/// tones in the callers below and A and B are not.
std::vector<NoteEvent> verseOverChorusPeak(std::vector<Section>& sections) {
  Section verse(SectionType::A);
  verse.bars = 2;
  verse.start_bar = 0;
  verse.start_tick = 0;
  Section chorus(SectionType::Chorus);
  chorus.bars = 2;
  chorus.start_bar = 2;
  chorus.start_tick = 2 * TICKS_PER_BAR;
  sections = {verse, chorus};

  std::vector<NoteEvent> notes;
  const uint8_t phrase[] = {74, 76, 77, 79, 77, 76, 74, 76};
  Tick tick = 0;
  for (uint8_t pitch : phrase) {
    notes.push_back(NoteEventTestHelper::create(tick, TICK_EIGHTH, pitch, 90));
    tick += TICK_EIGHTH;
  }
  notes.push_back(NoteEventTestHelper::create(2 * TICKS_PER_BAR, TICK_QUARTER, 67, 90));
  notes.push_back(
      NoteEventTestHelper::create(2 * TICKS_PER_BAR + TICK_QUARTER, TICK_QUARTER, 72, 90));
  return notes;
}

TEST(NonChorusCapTest, APhraseOverTheChorusPeakKeepsItsContour) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 2, 4, 5, 7, 9, 11});

  std::vector<Section> sections;
  std::vector<NoteEvent> notes = verseOverChorusPeak(sections);
  const std::vector<NoteEvent> before = notes;
  capNonChorusBelowChorusPeak(notes, harmony, sections, {}, 55);

  std::vector<int> written;
  std::vector<int> sung;
  for (size_t idx = 0; idx < notes.size(); ++idx) {
    if (notes[idx].start_tick >= 2 * TICKS_PER_BAR) continue;
    EXPECT_LT(notes[idx].note, 72)
        << "a verse note reaches the chorus peak at " << notes[idx].start_tick;
    sung.push_back(notes[idx].note);
    written.push_back(before[idx].note);
  }
  ASSERT_EQ(sung.size(), 8u);
  for (size_t idx = 1; idx < sung.size(); ++idx) {
    const int written_step = written[idx] - written[idx - 1];
    const int sung_step = sung[idx] - sung[idx - 1];
    EXPECT_EQ((written_step > 0) - (written_step < 0), (sung_step > 0) - (sung_step < 0))
        << "the cap turned the contour at note " << idx;
  }
}

TEST(NonChorusCapTest, APhraseNoShiftCanPlaceStillEndsUnderTheCeiling) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 2, 4, 5, 7, 9, 11});

  std::vector<Section> sections;
  std::vector<NoteEvent> notes = verseOverChorusPeak(sections);
  // A floor right under the ceiling leaves no room to move the phrase whole.
  capNonChorusBelowChorusPeak(notes, harmony, sections, {}, 69);

  for (const auto& note : notes) {
    if (note.start_tick >= 2 * TICKS_PER_BAR) continue;
    EXPECT_LT(note.note, 72) << "tick " << note.start_tick;
  }
}

TEST(NonChorusCapTest, AShiftedPhraseDoesNotLandOnThePitchBeforeIt) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 2, 4, 5, 7, 9, 11});

  Section verse(SectionType::A);
  verse.bars = 2;
  verse.start_bar = 0;
  verse.start_tick = 0;
  Section chorus(SectionType::Chorus);
  chorus.bars = 2;
  chorus.start_bar = 2;
  chorus.start_tick = 2 * TICKS_PER_BAR;
  const std::vector<Section> sections = {verse, chorus};

  // E4, then a phrase C5-E5 over the C5 chorus peak. The smallest shift the
  // chord admits puts the phrase's first note on that E4.
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_EIGHTH, 64, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR, TICK_EIGHTH, 72, 90),
      NoteEventTestHelper::create(TICKS_PER_BAR + TICK_EIGHTH, TICK_EIGHTH, 76, 90),
      NoteEventTestHelper::create(2 * TICKS_PER_BAR, TICK_QUARTER, 72, 90),
  };
  capNonChorusBelowChorusPeak(notes, harmony, sections, {{TICKS_PER_BAR, false}}, 55);

  ASSERT_EQ(notes[0].note, 64);
  EXPECT_NE(notes[1].note, notes[0].note) << "the shift made the phrase repeat the note before it";
  EXPECT_LT(notes[1].note, 72);
  EXPECT_LT(notes[2].note, 72);
  EXPECT_LT(notes[1].note, notes[2].note);
}

/// A two-bar verse ahead of a two-bar chorus.
std::vector<Section> verseThenChorus() {
  Section verse(SectionType::A);
  verse.bars = 2;
  verse.start_bar = 0;
  verse.start_tick = 0;
  Section chorus(SectionType::Chorus);
  chorus.bars = 2;
  chorus.start_bar = 2;
  chorus.start_tick = 2 * TICKS_PER_BAR;
  return {verse, chorus};
}

/// Quarter notes from @p start, one per pitch.
void appendQuarters(std::vector<NoteEvent>& notes, Tick start,
                    std::initializer_list<uint8_t> pitches) {
  for (uint8_t pitch : pitches) {
    notes.push_back(NoteEventTestHelper::create(start, TICK_QUARTER, pitch, 90));
    start += TICK_QUARTER;
  }
}

TEST(NonChorusCapTest, APhraseAShiftCanRepairIsNotDroppedAnOctave) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  // G4 C5 E5 C5 under a held C chord, over a chorus that peaks at C5. A third
  // down fits the ceiling but lands two notes off the chord; the octave is the
  // only shift that keeps all four on it.
  const std::vector<Section> sections = verseThenChorus();
  std::vector<NoteEvent> notes;
  appendQuarters(notes, 0, {67, 72, 76, 72});
  appendQuarters(notes, 2 * TICKS_PER_BAR, {64, 72});
  const std::vector<NoteEvent> before = notes;
  capNonChorusBelowChorusPeak(notes, harmony, sections, {}, 55);

  for (size_t idx = 0; idx < 4; ++idx) {
    EXPECT_LT(notes[idx].note, 72) << "note " << idx << " still reaches the chorus peak";
    EXPECT_LT(before[idx].note - notes[idx].note, 12) << "note " << idx << " fell an octave";
    EXPECT_NE(
        melody::classifyVocalTone(harmony, notes[idx].note, melody::neighborhoodAt(notes, idx)),
        melody::ToneLegality::Illegal)
        << "note " << idx << " was left on a tone the chord refuses";
  }
}

TEST(NonChorusCapTest, ARepairedNoteStaysOnItsSideOfBothNeighbours) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  // G4 C5 E5 rising into a chorus that peaks at E5. One step down leaves the
  // last note on D, whose nearest chord tone is the C the note before it took.
  const std::vector<Section> sections = verseThenChorus();
  std::vector<NoteEvent> notes;
  appendQuarters(notes, 0, {67, 72, 76});
  appendQuarters(notes, 2 * TICKS_PER_BAR, {76, 72});
  capNonChorusBelowChorusPeak(notes, harmony, sections, {}, 55);

  EXPECT_LT(notes[2].note, 76);
  EXPECT_LT(notes[0].note, notes[1].note) << "the rise into the second note was flattened";
  EXPECT_LT(notes[1].note, notes[2].note) << "the rise into the third note was flattened";
}

TEST(NonChorusCapTest, APlannedPhraseIsLoweredWithoutThePhraseBeforeIt) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 2, 4, 7, 9});

  // No rest separates the two phrases; only the plan says where the second
  // starts. A third down would fit both, so nothing but the plan keeps the
  // first where it was written.
  const std::vector<Section> sections = verseThenChorus();
  std::vector<NoteEvent> notes;
  appendQuarters(notes, 0, {67, 69, 67, 64});
  appendQuarters(notes, TICKS_PER_BAR, {72, 74, 72});
  appendQuarters(notes, 2 * TICKS_PER_BAR, {67, 72});
  capNonChorusBelowChorusPeak(notes, harmony, sections, {{TICKS_PER_BAR, false}}, 55);

  EXPECT_EQ(notes[0].note, 67);
  EXPECT_EQ(notes[1].note, 69);
  EXPECT_EQ(notes[2].note, 67);
  EXPECT_EQ(notes[3].note, 64);
  for (size_t idx = 4; idx < 7; ++idx) EXPECT_LT(notes[idx].note, 72) << "note " << idx;
  EXPECT_LT(notes[4].note, notes[5].note);
  EXPECT_GT(notes[5].note, notes[6].note);
}

TEST(NonChorusCapTest, APhraseThatRunsOnFromTheLastIsStillLoweredAsOne) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 2, 4, 5, 7});

  // B4 runs straight into a phrase C5 E5 C5. Every shift that fits puts the
  // phrase's first note below that B4, which is the price of lowering it.
  const std::vector<Section> sections = verseThenChorus();
  std::vector<NoteEvent> notes;
  appendQuarters(notes, 3 * TICK_QUARTER, {71});
  appendQuarters(notes, TICKS_PER_BAR, {72, 76, 72});
  appendQuarters(notes, 2 * TICKS_PER_BAR, {67, 72});
  capNonChorusBelowChorusPeak(notes, harmony, sections, {{TICKS_PER_BAR, true}}, 55);

  EXPECT_EQ(notes[0].note, 71);
  for (size_t idx = 1; idx < 4; ++idx) EXPECT_LT(notes[idx].note, 72) << "note " << idx;
  EXPECT_LT(notes[1].note, notes[2].note) << "the phrase lost its rise";
  EXPECT_GT(notes[2].note, notes[3].note) << "the phrase lost its fall";
}

TEST(NonChorusCapTest, ARepairAsksItsDirectionAcrossAPhraseStartWithNoBreath) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  // F4 rises into a phrase G4 E5 ahead of a chorus that peaks at E5. One step
  // down leaves the G on F, and the chord tone nearest to that is the E below
  // the note the phrase rose from.
  const std::vector<Section> sections = verseThenChorus();
  std::vector<NoteEvent> written;
  appendQuarters(written, TICKS_PER_BAR + TICK_QUARTER, {65});
  appendQuarters(written, TICKS_PER_BAR + TICK_HALF, {67, 76});
  appendQuarters(written, 2 * TICKS_PER_BAR, {72, 76});
  const Tick phrase_start = TICKS_PER_BAR + TICK_HALF;

  std::vector<NoteEvent> breathed = written;
  capNonChorusBelowChorusPeak(breathed, harmony, sections, {{phrase_start, false}}, 55);
  EXPECT_LT(breathed[1].note, breathed[0].note) << "a phrase after a breath may start lower";
  EXPECT_LT(breathed[2].note, 76);

  std::vector<NoteEvent> joined = written;
  capNonChorusBelowChorusPeak(joined, harmony, sections, {{phrase_start, true}}, 55);
  EXPECT_GT(joined[1].note, joined[0].note) << "the repair turned the line where it runs on";
  EXPECT_LT(joined[2].note, 76);
}

TEST(NonChorusCapTest, AVerseIsHeldUnderTheChorusItLeadsIntoNotTheSongsHighest) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 2, 4, 5, 7});

  // Two verse-chorus pairs. The first chorus peaks at C5, the second at G5.
  std::vector<Section> sections;
  const SectionType types[] = {SectionType::A, SectionType::Chorus, SectionType::A,
                               SectionType::Chorus};
  for (uint8_t idx = 0; idx < 4; ++idx) {
    Section section(types[idx]);
    section.bars = 1;
    section.start_bar = idx;
    section.start_tick = idx * TICKS_PER_BAR;
    sections.push_back(section);
  }
  std::vector<NoteEvent> notes;
  appendQuarters(notes, 0, {67, 72, 74, 72});
  appendQuarters(notes, TICKS_PER_BAR, {67, 72, 67});
  appendQuarters(notes, 2 * TICKS_PER_BAR, {67, 72, 74, 72});
  appendQuarters(notes, 3 * TICKS_PER_BAR, {72, 79, 76});
  capNonChorusBelowChorusPeak(notes, harmony, sections, {}, 55);

  for (size_t idx = 0; idx < 4; ++idx) {
    EXPECT_LT(notes[idx].note, 72) << "first verse note " << idx << " reaches its chorus";
  }
  // The second verse sits under a chorus that goes higher, and stays as written.
  EXPECT_EQ(notes[7].note, 67);
  EXPECT_EQ(notes[8].note, 72);
  EXPECT_EQ(notes[9].note, 74);
  EXPECT_EQ(notes[10].note, 72);
}

TEST(RestateChorusHeadTest, ACopyDoesNotRepeatAnUncopiedNeighbourWhereTheHeadMoved) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordTones({0, 2, 4, 5, 7, 9, 11});

  // The head rises C4 -> E4. The answer has an extra onset between the two the
  // head shares with it, so a copy onto the first would sit beside a C4 of its own.
  const Tick answer = 4 * TICKS_PER_BAR;
  std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_QUARTER, 60, 90),
      NoteEventTestHelper::create(TICK_QUARTER, TICK_QUARTER, 64, 90),
      NoteEventTestHelper::create(answer, TICK_EIGHTH, 62, 90),
      NoteEventTestHelper::create(answer + TICK_EIGHTH, TICK_EIGHTH, 60, 90),
      NoteEventTestHelper::create(answer + TICK_QUARTER, TICK_QUARTER, 65, 90),
  };
  restateChorusHead(notes, 0, 8, harmony);

  EXPECT_NE(notes[2].note, notes[3].note) << "the copy repeated a note the head did not repeat";
  EXPECT_EQ(notes[4].note, 64) << "the restatement itself must still happen";
}

TEST(HeadLiftTest, ALiftDoesNotLandOnTheNeighbourItMovedAwayFrom) {
  // F4 between G4 and B4: one scale step up is the G4 the line just left, so the
  // lift takes the next step, A4.
  const std::vector<NoteEvent> notes = {
      NoteEventTestHelper::create(0, TICK_EIGHTH, 67, 90),
      NoteEventTestHelper::create(TICK_EIGHTH, TICK_EIGHTH, 65, 90),
      NoteEventTestHelper::create(TICK_QUARTER, TICK_EIGHTH, 71, 90),
  };
  EXPECT_EQ(headLiftPitch(notes, 1, 84), 69);

  // With no neighbour in the way the lift is one scale step.
  const std::vector<NoteEvent> free_notes = {
      NoteEventTestHelper::create(0, TICK_EIGHTH, 60, 90),
      NoteEventTestHelper::create(TICK_EIGHTH, TICK_EIGHTH, 65, 90),
      NoteEventTestHelper::create(TICK_QUARTER, TICK_EIGHTH, 72, 90),
  };
  EXPECT_EQ(headLiftPitch(free_notes, 1, 84), 67);

  // Both steps blocked or over the ceiling: no lift.
  const std::vector<NoteEvent> boxed = {
      NoteEventTestHelper::create(0, TICK_EIGHTH, 67, 90),
      NoteEventTestHelper::create(TICK_EIGHTH, TICK_EIGHTH, 65, 90),
      NoteEventTestHelper::create(TICK_QUARTER, TICK_EIGHTH, 69, 90),
  };
  EXPECT_EQ(headLiftPitch(boxed, 1, 84), -1);
  EXPECT_EQ(headLiftPitch(free_notes, 1, 66), -1);
}

TEST(RestateChorusHeadTest, LeadDnaStampsTheMidpointLikeTheHead) {
  // The RhythmSync lead DNA rewrites the chorus head after the restatement was
  // made; it has to rewrite the midpoint the same way or the hook is sung once.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 8;

  const Tick mid = 4 * TICKS_PER_BAR;
  MidiTrack vocal;
  MidiTrack motif;
  for (int idx = 0; idx < 8; ++idx) {
    const Tick offset = static_cast<Tick>(idx) * TICK_QUARTER;
    vocal.addNote(NoteEventTestHelper::create(offset, TICK_QUARTER, 64, 90));
    vocal.addNote(NoteEventTestHelper::create(mid + offset, TICK_QUARTER, 76, 90));
  }

  GeneratorParams params;
  params.vocal_low = 60;
  params.vocal_high = 79;
  stampRhythmSyncLeadVocal(vocal, {chorus}, params, harmony);
  shapeRhythmSyncLeadMotif(motif, vocal, {chorus}, harmony);

  std::map<Tick, uint8_t> pitch_at;
  for (const auto& note : vocal.notes()) pitch_at[note.start_tick] = note.note;
  for (int idx = 0; idx < 8; ++idx) {
    const Tick offset = static_cast<Tick>(idx) * TICK_QUARTER;
    EXPECT_EQ(pitch_at[mid + offset], pitch_at[offset]) << "onset " << idx;
  }
}

TEST(RhythmSyncLeadTest, AStampedSectionStaysUnderTheHookItLeadsInto) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  std::vector<Section> sections;
  const SectionType types[] = {SectionType::A, SectionType::B, SectionType::Chorus};
  for (uint8_t idx = 0; idx < 3; ++idx) {
    Section section(types[idx]);
    section.start_bar = static_cast<uint8_t>(4 * idx);
    section.start_tick = 4 * idx * TICKS_PER_BAR;
    section.bars = 4;
    sections.push_back(section);
  }
  constexpr uint8_t kVocalLow = 57;
  auto stamped = [&](uint8_t vocal_high) {
    MidiTrack vocal;
    MidiTrack motif;
    for (const Section& section : sections) {
      for (int idx = 0; idx < 16; ++idx) {
        vocal.addNote(NoteEventTestHelper::create(
            section.start_tick + static_cast<Tick>(idx) * TICK_QUARTER, TICK_QUARTER, 67, 90));
      }
    }
    GeneratorParams params;
    params.vocal_low = kVocalLow;
    params.vocal_high = vocal_high;
    stampRhythmSyncLeadVocal(vocal, sections, params, harmony);
    shapeRhythmSyncLeadMotif(motif, vocal, sections, harmony);
    return vocal.notes();
  };
  auto peakIn = [](const std::vector<NoteEvent>& notes, const Section& section) {
    int peak = 0;
    for (const NoteEvent& note : notes) {
      if (note.start_tick >= section.start_tick && note.start_tick < section.endTick()) {
        peak = std::max<int>(peak, note.note);
      }
    }
    return peak;
  };

  // A range the pre-chorus climb does not fit under: its octave is the singer's top.
  constexpr uint8_t kNarrowHigh = 79;
  const std::vector<NoteEvent> narrow = stamped(kNarrowHigh);
  const ChorusPeaks peaks = realizedChorusPeaks(narrow, sections);
  for (const Section& section : sections) {
    if (section.type == SectionType::Chorus) continue;
    EXPECT_LE(peakIn(narrow, section),
              vocalCeilingAt(section.start_tick, sections, peaks, kNarrowHigh))
        << "section at bar " << static_cast<int>(section.start_bar);
  }
  EXPECT_LT(peakIn(narrow, sections[1]), peakIn(narrow, sections[2]));

  // Control: with room for both figures the climb keeps its whole octave.
  constexpr uint8_t kWideHigh = 91;
  const int climb_base = (kVocalLow + kWideHigh) / 2 - 1;
  const std::vector<NoteEvent> wide = stamped(kWideHigh);
  EXPECT_GE(peakIn(wide, sections[1]), climb_base + 11);
  EXPECT_LT(peakIn(wide, sections[1]), peakIn(wide, sections[2]));
}

TEST(RhythmSyncLeadTest, AStampedFigureKeepsTheOrderOfItsDegrees) {
  // Nothing here refuses a scale tone: every pitch is consonant with the other
  // tracks, and over the dominant no scale tone is an avoid note. What decides
  // the line is the figure alone.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(4);

  std::vector<Section> sections;
  const SectionType types[] = {SectionType::A, SectionType::B, SectionType::Chorus, SectionType::B,
                               SectionType::Chorus};
  for (uint8_t idx = 0; idx < 5; ++idx) {
    Section section(types[idx]);
    section.start_bar = static_cast<uint8_t>(4 * idx);
    section.start_tick = 4 * idx * TICKS_PER_BAR;
    section.bars = 4;
    sections.push_back(section);
  }

  // The figures as designed, in scale steps above each section's base.
  struct Figure {
    size_t section;
    std::vector<int> degrees;
  };
  const Figure figures[] = {
      {0, {0, 0, 1, 0, 2, 1, 0, 1}},              // verse
      {1, {0, 1, 2, 3, 4, 5, 4, 5, 6, 7}},        // pre-chorus climb
      {2, {0, 0, 1, 3, 5, 5, 4, 3, 2, 4, 5, 7}},  // hook
      {4, {0, 0, 1, 3, 5, 5, 7, 5, 4, 5, 7, 7}},  // the last hook
  };
  constexpr size_t kStampedNotes = 12;
  auto sign = [](int value) { return (value > 0) - (value < 0); };

  for (uint8_t vocal_high : {uint8_t{79}, uint8_t{91}}) {
    MidiTrack vocal;
    MidiTrack motif;
    for (const Section& section : sections) {
      for (int idx = 0; idx < 16; ++idx) {
        vocal.addNote(NoteEventTestHelper::create(
            section.start_tick + static_cast<Tick>(idx) * TICK_QUARTER, TICK_QUARTER, 67, 90));
      }
    }
    GeneratorParams params;
    params.vocal_low = 57;
    params.vocal_high = vocal_high;
    stampRhythmSyncLeadVocal(vocal, sections, params, harmony);
    shapeRhythmSyncLeadMotif(motif, vocal, sections, harmony);

    for (const Figure& figure : figures) {
      const Section& section = sections[figure.section];
      std::vector<int> line;
      for (const NoteEvent& note : vocal.notes()) {
        if (note.start_tick >= section.start_tick && line.size() < kStampedNotes) {
          line.push_back(note.note);
        }
      }
      ASSERT_EQ(line.size(), kStampedNotes);
      std::string sung;
      for (int pitch : line) sung += std::to_string(pitch) + " ";
      // A higher degree is a higher pitch and a repeated degree the same one, so
      // the top degree alone holds the peak.
      int out_of_order = 0;
      for (size_t later = 1; later < line.size(); ++later) {
        for (size_t earlier = 0; earlier < later; ++earlier) {
          const int degree_step = figure.degrees[later % figure.degrees.size()] -
                                  figure.degrees[earlier % figure.degrees.size()];
          if (sign(line[later] - line[earlier]) != sign(degree_step)) ++out_of_order;
        }
      }
      EXPECT_EQ(out_of_order, 0) << "top " << static_cast<int>(vocal_high) << ", section at bar "
                                 << static_cast<int>(section.start_bar) << ": " << sung;
    }
  }
}

TEST(RhythmSyncLeadTest, APhraseBelowItsWindowKeepsItsContour) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;

  // The stamped figure, a breath, then a phrase written under the chorus window.
  constexpr int kStampedNotes = 12;
  // Moved into the window no note of it is one the chord refuses, so the move
  // alone decides what is sung.
  const std::vector<int> composed = {67, 65, 64, 60, 64, 65, 67};
  const Tick phrase_start = kStampedNotes * TICK_EIGHTH + TICK_QUARTER;
  MidiTrack vocal;
  MidiTrack motif;
  for (int idx = 0; idx < kStampedNotes; ++idx) {
    vocal.addNote(
        NoteEventTestHelper::create(static_cast<Tick>(idx) * TICK_EIGHTH, TICK_EIGHTH, 72, 90));
  }
  for (size_t idx = 0; idx < composed.size(); ++idx) {
    vocal.addNote(NoteEventTestHelper::create(phrase_start + static_cast<Tick>(idx) * TICK_EIGHTH,
                                              TICK_EIGHTH, static_cast<uint8_t>(composed[idx]),
                                              90));
  }
  GeneratorParams params;
  params.vocal_low = 57;
  params.vocal_high = 79;
  stampRhythmSyncLeadVocal(vocal, {chorus}, params, harmony);
  shapeRhythmSyncLeadMotif(motif, vocal, {chorus}, harmony);

  std::vector<int> sung;
  for (const NoteEvent& note : vocal.notes()) {
    if (note.start_tick >= phrase_start) sung.push_back(note.note);
  }
  ASSERT_EQ(sung.size(), composed.size());
  auto sign = [](int value) { return (value > 0) - (value < 0); };
  std::string line;
  for (int pitch : sung) line += std::to_string(pitch) + " ";
  EXPECT_GT(sung.front(), composed.front()) << "the phrase was not moved: " << line;
  for (size_t idx = 1; idx < sung.size(); ++idx) {
    EXPECT_EQ(sign(sung[idx] - sung[idx - 1]), sign(composed[idx] - composed[idx - 1]))
        << "interval " << idx << ": " << line;
  }
}

TEST(RhythmSyncLeadTest, APhraseEndMovedIntoTheWindowStillLandsOnItsClose) {
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;

  // The stamped figure, a breath, then a phrase that closes on the tonic.
  constexpr int kStampedNotes = 12;
  const std::vector<int> composed = {64, 62, 64, 65, 64, 62, 60};
  const Tick phrase_start = kStampedNotes * TICK_EIGHTH + TICK_QUARTER;
  MidiTrack vocal;
  MidiTrack motif;
  for (int idx = 0; idx < kStampedNotes; ++idx) {
    vocal.addNote(
        NoteEventTestHelper::create(static_cast<Tick>(idx) * TICK_EIGHTH, TICK_EIGHTH, 72, 90));
  }
  for (size_t idx = 0; idx < composed.size(); ++idx) {
    NoteEvent note =
        NoteEventTestHelper::create(phrase_start + static_cast<Tick>(idx) * TICK_EIGHTH,
                                    TICK_EIGHTH, static_cast<uint8_t>(composed[idx]), 90);
    if (idx + 1 == composed.size()) note.phrase_close = PhraseClose::Final;
    vocal.addNote(note);
  }
  GeneratorParams params;
  params.vocal_low = 57;
  params.vocal_high = 79;
  stampRhythmSyncLeadVocal(vocal, {chorus}, params, harmony);
  shapeRhythmSyncLeadMotif(motif, vocal, {chorus}, harmony);

  std::vector<int> sung;
  for (const NoteEvent& note : vocal.notes()) {
    if (note.start_tick >= phrase_start) sung.push_back(note.note);
  }
  ASSERT_EQ(sung.size(), composed.size());
  std::string line;
  for (int pitch : sung) line += std::to_string(pitch) + " ";
  ASSERT_GT(sung.front(), composed.front()) << "the phrase was not moved: " << line;
  EXPECT_EQ(sung.back() % 12, 0) << "a final close moved off the tonic: " << line;
}

TEST(RhythmSyncLeadTest, AHeldPitchMovedIntoTheWindowStaysOnePitchAcrossChords) {
  // I and V by the beat: the pitch the held note is moved to is an avoid note
  // over one and not over the other.
  struct ChordPerBeat : test::StubHarmonyContext {
    int8_t getChordDegreeAt(Tick tick) const override {
      return (tick / TICKS_PER_BEAT) % 2 == 0 ? 0 : 4;
    }
  };
  ChordPerBeat harmony;
  harmony.setAllPitchesSafe(true);

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;

  constexpr int kStampedNotes = 12;
  constexpr int kHeldNotes = 4;
  const Tick phrase_start = 2 * TICKS_PER_BAR;
  MidiTrack vocal;
  MidiTrack motif;
  for (int idx = 0; idx < kStampedNotes; ++idx) {
    vocal.addNote(
        NoteEventTestHelper::create(static_cast<Tick>(idx) * TICK_EIGHTH, TICK_EIGHTH, 72, 90));
  }
  // A4 held a beat at a time, then the low note that takes the phrase up.
  for (int idx = 0; idx < kHeldNotes; ++idx) {
    vocal.addNote(NoteEventTestHelper::create(phrase_start + static_cast<Tick>(idx) * TICK_QUARTER,
                                              TICK_QUARTER, 69, 90));
  }
  vocal.addNote(
      NoteEventTestHelper::create(phrase_start + kHeldNotes * TICK_QUARTER, TICK_QUARTER, 60, 90));
  GeneratorParams params;
  params.vocal_low = 57;
  params.vocal_high = 79;
  stampRhythmSyncLeadVocal(vocal, {chorus}, params, harmony);
  shapeRhythmSyncLeadMotif(motif, vocal, {chorus}, harmony);

  std::vector<int> held;
  for (const NoteEvent& note : vocal.notes()) {
    if (note.start_tick >= phrase_start && static_cast<int>(held.size()) < kHeldNotes) {
      held.push_back(note.note);
    }
  }
  ASSERT_EQ(static_cast<int>(held.size()), kHeldNotes);
  std::string line;
  for (int pitch : held) line += std::to_string(pitch) + " ";
  EXPECT_GT(held.front(), 69) << "the phrase was not moved: " << line;
  for (int pitch : held) EXPECT_EQ(pitch, held.front()) << line;
}

TEST(RhythmSyncLeadTest, APushedNoteHeldIntoTheNextChordStaysInIt) {
  // Am until bar 3, then G.
  constexpr Tick kChange = 3 * TICKS_PER_BAR;
  struct AmThenG : test::StubHarmonyContext {
    int8_t getChordDegreeAt(Tick tick) const override { return tick < kChange ? 5 : 4; }
    Tick getNextChordChangeTick(Tick after) const override { return after < kChange ? kChange : 0; }
  };
  AmThenG harmony;
  harmony.setAllPitchesSafe(true);

  Section chorus(SectionType::Chorus);
  chorus.start_tick = 0;
  chorus.bars = 4;

  constexpr int kStampedNotes = 12;
  const Tick phrase_start = 2 * TICKS_PER_BAR;
  const Tick pushed = kChange - 30;
  MidiTrack vocal;
  MidiTrack motif;
  for (int idx = 0; idx < kStampedNotes; ++idx) {
    vocal.addNote(
        NoteEventTestHelper::create(static_cast<Tick>(idx) * TICK_EIGHTH, TICK_EIGHTH, 64, 90));
  }
  // D5 C5, then B4 pushed ahead of the bar line and held a beat into G.
  vocal.addNote(NoteEventTestHelper::create(phrase_start, TICK_QUARTER, 74, 90));
  vocal.addNote(NoteEventTestHelper::create(phrase_start + TICK_QUARTER, TICK_QUARTER, 72, 90));
  vocal.addNote(NoteEventTestHelper::create(pushed, TICK_QUARTER + 30, 71, 90));
  GeneratorParams params;
  params.vocal_low = 57;
  params.vocal_high = 79;
  stampRhythmSyncLeadVocal(vocal, {chorus}, params, harmony);
  shapeRhythmSyncLeadMotif(motif, vocal, {chorus}, harmony);

  std::vector<int> sung;
  for (const NoteEvent& note : vocal.notes()) {
    if (note.start_tick >= phrase_start) sung.push_back(note.note);
  }
  ASSERT_EQ(sung.size(), 3u);
  std::string line;
  for (int pitch : sung) line += std::to_string(pitch) + " ";
  ASSERT_GT(sung.front(), 74) << "the phrase was not moved: " << line;
  EXPECT_TRUE(chordOrTensionContains(sung.back() % 12, kChange, harmony))
      << "the pushed note is held into G on a pitch G has no place for: " << line;
}

}  // namespace
}  // namespace midisketch

// ============================================================================
// Replayed hook chant and the transition pickup
// ============================================================================

#include "track/vocal/phrase_cache.h"

namespace midisketch {
namespace {

TEST(HookRepetitionTest, BetrayalOnAReplayLeavesTheChantRunAlone) {
  // The cached chorus head can open on a chant; a betrayal reached on a replay
  // varies the notes around it and keeps every run note as it was.
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  std::mt19937 rng(20260903);
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  ASSERT_EQ(tmpl.betrayal_threshold, 3);

  std::vector<NoteEvent> original = makeHookHead(67);
  for (size_t i = 0; i < 4; ++i) {
    original[i].note = 67;
    original[i].is_syllabic_subdivision = true;
  }

  bool betrayed = false;
  for (int occurrence = 0; occurrence < 3; ++occurrence) {
    std::vector<NoteEvent> replayed = original;
    betrayed = designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79) || betrayed;
    for (size_t i = 0; i < 4; ++i) {
      EXPECT_EQ(replayed[i].note, original[i].note) << "occurrence " << occurrence << " note " << i;
      EXPECT_EQ(replayed[i].duration, original[i].duration);
    }
  }
  EXPECT_TRUE(betrayed) << "the threshold was never reached, so nothing was exercised";
  EXPECT_EQ(designer.hookRepetitionCount(), 3);
}

TEST(HookRepetitionTest, AReplayedPitchVariationIsOneTheVocalWalkKeeps) {
  // The walk that resolves the restated chorus snaps an illegal pitch back onto a
  // chord tone, so a variation written as one never sounds. The replay takes
  // only pitches the walk would keep, read with the walk's own neighbourhood.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  ASSERT_EQ(tmpl.betrayal_threshold, 3);

  // A stepwise line falling onto a long downbeat C: its varied last note has no
  // step to leave by, and the leap into the middle note's variation has none to arrive by.
  const uint8_t line[] = {72, 71, 69, 67, 65, 64, 62, 60};
  std::vector<NoteEvent> original;
  for (size_t i = 0; i < 7; ++i) {
    original.push_back(
        NoteEventTestHelper::create(static_cast<Tick>(i) * TICK_EIGHTH, TICK_EIGHTH, line[i], 90));
  }
  original.push_back(NoteEventTestHelper::create(TICKS_PER_BAR, TICK_HALF, line[7], 90));

  int varied = 0;
  for (uint32_t seed = 1; seed <= 40; ++seed) {
    MelodyDesigner designer;
    std::mt19937 rng(seed);
    for (int occurrence = 0; occurrence < 3; ++occurrence) {
      std::vector<NoteEvent> replayed = original;
      designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79);
      for (size_t i = 0; i < replayed.size(); ++i) {
        if (replayed[i].note == original[i].note) continue;
        ++varied;
        EXPECT_NE(melody::classifyVocalTone(harmony, replayed[i].note,
                                            melody::adjacentNeighborhood(replayed, i, replayed)),
                  melody::ToneLegality::Illegal)
            << "seed " << seed << " note " << i << " pitch " << int(replayed[i].note);
      }
    }
  }
  EXPECT_GT(varied, 0) << "no pitch variation was written, so nothing was exercised";
}

// A head of eighth notes the restated chorus replays, closed by a half note on
// the next downbeat. Only the last note (LastPitch) and the middle one
// (SingleLeap) are ever asked to change pitch.
std::vector<NoteEvent> makeReplayHead(const std::vector<uint8_t>& pitches) {
  std::vector<NoteEvent> head;
  for (size_t i = 0; i + 1 < pitches.size(); ++i) {
    head.push_back(NoteEventTestHelper::create(static_cast<Tick>(i) * TICK_EIGHTH, TICK_EIGHTH,
                                               pitches[i], 90));
  }
  head.push_back(NoteEventTestHelper::create(TICKS_PER_BAR, TICK_HALF, pitches.back(), 90));
  return head;
}

bool isAskedToChangePitch(size_t index, size_t head_size) {
  return index == head_size - 1 || index == head_size / 2;
}

TEST(HookRepetitionTest, AReplayedHeadNoteNobodyAskedToChangeReturnsAsCached) {
  // A restated chorus head is the hook. A note the variation leaves alone and
  // the vocal walk keeps comes back at its cached pitch, however short it is.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  // Every pitch is a chord tone, so the walk keeps each one where it stands.
  const std::vector<NoteEvent> original = makeReplayHead({60, 64, 67, 72, 67, 64, 67, 64});

  int replays = 0;
  for (uint32_t seed = 1; seed <= 40; ++seed) {
    MelodyDesigner designer;
    std::mt19937 rng(seed);
    for (int occurrence = 0; occurrence < 3; ++occurrence) {
      std::vector<NoteEvent> replayed = original;
      if (!designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79)) continue;
      ++replays;
      for (size_t i = 0; i < replayed.size(); ++i) {
        if (isAskedToChangePitch(i, replayed.size())) continue;
        EXPECT_EQ(replayed[i].note, original[i].note) << "seed " << seed << " note " << i;
      }
    }
  }
  EXPECT_GT(replays, 0) << "the head was never replayed, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedHeadNoteTheWalkRefusesIsReplacedByOneItKeeps) {
  // A cached pitch the walk would snap away is not written back as it was: the
  // replay picks again among the pitches the walk keeps, so what it writes is
  // what is heard.
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  // The D is leapt into and leapt out of: no figure licenses it.
  constexpr size_t kRefused = 2;
  const std::vector<NoteEvent> original = makeReplayHead({72, 67, 62, 72, 67, 64, 67, 64});
  ASSERT_EQ(melody::classifyVocalTone(harmony, original[kRefused].note,
                                      melody::adjacentNeighborhood(original, kRefused, original)),
            melody::ToneLegality::Illegal);

  int replays = 0;
  for (uint32_t seed = 1; seed <= 40; ++seed) {
    MelodyDesigner designer;
    std::mt19937 rng(seed);
    for (int occurrence = 0; occurrence < 3; ++occurrence) {
      std::vector<NoteEvent> replayed = original;
      if (!designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79)) continue;
      ++replays;
      EXPECT_NE(
          melody::classifyVocalTone(harmony, replayed[kRefused].note,
                                    melody::adjacentNeighborhood(replayed, kRefused, replayed)),
          melody::ToneLegality::Illegal)
          << "seed " << seed << " pitch " << int(replayed[kRefused].note);
    }
  }
  EXPECT_GT(replays, 0) << "the head was never replayed, so nothing was exercised";
}

// Eight head notes and the note after them; every note abuts its successor except where
// `rest_after` leaves a rest of `rest` ticks.
std::vector<NoteEvent> makeAbuttingHead(int rest_after, Tick rest = TICK_EIGHTH) {
  const uint8_t line[] = {60, 64, 67, 72, 67, 64, 60, 64, 67};
  std::vector<NoteEvent> notes;
  Tick start = 0;
  for (int i = 0; i < 9; ++i) {
    notes.push_back(NoteEventTestHelper::create(start, TICK_EIGHTH, line[i], 90));
    start += TICK_EIGHTH + (i == rest_after ? rest : 0);
  }
  return notes;
}

// A stub whose one chord change, at `change` (none when 0), hears every note held over it as a
// non-chord tone.
class OneChordChangeHarmony : public test::StubHarmonyContext {
 public:
  explicit OneChordChangeHarmony(Tick change) : change_(change) {}
  ChordBoundaryInfo analyzeChordBoundary(uint8_t /*pitch*/, Tick start,
                                         Tick duration) const override {
    ChordBoundaryInfo info;
    info.safe_duration = duration;
    if (change_ == 0 || start >= change_ || start + duration <= change_) return info;
    info.boundary_tick = change_;
    info.overlap_ticks = start + duration - change_;
    info.safety = CrossBoundarySafety::NonChordTone;
    info.safe_duration = change_ - start;
    return info;
  }

 private:
  Tick change_;
};

// Replays the head across seeds; counts head notes made longer and shorter, and expects no head
// note to run into its successor. `off_grid_shorter` counts shortened notes ending off the 16th
// grid; `crossing` counts lengthened notes held over `change`.
std::pair<int, int> replayDurationChanges(const std::vector<NoteEvent>& original,
                                          int* off_grid_shorter = nullptr, Tick change = 0,
                                          int* crossing = nullptr) {
  OneChordChangeHarmony harmony(change);
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  const MelodyTemplate& tmpl = getTemplate(MelodyTemplateId::RunUpTarget);
  int longer = 0, shorter = 0;
  for (uint32_t seed = 1; seed <= 60; ++seed) {
    MelodyDesigner designer;
    std::mt19937 rng(seed);
    for (int occurrence = 0; occurrence < 3; ++occurrence) {
      std::vector<NoteEvent> replayed = original;
      designer.replayHookOccurrence(tmpl, replayed, harmony, rng, 55, 79);
      for (size_t i = 0; i + 1 < replayed.size(); ++i) {
        longer += replayed[i].duration > original[i].duration;
        shorter += replayed[i].duration < original[i].duration;
        if (off_grid_shorter && replayed[i].duration < original[i].duration) {
          *off_grid_shorter +=
              (replayed[i].start_tick + replayed[i].duration) % TICK_SIXTEENTH != 0;
        }
        if (crossing && replayed[i].duration > original[i].duration) {
          *crossing += replayed[i].start_tick < change &&
                       replayed[i].start_tick + replayed[i].duration > change;
        }
        EXPECT_LE(replayed[i].start_tick + replayed[i].duration, replayed[i + 1].start_tick)
            << "seed " << seed << " note " << i;
      }
    }
  }
  return {longer, shorter};
}

TEST(HookRepetitionTest, AReplayedExtensionTakesTheLatestHeadNoteWithRoom) {
  // The last head note abuts the note after it, so lengthening it is clipped back
  // before it sounds. The extension goes to the latest note with a rest after it.
  const auto [longer, shorter] = replayDurationChanges(makeAbuttingHead(5));
  EXPECT_GT(longer, 0) << "no extension was written, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedExtensionLeavesTheHeadsOnlyBreath) {
  // The head's one rest is a 16th, exactly the room the note before it has: lengthening
  // that note would sing through the breath, so the replay rests instead.
  const auto [longer, shorter] = replayDurationChanges(makeAbuttingHead(5, TICK_SIXTEENTH));
  EXPECT_EQ(longer, 0);
  EXPECT_GT(shorter, 0) << "no rest was written, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedExtensionWithNoRoomRestsInstead) {
  // No head note has a rest after it: the replay rests before the last note rather
  // than writing an extension nothing can keep.
  const auto [longer, shorter] = replayDurationChanges(makeAbuttingHead(-1));
  EXPECT_EQ(longer, 0);
  EXPECT_GT(shorter, 0) << "no rest was written, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedExtensionTakesNoRoomTheChordChangeWouldCutBack) {
  // The only note with room is held into a chord change as a non-chord tone if extended, and the
  // final vocal clip would end it on the change again: the replay rests instead.
  const std::vector<NoteEvent> head = makeAbuttingHead(5);
  const Tick change = head[5].start_tick + head[5].duration;
  int crossing = 0;
  const auto [longer, shorter] = replayDurationChanges(head, nullptr, change, &crossing);
  EXPECT_EQ(crossing, 0);
  EXPECT_EQ(longer, 0);
  EXPECT_GT(shorter, 0) << "no rest was written, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedRestEndsOnTheSixteenthGrid) {
  // Two thirds of an eighth ends a third of the way into a 16th: the rest the replay writes
  // before the head's last note ends the note before it on the grid instead.
  int off_grid = 0;
  const auto [longer, shorter] = replayDurationChanges(makeAbuttingHead(2), &off_grid);
  EXPECT_EQ(off_grid, 0);
  EXPECT_GT(shorter, 0) << "no rest was written, so nothing was exercised";
}

TEST(HookRepetitionTest, AReplayedRestTheNoteBeforeTheLastCannotHoldGoesEarlier) {
  // Two thirds of a 16th floors to nothing on the grid, so the rest goes to the latest earlier
  // head note that can end on the grid after its start.
  std::vector<NoteEvent> head = makeAbuttingHead(2);
  head[6].duration = TICK_SIXTEENTH;
  int off_grid = 0;
  const auto [longer, shorter] = replayDurationChanges(head, &off_grid);
  EXPECT_EQ(off_grid, 0);
  EXPECT_GT(shorter, 0) << "no rest was written, so nothing was exercised";
}

MelodyDesigner::SectionContext pickupContext(const SectionTransition& transition) {
  MelodyDesigner::SectionContext ctx;
  ctx.section_type = SectionType::B;
  ctx.section_start = 0;
  ctx.section_end = 2 * TICKS_PER_BAR;
  ctx.section_bars = 2;
  ctx.vocal_low = 55;
  ctx.vocal_high = 84;
  ctx.max_leap_semitones = 12;
  ctx.tessitura = calculateTessitura(ctx.vocal_low, ctx.vocal_high);
  ctx.tessitura.center = 67;
  ctx.transition_to_next = &transition;
  return ctx;
}

TEST(TransitionLeadingToneTest, PickupSitsAtTheEndOfAnyBreath) {
  // The table pickup is written whatever breath the phrase ends on: after a
  // long rest, and after a line sung up to the section end, which gives a
  // breath back in front of it. Switched off, none is written.
  MelodyDesigner designer;
  test::StubHarmonyContext harmony;
  harmony.setAllPitchesSafe(true);
  harmony.setChordDegree(0);
  harmony.setChordTones({0, 4, 7});
  SectionTransition transition{SectionType::B, SectionType::Chorus, 0, 1, true};
  const auto ctx = pickupContext(transition);
  const Tick pickup = ctx.section_end - TICKS_PER_BEAT / 4;

  for (Tick last_end : {ctx.section_end - TICK_HALF, ctx.section_end}) {
    std::vector<NoteEvent> notes = {
        NoteEventTestHelper::create(0, TICKS_PER_BAR, 64, 90),
        NoteEventTestHelper::create(TICKS_PER_BAR, last_end - TICKS_PER_BAR, 67, 90)};
    designer.applyTransitionApproach(notes, ctx, harmony);
    ASSERT_EQ(notes.size(), 3u) << "no pickup after a line ending at " << last_end;
    EXPECT_EQ(notes.back().start_tick, pickup);
    const NoteEvent& before = notes[1];
    EXPECT_GE(pickup - (before.start_tick + before.duration), kMinBreathTicks);
  }

  auto off = pickupContext(transition);
  off.use_leading_tone = false;
  std::vector<NoteEvent> notes = {NoteEventTestHelper::create(0, TICKS_PER_BAR, 64, 90)};
  designer.applyTransitionApproach(notes, off, harmony);
  EXPECT_EQ(notes.size(), 1u);
}

TEST(VocalCeilingTest, TheTopUnderAHookIsTheHighestScaleToneBelowItsPeak) {
  std::vector<Section> built;
  const SectionType types[] = {SectionType::B, SectionType::Chorus};
  for (uint8_t idx = 0; idx < 2; ++idx) {
    Section section(types[idx]);
    section.start_bar = static_cast<uint8_t>(2 * idx);
    section.start_tick = 2 * idx * TICKS_PER_BAR;
    section.bars = 2;
    built.push_back(section);
  }
  int snapped = 0;
  for (uint8_t vocal_high : {76, 78, 84}) {
    for (int peak = 62; peak <= 86; ++peak) {
      const ChorusPeaks peaks{static_cast<uint8_t>(peak), {}};
      const int bound = std::min<int>(vocal_high, peak - 1);
      const int top = vocalCeilingAt(0, built, peaks, vocal_high);
      EXPECT_TRUE(isScaleTone(top % 12)) << "peak " << peak << " high " << int{vocal_high};
      EXPECT_LE(top, bound) << "peak " << peak << " high " << int{vocal_high};
      for (int between = top + 1; between <= bound; ++between) {
        EXPECT_FALSE(isScaleTone(between % 12)) << "peak " << peak << " high " << int{vocal_high}
                                                << ": " << between << " is a higher top";
      }
      if (top < bound) ++snapped;
      // The hook itself keeps the configured range.
      EXPECT_EQ(vocalCeilingAt(2 * TICKS_PER_BAR, built, peaks, vocal_high), vocal_high);
    }
  }
  EXPECT_GT(snapped, 0) << "No peak asked had a non-scale tone under it";
}

}  // namespace
}  // namespace midisketch
